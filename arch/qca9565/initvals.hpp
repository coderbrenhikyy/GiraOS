#pragma once
// GiraOS Elite v4.7 — Tabelas de inicializacao (initvals), canais 2,4 GHz e taxas 802.11b/g/n do QCA9565.
// 100% autoral e freestanding (-ffreestanding -nostdlib -Wall -Wextra -Werror).
//
// Organizacao:
//   - Tabelas de registradores base (Core/PCIe/WA, MAC/DCU, BB/PHY comum, modo HT20/HT40,
//     ganho TX WB335 e ganho RX LNA/XLNA para QCA9565 1x1 2,4 GHz).
//   - Tabela de canais 1..14 (2412..2484 MHz) com parametros de sintetizador RF (cristal 40 MHz).
//   - Tabela de taxas CCK / OFDM / HT20 MCS0..7 com codigos de hardware AR9300 e calculo de duracao.

#include "regs.hpp"

namespace qca9565 {

struct RegVal {
    uint32_t reg;
    uint32_t val;
};

struct ModeVal {
    uint32_t reg;
    uint32_t ht20;
    uint32_t ht40;
};

// ------------------------------------------------------------------ Initvals Core / PCIe / MAC
inline constexpr RegVal kInitCorePcie[] = {
    {AR_WA,                 AR_WA_AR9565_DEFAULT},
    {AR_PCIE_PM_CTRL,       AR_PCIE_PM_CTRL_ENA},
    {AR_CFG,                0x00000000u}, // Little-endian x86_64/ARM64 sem byte-swap
    {AR_TXCFG,              AR_TXCFG_DMASZ_128B | AR_TXCFG_FTRIG_512B},
    {AR_RXCFG,              AR_RXCFG_DMASZ_128B},
    {AR_DATABUF_SIZE,       2048u},
    {AR_RXFIFO_CFG,         0x00000010u},
    {AR_RXBP_THRESH,        0x00000008u},
    {AR_MIRT,               0x00000000u}, // Sem mitigacao excessiva de IRQ
    {AR_TOPS,               0x00000008u},
    {AR_RXNPTO,             0x00000008u},
    {AR_TXNPTO,             0x00000010u},
    {AR_RPGTO,              0x00000000u},
    {AR_MACMISC,            0x00000000u},
    {AR_TIME_OUT,           0x04000400u}, // ACK + CTS timeout seguros (2,4 GHz)
    {AR_RSSI_THR,           0x00000700u},
    {AR_USEC,               0x00000027u}, // 40 MHz ref -> 39 (40 - 1) ciclos/us
    {AR_D_GBL_IFS_SIFS,     0x00000190u}, // SIFS 10 us @ 40 MHz (400 ticks)
    {AR_D_GBL_IFS_SLOT,     0x00000168u}, // Short slot 9 us @ 40 MHz (360 ticks)
    {AR_D_GBL_IFS_EIFS,     0x00000E60u}, // EIFS 92 us @ 40 MHz
    {AR_D_GBL_IFS_MISC,     0x00000000u},
    {AR_PHY_ERR_MASK_1,     0x00000000u},
    {AR_PHY_ERR_MASK_2,     0x00000000u},
};

// ------------------------------------------------------------------ Initvals Baseband / PHY Comum (AR9565 1x1)
inline constexpr RegVal kInitBasebandCommon[] = {
    {AR_PHY_RX_CHAINMASK,   0x00000001u}, // WB335 1x1 chain 0
    {AR_PHY_CAL_CHAINMASK,  0x00000001u},
    {AR_PHY_SELF_GEN_MASK,  0x00000001u},
    {AR_PHY_ANALOG_SWAP,    0x00000000u},
    {AR_PHY_TIMING2,        0x00000000u},
    {AR_PHY_TIMING3,        0x00000000u},
    {AR_PHY_TIMING4,        0x0000000Au}, // IQ cal log count max = 10
    {AR_PHY_TIMING5,        0xD00A800Du},
    {AR_PHY_FIND_SIG,       0x7EC84D2Eu},
    {AR_PHY_FIND_SIG_LOW,   0x00000014u},
    {AR_PHY_SFCORR,         0x05101018u},
    {AR_PHY_SFCORR_LOW,     0x15442014u},
    {AR_PHY_SFCORR_EXT,     0x05101018u},
    {AR_PHY_RESTART,        0x00050000u},
    {AR_PHY_CCK_DETECT,     0x803E6888u},
    {AR_PHY_RF_BIAS1,       0x00005522u},
    {AR_PHY_RF_LNA_CTRL,    0x00000013u}, // LNA + XLNA habilitados para WB335
};

// ------------------------------------------------------------------ Initvals por modo (HT20 vs HT40 em 2,4 GHz)
inline constexpr ModeVal kInitMode2G[] = {
    {AR_PHY_GEN_CTRL, AR_PHY_GC_HT_EN | AR_PHY_GC_GF_DETECT,
                      AR_PHY_GC_HT_EN | AR_PHY_GC_GF_DETECT | AR_PHY_GC_DYN2040_EN | AR_PHY_GC_SHORT_GI_40},
    {AR_PHY_MODE,     AR_PHY_MODE_OFDM | AR_PHY_MODE_DYNAMIC | AR_PHY_MODE_DYN_CCK,
                      AR_PHY_MODE_OFDM | AR_PHY_MODE_DYNAMIC | AR_PHY_MODE_DYN_CCK},
    {AR_PHY_TIMING11, 0x00000000u, 0x00000000u},
};

// ------------------------------------------------------------------ Canais 2,4 GHz (1..14)
struct Channel2G {
    uint8_t  ch;
    uint16_t freq_mhz;
    bool     has_2464_spur; // canais 11..13 proximos ao harmonico de 2464 MHz do cristal
};

inline constexpr Channel2G kChannels2G[14] = {
    { 1, 2412, false},
    { 2, 2417, false},
    { 3, 2422, false},
    { 4, 2427, false},
    { 5, 2432, false},
    { 6, 2437, false},
    { 7, 2442, false},
    { 8, 2447, false},
    { 9, 2452, false},
    {10, 2457, false},
    {11, 2462, true },
    {12, 2467, true },
    {13, 2472, true },
    {14, 2484, false},
};

inline const Channel2G* find_channel_2g(uint8_t ch) {
    if (ch < 1u || ch > 14u) return nullptr;
    return &kChannels2G[ch - 1u];
}

// Calcula os divisores fracionarios do sintetizador RF (cristal 40 MHz) para 2,4 GHz.
// f_vco = 2 * freq_mhz; N = floor((freq_mhz * 2^17) / 40) dividido em parte inteira + fracionaria.
struct SynthDividers {
    uint32_t synth_ctrl; // AR_PHY_SYNTH_CONTROL: [8:0]=ch_sel_int, [16]=bMode, [17]=fracMode, [18]=enable
    uint32_t synth_frac; // AR_PHY_SYNTH_FRAC: [17:0]=ch_sel_frac
};

inline SynthDividers compute_synth_2g_40mhz(uint16_t freq_mhz) {
    // Escala: 40 MHz de referencia -> passo fracionario de 17 bits (131072).
    // (freq_mhz * 131072) / 40 = int_part * 131072 + frac_part
    uint64_t scaled = (static_cast<uint64_t>(freq_mhz) << 17) / 40ULL;
    uint32_t int_part  = static_cast<uint32_t>(scaled >> 17) & 0x1FFu;
    uint32_t frac_part = static_cast<uint32_t>(scaled & 0x1FFFFu);
    SynthDividers d{};
    d.synth_ctrl = int_part | (1u << 16) | (1u << 17) | (1u << 18); // bMode=2.4G, fracMode=1, synth_en=1
    d.synth_frac = frac_part;
    return d;
}

// ------------------------------------------------------------------ Tabela de Taxas 802.11b/g/n
enum class PhyType : uint8_t { CCK = 0, OFDM = 1, HT20 = 2 };

struct RateEntry {
    uint8_t  hw_code;     // Codigo de taxa no descritor AR9300 (ds_ctl14)
    PhyType  phy;
    uint16_t kbps_x10;    // Taxa em unidades de 100 kbps (ex.: 10 = 1 Mbps, 540 = 54 Mbps, 650 = 65 Mbps)
    uint8_t  mcs_idx;     // Indice MCS (para HT20) ou 0xFF
};

// Codigos de hardware AR9300/AR9565:
//   CCK: 0x1B=1M, 0x1A=2M, 0x19=5.5M, 0x18=11M
//   OFDM: 0x0B=6M, 0x0F=9M, 0x0A=12M, 0x0E=18M, 0x09=24M, 0x0D=36M, 0x08=48M, 0x0C=54M
//   HT MCS0..7: 0x80..0x87
inline constexpr RateEntry kRates[] = {
    {0x1Bu, PhyType::CCK,   10, 0xFF}, //  0:  1.0 Mbps CCK
    {0x1Au, PhyType::CCK,   20, 0xFF}, //  1:  2.0 Mbps CCK
    {0x19u, PhyType::CCK,   55, 0xFF}, //  2:  5.5 Mbps CCK
    {0x18u, PhyType::CCK,  110, 0xFF}, //  3: 11.0 Mbps CCK
    {0x0Bu, PhyType::OFDM,  60, 0xFF}, //  4:  6.0 Mbps OFDM
    {0x0Au, PhyType::OFDM, 120, 0xFF}, //  5: 12.0 Mbps OFDM
    {0x09u, PhyType::OFDM, 240, 0xFF}, //  6: 24.0 Mbps OFDM
    {0x0Du, PhyType::OFDM, 360, 0xFF}, //  7: 36.0 Mbps OFDM
    {0x08u, PhyType::OFDM, 480, 0xFF}, //  8: 48.0 Mbps OFDM
    {0x0Cu, PhyType::OFDM, 540, 0xFF}, //  9: 54.0 Mbps OFDM
    {0x80u, PhyType::HT20,  65, 0   }, // 10: MCS0  6.5 Mbps
    {0x81u, PhyType::HT20, 130, 1   }, // 11: MCS1 13.0 Mbps
    {0x82u, PhyType::HT20, 195, 2   }, // 12: MCS2 19.5 Mbps
    {0x83u, PhyType::HT20, 260, 3   }, // 13: MCS3 26.0 Mbps
    {0x84u, PhyType::HT20, 390, 4   }, // 14: MCS4 39.0 Mbps
    {0x85u, PhyType::HT20, 520, 5   }, // 15: MCS5 52.0 Mbps
    {0x86u, PhyType::HT20, 585, 6   }, // 16: MCS6 58.5 Mbps
    {0x87u, PhyType::HT20, 650, 7   }, // 17: MCS7 65.0 Mbps (1x1 HT20 LGI)
};
inline constexpr size_t kNumRates = sizeof(kRates) / sizeof(kRates[0]);

// Duracao aproximada no ar em microssegundos (usada em ds_ctl15/16 para NAV/ACK).
inline uint16_t compute_frame_duration_us(size_t frame_bytes, const RateEntry& r) {
    uint32_t bits = static_cast<uint32_t>((frame_bytes + 4u) * 8u);
    uint32_t preamble = (r.phy == PhyType::CCK) ? 192u : (r.phy == PhyType::OFDM ? 20u : 36u);
    uint32_t kbps = static_cast<uint32_t>(r.kbps_x10) * 100u;
    if (kbps == 0) return 1000u;
    uint32_t tx_us = (bits * 1000u + kbps - 1u) / kbps;
    uint32_t total = preamble + tx_us + 10u; // + SIFS
    return total > 0x7FFFu ? 0x7FFFu : static_cast<uint16_t>(total);
}

} // namespace qca9565
