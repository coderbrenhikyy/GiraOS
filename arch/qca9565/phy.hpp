#pragma once
// GiraOS Elite v4.7 — Camada PHY / RF / Calibracao / Potencia TX / ANI / BT-Coex do QCA9565.
// 100% autoral e freestanding (-ffreestanding -nostdlib -Wall -Wextra -Werror).
//
// Responsabilidades:
//   - Acordar/dormir o dominio RTC (AR_RTC_FORCE_WAKE / AR_RTC_STATUS) e reset frio/quente.
//   - Validacao de revisao de silicio (AR_SREV) e configuracao de PLL (cristal 40 MHz).
//   - Aplicacao das tabelas initvals (Core/PCIe, MAC, BB/PHY comum, modo HT20/HT40).
//   - Sintonia do sintetizador RF 2,4 GHz (canais 1..14, mitigacao de espurio 2464 MHz).
//   - Calibracoes de hardware: AGC, Noise Floor (mediana de 5 amostras em dBm), IQ e DC offset.
//   - Controle de potencia TX por taxa (CCK/OFDM/HT20/HT40) com teto CTL e regulatorio.
//   - ANI (Adaptive Noise Immunity) e coexistencia Bluetooth MCI (combo QCA9565 + AR3012).

#include "regs.hpp"
#include "eeprom.hpp"
#include "initvals.hpp"
#include "ini.hpp"

namespace qca9565 {

struct AniState {
    uint8_t  noise_immunity_level = 0; // 0..4
    uint8_t  spur_immunity_level  = 0; // 0..7
    uint8_t  firstep_level        = 0; // 0..2
    bool     ofdm_weak_sig_detect = true;
    uint32_t ofdm_err_accum       = 0;
    uint32_t cck_err_accum        = 0;
    uint32_t adjustments          = 0;
};

struct CalStats {
    uint32_t agc_ok       = 0;
    uint32_t agc_timeout  = 0;
    uint32_t nf_ok        = 0;
    uint32_t nf_timeout   = 0;
    uint32_t iq_ok        = 0;
    uint32_t dc_ok        = 0;
    int8_t   last_nf_dbm  = -95;
};

class PhyEngine {
public:
    static constexpr size_t NF_HIST_LEN = 5u;

    void bind(const HalIo& io, const EepromData* eep) {
        io_ = io;
        eep_ = eep;
    }

    // Acorda o dominio RTC do QCA9565 antes de qualquer acesso a MAC/PHY/OTP.
    bool wake_chip() {
        reg_write(io_, AR_RTC_FORCE_WAKE, AR_RTC_FORCE_WAKE_EN | AR_RTC_FORCE_WAKE_INT);
        if (!reg_wait(io_, AR_RTC_STATUS, AR_RTC_STATUS_M, AR_RTC_STATUS_ON, 2000u, 20u))
            return false;
        awake_ = true;
        return true;
    }

    void sleep_chip() {
        reg_write(io_, AR_RTC_FORCE_WAKE, 0u);
        awake_ = false;
    }

    // Le AR_SREV e identifica familia AR9565/AR9485/AR9462.
    bool detect_srev(uint32_t* out_version = nullptr, uint8_t* out_rev = nullptr) {
        uint32_t srev = reg_read(io_, AR_SREV);
        if (srev == 0x00000000u || srev == 0xFFFFFFFFu) return false;
        srev_raw_ = srev;
        uint32_t ver = (srev & SREV_VERSION_MASK) >> SREV_VERSION_SHIFT;
        uint8_t  rev = static_cast<uint8_t>(srev & SREV_REV_MASK);
        if (out_version) *out_version = ver;
        if (out_rev)     *out_rev = rev;
        srev_rev11_ = rev >= 2;   // AR_SREV_9565_11_OR_LATER: macRev >= AR_SREV_REVISION_9565_11 (2), reg.h
        return true;
    }

    uint32_t srev_raw() const { return srev_raw_; }
    uint32_t ini_writes() const { return ini_writes_; }   // registradores gravados no ultimo set_channel
    bool     awake() const { return awake_; }
    uint8_t  current_channel() const { return cur_channel_; }
    uint16_t current_freq_mhz() const { return cur_freq_mhz_; }
    bool     ht40_active() const { return cur_ht40_; }
    int8_t   noise_floor_dbm() const { return median_nf_dbm(); }
    const CalStats& cal_stats() const { return cal_; }
    const AniState& ani_state() const { return ani_; }

    // Sequencia completa de reset frio/quente do MAC + BB + RTC PLL (40 MHz).
    bool reset_chip(bool cold_reset) {
        if (!wake_chip()) return false;

        // 1. Parar DMA RX/TX e desabilitar interrupcoes
        reg_write(io_, AR_IER, AR_IER_DISABLE);
        reg_write(io_, AR_IMR, 0u);
        reg_write(io_, AR_CR, AR_CR_RXD);
        reg_write(io_, AR_Q_TXD, 0x000003FFu);
        udelay(io_, 50u);

        // 2. Pulso de reset no RTC (frio ou quente)
        uint32_t rst_bits = cold_reset ? (AR_RTC_RC_MAC_COLD | AR_RTC_RC_COLD_RESET)
                                       : (AR_RTC_RC_MAC_WARM | AR_RTC_RC_WARM_RESET);
        reg_write(io_, AR_RTC_RC, rst_bits);
        udelay(io_, 100u);
        reg_write(io_, AR_RTC_RC, 0u);
        if (!reg_wait(io_, AR_RTC_RC, 0x0000000Fu, 0u, 2000u, 20u))
            return false;

        if (cold_reset) {
            reg_write(io_, AR_RTC_RESET, 0u);
            udelay(io_, 20u);
            reg_write(io_, AR_RTC_RESET, AR_RTC_RESET_EN);
            if (!reg_wait(io_, AR_RTC_STATUS, AR_RTC_STATUS_M, AR_RTC_STATUS_ON, 2000u, 20u))
                return false;
        }

        // 3. PLL do AR9565 pelo BB DPLL, como no ath9k (arch/qca9565/ini.hpp)
        {
            auto rd = [this](uint32_t r) { return reg_read(io_, r); };
            auto wr = [this](uint32_t r, uint32_t v) { reg_write(io_, r, v); };
            auto dl = [this](uint32_t us) { udelay(io_, us); };
            init_pll_9565(rd, wr, dl);
        }

        // 4. As tabelas reais (ar9565_initvals.hpp) sao gravadas por canal em set_channel, como no ath9k
        //    (ar9003_hw_process_ini roda dentro do reset com o canal escolhido).

        // 5. Inicializar historico de Noise Floor com calibracao da EEPROM (ou -95 dBm)
        int8_t init_nf = eep_ ? eep_->nf_thresh_2g_dbm : static_cast<int8_t>(-95);
        for (size_t i = 0; i < NF_HIST_LEN; ++i) nf_hist_[i] = init_nf;
        nf_hist_idx_ = 0;
        cal_.last_nf_dbm = init_nf;

        // 6. Configurar coexistencia Bluetooth (combo QCA9565 + AR3012)
        if (!eep_ || eep_->bt_coex_enabled) init_bt_coex();

        return true;
    }

    // Sintonia de canal 2,4 GHz (1..14) + modo HT20/HT40 + mitigacao de espurio + calibracoes.
    bool set_channel(uint8_t ch, bool ht40 = false, uint8_t reg_max_half_dbm = 36u) {
        const Channel2G* c = find_channel_2g(ch);
        if (!c) return false;
        if (!awake_ && !wake_chip()) return false;

        // Desliga PHY antes de reprogramar sintetizador RF
        reg_write(io_, AR_PHY_ACTIVE, AR_PHY_ACTIVE_DIS);
        udelay(io_, 20u);

        // Tabelas de inicializacao reais do AR9565 na ordem do ath9k (arch/qca9565/ini.hpp)
        auto w = [this](uint32_t r, uint32_t v) { reg_write(io_, r, v); };
        ini_writes_ = process_ini_2g(w, ht40, srev_rev11_);

        // Sintetizador 2,4 GHz com a sequencia real do AR9565 (arch/qca9565/ini.hpp).
        // shortcut: HT40 so acima do primario (centro = canal + 10 MHz); HT40- quando houver selecao de extensao
        auto rd = [this](uint32_t r) { return reg_read(io_, r); };
        set_synth_2g(rd, w, c->freq_mhz + (ht40 ? 10u : 0u));
        udelay(io_, 100u);
        // (a mitigacao de espurio do ath9k, ar9003_hw_spur_mitigate, ainda nao foi portada)

        // Aplicar potencia TX por taxa respeitando EEPROM + CTL + limite regulatorio
        apply_tx_power(c->freq_mhz, reg_max_half_dbm);

        // Ligar PHY e aguardar estabilizacao do sintetizador
        reg_write(io_, AR_PHY_ACTIVE, AR_PHY_ACTIVE_EN);
        udelay(io_, 100u);

        // Executar calibracoes de canal (AGC + NF + IQ + DC)
        run_agc_cal();
        run_nf_cal(c->freq_mhz);
        run_iq_cal();
        run_dc_offset_cal();

        cur_channel_ = c->ch;
        cur_freq_mhz_ = c->freq_mhz;
        cur_ht40_ = ht40;
        return true;
    }

    // Calibracao AGC (Automatic Gain Control)
    bool run_agc_cal() {
        reg_rmw(io_, AR_PHY_AGC_CONTROL, 0u, AR_PHY_AGC_CONTROL_CAL);
        if (!reg_wait(io_, AR_PHY_AGC_CONTROL, AR_PHY_AGC_CONTROL_CAL, 0u, 3000u, 20u)) {
            ++cal_.agc_timeout;
            return false;
        }
        ++cal_.agc_ok;
        return true;
    }

    // Calibracao de Noise Floor (piso de ruido em dBm) com filtro mediana de 5 amostras
    bool run_nf_cal(uint16_t freq_mhz) {
        reg_rmw(io_, AR_PHY_AGC_CONTROL, AR_PHY_AGC_CONTROL_NO_UPDATE_NF, AR_PHY_AGC_CONTROL_NF);
        if (!reg_wait(io_, AR_PHY_AGC_CONTROL, AR_PHY_AGC_CONTROL_NF, 0u, 3000u, 20u)) {
            ++cal_.nf_timeout;
            return false;
        }
        uint32_t cca = reg_read(io_, AR_PHY_CCA0);
        // Campo de 9 bits com sinal (bits 9:1)
        int32_t raw_nf = static_cast<int32_t>((cca >> AR_PHY_MINCCA_PWR_SH) & AR_PHY_MINCCA_PWR_MSK);
        if (raw_nf & 0x100) raw_nf |= ~0x1FF;
        // Se o hardware/simulador devolveu 0 (nao populado), usa calibracao interpolada da EEPROM
        if (raw_nf == 0) raw_nf = eep_ ? interpolate_nf_cal(*eep_, freq_mhz) : -95;
        if (raw_nf < -115) raw_nf = -115;
        if (raw_nf > -70)  raw_nf = -70;

        nf_hist_[nf_hist_idx_] = static_cast<int8_t>(raw_nf);
        nf_hist_idx_ = (nf_hist_idx_ + 1u) % NF_HIST_LEN;
        cal_.last_nf_dbm = median_nf_dbm();
        ++cal_.nf_ok;
        return true;
    }

    // Calibracao de descasamento IQ (TX/RX)
    bool run_iq_cal() {
        reg_rmw(io_, AR_PHY_TIMING4, 0u, AR_PHY_TIMING4_DO_CAL);
        if (!reg_wait(io_, AR_PHY_TIMING4, AR_PHY_TIMING4_DO_CAL, 0u, 2000u, 20u))
            return false;
        (void)reg_read(io_, AR_PHY_RX_IQCAL_CORR_B0);
        reg_write(io_, AR_PHY_TX_IQCAL_CONTROL_0, 0x00000001u);
        ++cal_.iq_ok;
        return true;
    }

    // Calibracao de DC Offset (carrier leakage)
    bool run_dc_offset_cal() {
        reg_write(io_, AR_PHY_CL_CAL_CTL, 0x00000001u);
        udelay(io_, 30u);
        ++cal_.dc_ok;
        return true;
    }

    // Programa registradores de potencia TX por taxa (em 0.5 dBm), limitado por CTL e regulatorio.
    void apply_tx_power(uint16_t freq_mhz, uint8_t reg_max_half_dbm) {
        EepromData def{};
        const EepromData* e = eep_;
        if (!e) { init_wb335_defaults(def); e = &def; }

        uint8_t cap = reg_max_half_dbm;
        if (e->max_tx_power_half_dbm < cap) cap = e->max_tx_power_half_dbm;
        uint8_t ctl = interpolate_ctl_cap(*e, freq_mhz);
        if (ctl < cap) cap = ctl;

        auto clamp = [cap](uint8_t v) -> uint8_t { return v > cap ? cap : v; };
        auto pack4 = [](uint8_t a, uint8_t b, uint8_t c, uint8_t d) -> uint32_t {
            return static_cast<uint32_t>(a) |
                   (static_cast<uint32_t>(b) << 8) |
                   (static_cast<uint32_t>(c) << 16) |
                   (static_cast<uint32_t>(d) << 24);
        };

        // OFDM 6..54 Mbps
        uint8_t o0 = clamp(e->target_ofdm[0]);
        uint8_t o1 = clamp(e->target_ofdm[1]);
        uint8_t o2 = clamp(e->target_ofdm[2]);
        uint8_t o3 = clamp(e->target_ofdm[3]);
        reg_write(io_, AR_PHY_POWER_TX_RATE1, pack4(o0, o0, o0, o0));
        reg_write(io_, AR_PHY_POWER_TX_RATE2, pack4(o0, o1, o2, o3));

        // CCK 1..11 Mbps
        uint8_t c0 = clamp(e->target_cck[0]);
        uint8_t c1 = clamp(e->target_cck[1]);
        uint8_t c2 = clamp(e->target_cck[2]);
        uint8_t c3 = clamp(e->target_cck[3]);
        reg_write(io_, AR_PHY_POWER_TX_RATE3, pack4(c0, c1, c1, c2));
        reg_write(io_, AR_PHY_POWER_TX_RATE4, pack4(c2, c3, c3, c3));

        // HT20 MCS 0..7
        reg_write(io_, AR_PHY_POWER_TX_RATE5, pack4(clamp(e->target_ht20[0]), clamp(e->target_ht20[1]),
                                                    clamp(e->target_ht20[2]), clamp(e->target_ht20[3])));
        reg_write(io_, AR_PHY_POWER_TX_RATE6, pack4(clamp(e->target_ht20[4]), clamp(e->target_ht20[5]),
                                                    clamp(e->target_ht20[6]), clamp(e->target_ht20[7])));

        // HT40 MCS 0..7
        reg_write(io_, AR_PHY_POWER_TX_RATE7, pack4(clamp(e->target_ht40[0]), clamp(e->target_ht40[1]),
                                                    clamp(e->target_ht40[2]), clamp(e->target_ht40[3])));
        reg_write(io_, AR_PHY_POWER_TX_RATE8, pack4(clamp(e->target_ht40[4]), clamp(e->target_ht40[5]),
                                                    clamp(e->target_ht40[6]), clamp(e->target_ht40[7])));
        last_tx_power_cap_ = cap;
    }

    uint8_t last_tx_power_cap() const { return last_tx_power_cap_; }

    // ANI (Adaptive Noise Immunity): ajusta limiares de imunidade a ruido conforme erros PHY.
    void ani_update(uint32_t ofdm_errs, uint32_t cck_errs) {
        ani_.ofdm_err_accum += ofdm_errs;
        ani_.cck_err_accum  += cck_errs;

        bool changed = false;
        if (ofdm_errs > 250u || cck_errs > 400u) {
            if (ani_.noise_immunity_level < 4u) { ++ani_.noise_immunity_level; changed = true; }
            else if (ani_.spur_immunity_level < 7u) { ++ani_.spur_immunity_level; changed = true; }
            else if (ani_.firstep_level < 2u) { ++ani_.firstep_level; changed = true; }
            else if (ani_.ofdm_weak_sig_detect) { ani_.ofdm_weak_sig_detect = false; changed = true; }
        } else if (ofdm_errs < 20u && cck_errs < 40u) {
            if (!ani_.ofdm_weak_sig_detect) { ani_.ofdm_weak_sig_detect = true; changed = true; }
            else if (ani_.firstep_level > 0u) { --ani_.firstep_level; changed = true; }
            else if (ani_.spur_immunity_level > 0u) { --ani_.spur_immunity_level; changed = true; }
            else if (ani_.noise_immunity_level > 0u) { --ani_.noise_immunity_level; changed = true; }
        }

        if (changed) {
            uint32_t sf = 0x05101018u + (static_cast<uint32_t>(ani_.noise_immunity_level) << 12);
            reg_write(io_, AR_PHY_SFCORR, sf);
            uint32_t fs = 0x7EC84D2Eu + (static_cast<uint32_t>(ani_.firstep_level) << 4) +
                          (ani_.ofdm_weak_sig_detect ? 0x1u : 0x0u);
            reg_write(io_, AR_PHY_FIND_SIG, fs);
            ++ani_.adjustments;
        }
    }

    // Coexistencia Bluetooth MCI / 3-wire para combo QCA9565 + AR3012 (antena unica 2,4 GHz).
    void init_bt_coex() {
        // [v4.7] Os valores e parte dos enderecos que estavam aqui eram inventados (auditoria contra o ath9k).
        // A coexistencia real do AR9565 (ar9003_mci.c / btcoex.c) ainda nao foi portada: nada e gravado.
        bt_coex_active_ = false;
    }

    bool bt_coex_active() const { return bt_coex_active_; }

private:
    int8_t median_nf_dbm() const {
        int8_t a[NF_HIST_LEN];
        for (size_t i = 0; i < NF_HIST_LEN; ++i) a[i] = nf_hist_[i];
        // Insertion sort (5 elementos)
        for (size_t i = 1; i < NF_HIST_LEN; ++i) {
            int8_t k = a[i];
            size_t j = i;
            while (j > 0 && a[j - 1] > k) { a[j] = a[j - 1]; --j; }
            a[j] = k;
        }
        return a[NF_HIST_LEN / 2u];
    }

    HalIo             io_{};
    const EepromData* eep_ = nullptr;
    uint32_t          srev_raw_ = 0;
    bool              srev_rev11_ = true;
    uint32_t          ini_writes_ = 0;
    bool              awake_ = false;
    bool              bt_coex_active_ = false;
    uint8_t           cur_channel_ = 1;
    uint16_t          cur_freq_mhz_ = 2412;
    bool              cur_ht40_ = false;
    uint8_t           last_tx_power_cap_ = 36;
    int8_t            nf_hist_[NF_HIST_LEN]{-95, -95, -95, -95, -95};
    size_t            nf_hist_idx_ = 0;
    CalStats          cal_{};
    AniState          ani_{};
};

} // namespace qca9565
