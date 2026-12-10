// Teste de host da camada de radio completa do Qualcomm Atheros QCA9565 (arch/qca9565/*).
// Simula em memoria o silicio AR9565 (PCI 168C:0036, Dell Inspiron 15 5558):
//   - Acordar RTC (AR_RTC_FORCE_WAKE -> AR_RTC_STATUS_ON), AR_SREV, reset frio/quente e PLL 40 MHz.
//   - Leitura OTP (AR_OTP_BASE + AR_OTP_STATUS), decodificacao de blocos comprimidos (NONE/PAIRS/BLOCK),
//     validacao de checksum XOR-16 e rejeicao de bloco corrompido.
//   - Sintonia de canais 2,4 GHz (1..14), calculo do sintetizador fracionario 40 MHz e mitigacao de espurio 2464 MHz.
//   - Calibracoes AGC, Noise Floor (mediana de 5 amostras), IQ e DC offset.
//   - Potencia TX por taxa (CCK/OFDM/HT20/HT40) com teto CTL por borda de banda.
//   - ANI (Adaptive Noise Immunity) e coexistencia Bluetooth MCI (AR_BTCOEX_CTRL / WL_WEIGHTS).
//   - Motor EDMA TX (QCU 0 Dados / QCU 1 Mgmt, descritor 128B, multi-rate retry, TX Status Ring, RateControl).
//   - Motor EDMA RX (AR_LP_RXDP, RxStatus 48B, extracao RSSI real, remocao FCS, rejeicao CRC/PHY, reposicao).
//   - KeyCache de hardware (128 slots em 0x8800) e recuperacao de erro fatal via service_irq().
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "../arch/qca9565/radio.hpp"

namespace {

int g_pass = 0, g_fail = 0;
#define CHECK(c, m) do { if (c) { ++g_pass; } else { ++g_fail; std::printf("FAIL: %s (L%d)\n", m, __LINE__); } } while (0)

// Monta imagem EEPROM plana valida para AR9565 (0x50 bytes)
std::vector<uint8_t> make_flat_eeprom(const uint8_t mac[6]) {
    std::vector<uint8_t> img(0x50, 0);
    img[0] = uint8_t(qca9565::EEP_MAGIC_AR9565 & 0xFFu);
    img[1] = uint8_t(qca9565::EEP_MAGIC_AR9565 >> 8);
    img[2] = 0x60; img[3] = 0x00; // reg_dmn[0]
    img[4] = 0x1F; img[5] = 0x00; // reg_dmn[1]
    std::memcpy(&img[6], mac, 6);
    img[0x0C] = 0x01; // tx_mask 1x1
    img[0x0D] = 0x01; // rx_mask 1x1
    img[0x0E] = 0x07; // bt_coex=1, ant_div=3
    img[0x0F] = 28;   // temp_slope
    const uint8_t fbins[8] = {112, 122, 132, 142, 152, 162, 172, 184};
    for (int i = 0; i < 8; ++i) {
        img[0x10 + i] = fbins[i];
        img[0x18 + i] = uint8_t(19);
        img[0x20 + i] = uint8_t(static_cast<int8_t>(-96));
    }
    for (int i = 0; i < 4; ++i) img[0x28 + i] = 36; // CCK 18 dBm
    for (int i = 0; i < 4; ++i) img[0x2C + i] = 34; // OFDM 17 dBm
    for (int i = 0; i < 14; ++i) img[0x30 + i] = 34; // HT20 17 dBm
    for (int i = 0; i < 14; ++i) img[0x3E + i] = 32; // HT40 16 dBm
    img[0x4C] = 30; // CTL edge low (ch 1) = 15 dBm
    img[0x4D] = 36; // CTL mid = 18 dBm
    img[0x4E] = 28; // CTL edge high (ch 11..13) = 14 dBm
    return img;
}

// Empacota um bloco AR9300 comprimido (code, payload, checksum XOR-16)
std::vector<uint8_t> pack_eep_block(uint8_t code, const std::vector<uint8_t>& payload, uint8_t maj = 2, uint8_t min = 1) {
    uint32_t hdr = (uint32_t(code & 7u)) | (uint32_t(payload.size() & 0xFFFu) << 8) |
                   (uint32_t(maj & 0xFu) << 20) | (uint32_t(min) << 24);
    uint16_t csum = qca9565::compute_xor16(payload.data(), payload.size());
    std::vector<uint8_t> out;
    out.push_back(uint8_t(hdr)); out.push_back(uint8_t(hdr >> 8));
    out.push_back(uint8_t(hdr >> 16)); out.push_back(uint8_t(hdr >> 24));
    out.insert(out.end(), payload.begin(), payload.end());
    out.push_back(uint8_t(csum)); out.push_back(uint8_t(csum >> 8));
    return out;
}

// Simulador de registradores MMIO + OTP + EDMA do QCA9565
struct FakeQca9565Hw {
    std::unordered_map<uint32_t, uint32_t> regs;
    uint8_t otp[qca9565::AR_OTP_SIZE_BYTES]{};
    bool    otp_loaded = false;
    int32_t sim_nf_dbm = -94;
    uint32_t pending_isr = 0;
    uint32_t rx_fifo_pushes = 0;
    uint32_t tx_kicks = 0;
    uint32_t last_tx_qcu = 0;
    uint32_t last_txdp = 0;
    std::vector<uint32_t> rx_fifo;

    FakeQca9565Hw() {
        regs[qca9565::AR_SREV] = (qca9565::SREV_VERSION_AR9565 << qca9565::SREV_VERSION_SHIFT) | 0x01u;
        regs[qca9565::AR_RTC_STATUS] = qca9565::AR_RTC_STATUS_SLEEP;
    }

    void load_otp(const std::vector<uint8_t>& blob) {
        std::memset(otp, 0, sizeof(otp));
        size_t n = blob.size() < sizeof(otp) ? blob.size() : sizeof(otp);
        std::memcpy(otp, blob.data(), n);
        otp_loaded = true;
    }

    static uint32_t rd32(void* ctx, uint32_t reg) {
        auto* hw = static_cast<FakeQca9565Hw*>(ctx);
        if (reg >= qca9565::AR_OTP_BASE && reg < qca9565::AR_OTP_BASE + qca9565::AR_OTP_SIZE_BYTES) {
            uint32_t off = reg - qca9565::AR_OTP_BASE;
            hw->regs[qca9565::AR_OTP_STATUS] = qca9565::AR_OTP_STATUS_VALID;
            return uint32_t(hw->otp[off]) | (uint32_t(hw->otp[off + 1]) << 8) |
                   (uint32_t(hw->otp[off + 2]) << 16) | (uint32_t(hw->otp[off + 3]) << 24);
        }
        if (reg == qca9565::AR_PHY_CCA0) {
            uint32_t nf9 = static_cast<uint32_t>(hw->sim_nf_dbm) & 0x1FFu;
            return nf9 << qca9565::AR_PHY_MINCCA_PWR_SH;
        }
        if (reg == qca9565::AR_ISR_RAC) {
            uint32_t v = hw->pending_isr;
            hw->pending_isr = 0;
            return v;
        }
        auto it = hw->regs.find(reg);
        return it != hw->regs.end() ? it->second : 0u;
    }

    static void wr32(void* ctx, uint32_t reg, uint32_t val) {
        auto* hw = static_cast<FakeQca9565Hw*>(ctx);
        hw->regs[reg] = val;
        if (reg == qca9565::AR_RTC_FORCE_WAKE) {
            hw->regs[qca9565::AR_RTC_STATUS] = (val & qca9565::AR_RTC_FORCE_WAKE_EN)
                                               ? qca9565::AR_RTC_STATUS_ON
                                               : qca9565::AR_RTC_STATUS_SLEEP;
        } else if (reg == qca9565::AR_RTC_RESET && (val & qca9565::AR_RTC_RESET_EN)) {
            hw->regs[qca9565::AR_RTC_STATUS] = qca9565::AR_RTC_STATUS_ON;
        } else if (reg == qca9565::AR_PHY_AGC_CONTROL) {
            // Simula conclusao imediata das calibracoes AGC/NF
            hw->regs[reg] = val & ~(qca9565::AR_PHY_AGC_CONTROL_CAL | qca9565::AR_PHY_AGC_CONTROL_NF);
        } else if (reg == qca9565::AR_PHY_TIMING4) {
            hw->regs[reg] = val & ~qca9565::AR_PHY_TIMING4_DO_CAL;
        } else if (reg == qca9565::AR_LP_RXDP) {
            ++hw->rx_fifo_pushes;
            hw->rx_fifo.push_back(val);
        } else if (reg >= qca9565::AR_Q0_TXDP && reg < qca9565::AR_Q0_TXDP + 40u) {
            hw->last_tx_qcu = (reg - qca9565::AR_Q0_TXDP) / 4u;
            hw->last_txdp = val;
        } else if (reg == qca9565::AR_Q_TXE && val != 0) {
            ++hw->tx_kicks;
        }
    }

    static void udelay(void*, uint32_t) {}

    qca9565::HalIo io() { return qca9565::HalIo{this, &rd32, &wr32, &udelay}; }
};

} // namespace

int main() {
    // 1. Testes unitarios de OTP / EEPROM (compressao NONE, PAIRS, BLOCK e checksum invalido)
    {
        const uint8_t mac[6] = {0x74, 0xE5, 0x43, 0x55, 0x58, 0x9A};
        auto flat = make_flat_eeprom(mac);
        auto stream = pack_eep_block(qca9565::EEP_COMP_NONE, flat);
        qca9565::EepromData eep{};
        CHECK(qca9565::decode_compressed_stream(stream.data(), stream.size(), eep), "EEPROM bloco NONE valido");
        CHECK(eep.valid && std::memcmp(eep.mac, mac, 6) == 0 && eep.bt_coex_enabled, "MAC e flags extraidos da EEPROM");
        CHECK(eep.ctl_edge_low_half_dbm == 30 && eep.ctl_edge_high_half_dbm == 28, "limites CTL extraidos");

        // Corromper 1 byte -> checksum XOR-16 deve recusar
        auto bad = stream;
        bad[10] ^= 0x80u;
        qca9565::EepromData eep_bad{};
        CHECK(!qca9565::decode_compressed_stream(bad.data(), bad.size(), eep_bad), "EEPROM corrompida recusada pelo XOR-16");

        // Bloco delta (PAIRS) alterando ultimo byte do MAC sobre bloco base
        std::vector<uint8_t> delta = {0x0B, 0x01, 0xBB}; // pula 11 bytes (offset 0x0B = mac[5]), grava 1 byte = 0xBB
        auto stream2 = stream;
        auto blk2 = pack_eep_block(qca9565::EEP_COMP_PAIRS, delta);
        stream2.insert(stream2.end(), blk2.begin(), blk2.end());
        qca9565::EepromData eep2{};
        CHECK(qca9565::decode_compressed_stream(stream2.data(), stream2.size(), eep2) &&
              eep2.blocks_decoded == 2 && eep2.mac[5] == 0xBB, "EEPROM delta PAIRS aplicado sobre bloco base");
    }

    // 2. Sintetizador RF 2,4 GHz e duracao de quadros
    {
        auto d1 = qca9565::compute_synth_2g_40mhz(2412);
        auto d6 = qca9565::compute_synth_2g_40mhz(2437);
        auto d11 = qca9565::compute_synth_2g_40mhz(2462);
        CHECK((d1.synth_ctrl & 0x1FFu) == 60u && (d6.synth_ctrl & 0x1FFu) == 60u && (d11.synth_ctrl & 0x1FFu) == 61u,
              "divisor inteiro do sintetizador 40 MHz para ch 1/6/11");
        CHECK(d1.synth_frac < d6.synth_frac, "parte fracionaria monotonicamente crescente entre ch 1 e ch 6");
        CHECK(qca9565::compute_frame_duration_us(1500, qca9565::kRates[0]) >
              qca9565::compute_frame_duration_us(1500, qca9565::kRates[17]),
              "duracao 1 Mbps CCK > MCS7 65 Mbps");
    }

    // 3. Bring-up completo do Qca9565Radio sobre FakeQca9565Hw
    static qca9565::DmaArena arena{};
    FakeQca9565Hw hw;
    const uint8_t dell_mac[6] = {0x34, 0xE6, 0xAD, 0x55, 0x58, 0x01};
    hw.load_otp(pack_eep_block(qca9565::EEP_COMP_NONE, make_flat_eeprom(dell_mac)));

    qca9565::Qca9565Radio radio;
    CHECK(radio.init(hw.io(), &arena), "Qca9565Radio::init() completo");
    CHECK(radio.ready() && radio.eeprom().from_otp && std::memcmp(radio.mac(), dell_mac, 6) == 0,
          "MAC real lido da OTP e programado no hardware");
    // Tabelas reais da Qualcomm (ath9k, ISC) gravadas na ordem de ar9003_hw_process_ini: 0x8170 vem de mac_core.
    uint32_t ini_expected = 0;
    auto count_w = [&](uint32_t, uint32_t) { ++ini_expected; };
    qca9565::process_ini_2g(count_w, false);
    CHECK(hw.regs[0x8170u] == 0x18486200u && radio.phy().ini_writes() == ini_expected && ini_expected > 700u,
          "tabelas reais do AR9565 gravadas inteiras (mac_core 0x8170 = 0x18486200)");
    CHECK(hw.rx_fifo_pushes == qca9565::DmaArena::RX_RING_N, "32 buffers RX enfileirados em AR_LP_RXDP");
    CHECK(radio.phy().cal_stats().agc_ok >= 1 && radio.phy().cal_stats().nf_ok >= 1 &&
          radio.phy().cal_stats().iq_ok >= 1 && radio.phy().cal_stats().dc_ok >= 1,
          "calibracoes AGC/NF/IQ/DC executadas no init");
    CHECK(radio.phy().last_tx_power_cap() == 30u, "canal 1 respeita teto CTL borda inferior (15.0 dBm)");

    // 4. Troca de canal: ch 6 (miolo, sem espurio) -> ch 11 (borda superior + espurio 2464 MHz)
    CHECK(radio.set_channel(6, false) && radio.current_channel() == 6 &&
          radio.phy().last_tx_power_cap() == 36u,
          "canal 6: potencia 18 dBm");
    CHECK(radio.set_channel(11, false) && radio.current_channel() == 11 &&
          radio.phy().last_tx_power_cap() == 28u &&
          hw.regs[qca9565::AR9565_PHY_SYNTH7] == ((((82u << 17) | 8738u) << 2) | (1u << 30) | (1u << 31)) &&
          hw.regs[qca9565::AR9565_PHY_SYNTH_CONTROL] == (1u << 29),
          "canal 11 (2462 MHz): sintetizador pela formula do ath9k (chansel 82, frac 8738) e teto CTL 14 dBm");
    CHECK(qca9565::chansel_2g(2412) == ((80u << 17) | 0xCCCCu), "canal 1: chansel 80, frac 0xCCCC (ref 40 MHz)");
    {
        const uint32_t d1 = hw.regs[qca9565::AR9565_CH0_BB_DPLL1], d2 = hw.regs[qca9565::AR9565_CH0_BB_DPLL2];
        CHECK((d1 >> 27) == 0x5u && ((d1 >> 18) & 0x1FFu) == 0x58u && (d1 & 0x3FFFFu) == 0u &&
              ((d2 >> 19) & 0x7Fu) == 0x40u && ((d2 >> 26) & 0xFu) == 0x4u && !(d2 & 0x00010000u) && (d2 & 0x40000000u),
              "PLL do AR9565 pelo BB DPLL com os valores do ath9k (refdiv 5, nini 0x58, kd 0x40, ki 4, ligado)");
    }
    CHECK(!radio.set_channel(15, false), "canal invalido 15 recusado");
    CHECK(radio.step_scan_channel() && radio.current_channel() == 12, "step_scan_channel avanca 11 -> 12");

    // 5. TX EDMA: quadro de gerenciamento (QCU 1, 1 Mbps) e quadro de dados (QCU 0, MCS0)
    uint8_t probe_req[48]{};
    probe_req[0] = 0x40; // Management Probe Request (type=0)
    probe_req[4] = 0xFF; probe_req[5] = 0xFF; probe_req[6] = 0xFF;
    probe_req[7] = 0xFF; probe_req[8] = 0xFF; probe_req[9] = 0xFF;
    CHECK(radio.tx_frame(probe_req, sizeof(probe_req)), "TX Probe Request enfileirado");
    CHECK(hw.last_tx_qcu == qca9565::Qca9565Radio::QCU_MGMT && hw.tx_kicks == 1, "Mgmt roteado para QCU 1");
    CHECK((arena.tx_desc[0].ds_ctl11 & qca9565::TXCTL11_NO_ACK) != 0 &&
          (arena.tx_desc[0].ds_ctl14 & 0xFFu) == 0x1Bu, "Broadcast Mgmt sem ACK em 1 Mbps CCK");

    uint8_t data_frame[600]{};
    data_frame[0] = 0x08; // Data frame (type=2)
    data_frame[4] = 0xAA; // Unicast
    CHECK(radio.tx_frame(data_frame, sizeof(data_frame)), "TX Data 600B enfileirado");
    CHECK(hw.last_tx_qcu == qca9565::Qca9565Radio::QCU_DATA && hw.tx_kicks == 2, "Data roteado para QCU 0");
    CHECK((arena.tx_desc[1].ds_ctl11 & qca9565::TXCTL11_RTS_ENA) != 0 &&
          (arena.tx_desc[1].ds_ctl14 & 0xFFu) == 0x80u, "Data >512B com RTS habilitado e MCS0");

    // Simular 8 conclusoes TX OK sem retry -> RateControl deve subir de MCS0 (10) para MCS1 (11)
    size_t idx_before = radio.rate_control().cur_idx;
    for (int i = 0; i < 8; ++i) {
        arena.tx_status[i].status3 = qca9565::TXS3_FRM_XMIT_OK;
        arena.tx_status[i].status4 = 0u;
        arena.tx_status[i].status8 = qca9565::TXS8_TX_DONE;
    }
    CHECK(radio.reap_tx_status() == 8 && radio.rate_control().cur_idx == idx_before + 1,
          "TX Status Ring colhido e RateControl subiu para MCS1");

    // 6. RX EDMA: quadro valido com FCS + RSSI real, e quadro com CRC error descartado
    {
        // Slot 0: quadro com CRC error -> deve ser descartado e reposto
        auto* st0 = reinterpret_cast<qca9565::RxStatus*>(arena.rx_buf[0]);
        st0->status2  = 64u;
        st0->status11 = qca9565::RXS11_RX_DONE | qca9565::RXS11_CRC_ERR;

        // Slot 1: beacon valido de 44 bytes (40B payload + 4B FCS), rssi_rel = +32 dB -> -94 + 32 = -62 dBm
        auto* st1 = reinterpret_cast<qca9565::RxStatus*>(arena.rx_buf[1]);
        st1->status2  = 44u;
        st1->status5  = 32u << 24;
        st1->status11 = qca9565::RXS11_RX_DONE | qca9565::RXS11_RX_FRAME_OK;
        uint8_t* p1 = arena.rx_buf[1] + sizeof(qca9565::RxStatus);
        p1[0] = 0x80; // Beacon
        p1[39] = 0x42;

        uint8_t rx_out[128]{};
        int8_t rssi = 0;
        uint32_t pushes_before = hw.rx_fifo_pushes;
        size_t got = radio.rx_frame(rx_out, sizeof(rx_out), &rssi);
        CHECK(got == 40u && rx_out[0] == 0x80 && rx_out[39] == 0x42, "RX EDMA entregou quadro valido sem FCS");
        CHECK(rssi <= -55 && rssi >= -70, "RSSI calculado a partir do Noise Floor calibrado");
        CHECK(radio.stats().rx_crc_err == 1 && radio.stats().rx_frames == 1, "quadro CRC error descartado e contabilizado");
        CHECK(hw.rx_fifo_pushes == pushes_before + 2, "ambos os buffers RX devolvidos ao AR_LP_RXDP");
    }

    // 7. KeyCache de hardware, ANI e recuperacao de IRQ fatal
    {
        const uint8_t tk[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
        CHECK(radio.keycache_set(4, qca9565::AR_KEYTABLE_TYPE_AES, tk, 16, dell_mac), "KeyCache CCMP slot 4 gravado");
        uint32_t base4 = qca9565::AR_KEYTABLE_BASE + 4u * 32u;
        CHECK((hw.regs[base4 + 0x1Cu] & qca9565::AR_KEYTABLE_VALID) != 0 &&
              hw.regs[base4 + 0x14u] == qca9565::AR_KEYTABLE_TYPE_AES, "registradores KeyCache validos");
        radio.keycache_clear(4);
        CHECK(hw.regs[base4 + 0x1Cu] == 0u, "KeyCache slot 4 limpo");

        // ANI com muitos erros OFDM deve elevar noise_immunity_level
        hw.regs[qca9565::AR_PHY_ERR_1] = 500u;
        hw.regs[qca9565::AR_PHY_ERR_2] = 0u;
        radio.periodic_calibrate();
        CHECK(radio.phy().ani_state().noise_immunity_level == 1u && radio.phy().ani_state().adjustments == 1u,
              "ANI elevou imunidade a ruido sob alta taxa de erros OFDM");

        // IRQ FATAL deve acionar warm reset e manter canal atual
        uint8_t ch_before = radio.current_channel();
        hw.pending_isr = qca9565::AR_ISR_FATAL;
        uint32_t isr = radio.service_irq();
        CHECK((isr & qca9565::AR_ISR_FATAL) != 0 && radio.stats().fatal_resets == 1 &&
              radio.current_channel() == ch_before, "service_irq recuperou AR_ISR_FATAL preservando canal");
    }

    radio.shutdown();
    CHECK(!radio.ready() && hw.regs[qca9565::AR_IER] == 0u, "shutdown desliga IRQ e poe radio em sleep");

    std::printf("[qca9565_radio] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
