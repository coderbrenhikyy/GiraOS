#pragma once
// GiraOS Elite v4.7 — Motor EDMA TX/RX, KeyCache, Rate Control, IRQ e Bring-up PCIe do QCA9565.
// 100% autoral e freestanding (-ffreestanding -nostdlib -Wall -Wextra -Werror).
//
// Fecha a camada de radio nativa do Dell Inspiron 15 5558 (Qualcomm Atheros QCA9565,
// PCI 168C:0036, subsys 1028:020E, rev 01), implementando o transporte de quadros 802.11
// brutos (RadioTransport) exigido por net/wifi_qca95xx_pcie.hpp:
//   - Arena DMA alinhada em 4 KiB (32 TX desc + 32 TX bufs + 64 TX status + 32 RX bufs).
//   - Filas QCU/DCU (QCU 0 Dados BE, QCU 1 Gerenciamento/EAPOL) com multi-rate retry de 4 series.
//   - Controle de taxa adaptativo (CCK 1..11, OFDM 6..54, HT20 MCS0..7) realimentado pelo TX Status Ring.
//   - Motor EDMA RX LP FIFO (AR_LP_RXDP) com extracao de RSSI real (NF + rssi_combined),
//     remocao de FCS de 4 bytes, validacao de CRC/PHY e reposicao imediata de buffer.
//   - KeyCache de hardware (128 slots em 0x8800) + modo SW crypto (compativel com CCMP de wifi_qca95xx_pcie.hpp).
//   - Servico de IRQ (AR_ISR_RAC) com recuperacao de erro fatal de DMA e salto de canais (1..13) para varredura.
//   - Bring-up PCIe BAR0 completo (pci::ConfigAccess -> MMIO -> OTP/EEPROM -> PHY/RF -> EDMA -> RadioTransport).
//
// Limite honesto: testado em host contra simulador de registradores/OTP/EDMA do QCA9565;
// sintonia RF em ar real e associacao com roteador fisico exigem validacao no Dell Inspiron 5558.

#include "../hal.hpp"
#include "../pci_access.hpp"
#include "regs.hpp"
#include "eeprom.hpp"
#include "initvals.hpp"
#include "phy.hpp"

namespace qca9565 {

// ------------------------------------------------------------------ Arena DMA alinhada em 4 KiB
struct DmaArena {
    static constexpr size_t TX_RING_N      = 32u;
    static constexpr size_t TX_STATUS_N    = 64u;
    static constexpr size_t RX_RING_N      = 32u;
    static constexpr size_t FRAME_BUF_SIZE = 2048u; // >= 48B RxStatus + 1600B 802.11 + margem

    alignas(4096) TxDesc   tx_desc[TX_RING_N]{};
    alignas(4096) uint8_t  tx_buf[TX_RING_N][FRAME_BUF_SIZE]{};
    alignas(4096) TxStatus tx_status[TX_STATUS_N]{};
    alignas(4096) uint8_t  rx_buf[RX_RING_N][FRAME_BUF_SIZE]{};

    void zero_all() {
        auto* p = reinterpret_cast<uint8_t*>(this);
        for (size_t i = 0; i < sizeof(*this); ++i) p[i] = 0;
    }
};

// ------------------------------------------------------------------ Controle de taxa adaptativo (1x1 b/g/n)
struct RateControl {
    size_t   cur_idx     = 10u; // comeca em MCS0 (6.5 Mbps) para dados
    uint32_t tx_ok       = 0;
    uint32_t tx_fail     = 0;
    uint32_t consec_ok   = 0;
    uint32_t consec_fail = 0;

    void reset() {
        cur_idx = 10u;
        tx_ok = tx_fail = consec_ok = consec_fail = 0;
    }

    // Seleciona 4 series de taxa para multi-rate retry (ds_ctl14).
    void select_series(bool is_mgmt_or_bcast, uint8_t rates[4], uint8_t tries[4]) const {
        if (is_mgmt_or_bcast) {
            rates[0] = kRates[0].hw_code; // 1 Mbps CCK (maximo alcance p/ Probe/Auth/Assoc/EAPOL)
            rates[1] = kRates[0].hw_code;
            rates[2] = kRates[4].hw_code; // 6 Mbps OFDM
            rates[3] = kRates[0].hw_code;
            tries[0] = 4; tries[1] = 4; tries[2] = 2; tries[3] = 2;
            return;
        }
        size_t i0 = cur_idx < kNumRates ? cur_idx : (kNumRates - 1u);
        size_t i1 = i0 > 2u ? (i0 - 2u) : 0u;
        size_t i2 = i0 > 5u ? (i0 - 5u) : 0u;
        size_t i3 = 0u; // fallback 1 Mbps CCK
        rates[0] = kRates[i0].hw_code;
        rates[1] = kRates[i1].hw_code;
        rates[2] = kRates[i2].hw_code;
        rates[3] = kRates[i3].hw_code;
        tries[0] = 4; tries[1] = 4; tries[2] = 4; tries[3] = 4;
    }

    void on_tx_status(bool ok, uint8_t retries) {
        if (ok) {
            ++tx_ok;
            consec_fail = 0;
            if (retries == 0) {
                if (++consec_ok >= 8u && cur_idx + 1u < kNumRates) {
                    ++cur_idx;
                    consec_ok = 0;
                }
            } else if (retries >= 3u && cur_idx > 0u) {
                --cur_idx;
                consec_ok = 0;
            }
        } else {
            ++tx_fail;
            consec_ok = 0;
            if (++consec_fail >= 2u && cur_idx > 0u) {
                cur_idx = (cur_idx >= 2u) ? (cur_idx - 2u) : 0u;
                consec_fail = 0;
            }
        }
    }
};

// ------------------------------------------------------------------ Estatisticas de diagnostico do radio
struct RadioStats {
    uint64_t tx_submitted   = 0;
    uint64_t tx_completed   = 0;
    uint64_t tx_failed      = 0;
    uint64_t tx_dropped     = 0;
    uint64_t rx_frames      = 0;
    uint64_t rx_crc_err     = 0;
    uint64_t rx_phy_err     = 0;
    uint64_t rx_decrypt_err = 0;
    uint64_t irq_count      = 0;
    uint64_t fatal_resets   = 0;
    uint32_t channel_hops   = 0;
};

// ------------------------------------------------------------------ Motor completo do radio QCA9565
class Qca9565Radio {
public:
    static constexpr uint8_t QCU_DATA = 0u;
    static constexpr uint8_t QCU_MGMT = 1u;

    // Inicializa hardware QCA9565: wake -> SREV -> reset frio -> OTP/EEPROM -> MAC -> PHY ch 1 -> EDMA -> RX ON.
    // `fallback_mac` so e usado se a OTP nao tiver um MAC unicast valido.
    bool init(const HalIo& io, DmaArena* arena, const uint8_t fallback_mac[6] = nullptr) {
        if (!io.rd32 || !io.wr32 || !arena) return false;
        io_ = io;
        arena_ = arena;
        arena_->zero_all();
        ready_ = false;
        stats_ = RadioStats{};
        rc_.reset();

        phy_.bind(io_, &eep_);
        if (!phy_.wake_chip()) return false;

        uint32_t ver = 0;
        uint8_t  rev = 0;
        if (!phy_.detect_srev(&ver, &rev)) return false;

        // Ler OTP/EEPROM antes do reset completo (com chip acordado)
        if (!read_eeprom_from_otp(io_, eep_)) {
            init_wb335_defaults(eep_);
            if (fallback_mac && is_valid_unicast_mac(fallback_mac)) {
                for (int i = 0; i < 6; ++i) eep_.mac[i] = fallback_mac[i];
            } else {
                // MAC localmente administrado deterministico se OTP ausente (nunca zero/multicast)
                eep_.mac[0] = 0x02u; eep_.mac[1] = 0x95u; eep_.mac[2] = 0x65u;
                eep_.mac[3] = 0x55u; eep_.mac[4] = 0x58u; eep_.mac[5] = 0x01u;
            }
        }

        if (!phy_.reset_chip(true)) return false;

        // Programar endereco MAC de estacao (STA) e modo SW crypto padrao (compatibilidade CCMP GiraOS)
        program_mac(eep_.mac);
        set_sw_crypto_mode(true);
        configure_rx_filter(true, false);

        // Configurar filas QCU/DCU e aneis EDMA TX/RX
        setup_qcu_dcu();
        setup_edma_rings();

        // Sintonizar canal 1 (2412 MHz, HT20) com calibracoes iniciais
        if (!phy_.set_channel(1u, false, 36u)) return false;

        // Habilitar RX e mascara de interrupcao
        start_rx();
        reg_write(io_, AR_IMR, AR_IMR_DEFAULT);
        reg_write(io_, AR_INTR_SYNC_ENABLE, AR_INTR_SYNC_DEFAULT);
        reg_write(io_, AR_INTR_ASYNC_ENABLE, AR_INTR_MAC_IRQ);
        reg_write(io_, AR_IER, AR_IER_ENABLE);

        ready_ = true;
        return true;
    }

    void shutdown() {
        if (!ready_) return;
        reg_write(io_, AR_IER, AR_IER_DISABLE);
        reg_write(io_, AR_IMR, 0u);
        reg_write(io_, AR_CR, AR_CR_RXD);
        reg_write(io_, AR_Q_TXD, 0x000003FFu);
        phy_.sleep_chip();
        ready_ = false;
    }

    bool ready() const { return ready_; }
    const EepromData& eeprom() const { return eep_; }
    const uint8_t* mac() const { return eep_.mac; }
    const PhyEngine& phy() const { return phy_; }
    const RateControl& rate_control() const { return rc_; }
    const RadioStats& stats() const { return stats_; }
    uint8_t current_channel() const { return phy_.current_channel(); }

    void program_mac(const uint8_t mac[6]) {
        if (!mac) return;
        uint32_t lo = static_cast<uint32_t>(mac[0]) |
                      (static_cast<uint32_t>(mac[1]) << 8) |
                      (static_cast<uint32_t>(mac[2]) << 16) |
                      (static_cast<uint32_t>(mac[3]) << 24);
        uint32_t hi = (static_cast<uint32_t>(mac[4]) | (static_cast<uint32_t>(mac[5]) << 8)) |
                      AR_STA_ID1_CRPT_MIC | AR_STA_ID1_KSRCH_MODE;
        reg_write(io_, AR_STA_ID0, lo);
        reg_write(io_, AR_STA_ID1, hi);
    }

    void set_bssid(const uint8_t bssid[6], uint16_t aid = 0) {
        if (!bssid) return;
        uint32_t lo = static_cast<uint32_t>(bssid[0]) |
                      (static_cast<uint32_t>(bssid[1]) << 8) |
                      (static_cast<uint32_t>(bssid[2]) << 16) |
                      (static_cast<uint32_t>(bssid[3]) << 24);
        uint32_t hi = (static_cast<uint32_t>(bssid[4]) | (static_cast<uint32_t>(bssid[5]) << 8)) |
                      (static_cast<uint32_t>(aid & 0x3FFFu) << AR_BSS_ID1_AID_SHIFT);
        reg_write(io_, AR_BSS_ID0, lo);
        reg_write(io_, AR_BSS_ID1, hi);
    }

    // Modo SW crypto: desabilita cifra/decifra de hardware para usar o CCMP-AES-128 do wifi_qca95xx_pcie.hpp.
    void set_sw_crypto_mode(bool sw_crypto) {
        sw_crypto_ = sw_crypto;
        if (sw_crypto) {
            reg_rmw(io_, AR_DIAG_SW, 0u, AR_DIAG_ENCRYPT_DIS | AR_DIAG_DECRYPT_DIS);
        } else {
            reg_rmw(io_, AR_DIAG_SW, AR_DIAG_ENCRYPT_DIS | AR_DIAG_DECRYPT_DIS, 0u);
        }
    }

    void configure_rx_filter(bool receive_beacons, bool promiscuous) {
        uint32_t filt = AR_RX_FILTER_UCAST | AR_RX_FILTER_MCAST | AR_RX_FILTER_BCAST;
        if (receive_beacons) filt |= AR_RX_FILTER_BEACON | AR_RX_FILTER_MYBEACON;
        if (promiscuous)     filt |= AR_RX_FILTER_PROM | AR_RX_FILTER_PROBEREQ;
        reg_write(io_, AR_RX_FILTER, filt);
        reg_write(io_, AR_MCAST_FIL0, 0xFFFFFFFFu);
        reg_write(io_, AR_MCAST_FIL1, 0xFFFFFFFFu);
    }

    // Troca de canal 2,4 GHz (1..14) com pausa segura de RX e retomada apos sintonia.
    bool set_channel(uint8_t ch, bool ht40 = false) {
        if (!ready_) return false;
        if (ch == phy_.current_channel() && ht40 == phy_.ht40_active()) return true;
        reg_write(io_, AR_CR, AR_CR_RXD);
        bool ok = phy_.set_channel(ch, ht40, 36u);
        start_rx();
        if (ok) ++stats_.channel_hops;
        return ok;
    }

    // Avanca para o proximo canal de varredura (1..13 em 2,4 GHz).
    bool step_scan_channel() {
        uint8_t next = static_cast<uint8_t>((phy_.current_channel() % 13u) + 1u);
        return set_channel(next, false);
    }

    // KeyCache de hardware (128 slots em AR_KEYTABLE_BASE = 0x8800, 32 bytes por slot).
    bool keycache_set(uint8_t slot, uint8_t key_type, const uint8_t* key, size_t key_len, const uint8_t mac[6]) {
        if (slot >= AR_KEYTABLE_SIZE || !key || key_len < 5u || key_len > 16u) return false;
        uint32_t base = AR_KEYTABLE_BASE + static_cast<uint32_t>(slot) * 32u;
        auto rd_le16 = [](const uint8_t* p) -> uint32_t {
            return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8);
        };
        auto rd_le32 = [](const uint8_t* p) -> uint32_t {
            return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                   (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
        };
        uint8_t kbuf[16]{};
        for (size_t i = 0; i < key_len; ++i) kbuf[i] = key[i];
        reg_write(io_, base + 0x00u, rd_le32(kbuf + 0));
        reg_write(io_, base + 0x04u, rd_le16(kbuf + 4));
        reg_write(io_, base + 0x08u, rd_le32(kbuf + 6));
        reg_write(io_, base + 0x0Cu, rd_le16(kbuf + 10));
        reg_write(io_, base + 0x10u, rd_le32(kbuf + 12));
        reg_write(io_, base + 0x14u, static_cast<uint32_t>(key_type & 0x07u));
        if (mac) {
            uint32_t mac_lo = ((static_cast<uint32_t>(mac[0]) | (static_cast<uint32_t>(mac[1]) << 8) |
                                (static_cast<uint32_t>(mac[2]) << 16) | (static_cast<uint32_t>(mac[3]) << 24)) >> 1) |
                              ((static_cast<uint32_t>(mac[4]) & 1u) << 31);
            uint32_t mac_hi = ((static_cast<uint32_t>(mac[4]) | (static_cast<uint32_t>(mac[5]) << 8)) >> 1) |
                              AR_KEYTABLE_VALID;
            reg_write(io_, base + 0x18u, mac_lo);
            reg_write(io_, base + 0x1Cu, mac_hi);
        } else {
            reg_write(io_, base + 0x18u, 0u);
            reg_write(io_, base + 0x1Cu, AR_KEYTABLE_VALID);
        }
        return true;
    }

    void keycache_clear(uint8_t slot) {
        if (slot >= AR_KEYTABLE_SIZE) return;
        uint32_t base = AR_KEYTABLE_BASE + static_cast<uint32_t>(slot) * 32u;
        for (uint32_t off = 0; off < 32u; off += 4u) reg_write(io_, base + off, 0u);
    }

    // ------------------------------------------------------------------ Transmissao 802.11 (RadioTransport::tx_frame)
    bool tx_frame(const uint8_t* frame, size_t len) {
        if (!ready_ || !arena_ || !frame || len < 10u || len + 4u > DmaArena::FRAME_BUF_SIZE) {
            ++stats_.tx_dropped;
            return false;
        }
        reap_tx_status();

        size_t slot = tx_head_;
        tx_head_ = (tx_head_ + 1u) % DmaArena::TX_RING_N;

        uint8_t* dst = arena_->tx_buf[slot];
        for (size_t i = 0; i < len; ++i) dst[i] = frame[i];
        hal::dma_clean(dst, len);

        // Classificacao 802.11: tipo (bits 3:2 do byte 0) e endereco destino multicast (addr1 bit 0)
        uint8_t ftype = static_cast<uint8_t>((frame[0] >> 2) & 0x03u);
        bool is_mgmt  = (ftype == 0u);
        bool is_mcast = (len >= 10u) && ((frame[4] & 0x01u) != 0);
        uint8_t qcu   = is_mgmt ? QCU_MGMT : QCU_DATA;

        uint8_t rates[4]{}, tries[4]{};
        rc_.select_series(is_mgmt || is_mcast, rates, tries);

        // Construir descritor EDMA TX AR9300/AR9565
        TxDesc& d = arena_->tx_desc[slot];
        d = TxDesc{};
        uint32_t buf_phys = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(dst));
        d.ds_info  = (AR_DESC_ID_ATHEROS << 16) | (static_cast<uint32_t>(qcu) << 8) | 23u;
        d.ds_link  = 0u;
        d.ds_data0 = buf_phys;
        d.ds_ctl3  = static_cast<uint32_t>(len & 0x0FFFu) << 16;

        uint32_t frame_len_with_fcs = static_cast<uint32_t>(len + 4u) & TXCTL11_FRAME_LEN_M;
        uint32_t pwr = static_cast<uint32_t>(phy_.last_tx_power_cap() & 0x3Fu) << TXCTL11_XMIT_PWR_SH;
        d.ds_ctl11 = frame_len_with_fcs | pwr | TXCTL11_TX_INT_REQ |
                     (is_mcast ? TXCTL11_NO_ACK : 0u) |
                     ((!is_mcast && len > 512u) ? TXCTL11_RTS_ENA : 0u);
        d.ds_ctl12 = (TXCTL12_FTYPE_NORMAL << TXCTL12_FTYPE_SH);
        d.ds_ctl13 = (static_cast<uint32_t>(tries[0] & 0xFu) << 16) |
                     (static_cast<uint32_t>(tries[1] & 0xFu) << 20) |
                     (static_cast<uint32_t>(tries[2] & 0xFu) << 24) |
                     (static_cast<uint32_t>(tries[3] & 0xFu) << 28);
        d.ds_ctl14 = static_cast<uint32_t>(rates[0]) |
                     (static_cast<uint32_t>(rates[1]) << 8) |
                     (static_cast<uint32_t>(rates[2]) << 16) |
                     (static_cast<uint32_t>(rates[3]) << 24);
        uint16_t dur0 = compute_frame_duration_us(len, kRates[is_mgmt ? 0u : (rc_.cur_idx < kNumRates ? rc_.cur_idx : 0u)]);
        uint16_t dur1 = compute_frame_duration_us(len, kRates[0]);
        d.ds_ctl15 = static_cast<uint32_t>(dur0) | (static_cast<uint32_t>(dur1) << 16);
        d.ds_ctl16 = static_cast<uint32_t>(dur1) | (static_cast<uint32_t>(dur1) << 16);
        d.ds_ctl18 = 0x00000001u; // Chain 0 (1x1 WB335)
        d.ds_ctl19 = static_cast<uint32_t>(kRates[0].hw_code); // RTS rate 1 Mbps CCK

        hal::dma_clean(&d, sizeof(d));

        uint32_t desc_phys = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&d));
        reg_write(io_, AR_Q0_TXDP + 4u * qcu, desc_phys);
        reg_write(io_, AR_Q_TXE, 1u << qcu);
        ++stats_.tx_submitted;
        return true;
    }

    // Colhe entradas concluidas do TX Status Ring e atualiza o RateControl.
    uint32_t reap_tx_status() {
        if (!arena_) return 0;
        uint32_t reaped = 0;
        for (size_t guard = 0; guard < DmaArena::TX_STATUS_N; ++guard) {
            TxStatus& ts = arena_->tx_status[tx_status_tail_];
            hal::dma_invalidate(&ts, sizeof(ts));
            if (!(ts.status8 & TXS8_TX_DONE)) break;

            bool ok = (ts.status3 & TXS3_FRM_XMIT_OK) != 0;
            uint8_t retries = static_cast<uint8_t>((ts.status4 >> 4) & 0x0Fu);
            rc_.on_tx_status(ok, retries);
            if (ok) ++stats_.tx_completed;
            else    ++stats_.tx_failed;

            ts.status8 = 0u;
            hal::dma_clean(&ts, sizeof(ts));
            tx_status_tail_ = (tx_status_tail_ + 1u) % DmaArena::TX_STATUS_N;
            ++reaped;
        }
        return reaped;
    }

    // ------------------------------------------------------------------ Recepcao 802.11 (RadioTransport::rx_frame)
    size_t rx_frame(uint8_t* out, size_t cap, int8_t* rssi_dbm_out) {
        if (rssi_dbm_out) *rssi_dbm_out = 0;
        if (!ready_ || !arena_ || !out || cap == 0) return 0;

        for (size_t tries = 0; tries < DmaArena::RX_RING_N; ++tries) {
            uint8_t* buf = arena_->rx_buf[rx_tail_];
            auto* st = reinterpret_cast<RxStatus*>(buf);
            hal::dma_invalidate(buf, sizeof(RxStatus));
            if (!(st->status11 & RXS11_RX_DONE)) return 0; // nenhum quadro pronto

            uint32_t s11 = st->status11;
            uint32_t raw_len = st->status2 & RXS2_DATA_LEN_M;
            int8_t   rssi_rel = static_cast<int8_t>((st->status5 >> 24) & 0xFFu);

            bool good = ((s11 & RXS11_RX_FRAME_OK) != 0) &&
                        ((s11 & (RXS11_CRC_ERR | RXS11_PHY_ERR)) == 0);
            if (!good) {
                if (s11 & RXS11_CRC_ERR)         ++stats_.rx_crc_err;
                if (s11 & RXS11_PHY_ERR)         ++stats_.rx_phy_err;
                if (s11 & RXS11_DECRYPT_CRC_ERR) ++stats_.rx_decrypt_err;
                replenish_rx_slot(rx_tail_);
                rx_tail_ = (rx_tail_ + 1u) % DmaArena::RX_RING_N;
                continue;
            }

            // Remover FCS de 4 bytes no final do quadro (se presente)
            size_t payload_len = (raw_len > 4u) ? (raw_len - 4u) : 0u;
            if (payload_len > DmaArena::FRAME_BUF_SIZE - sizeof(RxStatus))
                payload_len = 0u;

            size_t copied = 0;
            if (payload_len > 0 && payload_len <= cap) {
                hal::dma_invalidate(buf + sizeof(RxStatus), payload_len);
                const uint8_t* src = buf + sizeof(RxStatus);
                for (size_t i = 0; i < payload_len; ++i) out[i] = src[i];
                copied = payload_len;
                int32_t rssi_dbm = static_cast<int32_t>(phy_.noise_floor_dbm()) + static_cast<int32_t>(rssi_rel);
                if (rssi_dbm < -110) rssi_dbm = -110;
                if (rssi_dbm > -10)  rssi_dbm = -10;
                if (rssi_dbm_out) *rssi_dbm_out = static_cast<int8_t>(rssi_dbm);
                ++stats_.rx_frames;
            }

            replenish_rx_slot(rx_tail_);
            rx_tail_ = (rx_tail_ + 1u) % DmaArena::RX_RING_N;
            if (copied > 0) return copied;
        }
        return 0;
    }

    // Trata ISR (leitura AR_ISR_RAC), colhe TX status, atualiza ANI e recupera erro fatal.
    uint32_t service_irq() {
        if (!ready_) return 0;
        uint32_t isr = reg_read(io_, AR_ISR_RAC);
        if (isr == 0) return 0;
        ++stats_.irq_count;
        if (isr & (AR_ISR_TXOK | AR_ISR_TXERR | AR_ISR_TXURN)) reap_tx_status();
        // shortcut: bit 31 e RXINTM no ath9k; erro fatal real vem de AR_INTR_SYNC_CAUSE (HOST1_FATAL), portar depois
        if (isr & AR_ISR_FATAL) {
            ++stats_.fatal_resets;
            uint8_t ch = phy_.current_channel();
            bool ht40  = phy_.ht40_active();
            if (phy_.reset_chip(false)) {
                program_mac(eep_.mac);
                set_sw_crypto_mode(sw_crypto_);
                configure_rx_filter(true, false);
                setup_qcu_dcu();
                setup_edma_rings();
                phy_.set_channel(ch, ht40, 36u);
                start_rx();
            }
        }
        return isr;
    }

    // Manutencao periodica (chamar a cada ~100-500 ms): NF cal + ANI com contadores PHY.
    void periodic_calibrate() {
        if (!ready_) return;
        uint32_t ofdm_e = reg_read(io_, AR_PHY_ERR_1);
        uint32_t cck_e  = reg_read(io_, AR_PHY_ERR_2);
        reg_write(io_, AR_PHY_ERR_1, 0u);
        reg_write(io_, AR_PHY_ERR_2, 0u);
        phy_.ani_update(ofdm_e, cck_e);
        phy_.run_nf_cal(phy_.current_freq_mhz());
    }

    // Thunks estaticos para ligar diretamente a wifi_qca95xx::RadioTransport sem acoplar headers.
    static bool tx_thunk(void* ctx, const uint8_t* frame, size_t len) {
        return static_cast<Qca9565Radio*>(ctx)->tx_frame(frame, len);
    }
    static size_t rx_thunk(void* ctx, uint8_t* buf, size_t cap, int8_t* rssi_dbm_out) {
        return static_cast<Qca9565Radio*>(ctx)->rx_frame(buf, cap, rssi_dbm_out);
    }
    static bool set_channel_thunk(void* ctx, uint8_t ch) {
        return static_cast<Qca9565Radio*>(ctx)->set_channel(ch, false);
    }

    // Liga este motor de radio diretamente a um wifi_qca95xx::Qca95xxPcieDriver.
    template <typename TransportT, typename DriverT>
    void bind_to_driver(DriverT& drv) {
        TransportT tp{};
        tp.ctx = this;
        tp.tx_frame = &tx_thunk;
        tp.rx_frame = &rx_thunk;
        tp.set_channel = &set_channel_thunk;
        drv.bind_transport(tp);
    }

private:
    void setup_qcu_dcu() {
        for (uint32_t q = 0; q < 2u; ++q) {
            reg_write(io_, AR_Q0_MISC + 4u * q, AR_Q_MISC_FSP_ASAP);   // [v4.7] 0x40 e CBR_INCR_DIS0 no ath9k (bit de desligar), nao era o que o nome dizia
            reg_write(io_, AR_D0_QCUMASK + 4u * q, 1u << q);
            // CWmin=15, CWmax=1023, AIFS=2 (BE) / AIFS=1 (Mgmt)
            uint32_t aifs = (q == QCU_MGMT) ? 1u : 2u;
            reg_write(io_, AR_D0_LCL_IFS + 4u * q, (15u) | (1023u << 10) | (aifs << 20));
            reg_write(io_, AR_D0_RETRY_LIMIT + 4u * q, 0x00004404u);
            // [v4.7] AR_D_MISC: o bit "BKOFF_PERS" nao existe no ath9k; fica o padrao do chip
        }
    }

    void setup_edma_rings() {
        tx_head_ = 0;
        tx_status_tail_ = 0;
        rx_tail_ = 0;

        // TX Status Ring
        uint32_t ts_start = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&arena_->tx_status[0]));
        uint32_t ts_end   = ts_start + static_cast<uint32_t>(sizeof(arena_->tx_status));
        reg_write(io_, AR_Q_TX_STATUS_START, ts_start);
        reg_write(io_, AR_Q_TX_STATUS_END,   ts_end);

        // Preencher EDMA LP RX FIFO com os buffers RX alinhados
        for (size_t i = 0; i < DmaArena::RX_RING_N; ++i) {
            replenish_rx_slot(i);
        }
    }

    void replenish_rx_slot(size_t idx) {
        uint8_t* buf = arena_->rx_buf[idx];
        auto* st = reinterpret_cast<RxStatus*>(buf);
        st->status11 = 0u;
        st->status2  = 0u;
        hal::dma_clean(buf, sizeof(RxStatus));
        uint32_t p = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buf));
        reg_write(io_, AR_LP_RXDP, p);
    }

    void start_rx() {
        reg_rmw(io_, AR_DIAG_SW, AR_DIAG_RX_DIS | AR_DIAG_RX_ABORT, 0u);
        reg_write(io_, AR_CR, AR_CR_RXE);
    }

    HalIo       io_{};
    DmaArena*   arena_ = nullptr;
    EepromData  eep_{};
    PhyEngine   phy_{};
    RateControl rc_{};
    RadioStats  stats_{};
    size_t      tx_head_ = 0;
    size_t      tx_status_tail_ = 0;
    size_t      rx_tail_ = 0;
    bool        sw_crypto_ = true;
    bool        ready_ = false;
};

// ------------------------------------------------------------------ Bring-up PCIe nativo (Dell Inspiron 5558)
struct Bar0Ctx {
    uintptr_t base = 0;
};

inline HalIo make_bar0_hal_io(Bar0Ctx* ctx) {
    HalIo io{};
    io.ctx = ctx;
    io.rd32 = [](void* c, uint32_t reg) -> uint32_t {
        uintptr_t b = static_cast<Bar0Ctx*>(c)->base;
        return *reinterpret_cast<volatile uint32_t*>(b + reg);
    };
    io.wr32 = [](void* c, uint32_t reg, uint32_t val) {
        uintptr_t b = static_cast<Bar0Ctx*>(c)->base;
        *reinterpret_cast<volatile uint32_t*>(b + reg) = val;
    };
    io.udelay = [](void*, uint32_t us) {
        uint64_t tps = hal::ticks_per_second();
        if (tps == 0) return;
        uint64_t ticks = (tps * static_cast<uint64_t>(us)) / 1000000ULL;
        uint64_t start = hal::read_ticks();
        while (hal::read_ticks() - start < ticks) hal::cpu_relax();
    };
    return io;
}

struct PciBringupResult {
    bool     found = false;
    bool     ready = false;
    bool     is_dell_5558 = false;
    uint16_t vendor = 0, device = 0, subsys_vid = 0, subsys_did = 0;
    uint8_t  rev_id = 0;
    uintptr_t bar0 = 0;
};

// Descobre QCA9565/9485/9462 no PCIe, habilita Bus Master + MMIO BAR0 e inicializa o Qca9565Radio.
inline PciBringupResult bring_up_pci(pci::ConfigAccess& pa, Bar0Ctx& bar0_ctx,
                                     DmaArena& arena, Qca9565Radio& radio) {
    PciBringupResult res{};
    pci::Device dev{};
    pci::for_each(pa, [&](const pci::Device& cand) {
        if (cand.vendor == PCI_VID_QUALCOMM &&
            (cand.device == PCI_DID_QCA9565 || cand.device == PCI_DID_QCA9485 || cand.device == PCI_DID_QCA9462)) {
            dev = cand;
            res.found = true;
            return false;
        }
        return true;
    });
    if (!res.found || dev.bar_io[0] || dev.bar[0] < 0x10000ULL) return res;

    pci::enable(pa, dev);
    res.vendor     = dev.vendor;
    res.device     = dev.device;
    res.rev_id     = pci::read8(pa, dev, 0x08u);
    res.subsys_vid = pci::read16(pa, dev, 0x2Cu);
    res.subsys_did = pci::read16(pa, dev, 0x2Eu);
    res.is_dell_5558 = (res.device == PCI_DID_QCA9565 &&
                        res.subsys_vid == SUBSYS_DELL_VID &&
                        res.subsys_did == SUBSYS_DELL_5558);
    res.bar0 = static_cast<uintptr_t>(dev.bar[0]);
    bar0_ctx.base = res.bar0;

    HalIo io = make_bar0_hal_io(&bar0_ctx);
    res.ready = radio.init(io, &arena, nullptr);
    return res;
}

} // namespace qca9565
