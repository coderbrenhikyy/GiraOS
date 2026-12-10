#pragma once
// GiraOS Elite v4.7 — Leitor de OTP/EEPROM e calibracao de fabrica do QCA9565 (AR9565).
// 100% autoral e freestanding (-ffreestanding -nostdlib -Wall -Wextra -Werror).
//
// O QCA9565 armazena dados de calibracao em memoria OTP (0x14000..0x14FFF) ou EEPROM
// no formato de blocos comprimidos da familia AR9300:
//   - Cabecalho de 4 bytes (code, reference, length, major/minor) + payload + checksum XOR 16-bit.
//   - Suporta blocos sem compressao (code=0) e blocos delta/LZ sobre template padrao (code=2/3).
//   - Extrai: endereco MAC de fabrica, dominio regulatorio, 8 piers de calibracao 2,4 GHz,
//     potencias alvo CCK/OFDM/HT20/HT40, limites de borda de banda (CTL) e flags de antena/BT-coex.

#include "regs.hpp"

namespace qca9565 {

inline constexpr size_t   EEP_MAX_SIZE      = 1088u; // Tamanho canonico da imagem EEPROM AR9300/AR9565
inline constexpr size_t   EEP_2G_CAL_PIERS  = 8u;
inline constexpr size_t   EEP_2G_CCK_RATES  = 4u;    // 1L, 2L/S, 5.5L/S, 11L/S
inline constexpr size_t   EEP_2G_OFDM_RATES = 4u;    // 6-24, 36, 48, 54
inline constexpr size_t   EEP_2G_HT_RATES   = 14u;   // MCS0..7 + compostos
inline constexpr uint16_t EEP_MAGIC_AR9565  = 0x9565u;

// Codigos de compressao do cabecalho de bloco OTP/EEPROM AR9300-family
inline constexpr uint8_t  EEP_COMP_NONE     = 0u;
inline constexpr uint8_t  EEP_COMP_LZMA     = 1u; // nao suportado em kernel sem tabela externa -> fallback template
inline constexpr uint8_t  EEP_COMP_PAIRS    = 2u; // pares (offset_delta, len, bytes...)
inline constexpr uint8_t  EEP_COMP_BLOCK    = 3u; // bloco unico (offset_lo, offset_hi, len, bytes...)

struct CalPier2G {
    uint16_t freq_mhz = 2412u;
    int8_t   ref_power_dbm = 18;
    uint8_t  volt_meas = 128u;
    uint8_t  temp_meas = 128u;
    int8_t   rx_nf_cal_dbm = -95;
    int8_t   rx_nf_pwr_dbm = -95;
};

struct EepromData {
    bool      valid = false;
    bool      from_otp = false;
    uint8_t   version_major = 0;
    uint8_t   version_minor = 0;
    uint8_t   mac[6]{};
    uint16_t  reg_dmn[2]{0x0060u, 0x001Fu}; // Padrao seguro mundial / BR (ETSI/FCC 2,4 GHz ch 1..11)
    uint8_t   tx_mask = 0x01u;              // QCA9565 WB335: 1x1 (chain 0)
    uint8_t   rx_mask = 0x01u;
    bool      bt_coex_enabled = true;       // Combo QCA9565 + AR3012
    uint8_t   ant_div_ctrl = 0x03u;         // Diversidade LNA1+LNA2 WB335
    int8_t    nf_thresh_2g_dbm = -95;
    uint8_t   temp_slope = 25u;
    uint8_t   max_tx_power_half_dbm = 36u;  // 18.0 dBm teto padrao seguro (em 0.5 dBm)

    CalPier2G piers_2g[EEP_2G_CAL_PIERS]{};
    uint8_t   target_cck[EEP_2G_CCK_RATES]{36, 36, 34, 34};      // 18, 18, 17, 17 dBm (half-dBm)
    uint8_t   target_ofdm[EEP_2G_OFDM_RATES]{34, 32, 30, 28};    // 17, 16, 15, 14 dBm
    uint8_t   target_ht20[EEP_2G_HT_RATES]{34, 34, 32, 32, 30, 28, 26, 24, 34, 32, 30, 28, 26, 24};
    uint8_t   target_ht40[EEP_2G_HT_RATES]{32, 32, 30, 30, 28, 26, 24, 22, 32, 30, 28, 26, 24, 22};

    // Limites de borda de banda (CTL): canal 1 (2412) e canal 11..13 (2462..2472) em half-dBm
    uint8_t   ctl_edge_low_half_dbm  = 32u; // 16.0 dBm na borda inferior (ch 1)
    uint8_t   ctl_edge_mid_half_dbm  = 36u; // 18.0 dBm no miolo (ch 2..10)
    uint8_t   ctl_edge_high_half_dbm = 30u; // 15.0 dBm na borda superior (ch 11..13)

    uint32_t  blocks_decoded = 0;
    uint16_t  last_checksum = 0;
};

// Converte codigo de canal 2,4 GHz da EEPROM AR9300 (freq = 2300 + code) para MHz.
inline uint16_t eep_fbin_to_mhz_2g(uint8_t fbin) {
    if (fbin == 0 || fbin == 0xFFu) return 2412u;
    uint16_t mhz = static_cast<uint16_t>(2300u + fbin);
    if (mhz < 2412u) mhz = 2412u;
    if (mhz > 2484u) mhz = 2484u;
    return mhz;
}

inline bool is_valid_unicast_mac(const uint8_t mac[6]) {
    bool all_zero = true, all_ff = true;
    for (int i = 0; i < 6; ++i) {
        if (mac[i] != 0x00u) all_zero = false;
        if (mac[i] != 0xFFu) all_ff = false;
    }
    if (all_zero || all_ff) return false;
    return (mac[0] & 0x01u) == 0;
}

// Checksum XOR de 16 bits (padrao AR9300 EEPROM blocks).
inline uint16_t compute_xor16(const uint8_t* data, size_t len) {
    uint16_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        uint16_t w = static_cast<uint16_t>(data[i] | (static_cast<uint16_t>(data[i + 1]) << 8));
        sum ^= w;
    }
    if (len & 1u) sum ^= static_cast<uint16_t>(data[len - 1]);
    return sum;
}

// Preenche valores seguros de referencia WB335 (QCA9565 1x1 2,4 GHz).
inline void init_wb335_defaults(EepromData& out) {
    out = EepromData{};
    static constexpr uint16_t kDefaultPiers[EEP_2G_CAL_PIERS] = {
        2412, 2422, 2432, 2442, 2452, 2462, 2472, 2484
    };
    for (size_t i = 0; i < EEP_2G_CAL_PIERS; ++i) {
        out.piers_2g[i].freq_mhz = kDefaultPiers[i];
        out.piers_2g[i].ref_power_dbm = 18;
        out.piers_2g[i].volt_meas = 128;
        out.piers_2g[i].temp_meas = 128;
        out.piers_2g[i].rx_nf_cal_dbm = -95;
        out.piers_2g[i].rx_nf_pwr_dbm = -95;
    }
}

// Le uma palavra de 32 bits da memoria OTP do AR9565 (offset em bytes, multiplo de 4).
inline bool otp_read_word(const HalIo& io, uint32_t byte_off, uint32_t& out_word) {
    if ((byte_off & 3u) != 0 || byte_off >= AR_OTP_SIZE_BYTES) return false;
    (void)reg_read(io, AR_OTP_BASE + byte_off); // dispara leitura OTP
    if (!reg_wait(io, AR_OTP_STATUS, AR_OTP_STATUS_TYPE, AR_OTP_STATUS_VALID, 1000u, 5u))
        return false;
    out_word = reg_read(io, AR_OTP_BASE + byte_off);
    return true;
}

// Le bloco bruto de OTP (ate `cap` bytes).
inline bool otp_read_region(const HalIo& io, uint32_t start_off, uint8_t* dst, size_t len) {
    if (!dst || len == 0 || start_off + len > AR_OTP_SIZE_BYTES) return false;
    for (size_t i = 0; i < len; i += 4) {
        uint32_t w = 0;
        if (!otp_read_word(io, static_cast<uint32_t>(start_off + i), w)) return false;
        for (size_t b = 0; b < 4 && i + b < len; ++b)
            dst[i + b] = static_cast<uint8_t>((w >> (b * 8)) & 0xFFu);
    }
    return true;
}

// Decodifica um buffer plano de imagem EEPROM (formato canonico AR9565 / GiraOS) para EepromData.
// Layout canonico (compativel com imagem descomprimida AR9300/AR9565):
//   [0x00..0x01] magic 0x9565 (ou version_major/minor)
//   [0x02..0x03] reg_dmn[0] LE16
//   [0x04..0x05] reg_dmn[1] LE16
//   [0x06..0x0B] mac[6]
//   [0x0C]       tx_mask (bit0 = chain 0)
//   [0x0D]       rx_mask
//   [0x0E]       flags (bit0 = bt_coex, bits 1..3 = ant_div_ctrl)
//   [0x0F]       temp_slope
//   [0x10..0x17] calFreqPier2G[8] (fbin: freq = 2300 + fbin)
//   [0x18..0x1F] calRefPower2G[8] (signed dBm)
//   [0x20..0x27] calNf2G[8] (signed dBm)
//   [0x28..0x2B] target_cck[4] (half-dBm)
//   [0x2C..0x2F] target_ofdm[4] (half-dBm)
//   [0x30..0x3D] target_ht20[14] (half-dBm)
//   [0x3E..0x4B] target_ht40[14] (half-dBm)
//   [0x4C..0x4E] ctl_edge_low / mid / high (half-dBm)
inline bool parse_flat_image(const uint8_t* img, size_t len, EepromData& out) {
    if (!img || len < 0x50u) return false;
    uint16_t magic = static_cast<uint16_t>(img[0] | (static_cast<uint16_t>(img[1]) << 8));
    if (magic != EEP_MAGIC_AR9565 && (img[0] == 0xFFu && img[1] == 0xFFu)) return false;

    const uint8_t* mac = img + 0x06u;
    if (!is_valid_unicast_mac(mac)) return false;

    out.reg_dmn[0] = static_cast<uint16_t>(img[2] | (static_cast<uint16_t>(img[3]) << 8));
    out.reg_dmn[1] = static_cast<uint16_t>(img[4] | (static_cast<uint16_t>(img[5]) << 8));
    for (int i = 0; i < 6; ++i) out.mac[i] = mac[i];
    out.tx_mask = img[0x0Cu] ? static_cast<uint8_t>(img[0x0Cu] & 0x07u) : 0x01u;
    out.rx_mask = img[0x0Du] ? static_cast<uint8_t>(img[0x0Du] & 0x07u) : 0x01u;
    out.bt_coex_enabled = (img[0x0Eu] & 0x01u) != 0;
    out.ant_div_ctrl = static_cast<uint8_t>((img[0x0Eu] >> 1) & 0x07u);
    out.temp_slope = img[0x0Fu] ? img[0x0Fu] : 25u;

    for (size_t i = 0; i < EEP_2G_CAL_PIERS; ++i) {
        out.piers_2g[i].freq_mhz = eep_fbin_to_mhz_2g(img[0x10u + i]);
        out.piers_2g[i].ref_power_dbm = static_cast<int8_t>(img[0x18u + i]);
        int8_t nf = static_cast<int8_t>(img[0x20u + i]);
        if (nf > -60 || nf < -120) nf = -95;
        out.piers_2g[i].rx_nf_cal_dbm = nf;
        out.piers_2g[i].rx_nf_pwr_dbm = nf;
    }
    for (size_t i = 0; i < EEP_2G_CCK_RATES; ++i)  if (img[0x28u + i]) out.target_cck[i]  = img[0x28u + i];
    for (size_t i = 0; i < EEP_2G_OFDM_RATES; ++i) if (img[0x2Cu + i]) out.target_ofdm[i] = img[0x2Cu + i];
    for (size_t i = 0; i < EEP_2G_HT_RATES; ++i)   if (img[0x30u + i]) out.target_ht20[i] = img[0x30u + i];
    for (size_t i = 0; i < EEP_2G_HT_RATES; ++i)   if (img[0x3Eu + i]) out.target_ht40[i] = img[0x3Eu + i];
    if (img[0x4Cu]) out.ctl_edge_low_half_dbm  = img[0x4Cu];
    if (img[0x4Du]) out.ctl_edge_mid_half_dbm  = img[0x4Du];
    if (img[0x4Eu]) out.ctl_edge_high_half_dbm = img[0x4Eu];

    out.valid = true;
    return true;
}

// Decodifica cadeia de blocos comprimidos AR9300-family a partir de um buffer bruto OTP/EEPROM.
// Cada bloco: [0..3] header = (code[2:0] | ref[7:3] | len[19:8] | major[23:20] | minor[31:24]),
//             [4 .. 4+len-1] payload, [4+len .. 4+len+1] checksum XOR-16 LE.
inline bool decode_compressed_stream(const uint8_t* raw, size_t raw_len, EepromData& out) {
    if (!raw || raw_len < 8u) return false;
    init_wb335_defaults(out);

    uint8_t flat[EEP_MAX_SIZE]{};
    size_t pos = 0;
    uint32_t decoded = 0;

    while (pos + 6u <= raw_len) {
        uint32_t hdr = static_cast<uint32_t>(raw[pos]) |
                       (static_cast<uint32_t>(raw[pos + 1]) << 8) |
                       (static_cast<uint32_t>(raw[pos + 2]) << 16) |
                       (static_cast<uint32_t>(raw[pos + 3]) << 24);
        if (hdr == 0x00000000u || hdr == 0xFFFFFFFFu) break;

        uint8_t  code  = static_cast<uint8_t>(hdr & 0x07u);
        uint16_t blen  = static_cast<uint16_t>((hdr >> 8) & 0x0FFFu);
        uint8_t  major = static_cast<uint8_t>((hdr >> 20) & 0x0Fu);
        uint8_t  minor = static_cast<uint8_t>((hdr >> 24) & 0xFFu);

        if (blen == 0 || pos + 4u + blen + 2u > raw_len) break;

        const uint8_t* payload = raw + pos + 4u;
        uint16_t stored_csum = static_cast<uint16_t>(payload[blen] | (static_cast<uint16_t>(payload[blen + 1]) << 8));
        uint16_t calc_csum   = compute_xor16(payload, blen);
        if (stored_csum != calc_csum) return false; // bloco corrompido: falha fechada

        out.version_major = major;
        out.version_minor = minor;
        out.last_checksum = calc_csum;

        if (code == EEP_COMP_NONE) {
            size_t copy_n = blen < EEP_MAX_SIZE ? blen : EEP_MAX_SIZE;
            for (size_t i = 0; i < copy_n; ++i) flat[i] = payload[i];
            ++decoded;
        } else if (code == EEP_COMP_PAIRS) {
            size_t cursor = 0;
            size_t p = 0;
            while (p + 2u <= blen) {
                uint8_t delta = payload[p++];
                uint8_t run   = payload[p++];
                cursor += delta;
                if (run == 0 || p + run > blen || cursor + run > EEP_MAX_SIZE) return false;
                for (size_t k = 0; k < run; ++k) flat[cursor + k] = payload[p++];
                cursor += run;
            }
            ++decoded;
        } else if (code == EEP_COMP_BLOCK) {
            if (blen < 3u) return false;
            uint16_t off = static_cast<uint16_t>(payload[0] | (static_cast<uint16_t>(payload[1]) << 8));
            size_t dlen = blen - 2u;
            if (static_cast<size_t>(off) + dlen > EEP_MAX_SIZE) return false;
            for (size_t k = 0; k < dlen; ++k) flat[off + k] = payload[2u + k];
            ++decoded;
        } else {
            // LZMA ou codigo desconhecido: interrompe com o que ja foi decodificado
            break;
        }
        pos += 4u + blen + 2u;
    }

    out.blocks_decoded = decoded;
    if (decoded == 0) return false;
    return parse_flat_image(flat, EEP_MAX_SIZE, out);
}

// Le e decodifica a OTP do QCA9565 via MMIO. Se a OTP estiver vazia ou ilegivel,
// preserva os defaults WB335 (valid=false) para o chamador decidir fallback seguro.
inline bool read_eeprom_from_otp(const HalIo& io, EepromData& out) {
    init_wb335_defaults(out);
    uint8_t raw[512]{};
    if (!otp_read_region(io, 0u, raw, sizeof(raw))) return false;
    if (!decode_compressed_stream(raw, sizeof(raw), out)) return false;
    out.from_otp = true;
    return true;
}

// Interpolacao linear da potencia de referencia (half-dBm) para uma frequencia 2,4 GHz.
inline uint8_t interpolate_ctl_cap(const EepromData& eep, uint16_t freq_mhz) {
    if (freq_mhz <= 2412u) return eep.ctl_edge_low_half_dbm;
    if (freq_mhz >= 2462u) return eep.ctl_edge_high_half_dbm;
    return eep.ctl_edge_mid_half_dbm;
}

inline int8_t interpolate_nf_cal(const EepromData& eep, uint16_t freq_mhz) {
    if (freq_mhz <= eep.piers_2g[0].freq_mhz) return eep.piers_2g[0].rx_nf_cal_dbm;
    for (size_t i = 1; i < EEP_2G_CAL_PIERS; ++i) {
        uint16_t f0 = eep.piers_2g[i - 1].freq_mhz;
        uint16_t f1 = eep.piers_2g[i].freq_mhz;
        if (freq_mhz <= f1 && f1 > f0) {
            int32_t y0 = eep.piers_2g[i - 1].rx_nf_cal_dbm;
            int32_t y1 = eep.piers_2g[i].rx_nf_cal_dbm;
            int32_t y  = y0 + ((y1 - y0) * static_cast<int32_t>(freq_mhz - f0)) / static_cast<int32_t>(f1 - f0);
            return static_cast<int8_t>(y);
        }
    }
    return eep.piers_2g[EEP_2G_CAL_PIERS - 1].rx_nf_cal_dbm;
}

} // namespace qca9565
