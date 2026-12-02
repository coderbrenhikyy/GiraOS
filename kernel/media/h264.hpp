#pragma once
// H.264 / AVC (ITU-T H.264) — decodificador do perfil Baseline restrito.
//
// Suporta: CAVLC, fatias I e P (varias fatias por quadro), I_NxN (4x4),
// I_16x16, I_PCM, P 16x16/16x8/8x16/8x8 (e sub 8x4/4x8/4x4), P_Skip,
// predicao intra (9 modos 4x4, 4 modos 16x16, 4 de croma), compensacao de
// movimento com 1/4 de pixel (filtro de 6 taps) e croma 1/8, varios quadros
// de referencia com reordenacao e marcacao (janela deslizante e MMCO),
// filtro de desbloqueio, 4:2:0 8 bits, recorte (cropping).
// Nao suporta (e diz): CABAC (perfis Main/High), fatias B, entrelacado
// (campos/MBAFF), transformada 8x8, FMO/ASO, 4:2:2/4:4:4 e mais de 8 bits.
//
// Seguranca: leitura de bits com limite, tamanhos validados antes de alocar,
// erro no meio da fatia encerra a fatia (o quadro sai com o que foi lido).
#include "../heap.hpp"

namespace h264 {

// ------------------------------------------------------------------ bits (RBSP)
struct Bits {
    const uint8_t* d = nullptr;
    size_t n = 0, pos = 0;          // pos em bits
    bool   err = false;
    uint32_t bit() { if (pos >= n * 8) { err = true; return 0; } uint32_t b = (d[pos >> 3] >> (7 - (pos & 7))) & 1u; ++pos; return b; }
    uint32_t u(int k) { uint32_t v = 0; for (int i = 0; i < k; ++i) v = (v << 1) | bit(); return v; }
    uint32_t peek16() const {
        uint32_t v = 0;
        for (int i = 0; i < 16; ++i) { size_t p = pos + static_cast<size_t>(i); v = (v << 1) | (p < n * 8 ? ((d[p >> 3] >> (7 - (p & 7))) & 1u) : 0u); }
        return v;
    }
    void skip(int k) { pos += static_cast<size_t>(k); if (pos > n * 8) err = true; }
    uint32_t ue() { int lz = 0; while (!bit()) { if (++lz > 31 || err) { err = true; return 0; } } return lz ? ((1u << lz) - 1 + u(lz)) : 0; }
    int32_t se() { uint32_t k = ue(); return (k & 1) ? static_cast<int32_t>((k + 1) / 2) : -static_cast<int32_t>(k / 2); }
    bool more_rbsp() const {
        if (pos >= n * 8) return false;
        size_t last = n * 8;                       // posicao do bit de parada (ultimo 1)
        size_t i = n;
        while (i > 0 && d[i - 1] == 0) --i;
        if (i == 0) return false;
        uint8_t b = d[i - 1];
        int t = 0;
        while (!((b >> t) & 1)) ++t;
        last = (i - 1) * 8 + static_cast<size_t>(7 - t);
        return pos < last;
    }
};

// Remove os bytes de prevencao de emulacao (00 00 03 -> 00 00).
inline size_t unescape(const uint8_t* in, size_t n, uint8_t* out) {
    size_t o = 0, z = 0;
    for (size_t i = 0; i < n; ++i) {
        if (z >= 2 && in[i] == 3) { z = 0; continue; }
        out[o++] = in[i];
        z = in[i] == 0 ? z + 1 : 0;
    }
    return o;
}

// ------------------------------------------------------------------ tabelas
struct Vlc { uint8_t len, code, sym; };
// coeff_token (Tabela 9-5): indice = total_coeff * 4 + trailing_ones
constexpr uint8_t CT_LEN[4][68] = {
    {1, 0, 0, 0, 6, 2, 0, 0, 8, 6, 3, 0, 9, 8, 7, 5, 10, 9, 8, 6, 11, 10, 9, 7, 13, 11, 10, 8, 13, 13, 11, 9, 13, 13, 13, 10,
     14, 14, 13, 11, 14, 14, 14, 13, 15, 15, 14, 14, 15, 15, 15, 14, 16, 15, 15, 15, 16, 16, 16, 15, 16, 16, 16, 16, 16, 16, 16, 16},
    {2, 0, 0, 0, 6, 2, 0, 0, 6, 5, 3, 0, 7, 6, 6, 4, 8, 6, 6, 4, 8, 7, 7, 5, 9, 8, 8, 6, 11, 9, 9, 6, 11, 11, 11, 7,
     12, 11, 11, 9, 12, 12, 12, 11, 12, 12, 12, 11, 13, 13, 13, 12, 13, 13, 13, 13, 13, 14, 13, 13, 14, 14, 14, 13, 14, 14, 14, 14},
    {4, 0, 0, 0, 6, 4, 0, 0, 6, 5, 4, 0, 6, 5, 5, 4, 7, 5, 5, 4, 7, 5, 5, 4, 7, 6, 6, 4, 7, 6, 6, 4, 8, 7, 7, 5,
     8, 8, 7, 6, 9, 8, 8, 7, 9, 9, 8, 8, 9, 9, 9, 8, 10, 9, 9, 9, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10},
    {6, 0, 0, 0, 6, 6, 0, 0, 6, 6, 6, 0, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
     6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6}};
constexpr uint8_t CT_BITS[4][68] = {
    {1, 0, 0, 0, 5, 1, 0, 0, 7, 4, 1, 0, 7, 6, 5, 3, 7, 6, 5, 3, 7, 6, 5, 4, 15, 6, 5, 4, 11, 14, 5, 4, 8, 10, 13, 4,
     15, 14, 9, 4, 11, 10, 13, 12, 15, 14, 9, 12, 11, 10, 13, 8, 15, 1, 9, 12, 11, 14, 13, 8, 7, 10, 9, 12, 4, 6, 5, 8},
    {3, 0, 0, 0, 11, 2, 0, 0, 7, 7, 3, 0, 7, 10, 9, 5, 7, 6, 5, 4, 4, 6, 5, 6, 7, 6, 5, 8, 15, 6, 5, 4, 11, 14, 13, 4,
     15, 10, 9, 4, 11, 14, 13, 12, 8, 10, 9, 8, 15, 14, 13, 12, 11, 10, 9, 12, 7, 11, 6, 8, 9, 8, 10, 1, 7, 6, 5, 4},
    {15, 0, 0, 0, 15, 14, 0, 0, 11, 15, 13, 0, 8, 12, 14, 12, 15, 10, 11, 11, 11, 8, 9, 10, 9, 14, 13, 9, 8, 10, 9, 8, 15, 14, 13, 13,
     11, 14, 10, 12, 15, 10, 13, 12, 11, 14, 9, 12, 8, 10, 13, 8, 13, 7, 9, 12, 9, 12, 11, 10, 5, 8, 7, 6, 1, 4, 3, 2},
    {3, 0, 0, 0, 0, 1, 0, 0, 4, 5, 6, 0, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
     32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63}};
constexpr uint8_t CDC_LEN[20] = {2, 0, 0, 0, 6, 1, 0, 0, 6, 6, 3, 0, 6, 7, 7, 6, 6, 8, 8, 7};
constexpr uint8_t CDC_BITS[20] = {1, 0, 0, 0, 7, 1, 0, 0, 4, 6, 1, 0, 3, 3, 2, 5, 2, 3, 2, 0};
constexpr uint8_t TZ_LEN[15][16] = {{1, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 9}, {3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 6, 6, 6, 6}, {4, 3, 3, 3, 4, 4, 3, 3, 4, 5, 5, 6, 5, 6},
                                    {5, 3, 4, 4, 3, 3, 3, 4, 3, 4, 5, 5, 5}, {4, 4, 4, 3, 3, 3, 3, 3, 4, 5, 4, 5}, {6, 5, 3, 3, 3, 3, 3, 3, 4, 3, 6},
                                    {6, 5, 3, 3, 3, 2, 3, 4, 3, 6}, {6, 4, 5, 3, 2, 2, 3, 3, 6}, {6, 6, 4, 2, 2, 3, 2, 5}, {5, 5, 3, 2, 2, 2, 4}, {4, 4, 3, 3, 1, 3},
                                    {4, 4, 2, 1, 3}, {3, 3, 1, 2}, {2, 2, 1}, {1, 1}};
constexpr uint8_t TZ_BITS[15][16] = {{1, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 1}, {7, 6, 5, 4, 3, 5, 4, 3, 2, 3, 2, 3, 2, 1, 0}, {5, 7, 6, 5, 4, 3, 4, 3, 2, 3, 2, 1, 1, 0},
                                     {3, 7, 5, 4, 6, 5, 4, 3, 3, 2, 2, 1, 0}, {5, 4, 3, 7, 6, 5, 4, 3, 2, 1, 1, 0}, {1, 1, 7, 6, 5, 4, 3, 2, 1, 1, 0},
                                     {1, 1, 5, 4, 3, 3, 2, 1, 1, 0}, {1, 1, 1, 3, 3, 2, 2, 1, 0}, {1, 0, 1, 3, 2, 1, 1, 1}, {1, 0, 1, 3, 2, 1, 1}, {0, 1, 1, 2, 1, 3},
                                     {0, 1, 1, 1, 1}, {0, 1, 1, 1}, {0, 1, 1}, {0, 1}};
constexpr uint8_t CTZ_LEN[3][4] = {{1, 2, 3, 3}, {1, 2, 2, 0}, {1, 1, 0, 0}};
constexpr uint8_t CTZ_BITS[3][4] = {{1, 1, 1, 0}, {1, 1, 0, 0}, {1, 0, 0, 0}};
constexpr uint8_t RUN_LEN[7][16] = {{1, 1}, {1, 2, 2}, {2, 2, 2, 2}, {2, 2, 2, 3, 3}, {2, 2, 3, 3, 3, 3}, {2, 3, 3, 3, 3, 3, 3}, {3, 3, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 11}};
constexpr uint8_t RUN_BITS[7][16] = {{1, 0}, {1, 1, 0}, {3, 2, 1, 0}, {3, 2, 1, 1, 0}, {3, 2, 3, 2, 1, 0}, {3, 0, 1, 3, 2, 5, 4}, {7, 6, 5, 4, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1}};
constexpr uint8_t CBP_INTRA[48] = {47, 31, 15, 0, 23, 27, 29, 30, 7, 11, 13, 14, 39, 43, 45, 46, 16, 3, 5, 10, 12, 19, 21, 26, 28, 35, 37, 42, 44, 1, 2, 4,
                                   8, 17, 18, 20, 24, 6, 9, 22, 25, 32, 33, 34, 36, 40, 38, 41};
constexpr uint8_t CBP_INTER[48] = {0, 16, 1, 2, 4, 8, 32, 3, 5, 10, 12, 15, 47, 7, 11, 13, 14, 6, 9, 31, 35, 37, 42, 44, 33, 34, 36, 40, 39, 43, 45, 46,
                                   17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41};
constexpr uint8_t ZZ4[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
constexpr uint8_t BLK_X[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3};
constexpr uint8_t BLK_Y[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};
constexpr int V4[6][3] = {{10, 16, 13}, {11, 18, 14}, {13, 20, 16}, {14, 23, 18}, {16, 25, 20}, {18, 29, 23}};
constexpr uint8_t QPC[52] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29,
                             29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39};
constexpr uint8_t ALPHA[52] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 5, 6, 7, 8, 9, 10, 12, 13, 15, 17, 20, 22, 25, 28,
                               32, 36, 40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144, 162, 182, 203, 226, 255, 255};
constexpr uint8_t BETA[52] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 6, 6, 7, 7, 8, 8,
                              9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18};
constexpr uint8_t TC0[52][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0},
                                {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 1, 1},
                                {0, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 2}, {1, 1, 2}, {1, 1, 2}, {1, 1, 2}, {1, 2, 3},
                                {1, 2, 3}, {2, 2, 3}, {2, 2, 4}, {2, 3, 4}, {2, 3, 4}, {3, 3, 5}, {3, 4, 6}, {3, 4, 6}, {4, 5, 7}, {4, 5, 8},
                                {4, 6, 9}, {5, 7, 10}, {6, 8, 11}, {6, 8, 13}, {7, 10, 14}, {8, 11, 16}, {9, 12, 18}, {10, 13, 20}, {11, 15, 23}, {13, 17, 25}};

inline int clip3(int a, int b, int x) { return x < a ? a : x > b ? b : x; }
inline uint8_t clip1(int x) { return static_cast<uint8_t>(x < 0 ? 0 : x > 255 ? 255 : x); }
inline int iabs(int x) { return x < 0 ? -x : x; }
inline int median3(int a, int b, int c) { int mx = a > b ? a : b; mx = mx > c ? mx : c; int mn = a < b ? a : b; mn = mn < c ? mn : c; return a + b + c - mx - mn; }

// ------------------------------------------------------------------ rotinas compartilhadas
// (o codificador usa exatamente as mesmas: a reconstrucao dele e a do decodificador sao iguais)

// Transformada inversa 4x4 + soma na predicao (d: coeficientes ja escalados, raster)
inline void idct4_add(const int* d, uint8_t* dst, int stride) {
    int t[16];
    for (int i = 0; i < 4; ++i) {
        const int* r = d + i * 4;
        int e0 = r[0] + r[2], e1 = r[0] - r[2], e2 = (r[1] >> 1) - r[3], e3 = r[1] + (r[3] >> 1);
        t[i * 4 + 0] = e0 + e3; t[i * 4 + 1] = e1 + e2; t[i * 4 + 2] = e1 - e2; t[i * 4 + 3] = e0 - e3;
    }
    for (int j = 0; j < 4; ++j) {
        int g0 = t[j] + t[8 + j], g1 = t[j] - t[8 + j], g2 = (t[4 + j] >> 1) - t[12 + j], g3 = t[4 + j] + (t[12 + j] >> 1);
        int h[4] = {g0 + g3, g1 + g2, g1 - g2, g0 - g3};
        for (int i = 0; i < 4; ++i) dst[i * stride + j] = clip1(dst[i * stride + j] + ((h[i] + 32) >> 6));
    }
}
// Escala de um bloco 4x4 (niveis em ordem de varredura -> raster escalado)
inline void dequant4(const int16_t* zz, int qp, int* out, bool skip_dc) {
    int qd = qp / 6, qm = qp % 6;
    for (int k = skip_dc ? 1 : 0; k < 16; ++k) {
        int r = ZZ4[k], i = r >> 2, j = r & 3;
        int v = (i % 2 == 0 && j % 2 == 0) ? V4[qm][0] : (i % 2 == 1 && j % 2 == 1) ? V4[qm][1] : V4[qm][2];
        out[r] = clip3(-32768, 32767, (zz[k] * v) << qd);
    }
}
// DC de luma do Intra16x16: Hadamard inverso + escala (niveis em varredura -> dc[16] raster de blocos)
inline void luma_dc_dequant(const int16_t* coef, int qp, int* dc) {
    int c[16], f[16], t[16];
    for (int k = 0; k < 16; ++k) c[ZZ4[k]] = coef[k];
    for (int i = 0; i < 4; ++i) {
        int a0 = c[i * 4 + 0], a1 = c[i * 4 + 1], a2 = c[i * 4 + 2], a3 = c[i * 4 + 3];
        t[i * 4 + 0] = a0 + a1 + a2 + a3; t[i * 4 + 1] = a0 + a1 - a2 - a3; t[i * 4 + 2] = a0 - a1 - a2 + a3; t[i * 4 + 3] = a0 - a1 + a2 - a3;
    }
    for (int j = 0; j < 4; ++j) {
        int a0 = t[j], a1 = t[4 + j], a2 = t[8 + j], a3 = t[12 + j];
        f[j] = a0 + a1 + a2 + a3; f[4 + j] = a0 + a1 - a2 - a3; f[8 + j] = a0 - a1 - a2 + a3; f[12 + j] = a0 - a1 + a2 - a3;
    }
    int ls = 16 * V4[qp % 6][0];
    for (int k = 0; k < 16; ++k) dc[k] = clip3(-32768, 32767, qp >= 36 ? (f[k] * ls) << (qp / 6 - 6) : (f[k] * ls + (1 << (5 - qp / 6))) >> (6 - qp / 6));
}
// DC de croma: Hadamard 2x2 inverso + escala (dcc[4] em raster) -> d0[4]
inline void chroma_dc_dequant(const int16_t* dcc, int qpc, int* d0) {
    int c0 = dcc[0], c1 = dcc[1], c2 = dcc[2], c3 = dcc[3];
    int f[4] = {c0 + c1 + c2 + c3, c0 - c1 + c2 - c3, c0 + c1 - c2 - c3, c0 - c1 - c2 + c3};
    int ls = 16 * V4[qpc % 6][0];
    for (int k = 0; k < 4; ++k) {
        int64_t sc = (static_cast<int64_t>(f[k]) * ls * (1 << (qpc / 6))) >> 5;
        d0[k] = static_cast<int>(sc < -32768 ? -32768 : sc > 32767 ? 32767 : sc);
    }
}
// Predicao Intra16x16 (vizinhos lidos de dst - S e dst - 1; ausentes valem 128)
inline void pred16(uint8_t* dst, int S, bool left, bool top, bool tl, int mode) {
    int T[17], L[17];
    T[0] = L[0] = tl ? dst[-S - 1] : 128;
    for (int i = 0; i < 16; ++i) { T[i + 1] = top ? dst[-S + i] : 128; L[i + 1] = left ? dst[i * S - 1] : 128; }
    if (mode == 0) { for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) dst[y * S + x] = static_cast<uint8_t>(T[x + 1]); return; }
    if (mode == 1) { for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) dst[y * S + x] = static_cast<uint8_t>(L[y + 1]); return; }
    if (mode == 2) {
        int sm = 0, v = 128;
        if (top && left) { for (int i = 1; i <= 16; ++i) sm += T[i] + L[i]; v = (sm + 16) >> 5; }
        else if (left) { for (int i = 1; i <= 16; ++i) sm += L[i]; v = (sm + 8) >> 4; }
        else if (top) { for (int i = 1; i <= 16; ++i) sm += T[i]; v = (sm + 8) >> 4; }
        for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) dst[y * S + x] = static_cast<uint8_t>(v);
        return;
    }
    int H = 0, V = 0;
    for (int i = 0; i < 8; ++i) { H += (i + 1) * (T[9 + i] - T[7 - i]); V += (i + 1) * (L[9 + i] - L[7 - i]); }
    int a = 16 * (L[16] + T[16]), b = (5 * H + 32) >> 6, c = (5 * V + 32) >> 6;
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) dst[y * S + x] = clip1((a + b * (x - 7) + c * (y - 7) + 16) >> 5);
}
// Predicao intra de croma 8x8 (um plano)
inline void predc(uint8_t* dst, int S, bool left, bool top, bool tl, int mode) {
    int T[9], L[9];
    T[0] = L[0] = tl ? dst[-S - 1] : 128;
    for (int i = 0; i < 8; ++i) { T[i + 1] = top ? dst[-S + i] : 128; L[i + 1] = left ? dst[i * S - 1] : 128; }
    if (mode == 0) {
        for (int by = 0; by < 2; ++by)
            for (int bx = 0; bx < 2; ++bx) {
                int st = 0, sl = 0;
                for (int i = 0; i < 4; ++i) { st += T[1 + bx * 4 + i]; sl += L[1 + by * 4 + i]; }
                int v = 128;
                if ((bx == 0 && by == 0) || (bx == 1 && by == 1)) {
                    if (top && left) v = (st + sl + 4) >> 3; else if (left) v = (sl + 2) >> 2; else if (top) v = (st + 2) >> 2;
                } else if (bx == 1 && by == 0) {
                    if (top) v = (st + 2) >> 2; else if (left) v = (sl + 2) >> 2;
                } else {
                    if (left) v = (sl + 2) >> 2; else if (top) v = (st + 2) >> 2;
                }
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) dst[(by * 4 + y) * S + bx * 4 + x] = static_cast<uint8_t>(v);
            }
    } else if (mode == 1) {
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) dst[y * S + x] = static_cast<uint8_t>(L[y + 1]);
    } else if (mode == 2) {
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) dst[y * S + x] = static_cast<uint8_t>(T[x + 1]);
    } else {
        int H = 0, V = 0;
        for (int i = 0; i < 4; ++i) { H += (i + 1) * (T[5 + i] - T[3 - i]); V += (i + 1) * (L[5 + i] - L[3 - i]); }
        int a = 16 * (L[8] + T[8]), b = (34 * H + 32) >> 6, c = (34 * V + 32) >> 6;
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) dst[y * S + x] = clip1((a + b * (x - 3) + c * (y - 3) + 16) >> 5);
    }
}

// ------------------------------------------------------------------ conjuntos de parametros
struct Sps {
    bool ok = false;
    int  profile = 0, level = 0, chroma_format = 1, log2_max_frame_num = 4, poc_type = 0, log2_max_poc_lsb = 4;
    bool delta_pic_order_always_zero = false;
    int  offset_for_non_ref_pic = 0, offset_top_bottom = 0, num_ref_frames_in_poc_cycle = 0;
    int  max_num_ref_frames = 1, mb_w = 0, mb_h = 0;
    bool frame_mbs_only = true;
    int  crop_l = 0, crop_r = 0, crop_t = 0, crop_b = 0;
};
struct Pps {
    bool ok = false;
    int  sps_id = 0;
    bool cabac = false, bottom_field_pic_order = false;
    int  num_slice_groups = 1, num_ref_idx_l0 = 1, num_ref_idx_l1 = 1;
    bool weighted_pred = false;
    int  weighted_bipred = 0, init_qp = 26, chroma_qp_offset = 0;
    bool deblock_ctrl = false, constrained_intra = false, redundant_pic_cnt_present = false, transform8x8 = false;
};

// ------------------------------------------------------------------ quadros e macroblocos
struct Picture {
    uint8_t* buf = nullptr;
    uint8_t* y = nullptr;
    uint8_t* u = nullptr;
    uint8_t* v = nullptr;
    int  w = 0, h = 0;                 // multiplo de 16
    int  frame_num = 0, pic_num = 0, long_idx = -1;
    bool short_ref = false, long_ref = false;
    int  id = 0;                       // identificador unico (comparar referencias no desbloqueio)
    bool alloc(int W, int H) {
        if (buf && w == W && h == H) return true;
        if (buf) kfree(buf);
        size_t n = static_cast<size_t>(W) * static_cast<size_t>(H);
        buf = static_cast<uint8_t*>(kmalloc(n + n / 2));
        if (!buf) { w = h = 0; return false; }
        y = buf; u = buf + n; v = u + n / 4; w = W; h = H;
        return true;
    }
    void release() { if (buf) kfree(buf); buf = nullptr; w = h = 0; }
};
// Compensacao de movimento de luma (1/4 de amostra, filtro de 6 taps) do bloco (x, y, w, h)
// da referencia r para dst (passo ds). Bordas: amostras repetidas (8.4.2.2.1).
inline void mc_luma(const Picture& r, int x, int y, int w, int h, int mvx, int mvy, uint8_t* dst, int ds) {
    const int W = r.w, H = r.h;
    const int fx = mvx & 3, fy = mvy & 3, bx = x + (mvx >> 2), by = y + (mvy >> 2);
    if (fx == 0 && fy == 0 && bx >= 0 && by >= 0 && bx + w <= W && by + h <= H) {   // caminho rapido: posicao inteira, dentro do quadro
        for (int j = 0; j < h; ++j) memcpy(dst + static_cast<size_t>(j) * static_cast<size_t>(ds), r.y + static_cast<size_t>(by + j) * static_cast<size_t>(W) + static_cast<size_t>(bx), static_cast<size_t>(w));
        return;
    }
    auto px = [&](int xx, int yy) -> int { xx = clip3(0, W - 1, xx); yy = clip3(0, H - 1, yy); return r.y[static_cast<size_t>(yy) * static_cast<size_t>(W) + static_cast<size_t>(xx)]; };
    auto tap = [](int a, int b, int c, int d, int e, int f) { return a - 5 * b + 20 * c + 20 * d - 5 * e + f; };
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            int xi = bx + i, yi = by + j;
            auto G = [&](int dx, int dy) { return px(xi + dx, yi + dy); };
            auto bh = [&](int dy) { return tap(G(-2, dy), G(-1, dy), G(0, dy), G(1, dy), G(2, dy), G(3, dy)); };
            auto hv = [&](int dx) { return tap(G(dx, -2), G(dx, -1), G(dx, 0), G(dx, 1), G(dx, 2), G(dx, 3)); };
            auto b = [&](int dy) { return static_cast<int>(clip1((bh(dy) + 16) >> 5)); };
            auto hh = [&](int dx) { return static_cast<int>(clip1((hv(dx) + 16) >> 5)); };
            auto jj = [&]() { return static_cast<int>(clip1((tap(bh(-2), bh(-1), bh(0), bh(1), bh(2), bh(3)) + 512) >> 10)); };
            int v;
            switch (fy * 4 + fx) {
                case 0: v = G(0, 0); break;
                case 1: v = (G(0, 0) + b(0) + 1) >> 1; break;
                case 2: v = b(0); break;
                case 3: v = (b(0) + G(1, 0) + 1) >> 1; break;
                case 4: v = (G(0, 0) + hh(0) + 1) >> 1; break;
                case 5: v = (b(0) + hh(0) + 1) >> 1; break;
                case 6: v = (b(0) + jj() + 1) >> 1; break;
                case 7: v = (b(0) + hh(1) + 1) >> 1; break;
                case 8: v = hh(0); break;
                case 9: v = (hh(0) + jj() + 1) >> 1; break;
                case 10: v = jj(); break;
                case 11: v = (jj() + hh(1) + 1) >> 1; break;
                case 12: v = (G(0, 1) + hh(0) + 1) >> 1; break;
                case 13: v = (hh(0) + b(1) + 1) >> 1; break;
                case 14: v = (jj() + b(1) + 1) >> 1; break;
                default: v = (hh(1) + b(1) + 1) >> 1; break;
            }
            dst[static_cast<size_t>(j) * static_cast<size_t>(ds) + static_cast<size_t>(i)] = static_cast<uint8_t>(v);
        }
}
// Compensacao de croma (1/8 de amostra, bilinear). x, y, w, h em unidades de luma.
inline void mc_chroma(const Picture& r, int x, int y, int w, int h, int mvx, int mvy, uint8_t* du, uint8_t* dv, int ds) {
    const int cw = r.w / 2, ch = r.h / 2, cx0 = x / 2, cy0 = y / 2, cwid = w / 2, chei = h / 2;
    const int fxc = mvx & 7, fyc = mvy & 7;
    for (int c = 0; c < 2; ++c) {
        const uint8_t* src = c ? r.v : r.u;
        uint8_t* dst = c ? dv : du;
        auto cp = [&](int xx, int yy) -> int { xx = clip3(0, cw - 1, xx); yy = clip3(0, ch - 1, yy); return src[static_cast<size_t>(yy) * static_cast<size_t>(cw) + static_cast<size_t>(xx)]; };
        for (int j = 0; j < chei; ++j)
            for (int i = 0; i < cwid; ++i) {
                int xi = cx0 + i + (mvx >> 3), yi = cy0 + j + (mvy >> 3);
                int v = ((8 - fxc) * (8 - fyc) * cp(xi, yi) + fxc * (8 - fyc) * cp(xi + 1, yi) + (8 - fxc) * fyc * cp(xi, yi + 1) + fxc * fyc * cp(xi + 1, yi + 1) + 32) >> 6;
                dst[static_cast<size_t>(j) * static_cast<size_t>(ds) + static_cast<size_t>(i)] = static_cast<uint8_t>(v);
            }
    }
}

struct Mb {
    uint8_t  avail;                    // decodificado nesta imagem
    uint8_t  intra, pcm, i4;           // i4: I_NxN
    uint16_t slice;
    uint8_t  qp, qpc;
    uint8_t  nz[16];                   // total_coeff por bloco 4x4 de luma (raster)
    uint8_t  nzc[2][4];                // croma AC (raster 2x2)
    int8_t   mode[16];                 // modos intra 4x4 (raster); -1 = nao I_NxN
    int16_t  mv[16][2];                // vetores por bloco 4x4 (raster)
    int8_t   ref[4];                   // indice de referencia por 8x8 (-1 intra)
    int32_t  refid[4];                 // identificador do quadro de referencia
    uint8_t  dbk_idc;
    int8_t   dbk_a, dbk_b;
};

class Decoder {
public:
    static constexpr int MAX_REFS = 16;
    const char* error = nullptr;
    int  frames = 0;                   // quadros produzidos
    bool corrupt = false;              // algum erro de fluxo (o quadro saiu parcial)

    ~Decoder() { release(); }
    void release() {
        for (auto& p : dpb_) p.release();
        cur_.release();
        out_.release();
        if (mbs_) kfree(mbs_);
        if (nal_) kfree(nal_);
        mbs_ = nullptr; nal_ = nullptr; nal_cap_ = 0;
    }
    // avcC do MP4 (AVCDecoderConfigurationRecord): SPS/PPS e tamanho do prefixo.
    bool set_avcc(const uint8_t* d, size_t n) {
        if (n < 7 || d[0] != 1) return fail("avcC invalido");
        nal_len_ = (d[4] & 3) + 1;
        size_t p = 5;
        int nsps = d[p++] & 31;
        for (int i = 0; i < nsps; ++i) {
            if (p + 2 > n) return fail("avcC truncado");
            size_t l = (static_cast<size_t>(d[p]) << 8) | d[p + 1];
            p += 2;
            if (p + l > n) return fail("avcC truncado");
            if (!nal(d + p, l)) return false;
            p += l;
        }
        if (p >= n) return fail("avcC sem PPS");
        int npps = d[p++];
        for (int i = 0; i < npps; ++i) {
            if (p + 2 > n) return fail("avcC truncado");
            size_t l = (static_cast<size_t>(d[p]) << 8) | d[p + 1];
            p += 2;
            if (p + l > n) return fail("avcC truncado");
            if (!nal(d + p, l)) return false;
            p += l;
        }
        return true;
    }
    // Uma amostra do MP4 (NALs com prefixo de tamanho). Retorna true se saiu um quadro.
    bool decode_sample(const uint8_t* d, size_t n) {
        size_t p = 0;
        bool any = false;
        while (p + static_cast<size_t>(nal_len_) <= n) {
            size_t l = 0;
            for (int i = 0; i < nal_len_; ++i) l = (l << 8) | d[p + static_cast<size_t>(i)];
            p += static_cast<size_t>(nal_len_);
            if (l == 0 || p + l > n) { corrupt = true; break; }
            if (!nal(d + p, l)) { if (error && fatal_) return false; }
            any = true;
            p += l;
        }
        return any && finish_picture();
    }
    // Fluxo Annex B (codigos de inicio 00 00 01). Chama on_frame para cada quadro.
    template <class F> bool decode_annexb(const uint8_t* d, size_t n, F on_frame) {
        size_t i = 0;
        auto next_start = [&](size_t from) { for (size_t k = from; k + 2 < n; ++k) if (d[k] == 0 && d[k + 1] == 0 && d[k + 2] == 1) return k; return n; };
        i = next_start(0);
        while (i < n) {
            size_t s = i + 3, e = next_start(s);
            size_t end = e;
            while (end > s && d[end - 1] == 0) --end;   // zeros finais pertencem ao proximo codigo
            if (end > s) {
                int type = d[s] & 31;
                if ((type == 1 || type == 5) && pending_ && end - s > 1) {
                    // nova imagem quando first_mb_in_slice == 0
                    Bits b; b.d = d + s + 1; b.n = end - s - 1;
                    if (b.ue() == 0) { if (finish_picture()) on_frame(*this); }
                } else if ((type == 9 || type == 7 || type == 8) && pending_) {
                    if (finish_picture()) on_frame(*this);
                }
                if (!nal(d + s, end - s) && error && fatal_) return false;
            }
            i = e;
        }
        if (pending_ && finish_picture()) on_frame(*this);
        return true;
    }
    // Ultimo quadro decodificado (ja recortado) em RGB 0xAARRGGBB (BT.601, faixa limitada).
    int width() const { return out_w_; }
    int height() const { return out_h_; }
    const Picture& output() const { return out_; }
    int crop_x() const { return crop_x_; }
    int crop_y() const { return crop_y_; }
    void to_rgb(uint32_t* dst) const {
        const Picture& p = out_;
        for (int y = 0; y < out_h_; ++y)
            for (int x = 0; x < out_w_; ++x) {
                int sx = x + crop_x_, sy = y + crop_y_;
                int Y = p.y[static_cast<size_t>(sy) * static_cast<size_t>(p.w) + static_cast<size_t>(sx)] - 16;
                int U = p.u[static_cast<size_t>(sy / 2) * static_cast<size_t>(p.w / 2) + static_cast<size_t>(sx / 2)] - 128;
                int V = p.v[static_cast<size_t>(sy / 2) * static_cast<size_t>(p.w / 2) + static_cast<size_t>(sx / 2)] - 128;
                int c = 298 * Y;
                int r = (c + 409 * V + 128) >> 8, g = (c - 100 * U - 208 * V + 128) >> 8, b = (c + 516 * U + 128) >> 8;
                dst[static_cast<size_t>(y) * static_cast<size_t>(out_w_) + static_cast<size_t>(x)] =
                    0xFF000000u | (static_cast<uint32_t>(clip1(r)) << 16) | (static_cast<uint32_t>(clip1(g)) << 8) | clip1(b);
            }
    }

private:
    Sps     sps_[32];
    Pps     pps_[256];
    Picture dpb_[MAX_REFS];
    Picture cur_, out_;
    Mb*     mbs_ = nullptr;
    int     mbs_n_ = 0;
    uint8_t* nal_ = nullptr;
    size_t  nal_cap_ = 0;
    int     nal_len_ = 4;
    bool    pending_ = false, fatal_ = false, cur_ref_ = false, cur_idr_ = false, cur_long_ = false;
    int     out_w_ = 0, out_h_ = 0, crop_x_ = 0, crop_y_ = 0, next_id_ = 1;
    int     slice_num_ = 0, cur_frame_num_ = 0;
    // copias do SPS/PPS ativos: um SPS novo (ou corrompido) no meio da imagem nao muda o
    // tamanho da imagem que esta sendo montada
    Sps     act_sps_;
    Pps     act_pps_;
    const Sps* sps_cur_ = &act_sps_;
    const Pps* pps_cur_ = &act_pps_;
    // marcacao (MMCO) da imagem atual
    struct Mmco { int op, a, b; };
    Mmco    mmco_[32];
    int     nmmco_ = 0;
    bool    adaptive_ = false;
    // fatia atual
    Picture* ref_[32] = {};
    int     nref_ = 0;
    int     qp_ = 26, slice_type_ = 0, dbk_idc_ = 0, dbk_a_ = 0, dbk_b_ = 0;

    bool fail(const char* e) { error = e; return false; }
    bool fatal(const char* e) { error = e; fatal_ = true; return false; }

    // ---------------------------------------------------------------- NAL
    bool nal(const uint8_t* d, size_t n) {
        if (n < 1) return true;
        if (n > nal_cap_) {
            if (nal_) kfree(nal_);
            nal_cap_ = n + 64;
            nal_ = static_cast<uint8_t*>(kmalloc(nal_cap_));
            if (!nal_) { nal_cap_ = 0; return fatal("memoria insuficiente"); }
        }
        int ref_idc = (d[0] >> 5) & 3, type = d[0] & 31;
        size_t m = unescape(d + 1, n - 1, nal_);
        Bits b;
        b.d = nal_; b.n = m;
        switch (type) {
            case 7: return parse_sps(b);
            case 8: return parse_pps(b);
            case 1: case 5: return slice(b, type == 5, ref_idc != 0);
            case 2: case 3: case 4: return fail("particionamento de dados nao suportado");
            case 20: case 14: return fail("SVC/MVC nao suportado");
            default: return true;                          // SEI, AUD, fim de sequencia...
        }
    }
    bool parse_sps(Bits& b) {
        Sps s;
        s.profile = static_cast<int>(b.u(8));
        b.u(8);
        s.level = static_cast<int>(b.u(8));
        uint32_t id = b.ue();
        if (id > 31) return fail("SPS invalido");
        if (s.profile == 100 || s.profile == 110 || s.profile == 122 || s.profile == 244 || s.profile == 44 || s.profile == 83 || s.profile == 86 ||
            s.profile == 118 || s.profile == 128) {
            s.chroma_format = static_cast<int>(b.ue());
            if (s.chroma_format == 3) b.u(1);
            uint32_t bdl = b.ue(), bdc = b.ue();
            b.u(1);
            if (b.u(1)) return fatal("matrizes de escala (perfil High) nao suportadas");
            if (bdl || bdc) return fatal("video com mais de 8 bits nao suportado");
        }
        if (s.chroma_format != 1) return fatal("so croma 4:2:0 e suportado");
        s.log2_max_frame_num = static_cast<int>(b.ue()) + 4;
        s.poc_type = static_cast<int>(b.ue());
        if (s.poc_type == 0) s.log2_max_poc_lsb = static_cast<int>(b.ue()) + 4;
        else if (s.poc_type == 1) {
            s.delta_pic_order_always_zero = b.u(1);
            s.offset_for_non_ref_pic = b.se();
            s.offset_top_bottom = b.se();
            s.num_ref_frames_in_poc_cycle = static_cast<int>(b.ue());
            if (s.num_ref_frames_in_poc_cycle > 255) return fail("SPS invalido");
            for (int i = 0; i < s.num_ref_frames_in_poc_cycle; ++i) b.se();
        }
        s.max_num_ref_frames = static_cast<int>(b.ue());
        b.u(1);
        s.mb_w = static_cast<int>(b.ue()) + 1;
        s.mb_h = static_cast<int>(b.ue()) + 1;
        s.frame_mbs_only = b.u(1);
        if (!s.frame_mbs_only) return fatal("video entrelacado nao suportado");
        b.u(1);                                             // direct_8x8_inference
        if (b.u(1)) { s.crop_l = static_cast<int>(b.ue()); s.crop_r = static_cast<int>(b.ue()); s.crop_t = static_cast<int>(b.ue()); s.crop_b = static_cast<int>(b.ue()); }
        if (b.err || s.mb_w > 512 || s.mb_h > 512 || static_cast<int64_t>(s.mb_w) * s.mb_h > 36864 || s.log2_max_frame_num > 16 || s.max_num_ref_frames > MAX_REFS)
            return fatal("SPS invalido ou grande demais");
        if (s.crop_l * 2 + s.crop_r * 2 >= s.mb_w * 16 || s.crop_t * 2 + s.crop_b * 2 >= s.mb_h * 16) return fatal("recorte invalido");
        s.ok = true;
        sps_[id] = s;
        return true;
    }
    bool parse_pps(Bits& b) {
        Pps p;
        uint32_t id = b.ue();
        p.sps_id = static_cast<int>(b.ue());
        if (id > 255 || p.sps_id > 31) return fail("PPS invalido");
        p.cabac = b.u(1);
        p.bottom_field_pic_order = b.u(1);
        p.num_slice_groups = static_cast<int>(b.ue()) + 1;
        if (p.num_slice_groups > 1) return fatal("FMO (grupos de fatias) nao suportado");
        p.num_ref_idx_l0 = static_cast<int>(b.ue()) + 1;
        p.num_ref_idx_l1 = static_cast<int>(b.ue()) + 1;
        p.weighted_pred = b.u(1);
        p.weighted_bipred = static_cast<int>(b.u(2));
        p.init_qp = 26 + b.se();
        b.se();                                             // pic_init_qs
        p.chroma_qp_offset = b.se();
        p.deblock_ctrl = b.u(1);
        p.constrained_intra = b.u(1);
        p.redundant_pic_cnt_present = b.u(1);
        if (b.more_rbsp()) {
            p.transform8x8 = b.u(1);
            if (b.u(1)) return fatal("matrizes de escala (perfil High) nao suportadas");
            b.se();
        }
        if (b.err || p.num_ref_idx_l0 > 32 || p.init_qp < 0 || p.init_qp > 51 || p.chroma_qp_offset < -12 || p.chroma_qp_offset > 12) return fatal("PPS invalido");
        p.ok = true;
        pps_[id] = p;
        return true;
    }

    // ---------------------------------------------------------------- referencias
    void sliding_window() {
        int nshort = 0, nlong = 0;
        for (auto& p : dpb_) { nshort += p.short_ref; nlong += p.long_ref; }
        int maxr = sps_cur_->max_num_ref_frames > 0 ? sps_cur_->max_num_ref_frames : 1;
        while (nshort + nlong >= maxr && nshort > 0) {
            Picture* old = nullptr;
            for (auto& p : dpb_) if (p.short_ref && (!old || wrap(p.frame_num) < wrap(old->frame_num))) old = &p;
            if (!old) break;
            old->short_ref = false;
            --nshort;
        }
    }
    int wrap(int fn) const { int mx = 1 << sps_cur_->log2_max_frame_num; return fn > cur_frame_num_ ? fn - mx : fn; }
    bool mark_current() {
        // marcacao da imagem que acabou de ser decodificada
        if (!cur_ref_) return true;
        if (cur_idr_) {
            for (auto& p : dpb_) { p.short_ref = false; p.long_ref = false; }
        } else if (adaptive_) {
            int mx = 1 << sps_cur_->log2_max_frame_num;
            for (int i = 0; i < nmmco_; ++i) {
                const Mmco& m = mmco_[i];
                if (m.op == 1 || m.op == 3) {
                    int pn = cur_frame_num_ - (m.a + 1);
                    for (auto& p : dpb_) if (p.short_ref && wrap(p.frame_num) == pn) { p.short_ref = false; if (m.op == 3) { p.long_ref = true; p.long_idx = m.b; } }
                    (void)mx;
                } else if (m.op == 2) { for (auto& p : dpb_) if (p.long_ref && p.long_idx == m.a) p.long_ref = false; }
                else if (m.op == 4) { for (auto& p : dpb_) if (p.long_ref && p.long_idx >= m.a) p.long_ref = false; }
                else if (m.op == 5) { for (auto& p : dpb_) { p.short_ref = false; p.long_ref = false; } cur_frame_num_ = 0; }
                else if (m.op == 6) { cur_long_ = true; for (auto& p : dpb_) if (p.long_ref && p.long_idx == m.a) p.long_ref = false; }
            }
        } else {
            sliding_window();
        }
        // guarda a imagem atual num lugar livre do DPB
        Picture* slot = nullptr;
        for (auto& p : dpb_) if (!p.short_ref && !p.long_ref) { slot = &p; break; }
        if (!slot) { sliding_window(); for (auto& p : dpb_) if (!p.short_ref && !p.long_ref) { slot = &p; break; } }
        if (!slot) return fail("DPB cheio");
        Picture tmp = *slot;
        *slot = cur_;
        cur_ = tmp;                                         // reaproveita o buffer antigo
        slot->frame_num = cur_frame_num_;
        slot->short_ref = !cur_long_;
        slot->long_ref = cur_long_;
        return true;
    }
    bool build_ref_list(Bits& b, int nref) {
        nref_ = 0;
        Picture* shorts[MAX_REFS];
        int ns = 0;
        for (auto& p : dpb_) if (p.short_ref) shorts[ns++] = &p;
        for (int i = 1; i < ns; ++i) { Picture* v = shorts[i]; int j = i - 1; while (j >= 0 && wrap(shorts[j]->frame_num) < wrap(v->frame_num)) { shorts[j + 1] = shorts[j]; --j; } shorts[j + 1] = v; }
        for (int i = 0; i < ns && nref_ < 32; ++i) ref_[nref_++] = shorts[i];
        Picture* longs[MAX_REFS];
        int nl = 0;
        for (auto& p : dpb_) if (p.long_ref) longs[nl++] = &p;
        for (int i = 1; i < nl; ++i) { Picture* v = longs[i]; int j = i - 1; while (j >= 0 && longs[j]->long_idx > v->long_idx) { longs[j + 1] = longs[j]; --j; } longs[j + 1] = v; }
        for (int i = 0; i < nl && nref_ < 32; ++i) ref_[nref_++] = longs[i];
        if (nref_ > nref) nref_ = nref;
        while (nref_ < nref && nref_ > 0) { ref_[nref_] = ref_[nref_ - 1]; ++nref_; }   // lista curta: repete (fluxo deficiente)
        // reordenacao (ref_pic_list_modification)
        if (b.u(1)) {
            int maxpn = 1 << sps_cur_->log2_max_frame_num;
            int pred = cur_frame_num_, idx = 0;
            for (int guard = 0; guard < 64; ++guard) {
                uint32_t op = b.ue();
                if (op == 3 || b.err) break;
                Picture* pic = nullptr;
                if (op == 0 || op == 1) {
                    int diff = static_cast<int>(b.ue()) + 1;
                    int no_wrap = op == 0 ? pred - diff : pred + diff;
                    if (no_wrap < 0) no_wrap += maxpn;
                    if (no_wrap >= maxpn) no_wrap -= maxpn;
                    pred = no_wrap;
                    int pn = no_wrap > cur_frame_num_ ? no_wrap - maxpn : no_wrap;
                    for (auto& p : dpb_) if (p.short_ref && wrap(p.frame_num) == pn) pic = &p;
                } else if (op == 2) {
                    int lt = static_cast<int>(b.ue());
                    for (auto& p : dpb_) if (p.long_ref && p.long_idx == lt) pic = &p;
                } else return fail("reordenacao invalida");
                if (!pic || idx >= nref) { corrupt = true; continue; }
                for (int k = nref_ < 32 ? nref_ : 31; k > idx; --k) ref_[k] = ref_[k - 1];
                ref_[idx++] = pic;
                if (nref_ < 32) ++nref_;
                int w = idx;                                // remove a duplicata que ficou depois
                for (int k = idx; k < nref_; ++k) if (ref_[k] != pic) ref_[w++] = ref_[k];
                nref_ = w;
            }
            if (nref_ > nref) nref_ = nref;
        }
        return true;
    }

    // ---------------------------------------------------------------- fatia
    bool slice(Bits& b, bool idr, bool is_ref) {
        uint32_t first_mb = b.ue();
        uint32_t st = b.ue();
        if (st > 9) return fail("tipo de fatia invalido");
        int type = static_cast<int>(st % 5);
        if (type == 1) return fatal("fatias B nao suportadas (perfil Main/High): use o perfil Baseline");
        if (type == 3 || type == 4) return fatal("fatias SP/SI nao suportadas");
        uint32_t pps_id = b.ue();
        if (pps_id > 255 || !pps_[pps_id].ok) return fail("PPS ausente");
        const Pps& pps = pps_[pps_id];
        if (!sps_[pps.sps_id].ok) return fail("SPS ausente");
        if (pps.cabac) return fatal("CABAC (perfis Main/High) nao suportado: use o perfil Baseline");
        if (pps.transform8x8) return fatal("transformada 8x8 (perfil High) nao suportada");
        if (pps.weighted_pred) return fatal("predicao ponderada nao suportada");
        const Sps& sps = sps_[pps.sps_id];
        int frame_num = static_cast<int>(b.u(sps.log2_max_frame_num));
        if (first_mb == 0 || !pending_) {
            if (pending_) finish_picture();
            if (!begin_picture(sps, pps, frame_num, idr, is_ref)) return false;
        } else if (sps.mb_w != act_sps_.mb_w || sps.mb_h != act_sps_.mb_h || sps.log2_max_frame_num != act_sps_.log2_max_frame_num) {
            corrupt = true;
            return fail("fatia de outra sequencia no meio da imagem");
        }
        act_pps_ = pps;
        if (first_mb >= static_cast<uint32_t>(mbs_n_)) return fail("primeiro macrobloco fora do quadro");
        if (idr) b.ue();                                    // idr_pic_id
        if (sps.poc_type == 0) { b.u(sps.log2_max_poc_lsb); if (pps.bottom_field_pic_order) b.se(); }
        else if (sps.poc_type == 1 && !sps.delta_pic_order_always_zero) { b.se(); if (pps.bottom_field_pic_order) b.se(); }
        if (pps.redundant_pic_cnt_present) { if (b.ue()) return true; }   // imagem redundante: ignora
        int nref = pps.num_ref_idx_l0;
        if (type == 0) {
            if (b.u(1)) nref = static_cast<int>(b.ue()) + 1;
            if (nref > 32) return fail("num_ref_idx invalido");
            if (!build_ref_list(b, nref)) return false;
            if (nref_ == 0) { corrupt = true; return fail("P sem referencia"); }
        }
        if (is_ref) {
            if (idr) { b.u(1); cur_long_ = b.u(1); adaptive_ = false; nmmco_ = 0; }
            else if ((adaptive_ = b.u(1))) {
                nmmco_ = 0;
                for (int guard = 0; guard < 64; ++guard) {
                    uint32_t op = b.ue();
                    if (op == 0 || b.err) break;
                    Mmco m{static_cast<int>(op), 0, 0};
                    if (op == 1 || op == 3) m.a = static_cast<int>(b.ue());
                    if (op == 2) m.a = static_cast<int>(b.ue());
                    if (op == 3 || op == 6) { if (op == 3) m.b = static_cast<int>(b.ue()); else m.a = static_cast<int>(b.ue()); }
                    if (op == 4) m.a = static_cast<int>(b.ue());
                    if (nmmco_ < 32) mmco_[nmmco_++] = m;
                }
            }
        }
        qp_ = pps.init_qp + b.se();
        if (qp_ < 0 || qp_ > 51) return fail("QP invalido");
        dbk_idc_ = 0; dbk_a_ = dbk_b_ = 0;
        if (pps.deblock_ctrl) {
            dbk_idc_ = static_cast<int>(b.ue());
            if (dbk_idc_ != 1) { dbk_a_ = b.se() * 2; dbk_b_ = b.se() * 2; }
            if (dbk_idc_ > 2) return fail("desbloqueio invalido");
        }
        if (b.err) return fail("cabecalho de fatia truncado");
        slice_type_ = type;
        ++slice_num_;
        return slice_data(b, static_cast<int>(first_mb));
    }
    bool begin_picture(const Sps& sps, const Pps& pps, int frame_num, bool idr, bool is_ref) {
        act_sps_ = sps; act_pps_ = pps;
        int W = sps.mb_w * 16, H = sps.mb_h * 16;
        if (!cur_.alloc(W, H)) return fatal("memoria insuficiente");
        cur_.id = next_id_++;
        int n = sps.mb_w * sps.mb_h;
        if (n != mbs_n_) {
            if (mbs_) kfree(mbs_);
            mbs_ = static_cast<Mb*>(kmalloc(sizeof(Mb) * static_cast<size_t>(n)));
            if (!mbs_) { mbs_n_ = 0; return fatal("memoria insuficiente"); }
            mbs_n_ = n;
        }
        for (int i = 0; i < n; ++i) mbs_[i].avail = 0;
        // quadros perdidos no meio (lacunas de frame_num) nao sao reconstruidos
        if (idr) { for (auto& p : dpb_) { p.short_ref = false; p.long_ref = false; } }
        cur_frame_num_ = frame_num;
        cur_ref_ = is_ref; cur_idr_ = idr; cur_long_ = false; adaptive_ = false; nmmco_ = 0;
        pending_ = true;
        out_w_ = W - (sps.crop_l + sps.crop_r) * 2;
        out_h_ = H - (sps.crop_t + sps.crop_b) * 2;
        crop_x_ = sps.crop_l * 2; crop_y_ = sps.crop_t * 2;
        // conteudo padrao (cinza) para macroblocos que faltarem
        size_t ys = static_cast<size_t>(W) * static_cast<size_t>(H);
        for (size_t i = 0; i < ys + ys / 2; ++i) cur_.buf[i] = 128;
        (void)pps;
        return true;
    }
    bool finish_picture() {
        if (!pending_) return false;
        pending_ = false;
        deblock_picture();
        // saida: copia o quadro (a imagem atual pode virar referencia)
        if (!out_.alloc(cur_.w, cur_.h)) return fatal("memoria insuficiente");
        size_t ys = static_cast<size_t>(cur_.w) * static_cast<size_t>(cur_.h);
        for (size_t i = 0; i < ys + ys / 2; ++i) out_.buf[i] = cur_.buf[i];
        mark_current();
        ++frames;
        return true;
    }

    // ---------------------------------------------------------------- dados da fatia
    bool slice_data(Bits& b, int first) {
        int mb = first, total = mbs_n_;
        int skip_run = -1;
        bool more = true;
        while (more && mb < total) {
            if (slice_type_ == 0) {
                if (skip_run < 0) skip_run = static_cast<int>(b.ue());
                if (skip_run > 0) {
                    --skip_run;
                    if (!p_skip(mb)) return false;
                    ++mb;
                    more = skip_run > 0 || b.more_rbsp();
                    continue;
                }
                skip_run = -1;
            }
            if (!macroblock(b, mb)) { corrupt = true; return fail(error ? error : "macrobloco corrompido"); }
            ++mb;
            more = b.more_rbsp();
            if (b.err) { corrupt = true; return fail("fatia truncada"); }
        }
        return true;
    }

    // Vizinho em 4x4 (coordenadas do bloco relativas ao macrobloco atual).
    const Mb* mb_at(int mbaddr, int dx, int dy) const {
        int mw = sps_cur_->mb_w, x = mbaddr % mw + dx, y = mbaddr / mw + dy;
        if (x < 0 || y < 0 || x >= mw || y >= sps_cur_->mb_h) return nullptr;
        const Mb* m = &mbs_[y * mw + x];
        return (m->avail && m->slice == slice_num_) ? m : nullptr;
    }
    void init_mb(Mb& m) {
        m.avail = 0; m.intra = 0; m.pcm = 0; m.i4 = 0; m.slice = static_cast<uint16_t>(slice_num_);
        for (int i = 0; i < 16; ++i) { m.nz[i] = 0; m.mode[i] = -1; m.mv[i][0] = m.mv[i][1] = 0; }
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 4; ++i) m.nzc[c][i] = 0;
        for (int i = 0; i < 4; ++i) { m.ref[i] = -1; m.refid[i] = 0; }
        m.dbk_idc = static_cast<uint8_t>(dbk_idc_); m.dbk_a = static_cast<int8_t>(dbk_a_); m.dbk_b = static_cast<int8_t>(dbk_b_);
    }
    void set_qp(Mb& m) {
        m.qp = static_cast<uint8_t>(qp_);
        m.qpc = QPC[clip3(0, 51, qp_ + pps_cur_->chroma_qp_offset)];
    }

    // nC (contexto do coeff_token) a partir dos vizinhos
    int nc_luma(int mbaddr, int bx, int by) const {
        const Mb& m = mbs_[mbaddr];
        int na = -1, nb = -1;
        if (bx > 0) na = m.nz[by * 4 + bx - 1];
        else if (const Mb* l = mb_at(mbaddr, -1, 0)) na = l->nz[by * 4 + 3];
        if (by > 0) nb = m.nz[(by - 1) * 4 + bx];
        else if (const Mb* t = mb_at(mbaddr, 0, -1)) nb = t->nz[12 + bx];
        if (na >= 0 && nb >= 0) return (na + nb + 1) >> 1;
        return na >= 0 ? na : nb >= 0 ? nb : 0;
    }
    int nc_chroma(int mbaddr, int c, int bx, int by) const {
        const Mb& m = mbs_[mbaddr];
        int na = -1, nb = -1;
        if (bx > 0) na = m.nzc[c][by * 2 + bx - 1];
        else if (const Mb* l = mb_at(mbaddr, -1, 0)) na = l->nzc[c][by * 2 + 1];
        if (by > 0) nb = m.nzc[c][(by - 1) * 2 + bx];
        else if (const Mb* t = mb_at(mbaddr, 0, -1)) nb = t->nzc[c][2 + bx];
        if (na >= 0 && nb >= 0) return (na + nb + 1) >> 1;
        return na >= 0 ? na : nb >= 0 ? nb : 0;
    }

    // Bloco residual CAVLC. coef[] em ordem de varredura a partir de start. Retorna total_coeff (ou -1).
    int residual(Bits& b, int nc, int start, int max_coeff, int16_t* coef) {
        int tc = -1, t1 = 0;
        uint32_t pk = b.peek16();
        if (nc == -1) {
            for (int i = 0; i < 20; ++i) {
                int l = CDC_LEN[i];
                if (!l) continue;
                if ((pk >> (16 - l)) == CDC_BITS[i]) { tc = i / 4; t1 = i % 4; b.skip(l); break; }
            }
        } else {
            int t = nc < 2 ? 0 : nc < 4 ? 1 : nc < 8 ? 2 : 3;
            for (int i = 0; i < 68; ++i) {
                int l = CT_LEN[t][i];
                if (!l) continue;
                if ((pk >> (16 - l)) == CT_BITS[t][i]) { tc = i / 4; t1 = i % 4; b.skip(l); break; }
            }
        }
        if (tc < 0 || tc > max_coeff) return -1;
        if (tc == 0) return 0;
        int level[16];
        int suffix = tc > 10 && t1 < 3 ? 1 : 0;
        for (int i = 0; i < tc; ++i) {
            if (i < t1) { level[i] = b.bit() ? -1 : 1; continue; }
            int prefix = 0;
            while (!b.bit()) { if (++prefix > 31 || b.err) return -1; }
            int code = (prefix < 15 ? prefix : 15) << suffix;
            int sfx_size = (prefix == 14 && suffix == 0) ? 4 : prefix >= 15 ? prefix - 3 : suffix;
            if (sfx_size > 0) code += static_cast<int>(b.u(sfx_size));
            if (prefix >= 15 && suffix == 0) code += 15;
            if (prefix >= 16) code += (1 << (prefix - 3)) - 4096;
            if (i == t1 && t1 < 3) code += 2;
            level[i] = (code % 2 == 0) ? (code + 2) >> 1 : (-code - 1) >> 1;
            if (level[i] > 32767 || level[i] < -32768) return -1;          // fora da faixa de 16 bits: fluxo invalido
            if (suffix == 0) suffix = 1;
            if (iabs(level[i]) > (3 << (suffix - 1)) && suffix < 6) ++suffix;
        }
        int zeros = 0;
        if (tc < max_coeff) {
            pk = b.peek16();
            bool found = false;
            if (max_coeff == 4) {
                const int row = tc - 1;
                for (int z = 0; z < 4 - tc + 1 && z < 4; ++z) { int l = CTZ_LEN[row][z]; if (l && (pk >> (16 - l)) == CTZ_BITS[row][z]) { zeros = z; b.skip(l); found = true; break; } }
            } else {
                const int row = tc - 1;
                for (int z = 0; z <= 16 - tc && z < 16; ++z) { int l = TZ_LEN[row][z]; if (l && (pk >> (16 - l)) == TZ_BITS[row][z]) { zeros = z; b.skip(l); found = true; break; } }
            }
            if (!found || zeros > max_coeff - tc) return -1;
        }
        int run[16];
        int left = zeros;
        for (int i = 0; i < tc - 1; ++i) {
            if (left > 0) {
                int row = left > 6 ? 6 : left - 1;
                pk = b.peek16();
                bool found = false;
                for (int r = 0; r <= (row == 6 ? 14 : left); ++r) { int l = RUN_LEN[row][r]; if (l && (pk >> (16 - l)) == RUN_BITS[row][r]) { run[i] = r; b.skip(l); found = true; break; } }
                if (!found || run[i] > left) return -1;
                left -= run[i];
            } else run[i] = 0;
        }
        run[tc - 1] = left;
        int pos = -1;
        for (int i = tc - 1; i >= 0; --i) {
            pos += run[i] + 1;
            if (start + pos >= start + max_coeff) return -1;
            coef[start + pos] = static_cast<int16_t>(level[i]);
        }
        return tc;
    }

    static void idct_add(int* d, uint8_t* dst, int stride) { idct4_add(d, dst, stride); }
    static void dequant(const int16_t* zz, int qp, int* out, bool skip_dc) { dequant4(zz, qp, out, skip_dc); }

    // ---------------------------------------------------------------- intra
    bool intra_avail(const Mb* n) const { return n && !(pps_cur_->constrained_intra && !n->intra); }
    void pred4x4(int mbaddr, int blk, int mode) {
        int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw;
        int bx = BLK_X[blk], by = BLK_Y[blk];
        int px = mx * 16 + bx * 4, py = my * 16 + by * 4, S = cur_.w;
        uint8_t* dst = cur_.y + static_cast<size_t>(py) * static_cast<size_t>(S) + static_cast<size_t>(px);
        bool left = bx > 0 || intra_avail(mb_at(mbaddr, -1, 0));
        bool top = by > 0 || intra_avail(mb_at(mbaddr, 0, -1));
        bool tl = (bx > 0 && by > 0) || (bx > 0 && by == 0 && intra_avail(mb_at(mbaddr, 0, -1))) || (bx == 0 && by > 0 && intra_avail(mb_at(mbaddr, -1, 0))) ||
                  (bx == 0 && by == 0 && intra_avail(mb_at(mbaddr, -1, -1)));
        bool tr;
        if (by == 0) tr = bx < 3 ? intra_avail(mb_at(mbaddr, 0, -1)) : intra_avail(mb_at(mbaddr, 1, -1));
        else tr = !(blk == 3 || blk == 7 || blk == 11 || blk == 13 || blk == 15 || blk == 5);
        if (blk == 5) tr = intra_avail(mb_at(mbaddr, 1, -1));
        int T[8] = {128, 128, 128, 128, 128, 128, 128, 128}, L[4] = {128, 128, 128, 128}, Q = 128;   // fluxo invalido: vizinho ausente vale 128
        if (top) for (int i = 0; i < 4; ++i) T[i] = dst[-S + i];
        if (top) for (int i = 4; i < 8; ++i) T[i] = tr ? dst[-S + i] : T[3];
        if (left) for (int i = 0; i < 4; ++i) L[i] = dst[i * S - 1];
        if (tl) Q = dst[-S - 1];
        auto P = [&](int x, int y) -> uint8_t& { return dst[y * S + x]; };
        auto t = [&](int x) { return x < 0 ? Q : T[x]; };
        auto l = [&](int y) { return y < 0 ? Q : L[y]; };
        switch (mode) {
            case 0: for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) P(x, y) = static_cast<uint8_t>(T[x]); break;
            case 1: for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) P(x, y) = static_cast<uint8_t>(L[y]); break;
            case 2: {
                int s = 0, v = 128;
                if (top && left) { for (int i = 0; i < 4; ++i) s += T[i] + L[i]; v = (s + 4) >> 3; }
                else if (left) { for (int i = 0; i < 4; ++i) s += L[i]; v = (s + 2) >> 2; }
                else if (top) { for (int i = 0; i < 4; ++i) s += T[i]; v = (s + 2) >> 2; }
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) P(x, y) = static_cast<uint8_t>(v);
                break;
            }
            case 3:
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x)
                    P(x, y) = static_cast<uint8_t>((x == 3 && y == 3) ? (T[6] + 3 * T[7] + 2) >> 2 : (T[x + y] + 2 * T[x + y + 1] + T[x + y + 2] + 2) >> 2);
                break;
            case 4:
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
                    int v;
                    if (x > y) v = (t(x - y - 2) + 2 * t(x - y - 1) + t(x - y) + 2) >> 2;
                    else if (x < y) v = (l(y - x - 2) + 2 * l(y - x - 1) + l(y - x) + 2) >> 2;
                    else v = (t(0) + 2 * Q + l(0) + 2) >> 2;
                    P(x, y) = static_cast<uint8_t>(v);
                }
                break;
            case 5:
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
                    int z = 2 * x - y, v;
                    if (z >= 0 && (z & 1) == 0) v = (t(x - (y >> 1) - 1) + t(x - (y >> 1)) + 1) >> 1;
                    else if (z >= 0) v = (t(x - (y >> 1) - 2) + 2 * t(x - (y >> 1) - 1) + t(x - (y >> 1)) + 2) >> 2;
                    else if (z == -1) v = (l(0) + 2 * Q + t(0) + 2) >> 2;
                    else v = (l(y - 1) + 2 * l(y - 2) + l(y - 3) + 2) >> 2;
                    P(x, y) = static_cast<uint8_t>(v);
                }
                break;
            case 6:
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
                    int z = 2 * y - x, v;
                    if (z >= 0 && (z & 1) == 0) v = (l(y - (x >> 1) - 1) + l(y - (x >> 1)) + 1) >> 1;
                    else if (z >= 0) v = (l(y - (x >> 1) - 2) + 2 * l(y - (x >> 1) - 1) + l(y - (x >> 1)) + 2) >> 2;
                    else if (z == -1) v = (l(0) + 2 * Q + t(0) + 2) >> 2;
                    else v = (t(x - 1) + 2 * t(x - 2) + t(x - 3) + 2) >> 2;
                    P(x, y) = static_cast<uint8_t>(v);
                }
                break;
            case 7:
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
                    int i = x + (y >> 1);
                    P(x, y) = static_cast<uint8_t>((y & 1) == 0 ? (T[i] + T[i + 1] + 1) >> 1 : (T[i] + 2 * T[i + 1] + T[i + 2] + 2) >> 2);
                }
                break;
            default:
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
                    int z = x + 2 * y, v;
                    if (z > 5) v = L[3];
                    else if (z == 5) v = (L[2] + 3 * L[3] + 2) >> 2;
                    else if ((z & 1) == 0) v = (L[y + (x >> 1)] + L[y + (x >> 1) + 1] + 1) >> 1;
                    else v = (L[y + (x >> 1)] + 2 * L[y + (x >> 1) + 1] + L[y + (x >> 1) + 2] + 2) >> 2;
                    P(x, y) = static_cast<uint8_t>(v);
                }
                break;
        }
    }
    void pred16x16(int mbaddr, int mode) {
        int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw, S = cur_.w;
        uint8_t* dst = cur_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        pred16(dst, S, intra_avail(mb_at(mbaddr, -1, 0)), intra_avail(mb_at(mbaddr, 0, -1)), intra_avail(mb_at(mbaddr, -1, -1)), mode);
    }
    void pred_chroma(int mbaddr, int mode) {
        int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw, S = cur_.w / 2;
        bool left = intra_avail(mb_at(mbaddr, -1, 0)), top = intra_avail(mb_at(mbaddr, 0, -1)), tl = intra_avail(mb_at(mbaddr, -1, -1));
        size_t o = static_cast<size_t>(my * 8) * static_cast<size_t>(S) + static_cast<size_t>(mx * 8);
        predc(cur_.u + o, S, left, top, tl, mode);
        predc(cur_.v + o, S, left, top, tl, mode);
    }

    // ---------------------------------------------------------------- inter
    // Cache de movimento 6x5 (linha -1 e coluna -1 vizinhas) em blocos 4x4.
    struct MvCache { int8_t ref[5][6]; int32_t refid[5][6]; int16_t mv[5][6][2]; };
    void load_cache(int mbaddr, MvCache& c) {
        for (int y = 0; y < 5; ++y) for (int x = 0; x < 6; ++x) { c.ref[y][x] = -2; c.mv[y][x][0] = c.mv[y][x][1] = 0; c.refid[y][x] = 0; }
        auto put = [&](const Mb* m, int sx, int sy, int cx, int cy) {
            if (!m) return;
            int r = sy * 4 + sx;
            c.ref[cy][cx] = m->intra ? -1 : m->ref[(sy / 2) * 2 + sx / 2];
            c.mv[cy][cx][0] = m->mv[r][0]; c.mv[cy][cx][1] = m->mv[r][1];
        };
        put(mb_at(mbaddr, -1, -1), 3, 3, 0, 0);
        for (int i = 0; i < 4; ++i) put(mb_at(mbaddr, 0, -1), i, 3, 1 + i, 0);
        put(mb_at(mbaddr, 1, -1), 0, 3, 5, 0);
        for (int i = 0; i < 4; ++i) put(mb_at(mbaddr, -1, 0), 3, i, 0, 1 + i);
    }
    // Predicao do vetor (8.4.1.3) para a particao (x, y, w, h) em blocos 4x4.
    void mv_pred(MvCache& c, int x, int y, int w, int, int ref, int shape, int part, int& mvx, int& mvy) {
        int ax = x, ay = y + 1, bx = x + 1, by = y, cx = x + w + 1, cy = y;       // em coordenadas do cache (+1)
        int ra = c.ref[ay][ax], rb = c.ref[by][bx];
        int rc = cx < 6 ? c.ref[cy][cx] : -2;
        int16_t* ma = c.mv[ay][ax];
        int16_t* mbv = c.mv[by][bx];
        int16_t zero[2] = {0, 0};
        int16_t* mc = cx < 6 ? c.mv[cy][cx] : zero;
        if (rc == -2) { rc = c.ref[y][x]; mc = c.mv[y][x]; }                        // C indisponivel: usa D
        if (rb == -2 && rc == -2 && ra != -2) { rb = ra; rc = ra; mbv = ma; mc = ma; }
        int na = ra < 0 ? -1 : ra, nb = rb < 0 ? -1 : rb, ncc = rc < 0 ? -1 : rc;
        int16_t z0[2] = {0, 0};
        if (ra < 0) ma = z0;
        if (rb < 0) mbv = z0;
        if (rc < 0) mc = z0;
        if (shape == 1) {                                  // 16x8
            if (part == 0 && nb == ref) { mvx = mbv[0]; mvy = mbv[1]; return; }
            if (part == 1 && na == ref) { mvx = ma[0]; mvy = ma[1]; return; }
        } else if (shape == 2) {                           // 8x16
            if (part == 0 && na == ref) { mvx = ma[0]; mvy = ma[1]; return; }
            if (part == 1 && ncc == ref) { mvx = mc[0]; mvy = mc[1]; return; }
        }
        int match = (na == ref) + (nb == ref) + (ncc == ref);
        if (match == 1) {
            const int16_t* m = na == ref ? ma : nb == ref ? mbv : mc;
            mvx = m[0]; mvy = m[1];
            return;
        }
        mvx = median3(ma[0], mbv[0], mc[0]);
        mvy = median3(ma[1], mbv[1], mc[1]);
    }
    void set_part(MvCache& c, Mb& m, int x, int y, int w, int h, int ref, int mvx, int mvy) {
        for (int yy = y; yy < y + h; ++yy)
            for (int xx = x; xx < x + w; ++xx) {
                c.ref[yy + 1][xx + 1] = static_cast<int8_t>(ref);
                c.mv[yy + 1][xx + 1][0] = static_cast<int16_t>(mvx); c.mv[yy + 1][xx + 1][1] = static_cast<int16_t>(mvy);
                m.mv[yy * 4 + xx][0] = static_cast<int16_t>(mvx); m.mv[yy * 4 + xx][1] = static_cast<int16_t>(mvy);
                m.ref[(yy / 2) * 2 + xx / 2] = static_cast<int8_t>(ref);
                m.refid[(yy / 2) * 2 + xx / 2] = ref >= 0 && ref < nref_ && ref_[ref] ? ref_[ref]->id : 0;
            }
    }
    // Compensacao de movimento de um bloco (x, y, w, h em pixels de luma no quadro)
    void mc_block(const Picture* r, int x, int y, int w, int h, int mvx, int mvy) {
        if (!r || !r->buf || r->w != cur_.w || r->h != cur_.h) { corrupt = true; return; }   // referencia ausente ou de outro tamanho
        size_t S = static_cast<size_t>(cur_.w), SC = S / 2;
        mc_luma(*r, x, y, w, h, mvx, mvy, cur_.y + static_cast<size_t>(y) * S + static_cast<size_t>(x), cur_.w);
        size_t oc = static_cast<size_t>(y / 2) * SC + static_cast<size_t>(x / 2);
        mc_chroma(*r, x, y, w, h, mvx, mvy, cur_.u + oc, cur_.v + oc, cur_.w / 2);
    }
    bool p_skip(int mbaddr) {
        Mb& m = mbs_[mbaddr];
        init_mb(m);
        set_qp(m);
        MvCache c;
        load_cache(mbaddr, c);
        int mvx = 0, mvy = 0;
        bool a_ok = c.ref[1][0] != -2, b_ok = c.ref[0][1] != -2;
        bool zero = !a_ok || !b_ok || (c.ref[1][0] == 0 && c.mv[1][0][0] == 0 && c.mv[1][0][1] == 0) || (c.ref[0][1] == 0 && c.mv[0][1][0] == 0 && c.mv[0][1][1] == 0);
        if (!zero) mv_pred(c, 0, 0, 4, 4, 0, 0, 0, mvx, mvy);
        set_part(c, m, 0, 0, 4, 4, 0, mvx, mvy);
        int mw = sps_cur_->mb_w;
        mc_block(nref_ ? ref_[0] : nullptr, (mbaddr % mw) * 16, (mbaddr / mw) * 16, 16, 16, mvx, mvy);
        m.avail = 1;
        return true;
    }

    // ---------------------------------------------------------------- macrobloco
    bool macroblock(Bits& b, int mbaddr) {
        Mb& m = mbs_[mbaddr];
        init_mb(m);
        int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw;
        uint32_t mbt = b.ue();
        bool intra = slice_type_ == 2;
        if (slice_type_ == 0) { if (mbt >= 5) { intra = true; mbt -= 5; } }
        if (intra && mbt > 25) return fail("mb_type invalido");
        if (!intra && mbt > 4) return fail("mb_type invalido");
        if (intra && mbt == 25) {                          // I_PCM
            while (b.pos & 7) b.bit();
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x) {
                    uint8_t v8 = static_cast<uint8_t>(b.u(8));
                    cur_.y[static_cast<size_t>(my * 16 + y) * static_cast<size_t>(cur_.w) + static_cast<size_t>(mx * 16 + x)] = v8;
                }
            // (sem "(c ? v : u)[i] = ..." numa expressao so: o GCC com -fsanitize=undefined
            //  gera codigo errado para esse padrao; com variaveis separadas fica correto)
            const size_t cs = static_cast<size_t>(cur_.w / 2);
            for (int c = 0; c < 2; ++c) {
                uint8_t* plane = c ? cur_.v : cur_.u;
                for (int y = 0; y < 8; ++y)
                    for (int x = 0; x < 8; ++x) {
                        uint8_t v8 = static_cast<uint8_t>(b.u(8));
                        plane[static_cast<size_t>(my * 8 + y) * cs + static_cast<size_t>(mx * 8 + x)] = v8;
                    }
            }
            m.intra = 1; m.pcm = 1;
            for (int i = 0; i < 16; ++i) { m.nz[i] = 16; m.mode[i] = 2; }
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 4; ++i) m.nzc[c][i] = 16;
            m.qp = 0; m.qpc = 0;
            m.avail = 1;
            return !b.err;
        }
        int cbp = 0, i16mode = -1;
        int modes[16];
        if (intra) {
            m.intra = 1;
            if (mbt == 0) {                                // I_NxN
                m.i4 = 1;
                for (int k = 0; k < 16; ++k) {
                    int bx = BLK_X[k], by = BLK_Y[k];
                    const Mb* na = bx > 0 ? &m : mb_at(mbaddr, -1, 0);
                    const Mb* nb = by > 0 ? &m : mb_at(mbaddr, 0, -1);
                    bool dcp = !na || !nb || (pps_cur_->constrained_intra && ((na != &m && !na->intra) || (nb != &m && !nb->intra)));
                    int ma = 2, mbm = 2;
                    if (!dcp) {
                        ma = na == &m ? m.mode[by * 4 + bx - 1] : (na->i4 ? na->mode[by * 4 + 3] : 2);
                        mbm = nb == &m ? m.mode[(by - 1) * 4 + bx] : (nb->i4 ? nb->mode[12 + bx] : 2);
                    }
                    int pred = dcp ? 2 : (ma < mbm ? ma : mbm);
                    int mode = pred;
                    if (!b.bit()) { int rem = static_cast<int>(b.u(3)); mode = rem < pred ? rem : rem + 1; }
                    modes[k] = mode;
                    m.mode[by * 4 + bx] = static_cast<int8_t>(mode);
                }
            } else {
                i16mode = static_cast<int>((mbt - 1) % 4);
                cbp = static_cast<int>(((mbt - 1) / 4) % 3) << 4 | (mbt >= 13 ? 15 : 0);
            }
            int cmode = static_cast<int>(b.ue());
            if (cmode > 3) return fail("modo de croma invalido");
            if (mbt == 0) {
                uint32_t code = b.ue();
                if (code > 47) return fail("cbp invalido");
                cbp = CBP_INTRA[code];
            }
            // residuo e reconstrucao
            int16_t coef[16];
            bool has_qp = mbt != 0 || cbp > 0;
            if (has_qp) { int dq = b.se(); if (dq < -26 || dq > 25) return fail("mb_qp_delta invalido"); qp_ = (qp_ + dq + 52) % 52; }
            set_qp(m);
            int qp = qp_;
            if (i16mode >= 0) {
                pred16x16(mbaddr, i16mode);
                for (auto& v : coef) v = 0;
                if (residual(b, nc_luma(mbaddr, 0, 0), 0, 16, coef) < 0) return fail("residuo DC invalido");
                int dc[16];
                luma_dc_dequant(coef, qp, dc);
                for (int k = 0; k < 16; ++k) {
                    int bx = BLK_X[k], by = BLK_Y[k];
                    int d[16] = {};
                    for (auto& v : coef) v = 0;
                    if (cbp & 15) {
                        int tc = residual(b, nc_luma(mbaddr, bx, by), 1, 15, coef);
                        if (tc < 0) return fail("residuo AC invalido");
                        m.nz[by * 4 + bx] = static_cast<uint8_t>(tc);
                        dequant(coef, qp, d, true);
                    }
                    d[0] = dc[by * 4 + bx];
                    idct_add(d, cur_.y + static_cast<size_t>(my * 16 + by * 4) * static_cast<size_t>(cur_.w) + static_cast<size_t>(mx * 16 + bx * 4), cur_.w);
                }
            } else {
                for (int k = 0; k < 16; ++k) {
                    int bx = BLK_X[k], by = BLK_Y[k];
                    pred4x4(mbaddr, k, modes[k]);
                    if (cbp & (1 << (k / 4))) {
                        for (auto& v : coef) v = 0;
                        int tc = residual(b, nc_luma(mbaddr, bx, by), 0, 16, coef);
                        if (tc < 0) return fail("residuo invalido");
                        m.nz[by * 4 + bx] = static_cast<uint8_t>(tc);
                        int d[16];
                        dequant(coef, qp, d, false);
                        idct_add(d, cur_.y + static_cast<size_t>(my * 16 + by * 4) * static_cast<size_t>(cur_.w) + static_cast<size_t>(mx * 16 + bx * 4), cur_.w);
                    }
                }
            }
            pred_chroma(mbaddr, cmode);
            if (!chroma_residual(b, mbaddr, cbp >> 4)) return false;
            m.avail = 1;
            return !b.err;
        }
        // ---- inter (P)
        MvCache c;
        load_cache(mbaddr, c);
        int nref = nref_;
        auto read_ref = [&]() -> int {
            if (nref <= 1) return 0;
            if (nref == 2) return b.bit() ? 0 : 1;
            uint32_t r = b.ue();
            return static_cast<int>(r);
        };
        int x0 = mx * 16, y0 = my * 16;
        if (mbt <= 2) {
            int parts = mbt == 0 ? 1 : 2;
            int refs[2] = {0, 0};
            for (int p = 0; p < parts; ++p) { refs[p] = read_ref(); if (refs[p] >= nref) return fail("ref_idx invalido"); }
            for (int p = 0; p < parts; ++p) {
                int px = 0, py = 0, w = 4, h = 4;
                if (mbt == 1) { py = p * 2; h = 2; }
                if (mbt == 2) { px = p * 2; w = 2; }
                int dx = b.se(), dy = b.se();
                int mvx = 0, mvy = 0;
                mv_pred(c, px, py, w, h, refs[p], static_cast<int>(mbt), p, mvx, mvy);
                mvx += dx; mvy += dy;
                set_part(c, m, px, py, w, h, refs[p], mvx, mvy);
                mc_block(ref_[refs[p]], x0 + px * 4, y0 + py * 4, w * 4, h * 4, mvx, mvy);
            }
        } else {
            int sub[4], refs[4] = {0, 0, 0, 0};
            for (int i = 0; i < 4; ++i) { uint32_t s = b.ue(); if (s > 3) return fail("sub_mb_type invalido"); sub[i] = static_cast<int>(s); }
            if (mbt == 3) for (int i = 0; i < 4; ++i) { refs[i] = read_ref(); if (refs[i] >= nref) return fail("ref_idx invalido"); }
            for (int i = 0; i < 4; ++i) {
                int sx = (i % 2) * 2, sy = (i / 2) * 2;
                int np = sub[i] == 0 ? 1 : sub[i] == 3 ? 4 : 2;
                for (int p = 0; p < np; ++p) {
                    int px = sx, py = sy, w = 2, h = 2;
                    if (sub[i] == 1) { py = sy + p; h = 1; }
                    else if (sub[i] == 2) { px = sx + p; w = 1; }
                    else if (sub[i] == 3) { px = sx + (p % 2); py = sy + (p / 2); w = h = 1; }
                    int dx = b.se(), dy = b.se();
                    int mvx = 0, mvy = 0;
                    mv_pred(c, px, py, w, h, refs[i], 0, 0, mvx, mvy);
                    mvx += dx; mvy += dy;
                    set_part(c, m, px, py, w, h, refs[i], mvx, mvy);
                    mc_block(ref_[refs[i]], x0 + px * 4, y0 + py * 4, w * 4, h * 4, mvx, mvy);
                }
            }
        }
        uint32_t code = b.ue();
        if (code > 47) return fail("cbp invalido");
        cbp = CBP_INTER[code];
        if (cbp > 0) { int dq = b.se(); if (dq < -26 || dq > 25) return fail("mb_qp_delta invalido"); qp_ = (qp_ + dq + 52) % 52; }
        set_qp(m);
        int16_t coef[16];
        for (int k = 0; k < 16; ++k) {
            int bx = BLK_X[k], by = BLK_Y[k];
            if (!(cbp & (1 << (k / 4)))) continue;
            for (auto& v : coef) v = 0;
            int tc = residual(b, nc_luma(mbaddr, bx, by), 0, 16, coef);
            if (tc < 0) return fail("residuo invalido");
            m.nz[by * 4 + bx] = static_cast<uint8_t>(tc);
            int d[16];
            dequant(coef, qp_, d, false);
            idct_add(d, cur_.y + static_cast<size_t>(y0 + by * 4) * static_cast<size_t>(cur_.w) + static_cast<size_t>(x0 + bx * 4), cur_.w);
        }
        if (!chroma_residual(b, mbaddr, cbp >> 4)) return false;
        m.avail = 1;
        return !b.err;
    }
    bool chroma_residual(Bits& b, int mbaddr, int ccbp) {
        Mb& m = mbs_[mbaddr];
        int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw, S = cur_.w / 2;
        int16_t dcc[2][4] = {};
        if (ccbp > 0) {
            for (int c = 0; c < 2; ++c) {
                int16_t t[4] = {};
                if (residual(b, -1, 0, 4, t) < 0) return fail("residuo DC de croma invalido");
                for (int i = 0; i < 4; ++i) dcc[c][i] = t[i];
            }
        }
        int16_t ac[2][4][16] = {};
        if (ccbp == 2) {
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 4; ++k) {
                    int bx = k % 2, by = k / 2;
                    int tc = residual(b, nc_chroma(mbaddr, c, bx, by), 1, 15, ac[c][k]);
                    if (tc < 0) return fail("residuo AC de croma invalido");
                    m.nzc[c][k] = static_cast<uint8_t>(tc);
                }
        }
        if (ccbp == 0) return true;
        int qpc = m.qpc;
        for (int c = 0; c < 2; ++c) {
            int d0[4];
            chroma_dc_dequant(dcc[c], qpc, d0);
            uint8_t* base = (c ? cur_.v : cur_.u) + static_cast<size_t>(my * 8) * static_cast<size_t>(S) + static_cast<size_t>(mx * 8);
            for (int k = 0; k < 4; ++k) {
                int d[16] = {};
                if (ccbp == 2) dequant(ac[c][k], qpc, d, true);
                d[0] = d0[k];
                idct_add(d, base + static_cast<size_t>((k / 2) * 4) * static_cast<size_t>(S) + static_cast<size_t>((k % 2) * 4), S);
            }
        }
        return true;
    }

    // ---------------------------------------------------------------- desbloqueio
    void filter_edge(uint8_t* p, int step, int across, int n, int bS, int qpav, int fa, int fb, bool chroma) {
        int ia = clip3(0, 51, qpav + fa), ib = clip3(0, 51, qpav + fb);
        int alpha = ALPHA[ia], beta = BETA[ib];
        for (int k = 0; k < n; ++k) {
            uint8_t* q = p + k * along_(step, across);
            int p0 = q[-across], p1 = q[-2 * across], q0 = q[0], q1 = q[across];
            if (!(iabs(p0 - q0) < alpha && iabs(p1 - p0) < beta && iabs(q1 - q0) < beta)) continue;
            if (chroma) {
                if (bS < 4) {
                    int tc = TC0[ia][bS - 1] + 1;
                    int dl = clip3(-tc, tc, (((q0 - p0) << 2) + (p1 - q1) + 4) >> 3);
                    q[-across] = clip1(p0 + dl); q[0] = clip1(q0 - dl);
                } else {
                    q[-across] = static_cast<uint8_t>((2 * p1 + p0 + q1 + 2) >> 2);
                    q[0] = static_cast<uint8_t>((2 * q1 + q0 + p1 + 2) >> 2);
                }
                continue;
            }
            int p2 = q[-3 * across], q2 = q[2 * across];
            int ap = iabs(p2 - p0), aq = iabs(q2 - q0);
            if (bS < 4) {
                int tc0 = TC0[ia][bS - 1];
                int tc = tc0 + (ap < beta) + (aq < beta);
                int dl = clip3(-tc, tc, (((q0 - p0) << 2) + (p1 - q1) + 4) >> 3);
                q[-across] = clip1(p0 + dl); q[0] = clip1(q0 - dl);
                if (ap < beta) q[-2 * across] = static_cast<uint8_t>(p1 + clip3(-tc0, tc0, (p2 + ((p0 + q0 + 1) >> 1) - (p1 << 1)) >> 1));
                if (aq < beta) q[across] = static_cast<uint8_t>(q1 + clip3(-tc0, tc0, (q2 + ((p0 + q0 + 1) >> 1) - (q1 << 1)) >> 1));
            } else {
                int p3 = q[-4 * across], q3 = q[3 * across];
                bool small = iabs(p0 - q0) < ((alpha >> 2) + 2);
                if (ap < beta && small) {
                    q[-across] = static_cast<uint8_t>((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
                    q[-2 * across] = static_cast<uint8_t>((p2 + p1 + p0 + q0 + 2) >> 2);
                    q[-3 * across] = static_cast<uint8_t>((2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
                } else q[-across] = static_cast<uint8_t>((2 * p1 + p0 + q1 + 2) >> 2);
                if (aq < beta && small) {
                    q[0] = static_cast<uint8_t>((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
                    q[across] = static_cast<uint8_t>((p0 + q0 + q1 + q2 + 2) >> 2);
                    q[2 * across] = static_cast<uint8_t>((2 * q3 + 3 * q2 + q1 + q0 + p0 + 4) >> 3);
                } else q[0] = static_cast<uint8_t>((2 * q1 + q0 + p1 + 2) >> 2);
            }
        }
    }
    static int along_(int step, int) { return step; }
    // bS entre o bloco 4x4 (pb de mp) e (qb de mq)
    static int bs(const Mb& mp, int pb, const Mb& mq, int qb, bool mb_edge) {
        if (mp.intra || mq.intra) return mb_edge ? 4 : 3;
        if (mp.nz[pb] || mq.nz[qb]) return 2;
        int rp = mp.refid[(pb / 8) * 2 + (pb % 4) / 2], rq = mq.refid[(qb / 8) * 2 + (qb % 4) / 2];
        if (rp != rq) return 1;
        if (iabs(mp.mv[pb][0] - mq.mv[qb][0]) >= 4 || iabs(mp.mv[pb][1] - mq.mv[qb][1]) >= 4) return 1;
        return 0;
    }
    void deblock_picture() {
        int mw = sps_cur_->mb_w, mh = sps_cur_->mb_h, S = cur_.w, SC = cur_.w / 2;
        for (int my = 0; my < mh; ++my)
            for (int mx = 0; mx < mw; ++mx) {
                const Mb& m = mbs_[my * mw + mx];
                if (!m.avail || m.dbk_idc == 1) continue;
                int qp = m.pcm ? 0 : m.qp;
                int qpc = m.pcm ? QPC[clip3(0, 51, pps_cur_->chroma_qp_offset)] : m.qpc;
                const Mb* left = mx > 0 ? &mbs_[my * mw + mx - 1] : nullptr;
                const Mb* top = my > 0 ? &mbs_[(my - 1) * mw + mx] : nullptr;
                if (left && (!left->avail || (m.dbk_idc == 2 && left->slice != m.slice))) left = nullptr;
                if (top && (!top->avail || (m.dbk_idc == 2 && top->slice != m.slice))) top = nullptr;
                uint8_t* Y = cur_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
                uint8_t* U = cur_.u + static_cast<size_t>(my * 8) * static_cast<size_t>(SC) + static_cast<size_t>(mx * 8);
                uint8_t* Vv = cur_.v + static_cast<size_t>(my * 8) * static_cast<size_t>(SC) + static_cast<size_t>(mx * 8);
                int bsv[4][4];                              // bordas verticais (x = 0,4,8,12) x linhas de 4
                int bsh[4][4];
                for (int e = 0; e < 4; ++e)
                    for (int r = 0; r < 4; ++r) {
                        if (e == 0) bsv[e][r] = left ? bs(*left, r * 4 + 3, m, r * 4, true) : 0;
                        else bsv[e][r] = bs(m, r * 4 + e - 1, m, r * 4 + e, false);
                        if (e == 0) bsh[e][r] = top ? bs(*top, 12 + r, m, r, true) : 0;
                        else bsh[e][r] = bs(m, (e - 1) * 4 + r, m, e * 4 + r, false);
                    }
                // luma: verticais, depois horizontais
                for (int e = 0; e < 4; ++e) {
                    int qpav = e == 0 && left ? ((left->pcm ? 0 : left->qp) + qp + 1) >> 1 : qp;
                    for (int r = 0; r < 4; ++r) if (bsv[e][r]) filter_edge(Y + static_cast<size_t>(r * 4) * static_cast<size_t>(S) + static_cast<size_t>(e * 4), S, 1, 4, bsv[e][r], qpav, m.dbk_a, m.dbk_b, false);
                }
                for (int e = 0; e < 4; ++e) {
                    int qpav = e == 0 && top ? ((top->pcm ? 0 : top->qp) + qp + 1) >> 1 : qp;
                    for (int r = 0; r < 4; ++r) if (bsh[e][r]) filter_edge(Y + static_cast<size_t>(e * 4) * static_cast<size_t>(S) + static_cast<size_t>(r * 4), 1, S, 4, bsh[e][r], qpav, m.dbk_a, m.dbk_b, false);
                }
                // croma: bordas 0 e 4 (bS da luma correspondente)
                for (int c = 0; c < 2; ++c) {
                    uint8_t* C = c ? Vv : U;
                    for (int e = 0; e < 2; ++e) {
                        int le = e * 2;
                        int qpav = e == 0 && left ? ((left->pcm ? QPC[clip3(0, 51, pps_cur_->chroma_qp_offset)] : left->qpc) + qpc + 1) >> 1 : qpc;
                        for (int r = 0; r < 4; ++r) if (bsv[le][r]) filter_edge(C + static_cast<size_t>(r * 2) * static_cast<size_t>(SC) + static_cast<size_t>(e * 4), SC, 1, 2, bsv[le][r], qpav, m.dbk_a, m.dbk_b, true);
                    }
                    for (int e = 0; e < 2; ++e) {
                        int le = e * 2;
                        int qpav = e == 0 && top ? ((top->pcm ? QPC[clip3(0, 51, pps_cur_->chroma_qp_offset)] : top->qpc) + qpc + 1) >> 1 : qpc;
                        for (int r = 0; r < 4; ++r) if (bsh[le][r]) filter_edge(C + static_cast<size_t>(e * 4) * static_cast<size_t>(SC) + static_cast<size_t>(r * 2), 1, SC, 2, bsh[le][r], qpav, m.dbk_a, m.dbk_b, true);
                    }
                }
            }
    }
};

} // namespace h264
