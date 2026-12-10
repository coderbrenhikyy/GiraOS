#pragma once
// GiraOS Elite v4.7 — Gravacao das tabelas de inicializacao do AR9565 na ordem do ath9k.
// Sequencia de ar9003_hw_process_ini (Linux, drivers/net/wireless/ath/ath9k/ar9003_phy.c) para 2,4 GHz:
//   coluna = 4 (HT20) ou 3 (HT40); tabela de 2 colunas usa a coluna 1 (ar9003_hw_prog_ini);
//   para PRE, CORE, POST: SOC, MAC, BB, RADIO; depois ganho RX (coluna 1) e ganho TX (coluna do modo).
// Atribuicao das tabelas como em ar9003_hw_init_mode_regs (ramo AR_SREV_9565 / 9565_11_OR_LATER).
// Os valores sao da Qualcomm Atheros (ISC, ar9565_initvals.hpp); este arquivo e autoral.
#include "ar9565_initvals.hpp"

namespace qca9565 {

// W: callable(uint32_t reg, uint32_t val). Devolve quantos registradores gravou.
template <class W> inline uint32_t prog_ini(W& w, const ar9565::Ini& t, uint8_t column) {
    if (!t.v || t.cols < 2) return 0;
    if (column >= t.cols) column = 1;
    for (uint32_t r = 0; r < t.rows; ++r) w(t.v[r * t.cols], t.v[r * t.cols + column]);
    return t.rows;
}

// rev11: silicio 1.1 ou mais novo (AR_SREV_9565_11_OR_LATER). xlna: placa com LNA externo (ganho RX comum);
// sem ele, a tabela "wo_xlna". tx_gain: tipo de ganho TX lido da EEPROM (0 = lowest_ob_db, padrao do ath9k).
template <class W> inline uint32_t process_ini_2g(W& w, bool ht40, bool rev11 = true, bool xlna = true, uint8_t tx_gain = 0) {
    using namespace ar9565;
    const uint8_t col = ht40 ? 3 : 4;
    uint32_t n = 0;
    n += prog_ini(w, ar9565_1p1_soc_preamble, col);                              // PRE (so SOC)
    n += prog_ini(w, ar9565_1p1_mac_core, col);                                  // CORE
    n += prog_ini(w, ar9565_1p1_baseband_core, col);
    n += prog_ini(w, ar9565_1p1_radio_core, col);
    n += prog_ini(w, ar9565_1p1_soc_postamble, col);                             // POST
    n += prog_ini(w, ar9565_1p1_mac_postamble, col);
    n += prog_ini(w, ar9565_1p1_baseband_postamble, col);
    n += prog_ini(w, rev11 ? ar9565_1p1_radio_postamble : ar9565_1p0_radio_postamble, col);
    n += prog_ini(w, xlna ? ar9565_1p1_Common_rx_gain_table : ar9565_1p1_common_wo_xlna_rx_gain_table, 1);
    const Ini& tx = tx_gain == 1 ? ar9565_1p1_modes_high_ob_db_tx_gain_table
                  : tx_gain == 2 ? ar9565_1p1_modes_low_ob_db_tx_gain_table
                  : tx_gain == 3 ? ar9565_1p1_modes_high_power_tx_gain_table
                                 : ar9565_1p1_Modes_lowest_ob_db_tx_gain_table;
    n += prog_ini(w, tx, col);
    return n;
}

// Sintetizador 2,4 GHz do AR9565 (ar9003_hw_set_channel, ramo AR_SREV_9565; enderecos de ar9003_phy.h).
// Frequencia = (3/4) * ref * (chansel + chanfrac / 2^17); ref 40 MHz -> divisor 120, ref 25 MHz -> 75.
inline constexpr uint32_t AR9565_PHY_SYNTH_CONTROL = 0xa200u + 0x140u;   // AR_SM_BASE + 0x140
inline constexpr uint32_t AR9565_PHY_SYNTH4 = 0x1608cu, AR9565_PHY_SYNTH7 = 0x16098u;
inline uint32_t chansel_2g(uint32_t freq_mhz, bool clk25 = false) {
    const uint32_t div = clk25 ? 75u : 120u;
    return (((freq_mhz * 4u) / div) << 17) | ((((freq_mhz * 4u) % div) * 0x20000u) / div);
}
// R: uint32_t(uint32_t reg); W: void(uint32_t reg, uint32_t val).
template <class R, class W> inline void set_synth_2g(R& rd, W& w, uint32_t freq_mhz, bool clk25 = false) {
    const uint32_t sel = chansel_2g(freq_mhz, clk25);
    w(AR9565_PHY_SYNTH_CONTROL, 1u << 29);                    // bMode = 2,4 GHz
    w(AR9565_PHY_SYNTH4, rd(AR9565_PHY_SYNTH4) | 1u);         // LONG_SHIFT_SELECT (bit 0 no AR9565)
    w(AR9565_PHY_SYNTH7, (sel << 2) | (1u << 30));            // fracMode = 1
    w(AR9565_PHY_SYNTH7, (sel << 2) | (1u << 30) | (1u << 31)); // pulso de carga do canal
}

// PLL do AR9565: BB DPLL (ath9k_hw_init_pll, ramo AR_SREV_9485 || AR_SREV_9565; campos de reg.h).
// O AR9565 NAO usa AR_RTC_PLL_CONTROL. ki=0x4, kd=0x40, refdiv=0x5, nini=0x58, nfrac=0.
inline constexpr uint32_t AR9565_CH0_BB_DPLL1 = 0x16180u, AR9565_CH0_BB_DPLL2 = 0x16184u, AR9565_CH0_BB_DPLL3 = 0x16188u;
template <class R, class W> inline void rmw_field(R& rd, W& w, uint32_t reg, uint32_t mask, uint32_t shift, uint32_t v) {
    w(reg, (rd(reg) & ~mask) | ((v << shift) & mask));
}
// D: void(uint32_t usec) para a espera de 1 ms do ath9k.
template <class R, class W, class D> inline void init_pll_9565(R& rd, W& w, D& delay_us) {
    rmw_field(rd, w, AR9565_CH0_BB_DPLL2, 0x00010000u, 16, 1);      // PLL_PWD = 1
    rmw_field(rd, w, AR9565_CH0_BB_DPLL2, 0x03F80000u, 19, 0x40);   // KD
    rmw_field(rd, w, AR9565_CH0_BB_DPLL2, 0x3C000000u, 26, 0x4);    // KI
    rmw_field(rd, w, AR9565_CH0_BB_DPLL1, 0xF8000000u, 27, 0x5);    // REFDIV
    rmw_field(rd, w, AR9565_CH0_BB_DPLL1, 0x07FC0000u, 18, 0x58);   // NINI
    rmw_field(rd, w, AR9565_CH0_BB_DPLL1, 0x0003FFFFu, 0, 0x0);     // NFRAC
    rmw_field(rd, w, AR9565_CH0_BB_DPLL2, 0x0000E000u, 13, 0x1);    // OUTDIV
    rmw_field(rd, w, AR9565_CH0_BB_DPLL2, 0x40000000u, 30, 0x1);    // LOCAL_PLL
    rmw_field(rd, w, AR9565_CH0_BB_DPLL2, 0x00040000u, 18, 0x1);    // EN_NEGTRIG
    rmw_field(rd, w, AR9565_CH0_BB_DPLL3, 0x3F800000u, 23, 0x6);    // PHASE_SHIFT
    rmw_field(rd, w, AR9565_CH0_BB_DPLL2, 0x00010000u, 16, 0);      // PLL_PWD = 0
    delay_us(1000u);
}

} // namespace qca9565
