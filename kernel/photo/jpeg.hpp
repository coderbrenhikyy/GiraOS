#pragma once
// JPEG baseline (ITU-T T.81 / JFIF) — gravador.
//
// YCbCr 4:2:0 (MCU de 16 x 16), DCT direta em ponto flutuante (definicao do
// padrao, separavel), tabelas de quantizacao do Anexo K escaladas pela
// qualidade (formula do IJG) e tabelas de Huffman padrao do Anexo K.
#include "../image.hpp"
#include "../kmath.hpp"

namespace jpeg {

namespace detail {
// ordem zigue-zague -> posicao natural (linha a linha)
constexpr uint8_t ZZ[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                            41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                            30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
constexpr uint8_t QL[64] = {16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
                            14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
                            18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
                            49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
constexpr uint8_t QC[64] = {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
                            99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                            99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
constexpr uint8_t DC_L_BITS[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
constexpr uint8_t DC_C_BITS[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
constexpr uint8_t DC_VALS[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr uint8_t AC_L_BITS[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d};
constexpr uint8_t AC_L_VALS[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
    0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18,
    0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5,
    0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};
constexpr uint8_t AC_C_BITS[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
constexpr uint8_t AC_C_VALS[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08,
    0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25,
    0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47,
    0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
    0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4,
    0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

struct Huff { uint16_t code[256]; uint8_t len[256]; };
inline void build_huff(const uint8_t bits[16], const uint8_t* vals, Huff& h) {
    for (int i = 0; i < 256; ++i) { h.code[i] = 0; h.len[i] = 0; }
    uint16_t code = 0;
    int k = 0;
    for (int l = 1; l <= 16; ++l) {
        for (int i = 0; i < bits[l - 1]; ++i) { h.code[vals[k]] = code; h.len[vals[k]] = static_cast<uint8_t>(l); ++k; ++code; }
        code = static_cast<uint16_t>(code << 1);
    }
}
} // namespace detail

class Encoder {
public:
    // px: 0xAARRGGBB; quality 1..100.
    bool encode(const uint32_t* px, int32_t w, int32_t h, int quality, kbuf& out) {
        using namespace detail;
        if (!px || w <= 0 || h <= 0 || w > 65535 || h > 65535) return false;
        out_ = &out; acc_ = 0; nacc_ = 0; ok_ = true;
        out.clear();
        quality = kstd::clamp_i32(quality, 1, 100);
        int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
        for (int i = 0; i < 64; ++i) {
            ql_[i] = static_cast<uint8_t>(kstd::clamp_i32((QL[i] * scale + 50) / 100, 1, 255));
            qc_[i] = static_cast<uint8_t>(kstd::clamp_i32((QC[i] * scale + 50) / 100, 1, 255));
        }
        build_huff(DC_L_BITS, DC_VALS, dcl_);
        build_huff(DC_C_BITS, DC_VALS, dcc_);
        build_huff(AC_L_BITS, AC_L_VALS, acl_);
        build_huff(AC_C_BITS, AC_C_VALS, acc_tab_);
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x) {
                double cu = u == 0 ? 0.70710678118654752 : 1.0;
                cos_[u][x] = static_cast<float>(0.5 * cu * kmath::cos((2 * x + 1) * u * kmath::PI / 16.0));
            }
        // cabecalhos
        static constexpr uint8_t SOI_APP0[20] = {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
        raw(SOI_APP0, 20);
        uint8_t dqt[4 + 130] = {0xFF, 0xDB, 0, 132, 0};
        for (int i = 0; i < 64; ++i) dqt[5 + i] = ql_[ZZ[i]];
        dqt[69] = 1;
        for (int i = 0; i < 64; ++i) dqt[70 + i] = qc_[ZZ[i]];
        raw(dqt, 134);
        uint8_t sof[19] = {0xFF, 0xC0, 0, 17, 8, static_cast<uint8_t>(h >> 8), static_cast<uint8_t>(h), static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w), 3,
                           1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
        raw(sof, 19);
        dht(0x00, DC_L_BITS, DC_VALS, 12);
        dht(0x10, AC_L_BITS, AC_L_VALS, 162);
        dht(0x01, DC_C_BITS, DC_VALS, 12);
        dht(0x11, AC_C_BITS, AC_C_VALS, 162);
        static constexpr uint8_t SOS[14] = {0xFF, 0xDA, 0, 12, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0};
        raw(SOS, 14);
        // dados: MCU 16 x 16 = 4 blocos Y + 1 Cb + 1 Cr
        int dcy = 0, dcb = 0, dcr = 0;
        float Y[4][64], Cb[64], Cr[64];
        for (int32_t my = 0; my < h && ok_; my += 16)
            for (int32_t mx = 0; mx < w && ok_; mx += 16) {
                for (int i = 0; i < 64; ++i) { Cb[i] = 0; Cr[i] = 0; }
                for (int yy = 0; yy < 16; ++yy)
                    for (int xx = 0; xx < 16; ++xx) {
                        int32_t sx = kstd::min_i32(mx + xx, w - 1), sy = kstd::min_i32(my + yy, h - 1);
                        uint32_t p = px[static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx)];
                        float r = static_cast<float>((p >> 16) & 255), g = static_cast<float>((p >> 8) & 255), b = static_cast<float>(p & 255);
                        int blk = (yy / 8) * 2 + (xx / 8);
                        Y[blk][(yy % 8) * 8 + (xx % 8)] = 0.299f * r + 0.587f * g + 0.114f * b - 128.0f;
                        int ci = (yy / 2) * 8 + (xx / 2);
                        Cb[ci] += (-0.168736f * r - 0.331264f * g + 0.5f * b) * 0.25f;
                        Cr[ci] += (0.5f * r - 0.418688f * g - 0.081312f * b) * 0.25f;
                    }
                for (int k = 0; k < 4; ++k) block(Y[k], ql_, dcy, dcl_, acl_);
                block(Cb, qc_, dcb, dcc_, acc_tab_);
                block(Cr, qc_, dcr, dcc_, acc_tab_);
            }
        if (nacc_ > 0) put_bits((1u << (8 - nacc_)) - 1, 8 - nacc_);   // completa o ultimo byte com 1s
        static constexpr uint8_t EOI[2] = {0xFF, 0xD9};
        raw(EOI, 2);
        return ok_;
    }

private:
    kbuf*        out_ = nullptr;
    uint32_t     acc_ = 0;
    int          nacc_ = 0;
    bool         ok_ = true;
    uint8_t      ql_[64] = {}, qc_[64] = {};
    float        cos_[8][8] = {};
    detail::Huff dcl_{}, dcc_{}, acl_{}, acc_tab_{};

    void raw(const uint8_t* d, size_t n) { if (!out_->append(d, n)) ok_ = false; }
    void dht(uint8_t cls_id, const uint8_t bits[16], const uint8_t* vals, int nvals) {
        uint8_t hdr[5] = {0xFF, 0xC4, static_cast<uint8_t>((3 + 16 + nvals) >> 8), static_cast<uint8_t>(3 + 16 + nvals), cls_id};
        raw(hdr, 5);
        raw(bits, 16);
        raw(vals, static_cast<size_t>(nvals));
    }
    void put_bits(uint32_t v, int n) {                       // MSB primeiro, com "byte stuffing"
        acc_ = (acc_ << n) | (v & ((1u << n) - 1));
        nacc_ += n;
        while (nacc_ >= 8) {
            uint8_t b = static_cast<uint8_t>(acc_ >> (nacc_ - 8));
            if (!out_->push(static_cast<char>(b))) ok_ = false;
            if (b == 0xFF && !out_->push(0)) ok_ = false;
            nacc_ -= 8;
        }
        acc_ &= (1u << nacc_) - 1;
    }
    static int bit_len(int v) { int a = v < 0 ? -v : v, n = 0; while (a) { ++n; a >>= 1; } return n; }
    void put_value(int v, int n) { if (n) put_bits(static_cast<uint32_t>(v < 0 ? v + (1 << n) - 1 : v), n); }
    void block(const float* in, const uint8_t* q, int& dc_prev, const detail::Huff& dc, const detail::Huff& ac) {
        float t[64], f[64];
        for (int y = 0; y < 8; ++y)
            for (int u = 0; u < 8; ++u) {
                float s = 0;
                for (int x = 0; x < 8; ++x) s += cos_[u][x] * in[y * 8 + x];
                t[y * 8 + u] = s;
            }
        for (int u = 0; u < 8; ++u)
            for (int v = 0; v < 8; ++v) {
                float s = 0;
                for (int y = 0; y < 8; ++y) s += cos_[v][y] * t[y * 8 + u];
                f[v * 8 + u] = s;
            }
        int zz[64];
        for (int k = 0; k < 64; ++k) {
            int n = detail::ZZ[k];
            float v = f[n] / static_cast<float>(q[n]);
            zz[k] = static_cast<int>(v < 0 ? v - 0.5f : v + 0.5f);
        }
        int diff = zz[0] - dc_prev;
        dc_prev = zz[0];
        int nb = bit_len(diff);
        put_bits(dc.code[nb], dc.len[nb]);
        put_value(diff, nb);
        int run = 0;
        for (int k = 1; k < 64; ++k) {
            if (zz[k] == 0) { ++run; continue; }
            while (run >= 16) { put_bits(ac.code[0xF0], ac.len[0xF0]); run -= 16; }
            if (zz[k] > 1023) zz[k] = 1023;                    // categoria maxima do AC no baseline
            if (zz[k] < -1023) zz[k] = -1023;
            int nbk = bit_len(zz[k]);
            int sym = (run << 4) | nbk;
            put_bits(ac.code[sym], ac.len[sym]);
            put_value(zz[k], nbk);
            run = 0;
        }
        if (run > 0) put_bits(ac.code[0x00], ac.len[0x00]);
    }
};

inline bool encode(const uint32_t* px, int32_t w, int32_t h, int quality, kbuf& out) {
    Encoder e;
    return e.encode(px, w, h, quality, out);
}

} // namespace jpeg

