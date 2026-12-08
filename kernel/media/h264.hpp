#pragma once
// H.264 / AVC (ITU-T H.264) — decodificador dos perfis Baseline, Main e High (quadros 4:2:0, 8 bits).
//
// Suporta: CAVLC e CABAC; fatias I, P e B (varias fatias por quadro); I_NxN (4x4 e 8x8), I_16x16,
// I_PCM; P e B com todas as particoes (16x16 ate 4x4), P_Skip, B_Skip e B_Direct (predicao direta
// espacial e temporal, com e sem direct_8x8_inference); bipredicao; predicao ponderada explicita
// (P e B) e implicita (B); transformada 8x8, predicao intra 8x8 e matrizes de escala (SPS e PPS,
// com as regras de recuo A e B); segundo deslocamento de QP de croma; ordem de exibicao (POC) dos
// tipos 0, 1 e 2; varios quadros de referencia, listas L0/L1 com reordenacao e marcacao (janela
// deslizante e MMCO, inclusive longo prazo); filtro de desbloqueio; recorte (cropping).
// Nao suporta (e diz): entrelacado (campos/MBAFF), FMO/ASO, fatias SP/SI, particionamento de
// dados, 4:0:0/4:2:2/4:4:4, mais de 8 bits e o modo sem perdas (transform bypass).
//
// Saida: cada imagem sai logo depois de decodificada (ordem de decodificacao), com o seu POC;
// quem exibe reordena (no MP4, pela tabela ctts). Seguranca: leitura de bits com limite, tamanhos
// validados antes de alocar, erro no meio da fatia encerra a fatia (o quadro sai com o que foi lido).
#include "../heap.hpp"
#include "h264_cabac_tables.hpp"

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

// ------------------------------------------------------------------ transformada 8x8 e matrizes de escala
// varredura em zigue-zague 8x8 (quadro): indice na varredura -> posicao raster (linha * 8 + coluna)
constexpr uint8_t ZZ8[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
                             35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
// normAdjust8x8 (8-317): 6 classes de posicao por qP % 6; a classe vem de (linha & 3, coluna & 3)
constexpr int V8[6][6] = {{20, 18, 32, 19, 25, 24}, {22, 19, 35, 21, 28, 26}, {26, 23, 42, 24, 33, 31},
                          {28, 25, 45, 26, 35, 33}, {32, 28, 51, 30, 40, 38}, {36, 32, 58, 34, 46, 43}};
constexpr uint8_t V8_CLASS[16] = {0, 3, 4, 3, 3, 1, 5, 1, 4, 5, 2, 5, 3, 1, 5, 1};
// matrizes padrao (tabelas 7-3 e 7-4), em ordem de varredura
constexpr uint8_t DEF4_INTRA[16] = {6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42};
constexpr uint8_t DEF4_INTER[16] = {10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34};
constexpr uint8_t DEF8_INTRA[64] = {6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23, 23, 23, 23, 23, 23, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27,
                                    27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31, 31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42};
constexpr uint8_t DEF8_INTER[64] = {9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21, 21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 24, 24, 24, 24,
                                    24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35};

// Transformada inversa 8x8 (8.5.13): linhas, depois colunas, e (x + 32) >> 6 somado a predicao.
inline void idct8_add(const int* d, uint8_t* dst, int stride) {
    int t[64];
    auto one = [](const int* s, int step, int* o, int ostep) {
        int a0 = s[0] + s[4 * step], a4 = s[0] - s[4 * step];
        int a2 = (s[2 * step] >> 1) - s[6 * step], a6 = s[2 * step] + (s[6 * step] >> 1);
        int b0 = a0 + a6, b2 = a4 + a2, b4 = a4 - a2, b6 = a0 - a6;
        int d1 = s[step], d3 = s[3 * step], d5 = s[5 * step], d7 = s[7 * step];
        int a1 = -d3 + d5 - d7 - (d7 >> 1), a3 = d1 + d7 - d3 - (d3 >> 1);
        int a5 = -d1 + d7 + d5 + (d5 >> 1), a7 = d3 + d5 + d1 + (d1 >> 1);
        int b1 = a1 + (a7 >> 2), b7 = a7 - (a1 >> 2), b3 = a3 + (a5 >> 2), b5 = (a3 >> 2) - a5;
        o[0] = b0 + b7; o[ostep] = b2 + b5; o[2 * ostep] = b4 + b3; o[3 * ostep] = b6 + b1;
        o[4 * ostep] = b6 - b1; o[5 * ostep] = b4 - b3; o[6 * ostep] = b2 - b5; o[7 * ostep] = b0 - b7;
    };
    for (int i = 0; i < 8; ++i) one(d + i * 8, 1, t + i * 8, 1);         // linhas
    int c[8];
    for (int j = 0; j < 8; ++j) {                                       // colunas
        one(t + j, 8, c, 1);
        for (int i = 0; i < 8; ++i) dst[i * stride + j] = clip1(dst[i * stride + j] + ((c[i] + 32) >> 6));
    }
}

// ------------------------------------------------------------------ conjuntos de parametros
struct Sps {
    bool ok = false;
    int  profile = 0, level = 0, chroma_format = 1, log2_max_frame_num = 4, poc_type = 0, log2_max_poc_lsb = 4;
    bool delta_pic_order_always_zero = false;
    int  offset_for_non_ref_pic = 0, offset_top_bottom = 0, num_ref_frames_in_poc_cycle = 0;
    int32_t offset_for_ref_frame[256];
    int  max_num_ref_frames = 1, mb_w = 0, mb_h = 0;
    bool frame_mbs_only = true, direct_8x8_inference = true;
    int  crop_l = 0, crop_r = 0, crop_t = 0, crop_b = 0;
    // matrizes efetivas da sequencia (raster): 6 listas 4x4 (Y/Cb/Cr intra, Y/Cb/Cr inter) e 2 de 8x8
    bool scaling = false;              // seq_scaling_matrix_present_flag
    uint8_t sl4[6][16], sl8[2][64];
};
struct Pps {
    bool ok = false;
    int  sps_id = 0;
    bool cabac = false, bottom_field_pic_order = false;
    int  num_slice_groups = 1, num_ref_idx_l0 = 1, num_ref_idx_l1 = 1;
    bool weighted_pred = false;
    int  weighted_bipred = 0, init_qp = 26, chroma_qp_offset = 0, chroma_qp_offset2 = 0;
    bool deblock_ctrl = false, constrained_intra = false, redundant_pic_cnt_present = false, transform8x8 = false;
    // matrizes da imagem: so valem se 'scaling'; listas ausentes recuam para as da sequencia (regra B)
    bool scaling = false;
    uint8_t present4 = 0, present8 = 0, default4 = 0, default8 = 0;   // bits por lista
    uint8_t sl4[6][16], sl8[2][64];
};

// ------------------------------------------------------------------ quadros
// Movimento de um macrobloco guardado com a imagem (para a predicao direta dos quadros B)
struct MbMotion {
    int16_t mv[2][16][2];              // por bloco 4x4 (raster), listas 0 e 1
    int8_t  ref[2][4];                 // indice de referencia por 8x8 (-1: lista nao usada/intra)
    int32_t refid[2][4];               // identificador da imagem referenciada (-1 se nao usada)
};
struct Picture {
    uint8_t* buf = nullptr;
    uint8_t* y = nullptr;
    uint8_t* u = nullptr;
    uint8_t* v = nullptr;
    int  w = 0, h = 0;                 // multiplo de 16
    int  frame_num = 0, pic_num = 0, long_idx = -1;
    bool short_ref = false, long_ref = false;
    int  id = 0;                       // identificador unico (comparar referencias no desbloqueio)
    int  poc = 0;                      // ordem de exibicao (PicOrderCnt)
    MbMotion* mot = nullptr;           // movimento por macrobloco (so o decodificador aloca)
    int  mot_n = 0;
    bool alloc(int W, int H) {
        if (buf && w == W && h == H) return true;
        if (buf) kfree(buf);
        size_t n = static_cast<size_t>(W) * static_cast<size_t>(H);
        buf = static_cast<uint8_t*>(kmalloc(n + n / 2));
        if (!buf) { w = h = 0; return false; }
        y = buf; u = buf + n; v = u + n / 4; w = W; h = H;
        return true;
    }
    bool alloc_motion(int n) {
        if (mot && mot_n == n) return true;
        if (mot) kfree(mot);
        mot = static_cast<MbMotion*>(kmalloc(sizeof(MbMotion) * static_cast<size_t>(n)));
        mot_n = mot ? n : 0;
        return mot != nullptr;
    }
    void release() {
        if (buf) kfree(buf);
        if (mot) kfree(mot);
        buf = nullptr; mot = nullptr; w = h = 0; mot_n = 0;
    }
};
// Compensacao de movimento de luma (1/4 de amostra, filtro de 6 taps) do bloco (x, y, w, h)
// da referencia r para dst (passo ds). Bordas: amostras repetidas (8.4.2.2.1).
// Uma janela (w+5)x(h+5) com as bordas ja repetidas e lida uma vez; os filtros meio-pixel
// horizontal (b), vertical (h) e central (j) saem dela sem testar limites a cada amostra,
// com a mesma aritmetica da norma (8-241 a 8-261). w e h ate 16.
inline void mc_luma(const Picture& r, int x, int y, int w, int h, int mvx, int mvy, uint8_t* dst, int ds) {
    const int W = r.w, H = r.h;
    const int fx = mvx & 3, fy = mvy & 3, bx = x + (mvx >> 2), by = y + (mvy >> 2);
    if (fx == 0 && fy == 0 && bx >= 0 && by >= 0 && bx + w <= W && by + h <= H) {   // caminho rapido: posicao inteira, dentro do quadro
        for (int j = 0; j < h; ++j) memcpy(dst + static_cast<size_t>(j) * static_cast<size_t>(ds), r.y + static_cast<size_t>(by + j) * static_cast<size_t>(W) + static_cast<size_t>(bx), static_cast<size_t>(w));
        return;
    }
    if (w > 16 || h > 16 || w <= 0 || h <= 0) return;
    const int ww = w + 5, wh = h + 5;
    uint8_t win[21 * 21];                               // amostras de (bx-2, by-2) a (bx+w+2, by+h+2)
    const bool inside = bx - 2 >= 0 && by - 2 >= 0 && bx + w + 3 <= W && by + h + 3 <= H;
    for (int j = 0; j < wh; ++j) {
        const uint8_t* row = r.y + static_cast<size_t>(clip3(0, H - 1, by - 2 + j)) * static_cast<size_t>(W);
        uint8_t* o = win + j * ww;
        if (inside) memcpy(o, row + bx - 2, static_cast<size_t>(ww));
        else for (int i = 0; i < ww; ++i) o[i] = row[clip3(0, W - 1, bx - 2 + i)];
    }
    auto tap = [](int a, int b, int c, int d, int e, int f) { return a - 5 * b + 20 * c + 20 * d - 5 * e + f; };
    auto G = [&](int i, int j) { return static_cast<int>(win[(j + 2) * ww + i + 2]); };
    const int cs = fy * 4 + fx;
    // b: meio-pixel horizontal (sem arredondar) em todas as linhas da janela; h: vertical, colunas 0..w
    int bh[21][16], hv[16][17];
    const bool need_b = fx != 0;                        // b e j so aparecem com deslocamento horizontal
    const bool need_h = fy != 0;                        // h so com deslocamento vertical
    if (need_b)
        for (int j = 0; j < wh; ++j) {
            const uint8_t* o = win + j * ww;
            for (int i = 0; i < w; ++i) bh[j][i] = tap(o[i], o[i + 1], o[i + 2], o[i + 3], o[i + 4], o[i + 5]);
        }
    if (need_h)
        for (int j = 0; j < h; ++j)
            for (int i = 0; i <= w && i + 2 < ww; ++i) {
                const uint8_t* c = win + j * ww + i + 2;
                hv[j][i] = tap(c[0], c[ww], c[2 * ww], c[3 * ww], c[4 * ww], c[5 * ww]);
            }
    auto B = [&](int i, int j) { return static_cast<int>(clip1((bh[j + 2][i] + 16) >> 5)); };      // b na linha j (j = h permitido)
    auto Hh = [&](int i, int j) { return static_cast<int>(clip1((hv[j][i] + 16) >> 5)); };         // h na coluna i (i = w permitido)
    auto J = [&](int i, int j) { return static_cast<int>(clip1((tap(bh[j][i], bh[j + 1][i], bh[j + 2][i], bh[j + 3][i], bh[j + 4][i], bh[j + 5][i]) + 512) >> 10)); };
    for (int j = 0; j < h; ++j) {
        uint8_t* o = dst + static_cast<size_t>(j) * static_cast<size_t>(ds);
        for (int i = 0; i < w; ++i) {
            int v;
            switch (cs) {
                case 0: v = G(i, j); break;
                case 1: v = (G(i, j) + B(i, j) + 1) >> 1; break;
                case 2: v = B(i, j); break;
                case 3: v = (B(i, j) + G(i + 1, j) + 1) >> 1; break;
                case 4: v = (G(i, j) + Hh(i, j) + 1) >> 1; break;
                case 5: v = (B(i, j) + Hh(i, j) + 1) >> 1; break;
                case 6: v = (B(i, j) + J(i, j) + 1) >> 1; break;
                case 7: v = (B(i, j) + Hh(i + 1, j) + 1) >> 1; break;
                case 8: v = Hh(i, j); break;
                case 9: v = (Hh(i, j) + J(i, j) + 1) >> 1; break;
                case 10: v = J(i, j); break;
                case 11: v = (J(i, j) + Hh(i + 1, j) + 1) >> 1; break;
                case 12: v = (G(i, j + 1) + Hh(i, j) + 1) >> 1; break;
                case 13: v = (Hh(i, j) + B(i, j + 1) + 1) >> 1; break;
                case 14: v = (J(i, j) + B(i, j + 1) + 1) >> 1; break;
                default: v = (Hh(i + 1, j) + B(i, j + 1) + 1) >> 1; break;
            }
            o[i] = static_cast<uint8_t>(v);
        }
    }
}
// Compensacao de croma (1/8 de amostra, bilinear). x, y, w, h em unidades de luma.
inline void mc_chroma(const Picture& r, int x, int y, int w, int h, int mvx, int mvy, uint8_t* du, uint8_t* dv, int ds) {
    const int cw = r.w / 2, ch = r.h / 2, cx0 = x / 2, cy0 = y / 2, cwid = w / 2, chei = h / 2;
    const int fxc = mvx & 7, fyc = mvy & 7;
    const int ox = cx0 + (mvx >> 3), oy = cy0 + (mvy >> 3);
    const int wa = (8 - fxc) * (8 - fyc), wb = fxc * (8 - fyc), wc = (8 - fxc) * fyc, wd = fxc * fyc;
    const bool inside = ox >= 0 && oy >= 0 && ox + cwid + 1 <= cw && oy + chei + 1 <= ch;
    for (int c = 0; c < 2; ++c) {
        const uint8_t* src = c ? r.v : r.u;
        uint8_t* dst = c ? dv : du;
        if (inside) {
            for (int j = 0; j < chei; ++j) {
                const uint8_t* s0 = src + static_cast<size_t>(oy + j) * static_cast<size_t>(cw) + static_cast<size_t>(ox);
                const uint8_t* s1 = s0 + cw;
                uint8_t* o = dst + static_cast<size_t>(j) * static_cast<size_t>(ds);
                for (int i = 0; i < cwid; ++i) o[i] = static_cast<uint8_t>((wa * s0[i] + wb * s0[i + 1] + wc * s1[i] + wd * s1[i + 1] + 32) >> 6);
            }
            continue;
        }
        auto cp = [&](int xx, int yy) -> int { xx = clip3(0, cw - 1, xx); yy = clip3(0, ch - 1, yy); return src[static_cast<size_t>(yy) * static_cast<size_t>(cw) + static_cast<size_t>(xx)]; };
        for (int j = 0; j < chei; ++j)
            for (int i = 0; i < cwid; ++i) {
                int xi = ox + i, yi = oy + j;
                int v = (wa * cp(xi, yi) + wb * cp(xi + 1, yi) + wc * cp(xi, yi + 1) + wd * cp(xi + 1, yi + 1) + 32) >> 6;
                dst[static_cast<size_t>(j) * static_cast<size_t>(ds) + static_cast<size_t>(i)] = static_cast<uint8_t>(v);
            }
    }
}

// Imagem 4:2:0 -> RGB 0xAARRGGBB (BT.601, faixa limitada): a regiao w x h a partir de (cx, cy).
// Tambem usada por quem guarda copias de quadros (a fonte de video do Revela).
inline void yuv_to_rgb(const Picture& p, int cx, int cy, int w, int h, uint32_t* dst) {
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int sx = x + cx, sy = y + cy;
            int Y = p.y[static_cast<size_t>(sy) * static_cast<size_t>(p.w) + static_cast<size_t>(sx)] - 16;
            int U = p.u[static_cast<size_t>(sy / 2) * static_cast<size_t>(p.w / 2) + static_cast<size_t>(sx / 2)] - 128;
            int V = p.v[static_cast<size_t>(sy / 2) * static_cast<size_t>(p.w / 2) + static_cast<size_t>(sx / 2)] - 128;
            int c = 298 * Y;
            int r = (c + 409 * V + 128) >> 8, g = (c - 100 * U - 208 * V + 128) >> 8, b = (c + 516 * U + 128) >> 8;
            dst[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
                0xFF000000u | (static_cast<uint32_t>(clip1(r)) << 16) | (static_cast<uint32_t>(clip1(g)) << 8) | clip1(b);
        }
}

// ------------------------------------------------------------------ CABAC (9.3)
struct Cabac {
    const uint8_t* d = nullptr;
    size_t   n = 0, pos = 0;           // pos em bits
    uint32_t range = 510, offset = 0;
    bool     err = false;
    uint8_t  st[cabac_tab::NCTX] = {}; // (pStateIdx << 1) | valMPS
    uint32_t bit() {
        size_t p = pos++;
        if (p >= n * 8) { if (p > n * 8 + 1024) err = true; return 0; }   // alem do fim: zeros (e erro se for longe)
        return (d[p >> 3] >> (7 - (p & 7))) & 1u;
    }
    // Inicio do motor no byte 'bytepos' (9.3.1.2)
    void start(const uint8_t* data, size_t nbytes, size_t bytepos) {
        d = data; n = nbytes; pos = bytepos * 8; err = false; range = 510; offset = 0;
        for (int i = 0; i < 9; ++i) offset = (offset << 1) | bit();
        if (offset >= 510) err = true;
    }
    // Inicializacao dos contextos (9.3.1.1)
    void init_ctx(bool islice, int idc, int qp) {
        const int8_t (*t)[2] = islice ? cabac_tab::INIT_I : idc == 0 ? cabac_tab::INIT_PB0 : idc == 1 ? cabac_tab::INIT_PB1 : cabac_tab::INIT_PB2;
        int q = clip3(0, 51, qp);
        for (int i = 0; i < cabac_tab::NCTX; ++i) {
            int pre = clip3(1, 126, ((t[i][0] * q) >> 4) + t[i][1]);
            st[i] = static_cast<uint8_t>(pre <= 63 ? (63 - pre) << 1 : ((pre - 64) << 1) | 1);
        }
    }
    int decision(int ctx) {
        uint8_t s = st[ctx];
        int p = s >> 1, mps = s & 1, bin;
        uint32_t lps = cabac_tab::RANGE_LPS[p][(range >> 6) & 3];
        range -= lps;
        if (offset >= range) {
            bin = mps ^ 1;
            offset -= range;
            range = lps;
            if (offset >= range) { err = true; offset = 0; }   // fluxo invalido: mantem o motor limitado
            if (p == 0) mps ^= 1;
            p = cabac_tab::TRANS_LPS[p];
        } else {
            bin = mps;
            if (p < 62) ++p;
        }
        st[ctx] = static_cast<uint8_t>((p << 1) | mps);
        while (range < 256) { range <<= 1; offset = (offset << 1) | bit(); }
        return bin;
    }
    int bypass() {
        offset = (offset << 1) | bit();
        if (offset >= range) { offset -= range; if (offset >= range) { err = true; offset = 0; } return 1; }
        return 0;
    }
    int terminate() {
        range -= 2;
        if (offset >= range) return 1;
        while (range < 256) { range <<= 1; offset = (offset << 1) | bit(); }
        return 0;
    }
};

// ------------------------------------------------------------------ macroblocos
struct Mb {
    uint8_t  avail;                    // decodificado nesta imagem
    uint8_t  intra, pcm, i4, i16;      // i4: I_NxN (4x4 ou 8x8)
    uint8_t  t8;                       // transform_size_8x8_flag
    uint8_t  skip, direct16;           // P_Skip/B_Skip; B_Skip ou B_Direct_16x16
    uint8_t  direct8;                  // bit k: bloco 8x8 k predito em modo direto
    uint16_t slice;
    uint8_t  qp, qpc, qpc2;            // QP de luma, de Cb e de Cr
    uint8_t  cbp;                      // bits 0-3: luma por 8x8; bits 4-5: croma (0, 1 ou 2)
    uint8_t  cmode;                    // intra_chroma_pred_mode (0 se inter)
    uint8_t  cbf_dc;                   // CABAC: bit 0 DC de luma (I16x16), bits 1/2 DC de Cb/Cr
    uint16_t nzd;                      // desbloqueio: bloco 4x4 com coeficientes (8x8: o bloco 8x8 todo)
    uint8_t  nz[16];                   // coeficientes por bloco 4x4 de luma (raster)
    uint8_t  nzc[2][4];                // croma AC (raster 2x2)
    int8_t   mode[16];                 // modos intra 4x4/8x8 (raster; 8x8 repetido nos 4 blocos)
    int16_t  mv[2][16][2];             // vetores por bloco 4x4 (raster), listas 0 e 1
    int8_t   ref[2][4];                // indice de referencia por 8x8 (-1 intra ou lista nao usada)
    int32_t  refid[2][4];              // identificador da imagem de referencia (-1 se nao usada)
    uint8_t  mvd[2][16][2];            // |mvd| (ate 70) por bloco 4x4: contexto do CABAC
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
        mbs_ = nullptr; nal_ = nullptr; nal_cap_ = 0; mbs_n_ = 0;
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
    // Fluxo Annex B (codigos de inicio 00 00 01). Chama on_frame para cada quadro (ordem de decodificacao).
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
    int poc() const { return out_poc_; }                 // ordem de exibicao do ultimo quadro
    bool idr() const { return out_idr_; }                // o ultimo quadro e IDR (o POC recomeca nele)
    const Picture& output() const { return out_; }
    int crop_x() const { return crop_x_; }
    int crop_y() const { return crop_y_; }
    void to_rgb(uint32_t* dst) const { yuv_to_rgb(out_, crop_x_, crop_y_, out_w_, out_h_, dst); }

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
    int     cur_long_idx_ = 0;
    int     out_w_ = 0, out_h_ = 0, crop_x_ = 0, crop_y_ = 0, next_id_ = 1, out_poc_ = 0;
    bool    out_idr_ = false;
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
    bool    adaptive_ = false, cur_mmco5_ = false;
    // ordem de exibicao (8.2.1): estado da imagem anterior
    int     prev_poc_msb_ = 0, prev_poc_lsb_ = 0, prev_frame_num_ = 0, prev_fn_offset_ = 0;
    bool    prev_mmco5_ = false;
    int     cur_poc_msb_ = 0, cur_poc_lsb_ = 0, cur_top_ = 0, cur_bottom_ = 0, cur_fn_offset_ = 0;
    // fatia atual
    Picture* list_[2][34] = {};
    int     nlist_[2] = {0, 0};
    int     qp_ = 26, slice_type_ = 2, dbk_idc_ = 0, dbk_a_ = 0, dbk_b_ = 0, cabac_idc_ = 0;
    bool    direct_spatial_ = true, cabac_ = false;
    // predicao ponderada: 0 padrao, 1 explicita, 2 implicita
    int     wmode_ = 0, luma_denom_ = 0, chroma_denom_ = 0;
    int16_t lw_[2][32], lo_[2][32], cw_[2][32][2], co_[2][32][2];
    int16_t implicit_w_[32][32];       // peso w0 da lista 0 (w1 = 64 - w0)
    int16_t dsf_[32];                  // fator de escala da direta temporal por refIdxL0
    // escala (LevelScale = matriz * normAdjust) por lista e qP % 6
    uint16_t ls4_[6][6][16];
    uint16_t ls8_[2][6][64];
    uint8_t  w4_[6][16], w8_[2][64];   // matrizes em uso (raster)
    bool     ls_valid_ = false;
    // entropia
    Bits*   bs_ = nullptr;
    Cabac   cab_;
    int     last_dqp_ = 0;             // mb_qp_delta do macrobloco anterior (contexto do CABAC)

    bool fail(const char* e) { error = e; return false; }
    bool fatal(const char* e) { error = e; fatal_ = true; return false; }
    // MMCO 5 tambem recomeca a contagem do POC (a imagem passa a valer 0)
    bool cur_mmco5_pending() const { if (!cur_ref_ || !adaptive_) return false; for (int i = 0; i < nmmco_; ++i) if (mmco_[i].op == 5) return true; return false; }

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
            case 1: case 5: return slice(b, type == 5, ref_idc);
            case 2: case 3: case 4: return fail("particionamento de dados nao suportado");
            case 20: case 14: return fail("SVC/MVC nao suportado");
            default: return true;                          // SEI, AUD, fim de sequencia...
        }
    }
    // scaling_list() (7.3.2.1.1.1): grava em raster; devolve false se o fluxo for invalido
    static bool scaling_list(Bits& b, uint8_t* raster, int size, bool& use_default) {
        int last = 8, next = 8;
        const uint8_t* zz = size == 16 ? ZZ4 : ZZ8;
        use_default = false;
        for (int j = 0; j < size; ++j) {
            if (next != 0) {
                int delta = b.se();
                if (delta < -128 || delta > 127) return false;
                next = (last + delta + 256) % 256;
                use_default = j == 0 && next == 0;
            }
            int v = next == 0 ? last : next;
            raster[zz[j]] = static_cast<uint8_t>(v);
            last = v;
        }
        return true;
    }
    static void default_list(uint8_t* raster, int size, bool intra) {
        const uint8_t* src = size == 16 ? (intra ? DEF4_INTRA : DEF4_INTER) : (intra ? DEF8_INTRA : DEF8_INTER);
        const uint8_t* zz = size == 16 ? ZZ4 : ZZ8;
        for (int j = 0; j < size; ++j) raster[zz[j]] = src[j];
    }
    bool parse_sps(Bits& b) {
        Sps s;
        s.profile = static_cast<int>(b.u(8));
        b.u(8);
        s.level = static_cast<int>(b.u(8));
        uint32_t id = b.ue();
        if (id > 31) return fail("SPS invalido");
        for (int i = 0; i < 6; ++i) for (int k = 0; k < 16; ++k) s.sl4[i][k] = 16;
        for (int i = 0; i < 2; ++i) for (int k = 0; k < 64; ++k) s.sl8[i][k] = 16;
        if (s.profile == 100 || s.profile == 110 || s.profile == 122 || s.profile == 244 || s.profile == 44 || s.profile == 83 || s.profile == 86 ||
            s.profile == 118 || s.profile == 128 || s.profile == 138 || s.profile == 139 || s.profile == 134 || s.profile == 135) {
            s.chroma_format = static_cast<int>(b.ue());
            if (s.chroma_format == 3) b.u(1);
            uint32_t bdl = b.ue(), bdc = b.ue();
            if (b.u(1)) return fatal("modo sem perdas (transform bypass) nao suportado");
            if (bdl || bdc) return fatal("video com mais de 8 bits nao suportado");
            if (b.u(1)) {                                   // seq_scaling_matrix_present_flag: recuo A
                s.scaling = true;
                int nl = s.chroma_format == 3 ? 12 : 8;
                for (int i = 0; i < nl && i < 8; ++i) {
                    bool present = b.u(1), use_def = false;
                    uint8_t* dst = i < 6 ? s.sl4[i] : s.sl8[i - 6];
                    int size = i < 6 ? 16 : 64;
                    bool intra = i < 3 || i == 6;
                    if (present) {
                        if (!scaling_list(b, dst, size, use_def)) return fatal("matriz de escala invalida");
                        if (use_def) default_list(dst, size, intra);
                    } else if (i == 0 || i == 3 || i >= 6) default_list(dst, size, intra);
                    else for (int k = 0; k < 16; ++k) dst[k] = s.sl4[i - 1][k];
                }
            }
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
            for (int i = 0; i < s.num_ref_frames_in_poc_cycle; ++i) s.offset_for_ref_frame[i] = b.se();
        } else if (s.poc_type != 2) return fail("SPS invalido");
        s.max_num_ref_frames = static_cast<int>(b.ue());
        b.u(1);                                             // gaps_in_frame_num_value_allowed_flag
        s.mb_w = static_cast<int>(b.ue()) + 1;
        s.mb_h = static_cast<int>(b.ue()) + 1;
        s.frame_mbs_only = b.u(1);
        if (!s.frame_mbs_only) return fatal("video entrelacado (campos/MBAFF) nao suportado");
        s.direct_8x8_inference = b.u(1);
        if (b.u(1)) { s.crop_l = static_cast<int>(b.ue()); s.crop_r = static_cast<int>(b.ue()); s.crop_t = static_cast<int>(b.ue()); s.crop_b = static_cast<int>(b.ue()); }
        if (b.err || s.mb_w > 512 || s.mb_h > 512 || static_cast<int64_t>(s.mb_w) * s.mb_h > 36864 || s.log2_max_frame_num > 16 || s.log2_max_poc_lsb > 16 ||
            s.max_num_ref_frames > MAX_REFS)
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
        p.chroma_qp_offset2 = p.chroma_qp_offset;
        if (b.more_rbsp()) {
            p.transform8x8 = b.u(1);
            p.scaling = b.u(1);
            if (p.scaling) {
                int nl = 6 + (p.transform8x8 ? 2 : 0);
                for (int i = 0; i < nl; ++i) {
                    if (!b.u(1)) continue;
                    bool use_def = false;
                    uint8_t* dst = i < 6 ? p.sl4[i] : p.sl8[i - 6];
                    if (!scaling_list(b, dst, i < 6 ? 16 : 64, use_def)) return fatal("matriz de escala invalida");
                    if (i < 6) { p.present4 |= static_cast<uint8_t>(1 << i); if (use_def) p.default4 |= static_cast<uint8_t>(1 << i); }
                    else { p.present8 |= static_cast<uint8_t>(1 << (i - 6)); if (use_def) p.default8 |= static_cast<uint8_t>(1 << (i - 6)); }
                }
            }
            p.chroma_qp_offset2 = b.se();
        }
        if (b.err || p.num_ref_idx_l0 > 32 || p.num_ref_idx_l1 > 32 || p.init_qp < 0 || p.init_qp > 51 || p.chroma_qp_offset < -12 || p.chroma_qp_offset > 12 ||
            p.chroma_qp_offset2 < -12 || p.chroma_qp_offset2 > 12 || p.weighted_bipred > 2)
            return fatal("PPS invalido");
        p.ok = true;
        pps_[id] = p;
        return true;
    }
    // Matrizes em uso e tabelas LevelScale (tabela 7-2). Lista ausente no PPS: as listas 0, 3, 6 e
    // 7 recuam para as da sequencia (regra B, se o SPS trouxe matrizes) ou para as padrao (regra A,
    // se nao trouxe: e assim que o x264 sinaliza cqm=jvt); as outras copiam a lista anterior.
    void setup_scaling() {
        const Sps& s = *sps_cur_;
        const Pps& p = *pps_cur_;
        uint8_t w4[6][16], w8[2][64];
        for (int i = 0; i < 6; ++i) {
            if (!p.scaling) { for (int k = 0; k < 16; ++k) w4[i][k] = s.sl4[i][k]; continue; }
            if (p.present4 & (1 << i)) {
                if (p.default4 & (1 << i)) default_list(w4[i], 16, i < 3);
                else for (int k = 0; k < 16; ++k) w4[i][k] = p.sl4[i][k];
            } else if (i == 0 || i == 3) {
                if (s.scaling) { for (int k = 0; k < 16; ++k) w4[i][k] = s.sl4[i][k]; }
                else default_list(w4[i], 16, i == 0);
            } else for (int k = 0; k < 16; ++k) w4[i][k] = w4[i - 1][k];
        }
        for (int i = 0; i < 2; ++i) {
            if (!p.scaling || !p.transform8x8) { for (int k = 0; k < 64; ++k) w8[i][k] = s.sl8[i][k]; continue; }
            if (p.present8 & (1 << i)) {
                if (p.default8 & (1 << i)) default_list(w8[i], 64, i == 0);
                else for (int k = 0; k < 64; ++k) w8[i][k] = p.sl8[i][k];
            } else if (s.scaling) { for (int k = 0; k < 64; ++k) w8[i][k] = s.sl8[i][k]; }
            else default_list(w8[i], 64, i == 0);
        }
        if (ls_valid_ && memcmp(w4, w4_, sizeof(w4)) == 0 && memcmp(w8, w8_, sizeof(w8)) == 0) return;
        memcpy(w4_, w4, sizeof(w4)); memcpy(w8_, w8, sizeof(w8));
        for (int m = 0; m < 6; ++m) {
            for (int i = 0; i < 6; ++i)
                for (int r = 0; r < 16; ++r) {
                    int y = r >> 2, x = r & 3;
                    int v = (y % 2 == 0 && x % 2 == 0) ? V4[m][0] : (y % 2 == 1 && x % 2 == 1) ? V4[m][1] : V4[m][2];
                    ls4_[i][m][r] = static_cast<uint16_t>(w4[i][r] * v);
                }
            for (int i = 0; i < 2; ++i)
                for (int r = 0; r < 64; ++r) ls8_[i][m][r] = static_cast<uint16_t>(w8[i][r] * V8[m][V8_CLASS[((r >> 3) & 3) * 4 + (r & 3)]]);
        }
        ls_valid_ = true;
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
        // marcacao da imagem que acabou de ser decodificada (8.2.5)
        if (!cur_ref_) return true;
        cur_mmco5_ = false;
        if (cur_idr_) {
            for (auto& p : dpb_) { p.short_ref = false; p.long_ref = false; }
            cur_long_idx_ = 0;
        } else if (adaptive_) {
            for (int i = 0; i < nmmco_; ++i) {
                const Mmco& m = mmco_[i];
                if (m.op == 1 || m.op == 3) {
                    int pn = cur_frame_num_ - (m.a + 1);
                    Picture* target = nullptr;
                    for (auto& p : dpb_) if (p.short_ref && wrap(p.frame_num) == pn) target = &p;
                    if (!target) continue;
                    if (m.op == 1) { target->short_ref = false; continue; }
                    for (auto& p : dpb_) if (&p != target && p.long_ref && p.long_idx == m.b) p.long_ref = false;
                    target->short_ref = false; target->long_ref = true; target->long_idx = m.b;
                } else if (m.op == 2) { for (auto& p : dpb_) if (p.long_ref && p.long_idx == m.a) p.long_ref = false; }
                else if (m.op == 4) { for (auto& p : dpb_) if (p.long_ref && p.long_idx >= m.a) p.long_ref = false; }
                else if (m.op == 5) { for (auto& p : dpb_) { p.short_ref = false; p.long_ref = false; } cur_mmco5_ = true; }
                else if (m.op == 6) { cur_long_ = true; cur_long_idx_ = m.a; for (auto& p : dpb_) if (p.long_ref && p.long_idx == m.a) p.long_ref = false; }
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
        slot->frame_num = cur_mmco5_ ? 0 : cur_frame_num_;
        slot->short_ref = !cur_long_;
        slot->long_ref = cur_long_;
        slot->long_idx = cur_long_ ? cur_long_idx_ : -1;
        if (cur_mmco5_) slot->poc = 0;                       // MMCO 5: a imagem passa a ter POC 0 (8.2.1)
        return true;
    }
    // Listas iniciais (8.2.4.2) e modificacoes (8.2.4.3)
    bool build_lists(Bits& b, int type) {
        Picture* sh[MAX_REFS];
        Picture* lg[MAX_REFS];
        int ns = 0, nl = 0;
        for (auto& p : dpb_) { if (p.short_ref) sh[ns++] = &p; else if (p.long_ref) lg[nl++] = &p; }
        for (int i = 1; i < nl; ++i) { Picture* v = lg[i]; int j = i - 1; while (j >= 0 && lg[j]->long_idx > v->long_idx) { lg[j + 1] = lg[j]; --j; } lg[j + 1] = v; }
        Picture* init[2][2 * MAX_REFS + 2];
        int len[2] = {0, 0};
        if (type == 0) {
            for (int i = 1; i < ns; ++i) { Picture* v = sh[i]; int j = i - 1; while (j >= 0 && wrap(sh[j]->frame_num) < wrap(v->frame_num)) { sh[j + 1] = sh[j]; --j; } sh[j + 1] = v; }
            for (int i = 0; i < ns; ++i) init[0][len[0]++] = sh[i];
            for (int i = 0; i < nl; ++i) init[0][len[0]++] = lg[i];
        } else {
            // B: antes (POC menor, decrescente) e depois (POC maior, crescente) da imagem atual
            for (int i = 1; i < ns; ++i) { Picture* v = sh[i]; int j = i - 1; while (j >= 0 && sh[j]->poc > v->poc) { sh[j + 1] = sh[j]; --j; } sh[j + 1] = v; }
            for (int X = 0; X < 2; ++X) {
                for (int pass = 0; pass < 2; ++pass) {
                    bool before = (pass == 0) == (X == 0);
                    if (before) { for (int i = ns - 1; i >= 0; --i) if (sh[i]->poc < cur_.poc) init[X][len[X]++] = sh[i]; }
                    else { for (int i = 0; i < ns; ++i) if (sh[i]->poc > cur_.poc) init[X][len[X]++] = sh[i]; }
                }
                for (int i = 0; i < nl; ++i) init[X][len[X]++] = lg[i];
            }
            if (len[1] > 1 && len[0] == len[1]) {
                bool same = true;
                for (int i = 0; i < len[0]; ++i) same = same && init[0][i] == init[1][i];
                if (same) { Picture* t = init[1][0]; init[1][0] = init[1][1]; init[1][1] = t; }
            }
        }
        for (int X = 0; X < (type == 1 ? 2 : 1); ++X) {
            int n = nlist_[X];
            for (int i = 0; i < n; ++i) list_[X][i] = i < len[X] ? init[X][i] : (len[X] ? init[X][len[X] - 1] : nullptr);  // lista curta: repete (fluxo deficiente)
            list_[X][n] = nullptr;
            if (!b.u(1)) continue;                          // ref_pic_list_modification_flag_lX
            int maxpn = 1 << sps_cur_->log2_max_frame_num;
            int pred = cur_frame_num_, idx = 0;
            for (int guard = 0; guard < 66; ++guard) {
                uint32_t op = b.ue();
                if (op == 3 || b.err) break;
                Picture* pic = nullptr;
                if (op == 0 || op == 1) {
                    int diff = static_cast<int>(b.ue()) + 1;
                    if (diff > maxpn) return fail("reordenacao invalida");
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
                if (!pic || idx >= n) { corrupt = true; continue; }
                for (int c = n; c > idx; --c) list_[X][c] = list_[X][c - 1];
                list_[X][idx++] = pic;
                int w = idx;
                for (int c = idx; c <= n; ++c) if (list_[X][c] != pic) list_[X][w++] = list_[X][c];
            }
            list_[X][n] = nullptr;
        }
        return true;
    }
    // pred_weight_table() (7.3.3.2)
    bool weight_table(Bits& b, int type) {
        luma_denom_ = static_cast<int>(b.ue());
        chroma_denom_ = static_cast<int>(b.ue());
        if (luma_denom_ > 7 || chroma_denom_ > 7) return fail("tabela de pesos invalida");
        for (int X = 0; X < (type == 1 ? 2 : 1); ++X)
            for (int i = 0; i < nlist_[X]; ++i) {
                // sem a flag, peso 2^denominador (pode ser 128) e deslocamento 0; os sinalizados
                // ficam em -128..127 (7.4.3.2)
                auto sval = [&](int16_t& dst) { int v = b.se(); dst = static_cast<int16_t>(v); return v >= -128 && v <= 127; };
                lw_[X][i] = static_cast<int16_t>(1 << luma_denom_); lo_[X][i] = 0;
                if (b.u(1) && !(sval(lw_[X][i]) && sval(lo_[X][i]))) return fail("tabela de pesos invalida");
                for (int c = 0; c < 2; ++c) { cw_[X][i][c] = static_cast<int16_t>(1 << chroma_denom_); co_[X][i][c] = 0; }
                if (b.u(1))
                    for (int c = 0; c < 2; ++c)
                        if (!(sval(cw_[X][i][c]) && sval(co_[X][i][c]))) return fail("tabela de pesos invalida");
            }
        return !b.err;
    }
    // Pesos implicitos (8.4.2.3.1) e fatores da direta temporal (8.4.1.2.3), por par de indices
    static int scale_factor(int cur, int poc0, int poc1, bool long0, bool long1, bool& ok) {
        int td = clip3(-128, 127, poc1 - poc0);
        ok = td != 0 && !long0 && !long1;
        if (!ok) return 256;
        int tb = clip3(-128, 127, cur - poc0);
        int tx = (16384 + iabs(td / 2)) / td;
        return clip3(-1024, 1023, (tb * tx + 32) >> 6);
    }
    void setup_b_factors() {
        Picture* p1 = list_[1][0];
        for (int i = 0; i < nlist_[0]; ++i) {
            Picture* p0 = list_[0][i];
            bool ok = false;
            dsf_[i] = static_cast<int16_t>(p0 && p1 ? scale_factor(cur_.poc, p0->poc, p1->poc, p0->long_ref, false, ok) : 256);
            if (wmode_ == 2)
                for (int j = 0; j < nlist_[1]; ++j) {
                    Picture* q = list_[1][j];
                    int w = 32;
                    if (p0 && q) {
                        int f = scale_factor(cur_.poc, p0->poc, q->poc, p0->long_ref, q->long_ref, ok);
                        if (ok && (f >> 2) >= -64 && (f >> 2) <= 128) w = 64 - (f >> 2);
                    }
                    implicit_w_[i][j] = static_cast<int16_t>(w);
                }
        }
    }

    // ---------------------------------------------------------------- fatia
    bool slice(Bits& b, bool idr, int ref_idc) {
        bool is_ref = ref_idc != 0;
        uint32_t first_mb = b.ue();
        uint32_t st = b.ue();
        if (st > 9) return fail("tipo de fatia invalido");
        int type = static_cast<int>(st % 5);               // 0 P, 1 B, 2 I, 3 SP, 4 SI
        if (type == 3 || type == 4) return fatal("fatias SP/SI nao suportadas");
        uint32_t pps_id = b.ue();
        if (pps_id > 255 || !pps_[pps_id].ok) return fail("PPS ausente");
        const Pps& pps = pps_[pps_id];
        if (!sps_[pps.sps_id].ok) return fail("SPS ausente");
        const Sps& sps = sps_[pps.sps_id];
        if (idr && type != 2) { corrupt = true; return fail("imagem IDR com fatia que nao e I"); }
        int frame_num = static_cast<int>(b.u(sps.log2_max_frame_num));
        if (idr) b.ue();                                    // idr_pic_id
        int poc_lsb = 0, d_bottom = 0, d0 = 0, d1 = 0;
        if (sps.poc_type == 0) { poc_lsb = static_cast<int>(b.u(sps.log2_max_poc_lsb)); if (pps.bottom_field_pic_order) d_bottom = b.se(); }
        else if (sps.poc_type == 1 && !sps.delta_pic_order_always_zero) { d0 = b.se(); if (pps.bottom_field_pic_order) d1 = b.se(); }
        if (pps.redundant_pic_cnt_present) { if (b.ue()) return true; }   // imagem redundante: ignora
        if (first_mb == 0 || !pending_) {
            if (pending_) finish_picture();
            if (!begin_picture(sps, pps, frame_num, idr, is_ref, poc_lsb, d_bottom, d0, d1)) return false;
        } else if (sps.mb_w != act_sps_.mb_w || sps.mb_h != act_sps_.mb_h || sps.log2_max_frame_num != act_sps_.log2_max_frame_num) {
            corrupt = true;
            return fail("fatia de outra sequencia no meio da imagem");
        }
        act_pps_ = pps;
        setup_scaling();
        if (first_mb >= static_cast<uint32_t>(mbs_n_)) return fail("primeiro macrobloco fora do quadro");
        direct_spatial_ = type == 1 ? b.u(1) != 0 : true;
        int n0 = pps.num_ref_idx_l0, n1 = pps.num_ref_idx_l1;
        if (type != 2 && b.u(1)) { n0 = static_cast<int>(b.ue()) + 1; if (type == 1) n1 = static_cast<int>(b.ue()) + 1; }
        if (n0 > 32 || n1 > 32) return fail("num_ref_idx invalido");
        nlist_[0] = type != 2 ? n0 : 0;
        nlist_[1] = type == 1 ? n1 : 0;
        if (type != 2) {
            if (!build_lists(b, type)) return false;
            if (!list_[0][0] || (type == 1 && !list_[1][0])) { corrupt = true; return fail("fatia P/B sem referencia"); }
        }
        wmode_ = 0;
        if ((pps.weighted_pred && type == 0) || (pps.weighted_bipred == 1 && type == 1)) { wmode_ = 1; if (!weight_table(b, type)) return false; }
        else if (pps.weighted_bipred == 2 && type == 1) wmode_ = 2;
        if (is_ref) {
            if (idr) { b.u(1); cur_long_ = b.u(1); adaptive_ = false; nmmco_ = 0; }
            else if ((adaptive_ = b.u(1))) {
                nmmco_ = 0;
                for (int guard = 0; guard < 66; ++guard) {
                    uint32_t op = b.ue();
                    if (op == 0 || b.err) break;
                    if (op > 6) return fail("MMCO invalido");
                    Mmco m{static_cast<int>(op), 0, 0};
                    if (op == 1 || op == 3) m.a = static_cast<int>(b.ue());
                    if (op == 2) m.a = static_cast<int>(b.ue());
                    if (op == 3) m.b = static_cast<int>(b.ue());
                    if (op == 6 || op == 4) m.a = static_cast<int>(b.ue());
                    if (nmmco_ < 32) mmco_[nmmco_++] = m;
                }
            }
        }
        cabac_idc_ = 0;
        if (pps.cabac && type != 2) { cabac_idc_ = static_cast<int>(b.ue()); if (cabac_idc_ > 2) return fail("cabac_init_idc invalido"); }
        qp_ = pps.init_qp + b.se();
        if (qp_ < 0 || qp_ > 51) return fail("QP invalido");
        dbk_idc_ = 0; dbk_a_ = dbk_b_ = 0;
        if (pps.deblock_ctrl) {
            dbk_idc_ = static_cast<int>(b.ue());
            if (dbk_idc_ > 2) return fail("desbloqueio invalido");
            if (dbk_idc_ != 1) { dbk_a_ = b.se() * 2; dbk_b_ = b.se() * 2; }
            if (dbk_a_ < -12 || dbk_a_ > 12 || dbk_b_ < -12 || dbk_b_ > 12) return fail("desbloqueio invalido");
        }
        if (b.err) return fail("cabecalho de fatia truncado");
        slice_type_ = type;
        cabac_ = pps.cabac;
        if (type == 1) setup_b_factors();
        ++slice_num_;
        return slice_data(b, static_cast<int>(first_mb));
    }
    bool begin_picture(const Sps& sps, const Pps& pps, int frame_num, bool idr, bool is_ref, int poc_lsb, int d_bottom, int d0, int d1) {
        act_sps_ = sps; act_pps_ = pps;
        int W = sps.mb_w * 16, H = sps.mb_h * 16;
        int n = sps.mb_w * sps.mb_h;
        if (!cur_.alloc(W, H) || !cur_.alloc_motion(n)) return fatal("memoria insuficiente");
        cur_.id = next_id_++;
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
        cur_ref_ = is_ref; cur_idr_ = idr; cur_long_ = false; cur_long_idx_ = 0; adaptive_ = false; nmmco_ = 0;
        // ordem de exibicao (8.2.1)
        int max_fn = 1 << sps.log2_max_frame_num;
        if (sps.poc_type == 0) {
            int pm = idr ? 0 : prev_poc_msb_, pl = idr ? 0 : prev_poc_lsb_;
            int max_lsb = 1 << sps.log2_max_poc_lsb, msb;
            if (poc_lsb < pl && pl - poc_lsb >= max_lsb / 2) msb = pm + max_lsb;
            else if (poc_lsb > pl && poc_lsb - pl > max_lsb / 2) msb = pm - max_lsb;
            else msb = pm;
            cur_poc_msb_ = msb; cur_poc_lsb_ = poc_lsb;
            cur_top_ = msb + poc_lsb;
            cur_bottom_ = cur_top_ + d_bottom;
        } else {
            int prev_off = prev_mmco5_ ? 0 : prev_fn_offset_;
            int off = idr ? 0 : (prev_frame_num_ > frame_num ? prev_off + max_fn : prev_off);
            cur_fn_offset_ = off;
            if (sps.poc_type == 1) {
                int ncyc = sps.num_ref_frames_in_poc_cycle;
                int64_t absn = ncyc ? static_cast<int64_t>(off) + frame_num : 0;
                if (!is_ref && absn > 0) --absn;
                int64_t expected = 0;
                if (absn > 0) {
                    int64_t delta_cycle = 0;
                    for (int i = 0; i < ncyc; ++i) delta_cycle += sps.offset_for_ref_frame[i];
                    int64_t cyc = (absn - 1) / ncyc, in = (absn - 1) % ncyc;
                    expected = cyc * delta_cycle;
                    for (int64_t i = 0; i <= in; ++i) expected += sps.offset_for_ref_frame[i];
                }
                if (!is_ref) expected += sps.offset_for_non_ref_pic;
                cur_top_ = static_cast<int>(expected + d0);
                cur_bottom_ = cur_top_ + sps.offset_top_bottom + d1;
            } else {
                int t = idr ? 0 : (is_ref ? 2 * (off + frame_num) : 2 * (off + frame_num) - 1);
                cur_top_ = cur_bottom_ = t;
            }
        }
        cur_.poc = cur_top_ < cur_bottom_ ? cur_top_ : cur_bottom_;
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
        out_idr_ = cur_idr_ || cur_mmco5_pending();
        out_poc_ = cur_idr_ || !out_idr_ ? cur_.poc : 0;   // MMCO 5: a imagem passa a ter POC 0 (8.2.1)
        // movimento guardado com a imagem (co-localizado da predicao direta)
        if (cur_ref_ && cur_.mot)
            for (int i = 0; i < mbs_n_ && i < cur_.mot_n; ++i) {
                const Mb& m = mbs_[i];
                MbMotion& o = cur_.mot[i];
                if (!m.avail) { for (int l = 0; l < 2; ++l) for (int k = 0; k < 4; ++k) { o.ref[l][k] = -1; o.refid[l][k] = -1; } memset(o.mv, 0, sizeof(o.mv)); continue; }
                memcpy(o.mv, m.mv, sizeof(o.mv));
                memcpy(o.ref, m.ref, sizeof(o.ref));
                memcpy(o.refid, m.refid, sizeof(o.refid));
            }
        mark_current();
        // estado para o POC da proxima imagem
        if (cur_mmco5_) {
            int temp = cur_top_ < cur_bottom_ ? cur_top_ : cur_bottom_;
            prev_poc_msb_ = 0; prev_poc_lsb_ = cur_top_ - temp;
            prev_fn_offset_ = 0; prev_frame_num_ = 0; prev_mmco5_ = true;
        } else {
            if (cur_ref_) { prev_poc_msb_ = cur_poc_msb_; prev_poc_lsb_ = cur_poc_lsb_; }
            prev_fn_offset_ = cur_fn_offset_; prev_frame_num_ = cur_frame_num_; prev_mmco5_ = false;
        }
        ++frames;
        return true;
    }

    // ---------------------------------------------------------------- dados da fatia
    bool slice_data(Bits& b, int first) {
        int mb = first, total = mbs_n_;
        last_dqp_ = 0;
        bs_ = &b;
        if (cabac_) {
            cab_.start(b.d, b.n, (b.pos + 7) >> 3);         // cabac_alignment_one_bit
            cab_.init_ctx(slice_type_ == 2, cabac_idc_, qp_);
            for (;;) {
                bool skip = slice_type_ != 2 && cabac_skip(mb);
                if (!(skip ? skipped_mb(mb) : macroblock(mb))) { corrupt = true; return fail(error ? error : "macrobloco corrompido"); }
                if (cab_.err) { corrupt = true; return fail("fatia truncada"); }
                if (cab_.terminate()) break;
                if (++mb >= total) { corrupt = true; return fail("fatia sem fim"); }
            }
            return true;
        }
        int skip_run = -1;
        bool more = true;
        while (more && mb < total) {
            if (slice_type_ != 2) {
                if (skip_run < 0) { skip_run = static_cast<int>(b.ue()); if (skip_run > total) { corrupt = true; return fail("mb_skip_run invalido"); } }
                if (skip_run > 0) {
                    --skip_run;
                    if (!skipped_mb(mb)) return false;
                    ++mb;
                    more = skip_run > 0 || b.more_rbsp();
                    continue;
                }
                skip_run = -1;
            }
            if (!macroblock(mb)) { corrupt = true; return fail(error ? error : "macrobloco corrompido"); }
            ++mb;
            more = b.more_rbsp();
            if (b.err) { corrupt = true; return fail("fatia truncada"); }
        }
        return true;
    }

    // Vizinho em macroblocos (deslocamento relativo ao atual); nulo se fora do quadro ou de outra fatia.
    const Mb* mb_at(int mbaddr, int dx, int dy) const {
        int mw = sps_cur_->mb_w, x = mbaddr % mw + dx, y = mbaddr / mw + dy;
        if (x < 0 || y < 0 || x >= mw || y >= sps_cur_->mb_h) return nullptr;
        const Mb* m = &mbs_[y * mw + x];
        return (m->avail && m->slice == slice_num_) ? m : nullptr;
    }
    void init_mb(Mb& m) {
        memset(&m, 0, sizeof(Mb));
        m.slice = static_cast<uint16_t>(slice_num_);
        for (int i = 0; i < 16; ++i) m.mode[i] = -1;
        for (int l = 0; l < 2; ++l) for (int i = 0; i < 4; ++i) { m.ref[l][i] = -1; m.refid[l][i] = -1; }
        m.dbk_idc = static_cast<uint8_t>(dbk_idc_); m.dbk_a = static_cast<int8_t>(dbk_a_); m.dbk_b = static_cast<int8_t>(dbk_b_);
    }
    void set_qp(Mb& m) {
        m.qp = static_cast<uint8_t>(qp_);
        m.qpc = QPC[clip3(0, 51, qp_ + pps_cur_->chroma_qp_offset)];
        m.qpc2 = QPC[clip3(0, 51, qp_ + pps_cur_->chroma_qp_offset2)];
    }

    // ---------------------------------------------------------------- elementos de sintaxe (CAVLC ou CABAC)
    int dec(int ctx) { return cab_.decision(ctx); }
    bool cabac_skip(int mbaddr) {
        const Mb* A = mb_at(mbaddr, -1, 0);
        const Mb* B = mb_at(mbaddr, 0, -1);
        int inc = (A && !A->skip) + (B && !B->skip);
        return dec((slice_type_ == 1 ? 24 : 11) + inc) != 0;
    }
    // mb_type de I (prefixo/sufixo, 9.3.2.5): 0 I_NxN, 1..24 I_16x16, 25 I_PCM
    int cabac_mb_type_i(int mbaddr, int base, bool islice) {
        int stb = base;
        if (islice) {
            const Mb* A = mb_at(mbaddr, -1, 0);
            const Mb* B = mb_at(mbaddr, 0, -1);
            int inc = (A && !A->i4) + (B && !B->i4);
            if (!dec(3 + inc)) return 0;
            stb = 5;
        } else if (!dec(base)) return 0;
        if (cab_.terminate()) return 25;
        int is = islice ? 1 : 0;
        int t = 1 + 12 * dec(stb + 1);
        if (dec(stb + 2)) t += 4 + 4 * dec(stb + 2 + is);
        t += 2 * dec(stb + 3 + is);
        t += dec(stb + 3 + 2 * is);
        return t;
    }
    // mb_type no espaco da fatia: I 0..25; P 0..4 (5.. intra); B 0..22 (23.. intra)
    int read_mb_type(int mbaddr) {
        if (!cabac_) { uint32_t v = bs_->ue(); return v > 60 ? -1 : static_cast<int>(v); }
        if (slice_type_ == 2) return cabac_mb_type_i(mbaddr, 3, true);
        if (slice_type_ == 0) {
            if (!dec(14)) { if (!dec(15)) return 3 * dec(16); return 2 - dec(17); }
            return 5 + cabac_mb_type_i(mbaddr, 17, false);
        }
        const Mb* A = mb_at(mbaddr, -1, 0);
        const Mb* B = mb_at(mbaddr, 0, -1);
        int inc = (A && !A->direct16) + (B && !B->direct16);
        if (!dec(27 + inc)) return 0;
        if (!dec(27 + 3)) return 1 + dec(27 + 5);
        int bits = dec(27 + 4) << 3;
        bits |= dec(27 + 5) << 2;
        bits |= dec(27 + 5) << 1;
        bits |= dec(27 + 5);
        if (bits < 8) return bits + 3;
        if (bits == 13) return 23 + cabac_mb_type_i(mbaddr, 32, false);
        if (bits == 14) return 11;
        if (bits == 15) return 22;
        bits = (bits << 1) | dec(27 + 5);
        return bits - 4;
    }
    int read_sub_type() {
        if (!cabac_) { uint32_t v = bs_->ue(); return v > 12 ? -1 : static_cast<int>(v); }
        if (slice_type_ == 0) {
            if (dec(21)) return 0;
            if (!dec(22)) return 1;
            return dec(23) ? 2 : 3;
        }
        if (!dec(36)) return 0;
        if (!dec(37)) return 1 + dec(39);
        int type = 3;
        if (dec(38)) {
            if (dec(39)) return 11 + dec(39);
            type += 4;
        }
        type += 2 * dec(39);
        type += dec(39);
        return type;
    }
    int read_t8(int mbaddr) {
        if (!cabac_) return static_cast<int>(bs_->u(1));
        const Mb* A = mb_at(mbaddr, -1, 0);
        const Mb* B = mb_at(mbaddr, 0, -1);
        return dec(399 + (A && A->t8) + (B && B->t8));
    }
    int read_intra_mode(int pred) {
        if (!cabac_) { if (bs_->bit()) return pred; int rem = static_cast<int>(bs_->u(3)); return rem < pred ? rem : rem + 1; }
        if (dec(68)) return pred;
        int rem = dec(69);
        rem |= dec(69) << 1;
        rem |= dec(69) << 2;
        return rem < pred ? rem : rem + 1;
    }
    int read_chroma_mode(int mbaddr) {
        if (!cabac_) { uint32_t v = bs_->ue(); return v > 3 ? -1 : static_cast<int>(v); }
        const Mb* A = mb_at(mbaddr, -1, 0);
        const Mb* B = mb_at(mbaddr, 0, -1);
        if (!dec(64 + (A && A->cmode != 0) + (B && B->cmode != 0))) return 0;
        if (!dec(64 + 3)) return 1;
        return dec(64 + 3) ? 3 : 2;
    }
    int read_cbp(int mbaddr, const Mb& m, bool intra_nxn) {
        if (!cabac_) {
            uint32_t code = bs_->ue();
            if (code > 47) return -1;
            return intra_nxn ? CBP_INTRA[code] : CBP_INTER[code];
        }
        const Mb* A = mb_at(mbaddr, -1, 0);
        const Mb* B = mb_at(mbaddr, 0, -1);
        // luma: condTermFlagN = 0 se o vizinho falta, e I_PCM ou tem o bit do 8x8 vizinho ligado
        auto cl = [](const Mb* n, int b8) { return n && !((n->cbp >> b8) & 1) ? 1 : 0; };
        int cbp = 0;
        cbp |= dec(73 + cl(A, 1) + 2 * cl(B, 2));
        cbp |= dec(73 + !(cbp & 1) + 2 * cl(B, 3)) << 1;
        cbp |= dec(73 + cl(A, 3) + 2 * !(cbp & 1)) << 2;
        cbp |= dec(73 + !(cbp & 4) + 2 * !(cbp & 2)) << 3;
        int ca = A ? (A->cbp >> 4) & 3 : 0, cb = B ? (B->cbp >> 4) & 3 : 0;
        if (dec(77 + (ca > 0) + 2 * (cb > 0))) cbp |= (1 + dec(77 + 4 + (ca == 2) + 2 * (cb == 2))) << 4;
        (void)m;
        return cbp;
    }
    // mb_qp_delta; -100 em erro
    int read_dqp() {
        if (!cabac_) { int v = bs_->se(); return (v < -26 || v > 25) ? -100 : v; }
        int ctx = last_dqp_ != 0 ? 1 : 0, val = 0;
        while (dec(60 + ctx)) {
            ctx = 2 + (ctx >> 1);
            if (++val > 102) return -100;
        }
        int v = (val & 1) ? (val + 1) >> 1 : -((val + 1) >> 1);
        return (v < -26 || v > 25) ? -100 : v;
    }
    // ref_idx de uma particao cujo canto superior esquerdo e o bloco (x, y) do cache
    struct MvCache;
    static constexpr int MVD_BAD = -2147483647 - 1;     // mvd invalido (fora da faixa)
    int read_ref(int X, int n, const MvCache& c, int x, int y);
    int read_mvd(int X, int comp, const MvCache& c, int x, int y, uint8_t& absv);

    // ---------------------------------------------------------------- residuo
    // nC (contexto do coeff_token do CAVLC) a partir dos vizinhos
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
    // Bloco residual CABAC (7.3.5.3.3 + 9.3). cbf_inc < 0: sem coded_block_flag (8x8 em 4:2:0).
    // coef[start + i] recebe o i-esimo coeficiente da varredura. Retorna quantos sao != 0 (ou -1).
    int residual_cabac(int cat, int cbf_inc, int16_t* coef, int start, int maxn) {
        static constexpr int CBF_OFF[5] = {0, 4, 8, 12, 16};
        static constexpr int SIG_OFF[5] = {0, 15, 29, 44, 47};
        static constexpr int ABS_OFF[5] = {0, 10, 20, 30, 39};
        if (cbf_inc >= 0 && !dec(85 + CBF_OFF[cat] + cbf_inc)) return 0;
        const int sig = cat == 5 ? 402 : 105 + SIG_OFF[cat];
        const int last = cat == 5 ? 417 : 166 + SIG_OFF[cat];
        const int absb = cat == 5 ? 426 : 227 + ABS_OFF[cat];
        int idx[64], n = 0;
        bool ended = false;
        for (int i = 0; i < maxn - 1; ++i) {
            int inc = cat == 5 ? cabac_tab::SIG_8x8[i] : cat == 3 ? (i < 2 ? i : 2) : i;
            if (dec(sig + inc)) {
                idx[n++] = i;
                int linc = cat == 5 ? cabac_tab::LAST_8x8[i] : cat == 3 ? (i < 2 ? i : 2) : i;
                if (dec(last + linc)) { ended = true; break; }
            }
        }
        if (!ended) idx[n++] = maxn - 1;
        int eq1 = 0, gt1 = 0;
        const int gmax = cat == 3 ? 3 : 4;
        for (int k = n - 1; k >= 0; --k) {
            int absv;
            if (!dec(absb + (gt1 ? 0 : (eq1 < 3 ? 1 + eq1 : 4)))) absv = 1;
            else {
                int ctx = absb + 5 + (gt1 < gmax ? gt1 : gmax);
                absv = 2;
                while (absv < 15 && dec(ctx)) ++absv;
                if (absv >= 15) {                           // sufixo Exp-Golomb de ordem 0 (bypass)
                    int j = 0;
                    while (cab_.bypass()) if (++j > 22) return -1;
                    int v = 1;
                    while (j-- > 0) v = 2 * v + cab_.bypass();
                    absv = v + 14;
                }
            }
            if (absv == 1) ++eq1; else ++gt1;
            if (absv > 32768) return -1;
            coef[start + idx[k]] = static_cast<int16_t>(cab_.bypass() ? -absv : absv);
        }
        return n;
    }

    // ---------------------------------------------------------------- escala
    static int clip16(int64_t v) { return static_cast<int>(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }
    // 4x4 (8.5.12.1): niveis em varredura -> raster escalado; DC fica de fora se skip_dc
    void deq4(const int16_t* zz, int list, int qp, int* out, bool skip_dc) const {
        const uint16_t* ls = ls4_[list][qp % 6];
        int qd = qp / 6;
        for (int k = skip_dc ? 1 : 0; k < 16; ++k) {
            int r = ZZ4[k], c = zz[k];
            if (!c) { out[r] = 0; continue; }
            int64_t v = static_cast<int64_t>(c) * ls[r];
            out[r] = clip16(qp >= 24 ? v * (1LL << (qd - 4)) : (v + (1LL << (3 - qd))) >> (4 - qd));
        }
    }
    void deq8(const int16_t* zz, int list, int qp, int* out) const {
        const uint16_t* ls = ls8_[list][qp % 6];
        int qd = qp / 6;
        for (int k = 0; k < 64; ++k) {
            int r = ZZ8[k], c = zz[k];
            if (!c) { out[r] = 0; continue; }
            int64_t v = static_cast<int64_t>(c) * ls[r];
            out[r] = clip16(qp >= 36 ? v * (1LL << (qd - 6)) : (v + (1LL << (5 - qd))) >> (6 - qd));
        }
    }
    // DC de luma do I_16x16 (8.5.10) com a matriz Intra Y
    void deq_luma_dc(const int16_t* coef, int qp, int* dc) const {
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
        int64_t ls = ls4_[0][qp % 6][0];
        int qd = qp / 6;
        for (int k = 0; k < 16; ++k) dc[k] = clip16(qp >= 36 ? f[k] * ls * (1LL << (qd - 6)) : (f[k] * ls + (1LL << (5 - qd))) >> (6 - qd));
    }
    // DC de croma 4:2:0 (8.5.11.2)
    void deq_chroma_dc(const int16_t* dcc, int list, int qpc, int* d0) const {
        int c0 = dcc[0], c1 = dcc[1], c2 = dcc[2], c3 = dcc[3];
        int f[4] = {c0 + c1 + c2 + c3, c0 - c1 + c2 - c3, c0 + c1 - c2 - c3, c0 - c1 - c2 + c3};
        int64_t ls = ls4_[list][qpc % 6][0];
        for (int k = 0; k < 4; ++k) d0[k] = clip16((f[k] * ls * (1LL << (qpc / 6))) >> 5);
    }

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
    // Predicao intra 8x8 (8.3.2) com a filtragem das amostras de referencia
    void pred8x8l(int mbaddr, int b8, int mode) {
        int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw, S = cur_.w;
        int bx = (b8 & 1) * 8, by = (b8 >> 1) * 8;
        uint8_t* dst = cur_.y + static_cast<size_t>(my * 16 + by) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16 + bx);
        const Mb* L = mb_at(mbaddr, -1, 0);
        const Mb* T = mb_at(mbaddr, 0, -1);
        bool left = bx > 0 || intra_avail(L);
        bool top = by > 0 || intra_avail(T);
        bool tl = b8 == 0 ? intra_avail(mb_at(mbaddr, -1, -1)) : b8 == 1 ? intra_avail(T) : b8 == 2 ? intra_avail(L) : true;
        bool tr = b8 == 0 ? intra_avail(T) : b8 == 1 ? intra_avail(mb_at(mbaddr, 1, -1)) : b8 == 2;
        int t[16], l[8], q = 128;
        for (int i = 0; i < 16; ++i) t[i] = 128;
        for (int i = 0; i < 8; ++i) l[i] = 128;
        if (top) {
            for (int i = 0; i < 8; ++i) t[i] = dst[-S + i];
            for (int i = 8; i < 16; ++i) t[i] = tr ? dst[-S + i] : t[7];
        }
        if (left) for (int i = 0; i < 8; ++i) l[i] = dst[i * S - 1];
        if (tl) q = dst[-S - 1];
        int ft[16], fl[8], fq = q;
        for (int i = 0; i < 16; ++i) ft[i] = t[i];
        for (int i = 0; i < 8; ++i) fl[i] = l[i];
        if (top) {
            ft[0] = tl ? (q + 2 * t[0] + t[1] + 2) >> 2 : (3 * t[0] + t[1] + 2) >> 2;
            for (int x = 1; x < 15; ++x) ft[x] = (t[x - 1] + 2 * t[x] + t[x + 1] + 2) >> 2;
            ft[15] = (t[14] + 3 * t[15] + 2) >> 2;
        }
        if (tl) {
            if (top && left) fq = (t[0] + 2 * q + l[0] + 2) >> 2;
            else if (top) fq = (3 * q + t[0] + 2) >> 2;
            else if (left) fq = (3 * q + l[0] + 2) >> 2;
        }
        if (left) {
            fl[0] = tl ? (q + 2 * l[0] + l[1] + 2) >> 2 : (3 * l[0] + l[1] + 2) >> 2;
            for (int y = 1; y < 7; ++y) fl[y] = (l[y - 1] + 2 * l[y] + l[y + 1] + 2) >> 2;
            fl[7] = (l[6] + 3 * l[7] + 2) >> 2;
        }
        auto T_ = [&](int i) { return i < 0 ? fq : ft[i]; };
        auto L_ = [&](int i) { return i < 0 ? fq : fl[i]; };
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                int v;
                switch (mode) {
                    case 0: v = ft[x]; break;
                    case 1: v = fl[y]; break;
                    case 2: {
                        int s = 0;
                        if (top && left) { for (int i = 0; i < 8; ++i) s += ft[i] + fl[i]; v = (s + 8) >> 4; }
                        else if (left) { for (int i = 0; i < 8; ++i) s += fl[i]; v = (s + 4) >> 3; }
                        else if (top) { for (int i = 0; i < 8; ++i) s += ft[i]; v = (s + 4) >> 3; }
                        else v = 128;
                        break;
                    }
                    case 3: v = (x == 7 && y == 7) ? (ft[14] + 3 * ft[15] + 2) >> 2 : (ft[x + y] + 2 * ft[x + y + 1] + ft[x + y + 2] + 2) >> 2; break;
                    case 4:
                        if (x > y) v = (T_(x - y - 2) + 2 * T_(x - y - 1) + T_(x - y) + 2) >> 2;
                        else if (x < y) v = (L_(y - x - 2) + 2 * L_(y - x - 1) + L_(y - x) + 2) >> 2;
                        else v = (T_(0) + 2 * fq + L_(0) + 2) >> 2;
                        break;
                    case 5: {
                        int z = 2 * x - y;
                        if (z >= 0 && (z & 1) == 0) v = (T_(x - (y >> 1) - 1) + T_(x - (y >> 1)) + 1) >> 1;
                        else if (z >= 0) v = (T_(x - (y >> 1) - 2) + 2 * T_(x - (y >> 1) - 1) + T_(x - (y >> 1)) + 2) >> 2;
                        else if (z == -1) v = (L_(0) + 2 * fq + T_(0) + 2) >> 2;
                        else v = (L_(y - 2 * x - 1) + 2 * L_(y - 2 * x - 2) + L_(y - 2 * x - 3) + 2) >> 2;
                        break;
                    }
                    case 6: {
                        int z = 2 * y - x;
                        if (z >= 0 && (z & 1) == 0) v = (L_(y - (x >> 1) - 1) + L_(y - (x >> 1)) + 1) >> 1;
                        else if (z >= 0) v = (L_(y - (x >> 1) - 2) + 2 * L_(y - (x >> 1) - 1) + L_(y - (x >> 1)) + 2) >> 2;
                        else if (z == -1) v = (L_(0) + 2 * fq + T_(0) + 2) >> 2;
                        else v = (T_(x - 2 * y - 1) + 2 * T_(x - 2 * y - 2) + T_(x - 2 * y - 3) + 2) >> 2;
                        break;
                    }
                    case 7: {
                        int i = x + (y >> 1);
                        v = (y & 1) == 0 ? (ft[i] + ft[i + 1] + 1) >> 1 : (ft[i] + 2 * ft[i + 1] + ft[i + 2] + 2) >> 2;
                        break;
                    }
                    default: {
                        int z = x + 2 * y, i = y + (x >> 1);
                        if (z > 13) v = fl[7];
                        else if (z == 13) v = (fl[6] + 3 * fl[7] + 2) >> 2;
                        else if ((z & 1) == 0) v = (fl[i] + fl[i + 1] + 1) >> 1;
                        else v = (fl[i] + 2 * fl[i + 1] + fl[i + 2] + 2) >> 2;
                        break;
                    }
                }
                dst[y * S + x] = static_cast<uint8_t>(v);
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
    // modo previsto de um bloco 4x4 (ou do canto de um 8x8) em (bx, by) (8.3.1.1 / 8.3.2.1)
    int pred_mode(int mbaddr, const Mb& m, int bx, int by) const {
        const Mb* na = bx > 0 ? &m : mb_at(mbaddr, -1, 0);
        const Mb* nb = by > 0 ? &m : mb_at(mbaddr, 0, -1);
        bool dcp = !na || !nb || (pps_cur_->constrained_intra && ((na != &m && !na->intra) || (nb != &m && !nb->intra)));
        if (dcp) return 2;
        int ma = na == &m ? m.mode[by * 4 + bx - 1] : (na->i4 ? na->mode[by * 4 + 3] : 2);
        int mbm = nb == &m ? m.mode[(by - 1) * 4 + bx] : (nb->i4 ? nb->mode[12 + bx] : 2);
        return ma < mbm ? ma : mbm;
    }

    // ---------------------------------------------------------------- inter
    // Cache de movimento 6x5 (linha -1 e coluna -1 vizinhas) em blocos 4x4, por lista.
    // ref: -2 indisponivel, -1 intra ou lista nao usada.
    struct MvCache {
        int8_t  ref[2][5][6];
        int16_t mv[2][5][6][2];
        uint8_t mvd[2][5][6][2];
        uint8_t direct[5][6];
    };
    void load_cache(int mbaddr, MvCache& c) {
        for (int l = 0; l < 2; ++l)
            for (int y = 0; y < 5; ++y)
                for (int x = 0; x < 6; ++x) { c.ref[l][y][x] = -2; c.mv[l][y][x][0] = c.mv[l][y][x][1] = 0; c.mvd[l][y][x][0] = c.mvd[l][y][x][1] = 0; }
        for (int y = 0; y < 5; ++y) for (int x = 0; x < 6; ++x) c.direct[y][x] = 0;
        auto put = [&](const Mb* m, int sx, int sy, int cx, int cy) {
            if (!m) return;
            int r = sy * 4 + sx, b8 = (sy / 2) * 2 + sx / 2;
            for (int l = 0; l < 2; ++l) {
                c.ref[l][cy][cx] = m->intra ? -1 : m->ref[l][b8];
                c.mv[l][cy][cx][0] = m->mv[l][r][0]; c.mv[l][cy][cx][1] = m->mv[l][r][1];
                c.mvd[l][cy][cx][0] = m->mvd[l][r][0]; c.mvd[l][cy][cx][1] = m->mvd[l][r][1];
            }
            c.direct[cy][cx] = (m->direct8 >> b8) & 1;
        };
        put(mb_at(mbaddr, -1, -1), 3, 3, 0, 0);
        const Mb* top = mb_at(mbaddr, 0, -1);
        for (int i = 0; i < 4; ++i) put(top, i, 3, 1 + i, 0);
        put(mb_at(mbaddr, 1, -1), 0, 3, 5, 0);
        const Mb* left = mb_at(mbaddr, -1, 0);
        for (int i = 0; i < 4; ++i) put(left, 3, i, 0, 1 + i);
    }
    // Predicao do vetor (8.4.1.3) da lista l para a particao (x, y, w) em blocos 4x4.
    static void mv_pred(const MvCache& c, int l, int x, int y, int w, int ref, int shape, int part, int& mvx, int& mvy) {
        int ax = x, ay = y + 1, bx = x + 1, by = y, cx = x + w + 1, cy = y;       // em coordenadas do cache (+1)
        int ra = c.ref[l][ay][ax], rb = c.ref[l][by][bx];
        int rc = cx < 6 ? c.ref[l][cy][cx] : -2;
        const int16_t* ma = c.mv[l][ay][ax];
        const int16_t* mbv = c.mv[l][by][bx];
        static const int16_t zero[2] = {0, 0};
        const int16_t* mc = cx < 6 ? c.mv[l][cy][cx] : zero;
        if (rc == -2) { rc = c.ref[l][y][x]; mc = c.mv[l][y][x]; }                  // C indisponivel: usa D
        if (rb == -2 && rc == -2 && ra != -2) { rb = ra; rc = ra; mbv = ma; mc = ma; }
        int na = ra < 0 ? -1 : ra, nb = rb < 0 ? -1 : rb, ncc = rc < 0 ? -1 : rc;
        if (ra < 0) ma = zero;
        if (rb < 0) mbv = zero;
        if (rc < 0) mc = zero;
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
    void set_part(MvCache& c, Mb& m, int l, int x, int y, int w, int h, int ref, int mvx, int mvy) {
        int32_t id = ref >= 0 && ref < nlist_[l] && list_[l][ref] ? list_[l][ref]->id : -1;
        if (ref < 0) { mvx = mvy = 0; }
        for (int yy = y; yy < y + h; ++yy)
            for (int xx = x; xx < x + w; ++xx) {
                c.ref[l][yy + 1][xx + 1] = static_cast<int8_t>(ref);
                c.mv[l][yy + 1][xx + 1][0] = static_cast<int16_t>(mvx); c.mv[l][yy + 1][xx + 1][1] = static_cast<int16_t>(mvy);
                m.mv[l][yy * 4 + xx][0] = static_cast<int16_t>(mvx); m.mv[l][yy * 4 + xx][1] = static_cast<int16_t>(mvy);
                m.ref[l][(yy / 2) * 2 + xx / 2] = static_cast<int8_t>(ref);
                m.refid[l][(yy / 2) * 2 + xx / 2] = id;
            }
    }
    void set_mvd(MvCache& c, Mb& m, int l, int x, int y, int w, int h, uint8_t ax, uint8_t ay) {
        for (int yy = y; yy < y + h; ++yy)
            for (int xx = x; xx < x + w; ++xx) {
                c.mvd[l][yy + 1][xx + 1][0] = ax; c.mvd[l][yy + 1][xx + 1][1] = ay;
                m.mvd[l][yy * 4 + xx][0] = ax; m.mvd[l][yy * 4 + xx][1] = ay;
            }
    }

    // Predicao direta (8.4.1.2) dos blocos 8x8 marcados em 'mask'
    struct Spatial { bool done; int ref[2]; int mv[2][2]; };
    void direct_spatial(int mbaddr, MvCache& c, Mb& m, int mask, Spatial& sp) {
        if (!sp.done) {
            sp.done = true;
            for (int l = 0; l < 2; ++l) {
                int ra = c.ref[l][1][0], rb = c.ref[l][0][1], rc = c.ref[l][0][5];
                if (rc == -2) rc = c.ref[l][0][0];
                auto minpos = [](int a, int b) { return (a >= 0 && b >= 0) ? (a < b ? a : b) : (a > b ? a : b); };
                sp.ref[l] = minpos(ra, minpos(rb, rc));
                if (sp.ref[l] < 0) sp.ref[l] = -1;
            }
            bool zero = sp.ref[0] < 0 && sp.ref[1] < 0;
            if (zero) sp.ref[0] = sp.ref[1] = 0;
            for (int l = 0; l < 2; ++l) {
                sp.mv[l][0] = sp.mv[l][1] = 0;
                if (!zero && sp.ref[l] >= 0) mv_pred(c, l, 0, 0, 4, sp.ref[l], 0, 0, sp.mv[l][0], sp.mv[l][1]);
            }
        }
        const Picture* col = list_[1][0];
        const MbMotion* cm = col && col->mot && col->mot_n == mbs_n_ ? &col->mot[mbaddr] : nullptr;
        bool col_short = col && !col->long_ref;
        bool inf = sps_cur_->direct_8x8_inference;
        for (int b8 = 0; b8 < 4; ++b8) {
            if (!((mask >> b8) & 1)) continue;
            int x8 = (b8 & 1) * 2, y8 = (b8 >> 1) * 2;
            for (int k = 0; k < 4; ++k) {
                int x = x8 + (k & 1), y = y8 + (k >> 1);
                int cb = inf ? ((b8 >> 1) * 3) * 4 + (b8 & 1) * 3 : y * 4 + x;   // bloco co-localizado
                bool colzero = false;
                if (cm && col_short) {
                    int r0 = cm->ref[0][b8], r1 = cm->ref[1][b8];
                    if (r0 == 0) colzero = iabs(cm->mv[0][cb][0]) <= 1 && iabs(cm->mv[0][cb][1]) <= 1;
                    else if (r0 < 0 && r1 == 0) colzero = iabs(cm->mv[1][cb][0]) <= 1 && iabs(cm->mv[1][cb][1]) <= 1;
                }
                for (int l = 0; l < 2; ++l) {
                    int r = sp.ref[l];
                    int mvx = sp.mv[l][0], mvy = sp.mv[l][1];
                    if (r < 0 || (r == 0 && colzero)) mvx = mvy = 0;
                    set_part(c, m, l, x, y, 1, 1, r, mvx, mvy);
                }
            }
        }
    }
    void direct_temporal(int mbaddr, MvCache& c, Mb& m, int mask) {
        const Picture* col = list_[1][0];
        const MbMotion* cm = col && col->mot && col->mot_n == mbs_n_ ? &col->mot[mbaddr] : nullptr;
        bool inf = sps_cur_->direct_8x8_inference;
        for (int b8 = 0; b8 < 4; ++b8) {
            if (!((mask >> b8) & 1)) continue;
            int x8 = (b8 & 1) * 2, y8 = (b8 >> 1) * 2;
            int r0 = 0, cl = 0;
            bool intra = !cm || (cm->ref[0][b8] < 0 && cm->ref[1][b8] < 0);
            if (!intra) {
                cl = cm->ref[0][b8] >= 0 ? 0 : 1;
                int32_t id = cm->refid[cl][b8];
                r0 = 0;
                for (int i = 0; i < nlist_[0]; ++i) if (list_[0][i] && list_[0][i]->id == id) { r0 = i; break; }
            }
            int f = dsf_[r0];
            for (int k = 0; k < 4; ++k) {
                int x = x8 + (k & 1), y = y8 + (k >> 1);
                int cb = inf ? ((b8 >> 1) * 3) * 4 + (b8 & 1) * 3 : y * 4 + x;
                int mcx = intra ? 0 : cm->mv[cl][cb][0], mcy = intra ? 0 : cm->mv[cl][cb][1];
                int m0x = (f * mcx + 128) >> 8, m0y = (f * mcy + 128) >> 8;
                set_part(c, m, 0, x, y, 1, 1, r0, m0x, m0y);
                set_part(c, m, 1, x, y, 1, 1, 0, m0x - mcx, m0y - mcy);
            }
        }
    }
    void direct(int mbaddr, MvCache& c, Mb& m, int mask, Spatial& sp) {
        m.direct8 = static_cast<uint8_t>(m.direct8 | mask);
        for (int b8 = 0; b8 < 4; ++b8)
            if ((mask >> b8) & 1)
                for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) c.direct[(b8 >> 1) * 2 + y + 1][(b8 & 1) * 2 + x + 1] = 1;
        if (direct_spatial_) direct_spatial(mbaddr, c, m, mask, sp);
        else direct_temporal(mbaddr, c, m, mask);
    }

    // Compensacao de movimento de um bloco (bx, by, bw, bh em 4x4) com os vetores ja definidos em m
    void mc_part(int mbaddr, const Mb& m, int bx, int by, int bw, int bh) {
        int mw = sps_cur_->mb_w;
        int x = (mbaddr % mw) * 16 + bx * 4, y = (mbaddr / mw) * 16 + by * 4, w = bw * 4, h = bh * 4;
        int b8 = (by / 2) * 2 + bx / 2, blk = by * 4 + bx;
        int r[2] = {m.ref[0][b8], m.ref[1][b8]};
        uint8_t py[2][256], pu[2][64], pv[2][64];
        bool use[2] = {false, false};
        for (int l = 0; l < 2; ++l) {
            if (r[l] < 0) continue;
            const Picture* rp = r[l] < nlist_[l] ? list_[l][r[l]] : nullptr;
            if (!rp || !rp->buf || rp->w != cur_.w || rp->h != cur_.h) { corrupt = true; continue; }   // referencia ausente ou de outro tamanho
            mc_luma(*rp, x, y, w, h, m.mv[l][blk][0], m.mv[l][blk][1], py[l], w);
            mc_chroma(*rp, x, y, w, h, m.mv[l][blk][0], m.mv[l][blk][1], pu[l], pv[l], w / 2);
            use[l] = true;
        }
        if (!use[0] && !use[1]) return;
        const size_t S = static_cast<size_t>(cur_.w), SC = S / 2;
        uint8_t* dy = cur_.y + static_cast<size_t>(y) * S + static_cast<size_t>(x);
        size_t oc = static_cast<size_t>(y / 2) * SC + static_cast<size_t>(x / 2);
        uint8_t* du = cur_.u + oc;
        uint8_t* dv = cur_.v + oc;
        const int cw = w / 2, ch = h / 2;
        if (use[0] && use[1]) {
            int lw0 = 1, lw1 = 1, lo = 0, cw0[2] = {1, 1}, cw1[2] = {1, 1}, co[2] = {0, 0}, ld = 0, cd = 0;
            bool weighted = wmode_ != 0;
            if (wmode_ == 1) {
                lw0 = lw_[0][r[0]]; lw1 = lw_[1][r[1]]; lo = (lo_[0][r[0]] + lo_[1][r[1]] + 1) >> 1; ld = luma_denom_; cd = chroma_denom_;
                for (int c2 = 0; c2 < 2; ++c2) { cw0[c2] = cw_[0][r[0]][c2]; cw1[c2] = cw_[1][r[1]][c2]; co[c2] = (co_[0][r[0]][c2] + co_[1][r[1]][c2] + 1) >> 1; }
            } else if (wmode_ == 2) {
                lw0 = implicit_w_[r[0]][r[1]]; lw1 = 64 - lw0; ld = cd = 5;
                cw0[0] = cw0[1] = lw0; cw1[0] = cw1[1] = lw1;
            }
            auto bi = [&](const uint8_t* a, const uint8_t* b2, uint8_t* d, size_t ds, int ww, int hh, int w0, int w1, int o, int den) {
                for (int j = 0; j < hh; ++j)
                    for (int i = 0; i < ww; ++i) {
                        int p0 = a[j * ww + i], p1 = b2[j * ww + i];
                        d[static_cast<size_t>(j) * ds + static_cast<size_t>(i)] = weighted ? clip1(((p0 * w0 + p1 * w1 + (1 << den)) >> (den + 1)) + o) : static_cast<uint8_t>((p0 + p1 + 1) >> 1);
                    }
            };
            bi(py[0], py[1], dy, S, w, h, lw0, lw1, lo, ld);
            bi(pu[0], pu[1], du, SC, cw, ch, cw0[0], cw1[0], co[0], cd);
            bi(pv[0], pv[1], dv, SC, cw, ch, cw0[1], cw1[1], co[1], cd);
            return;
        }
        int l = use[0] ? 0 : 1;
        bool explicit_w = wmode_ == 1;
        auto one = [&](const uint8_t* a, uint8_t* d, size_t ds, int ww, int hh, int wt, int o, int den) {
            for (int j = 0; j < hh; ++j)
                for (int i = 0; i < ww; ++i) {
                    int p = a[j * ww + i];
                    int v = !explicit_w ? p : den >= 1 ? ((p * wt + (1 << (den - 1))) >> den) + o : p * wt + o;
                    d[static_cast<size_t>(j) * ds + static_cast<size_t>(i)] = clip1(v);
                }
        };
        int rr = r[l];
        one(py[l], dy, S, w, h, explicit_w ? lw_[l][rr] : 1, explicit_w ? lo_[l][rr] : 0, luma_denom_);
        one(pu[l], du, SC, cw, ch, explicit_w ? cw_[l][rr][0] : 1, explicit_w ? co_[l][rr][0] : 0, chroma_denom_);
        one(pv[l], dv, SC, cw, ch, explicit_w ? cw_[l][rr][1] : 1, explicit_w ? co_[l][rr][1] : 0, chroma_denom_);
    }
    // Compensacao do macrobloco inteiro: junta blocos 4x4 com o mesmo movimento
    void mc_mb(int mbaddr, const Mb& m) {
        auto same = [&](int a, int b) {
            int a8 = (a / 8) * 2 + (a % 4) / 2, b8 = (b / 8) * 2 + (b % 4) / 2;
            for (int l = 0; l < 2; ++l) {
                if (m.ref[l][a8] != m.ref[l][b8]) return false;
                if (m.ref[l][a8] >= 0 && (m.mv[l][a][0] != m.mv[l][b][0] || m.mv[l][a][1] != m.mv[l][b][1])) return false;
            }
            return true;
        };
        bool all = true;
        for (int i = 1; i < 16 && all; ++i) all = same(0, i);
        if (all) { mc_part(mbaddr, m, 0, 0, 4, 4); return; }
        for (int b8 = 0; b8 < 4; ++b8) {
            int x = (b8 & 1) * 2, y = (b8 >> 1) * 2, r0 = y * 4 + x;
            if (same(r0, r0 + 1) && same(r0, r0 + 4) && same(r0, r0 + 5)) { mc_part(mbaddr, m, x, y, 2, 2); continue; }
            for (int k = 0; k < 4; ++k) mc_part(mbaddr, m, x + (k & 1), y + (k >> 1), 1, 1);
        }
    }

    // ---------------------------------------------------------------- macroblocos
    bool skipped_mb(int mbaddr) {
        Mb& m = mbs_[mbaddr];
        init_mb(m);
        set_qp(m);
        m.skip = 1;
        last_dqp_ = 0;
        MvCache c;
        load_cache(mbaddr, c);
        if (slice_type_ == 0) {                             // P_Skip (8.4.1.1)
            int mvx = 0, mvy = 0;
            bool a_ok = c.ref[0][1][0] != -2, b_ok = c.ref[0][0][1] != -2;
            bool zero = !a_ok || !b_ok || (c.ref[0][1][0] == 0 && c.mv[0][1][0][0] == 0 && c.mv[0][1][0][1] == 0) ||
                        (c.ref[0][0][1] == 0 && c.mv[0][0][1][0] == 0 && c.mv[0][0][1][1] == 0);
            if (!zero) mv_pred(c, 0, 0, 0, 4, 0, 0, 0, mvx, mvy);
            set_part(c, m, 0, 0, 0, 4, 4, 0, mvx, mvy);
        } else {                                            // B_Skip: direta no macrobloco todo
            m.direct16 = 1;
            Spatial sp{};
            direct(mbaddr, c, m, 15, sp);
        }
        mc_mb(mbaddr, m);
        m.avail = 1;
        return true;
    }
    // coded_block_flag: condTermFlagN de um bloco 4x4 de luma do vizinho n (bloco raster blk)
    int cbf_luma(const Mb* n, int blk, bool cur_intra) const {
        if (!n) return cur_intra ? 1 : 0;
        if (n->pcm) return 1;
        if (n->skip || !((n->cbp >> ((blk / 8) * 2 + (blk % 4) / 2)) & 1)) return 0;
        return n->nz[blk] != 0;
    }
    int cbf_chroma_ac(const Mb* n, int c, int blk, bool cur_intra) const {
        if (!n) return cur_intra ? 1 : 0;
        if (n->pcm) return 1;
        if (n->skip || ((n->cbp >> 4) & 3) != 2) return 0;
        return n->nzc[c][blk] != 0;
    }
    int cbf_chroma_dc(const Mb* n, int c, bool cur_intra) const {
        if (!n) return cur_intra ? 1 : 0;
        if (n->pcm) return 1;
        if (n->skip || ((n->cbp >> 4) & 3) == 0) return 0;
        return (n->cbf_dc >> (1 + c)) & 1;
    }
    int cbf_luma_dc(const Mb* n) const {
        if (!n) return 1;                                   // so ocorre em I_16x16 (intra)
        if (n->pcm) return 1;
        if (!n->i16) return 0;
        return n->cbf_dc & 1;
    }

    // Residuo do macrobloco (7.3.5.3): coeficientes em varredura, prontos para a reconstrucao
    struct Coefs {
        int16_t luma[256];                 // 4x4: bloco k em [k*16]; 8x8: bloco k em [k*64]
        int16_t dc[16];                    // DC do I_16x16
        int16_t cdc[2][4];
        int16_t cac[2][4][16];
    };
    bool parse_residual(int mbaddr, Mb& m, Coefs& co) {
        const bool intra = m.intra != 0;
        const Mb* A = mb_at(mbaddr, -1, 0);
        const Mb* B = mb_at(mbaddr, 0, -1);
        auto nb_luma = [&](int bx, int by, bool left) -> int {
            if (left) return bx > 0 ? cbf_luma(&m, by * 4 + bx - 1, intra) : cbf_luma(A, by * 4 + 3, intra);
            return by > 0 ? cbf_luma(&m, (by - 1) * 4 + bx, intra) : cbf_luma(B, 12 + bx, intra);
        };
        if (m.i16) {
            int tc;
            if (cabac_) tc = residual_cabac(0, cbf_luma_dc(A) + 2 * cbf_luma_dc(B), co.dc, 0, 16);
            else tc = residual(*bs_, nc_luma(mbaddr, 0, 0), 0, 16, co.dc);
            if (tc < 0) return fail("residuo DC invalido");
            if (tc > 0) m.cbf_dc |= 1;
        }
        for (int b8 = 0; b8 < 4; ++b8) {
            if (!((m.cbp >> b8) & 1)) continue;
            if (m.t8) {
                int16_t* d8 = co.luma + b8 * 64;
                int tot = 0;
                if (cabac_) {
                    tot = residual_cabac(5, -1, d8, 0, 64);
                    if (tot < 0) return fail("residuo 8x8 invalido");
                    for (int k = 0; k < 4; ++k) m.nz[BLK_Y[b8 * 4 + k] * 4 + BLK_X[b8 * 4 + k]] = static_cast<uint8_t>(tot);
                } else {
                    for (int k = 0; k < 4; ++k) {          // 4 blocos 4x4 intercalados (7.3.5.3.2)
                        int blk = b8 * 4 + k, bx = BLK_X[blk], by = BLK_Y[blk];
                        int16_t sub[16] = {};
                        int tc = residual(*bs_, nc_luma(mbaddr, bx, by), 0, 16, sub);
                        if (tc < 0) return fail("residuo 8x8 invalido");
                        m.nz[by * 4 + bx] = static_cast<uint8_t>(tc);
                        for (int i = 0; i < 16; ++i) d8[4 * i + k] = sub[i];
                        tot += tc;
                    }
                }
                if (tot) m.nzd = static_cast<uint16_t>(m.nzd | (0x33 << ((b8 >> 1) * 8 + (b8 & 1) * 2)));
                continue;
            }
            for (int k = 0; k < 4; ++k) {
                int blk = b8 * 4 + k, bx = BLK_X[blk], by = BLK_Y[blk];
                int16_t* d = co.luma + blk * 16;
                int tc;
                if (cabac_) tc = residual_cabac(m.i16 ? 1 : 2, nb_luma(bx, by, true) + 2 * nb_luma(bx, by, false), d, m.i16 ? 1 : 0, m.i16 ? 15 : 16);
                else tc = residual(*bs_, nc_luma(mbaddr, bx, by), m.i16 ? 1 : 0, m.i16 ? 15 : 16, d);
                if (tc < 0) return fail("residuo invalido");
                m.nz[by * 4 + bx] = static_cast<uint8_t>(tc);
                if (tc) m.nzd = static_cast<uint16_t>(m.nzd | (1 << (by * 4 + bx)));
            }
        }
        int ccbp = (m.cbp >> 4) & 3;
        if (ccbp) {
            for (int c = 0; c < 2; ++c) {
                int tc;
                if (cabac_) tc = residual_cabac(3, cbf_chroma_dc(A, c, intra) + 2 * cbf_chroma_dc(B, c, intra), co.cdc[c], 0, 4);
                else tc = residual(*bs_, -1, 0, 4, co.cdc[c]);
                if (tc < 0) return fail("residuo DC de croma invalido");
                if (tc > 0) m.cbf_dc |= static_cast<uint8_t>(2 << c);
            }
        }
        if (ccbp == 2) {
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 4; ++k) {
                    int bx = k % 2, by = k / 2, tc;
                    if (cabac_) {
                        int ia = bx > 0 ? cbf_chroma_ac(&m, c, k - 1, intra) : cbf_chroma_ac(A, c, by * 2 + 1, intra);
                        int ib = by > 0 ? cbf_chroma_ac(&m, c, k - 2, intra) : cbf_chroma_ac(B, c, 2 + bx, intra);
                        tc = residual_cabac(4, ia + 2 * ib, co.cac[c][k], 1, 15);
                    } else tc = residual(*bs_, nc_chroma(mbaddr, c, bx, by), 1, 15, co.cac[c][k]);
                    if (tc < 0) return fail("residuo AC de croma invalido");
                    m.nzc[c][k] = static_cast<uint8_t>(tc);
                }
        }
        return true;
    }
    // Residuo de luma (blocos 4x4 ou 8x8 com cbp) somado a predicao ja feita; nao usado no I_NxN.
    void add_luma(int mbaddr, const Mb& m, const Coefs& co, int list4, int list8) {
        int mw = sps_cur_->mb_w, x0 = (mbaddr % mw) * 16, y0 = (mbaddr / mw) * 16, S = cur_.w;
        for (int b8 = 0; b8 < 4; ++b8) {
            if (!((m.cbp >> b8) & 1)) continue;
            if (m.t8) {
                int d[64];
                deq8(co.luma + b8 * 64, list8, m.qp, d);
                idct8_add(d, cur_.y + static_cast<size_t>(y0 + (b8 >> 1) * 8) * static_cast<size_t>(S) + static_cast<size_t>(x0 + (b8 & 1) * 8), S);
                continue;
            }
            for (int k = 0; k < 4; ++k) {
                int blk = b8 * 4 + k, bx = BLK_X[blk], by = BLK_Y[blk];
                if (!m.nz[by * 4 + bx]) continue;
                int d[16];
                deq4(co.luma + blk * 16, list4, m.qp, d, false);
                idct4_add(d, cur_.y + static_cast<size_t>(y0 + by * 4) * static_cast<size_t>(S) + static_cast<size_t>(x0 + bx * 4), S);
            }
        }
    }
    void add_chroma(int mbaddr, const Mb& m, const Coefs& co) {
        int ccbp = (m.cbp >> 4) & 3;
        if (!ccbp) return;
        int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw, S = cur_.w / 2;
        for (int c = 0; c < 2; ++c) {
            int list = (m.intra ? 1 : 4) + c, qpc = c ? m.qpc2 : m.qpc;
            int d0[4];
            deq_chroma_dc(co.cdc[c], list, qpc, d0);
            uint8_t* base = (c ? cur_.v : cur_.u) + static_cast<size_t>(my * 8) * static_cast<size_t>(S) + static_cast<size_t>(mx * 8);
            for (int k = 0; k < 4; ++k) {
                int d[16] = {};
                if (ccbp == 2) deq4(co.cac[c][k], list, qpc, d, true);
                d[0] = d0[k];
                idct4_add(d, base + static_cast<size_t>((k / 2) * 4) * static_cast<size_t>(S) + static_cast<size_t>((k % 2) * 4), S);
            }
        }
    }

    bool macroblock(int mbaddr) {
        Mb& m = mbs_[mbaddr];
        init_mb(m);
        const int mw = sps_cur_->mb_w, mx = mbaddr % mw, my = mbaddr / mw;
        int mbt = read_mb_type(mbaddr);
        bool intra = slice_type_ == 2;
        if (slice_type_ == 0 && mbt >= 5) { intra = true; mbt -= 5; }
        if (slice_type_ == 1 && mbt >= 23) { intra = true; mbt -= 23; }
        if (mbt < 0 || (intra && mbt > 25) || (!intra && slice_type_ == 0 && mbt > 4) || (!intra && slice_type_ == 1 && mbt > 22)) return fail("mb_type invalido");
        if (intra && mbt == 25) {                          // I_PCM
            const uint8_t* src;
            size_t avail;
            if (cabac_) { size_t byte = (cab_.pos + 7) >> 3; src = cab_.d + (byte < cab_.n ? byte : cab_.n); avail = byte < cab_.n ? cab_.n - byte : 0; }
            else { while (bs_->pos & 7) bs_->bit(); size_t byte = bs_->pos >> 3; src = bs_->d + (byte < bs_->n ? byte : bs_->n); avail = byte < bs_->n ? bs_->n - byte : 0; }
            if (avail < 384) return fail("I_PCM truncado");
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x) cur_.y[static_cast<size_t>(my * 16 + y) * static_cast<size_t>(cur_.w) + static_cast<size_t>(mx * 16 + x)] = src[y * 16 + x];
            // (sem "(c ? v : u)[i] = ..." numa expressao so: o GCC com -fsanitize=undefined
            //  gera codigo errado para esse padrao; com variaveis separadas fica correto)
            const size_t cs = static_cast<size_t>(cur_.w / 2);
            for (int c = 0; c < 2; ++c) {
                uint8_t* plane = c ? cur_.v : cur_.u;
                for (int y = 0; y < 8; ++y)
                    for (int x = 0; x < 8; ++x) plane[static_cast<size_t>(my * 8 + y) * cs + static_cast<size_t>(mx * 8 + x)] = src[256 + c * 64 + y * 8 + x];
            }
            size_t after = static_cast<size_t>(src - (cabac_ ? cab_.d : bs_->d)) + 384;
            if (cabac_) cab_.start(cab_.d, cab_.n, after);
            else bs_->pos = after * 8;
            m.intra = 1; m.pcm = 1; m.cbp = 0x2F; m.cbf_dc = 7; m.nzd = 0xFFFF;
            for (int i = 0; i < 16; ++i) { m.nz[i] = 16; m.mode[i] = 2; }
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 4; ++i) m.nzc[c][i] = 16;
            m.qp = 0;
            m.qpc = QPC[clip3(0, 51, pps_cur_->chroma_qp_offset)];
            m.qpc2 = QPC[clip3(0, 51, pps_cur_->chroma_qp_offset2)];
            last_dqp_ = 0;
            m.avail = 1;
            return true;
        }
        Coefs co;
        memset(&co, 0, sizeof(co));
        if (intra) {
            m.intra = 1;
            int i16mode = -1;
            if (mbt == 0) {                                // I_NxN
                m.i4 = 1;
                if (pps_cur_->transform8x8) m.t8 = static_cast<uint8_t>(read_t8(mbaddr));
                if (m.t8) {
                    for (int b8 = 0; b8 < 4; ++b8) {
                        int bx = (b8 & 1) * 2, by = (b8 >> 1) * 2;
                        int mode = read_intra_mode(pred_mode(mbaddr, m, bx, by));
                        for (int k = 0; k < 4; ++k) m.mode[(by + (k >> 1)) * 4 + bx + (k & 1)] = static_cast<int8_t>(mode);
                    }
                } else {
                    for (int k = 0; k < 16; ++k) {
                        int bx = BLK_X[k], by = BLK_Y[k];
                        m.mode[by * 4 + bx] = static_cast<int8_t>(read_intra_mode(pred_mode(mbaddr, m, bx, by)));
                    }
                }
            } else {
                m.i16 = 1;
                i16mode = (mbt - 1) % 4;
                m.cbp = static_cast<uint8_t>((((mbt - 1) / 4) % 3) << 4 | (mbt >= 13 ? 15 : 0));
            }
            int cmode = read_chroma_mode(mbaddr);
            if (cmode < 0) return fail("modo de croma invalido");
            m.cmode = static_cast<uint8_t>(cmode);
            if (mbt == 0) {
                int cbp = read_cbp(mbaddr, m, true);
                if (cbp < 0) return fail("cbp invalido");
                m.cbp = static_cast<uint8_t>(cbp);
            }
            if (m.cbp || m.i16) {
                int dq = read_dqp();
                if (dq == -100) return fail("mb_qp_delta invalido");
                qp_ = (qp_ + dq + 52) % 52;
                last_dqp_ = dq;
            } else last_dqp_ = 0;
            set_qp(m);
            if (!parse_residual(mbaddr, m, co)) return false;
            if (cabac_ ? cab_.err : bs_->err) return fail("macrobloco truncado");
            // reconstrucao
            const int S = cur_.w;
            if (m.i16) {
                pred16x16(mbaddr, i16mode);
                int dc[16];
                deq_luma_dc(co.dc, m.qp, dc);
                for (int k = 0; k < 16; ++k) {
                    int bx = BLK_X[k], by = BLK_Y[k];
                    int d[16] = {};
                    if (m.cbp & 15) deq4(co.luma + k * 16, 0, m.qp, d, true);
                    d[0] = dc[by * 4 + bx];
                    idct4_add(d, cur_.y + static_cast<size_t>(my * 16 + by * 4) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16 + bx * 4), S);
                }
            } else if (m.t8) {
                for (int b8 = 0; b8 < 4; ++b8) {
                    int bx = (b8 & 1) * 2, by = (b8 >> 1) * 2;
                    pred8x8l(mbaddr, b8, m.mode[by * 4 + bx]);
                    if ((m.cbp >> b8) & 1) {
                        int d[64];
                        deq8(co.luma + b8 * 64, 0, m.qp, d);
                        idct8_add(d, cur_.y + static_cast<size_t>(my * 16 + by * 4) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16 + bx * 4), S);
                    }
                }
            } else {
                for (int k = 0; k < 16; ++k) {
                    int bx = BLK_X[k], by = BLK_Y[k];
                    pred4x4(mbaddr, k, m.mode[by * 4 + bx]);
                    if (m.nz[by * 4 + bx]) {
                        int d[16];
                        deq4(co.luma + k * 16, 0, m.qp, d, false);
                        idct4_add(d, cur_.y + static_cast<size_t>(my * 16 + by * 4) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16 + bx * 4), S);
                    }
                }
            }
            pred_chroma(mbaddr, cmode);
            add_chroma(mbaddr, m, co);
            if (m.cbp & 15) m.nzd = 0xFFFF;                 // intra: bS vem do tipo; mantem coerente
            m.avail = 1;
            return true;
        }
        // ---- inter (P e B)
        static constexpr uint8_t B_SHAPE[23] = {4, 0, 0, 0, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 3};
        static constexpr uint8_t B_PRED[23][2] = {{0, 0}, {1, 0}, {2, 0}, {3, 0}, {1, 1}, {1, 1}, {2, 2}, {2, 2}, {1, 2}, {1, 2}, {2, 1}, {2, 1},
                                                  {1, 3}, {1, 3}, {2, 3}, {2, 3}, {3, 1}, {3, 1}, {3, 2}, {3, 2}, {3, 3}, {3, 3}, {0, 0}};
        static constexpr uint8_t BSUB_PRED[13] = {0, 1, 2, 3, 1, 1, 2, 2, 3, 3, 1, 2, 3};
        static constexpr uint8_t BSUB_SHAPE[13] = {0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 3, 3, 3};
        MvCache c;
        load_cache(mbaddr, c);
        int shape;                                          // 0 16x16, 1 16x8, 2 8x16, 3 8x8, 4 direta 16x16
        int pred[4] = {0, 0, 0, 0};                         // por particao (ou sub-macrobloco): bit 0 L0, bit 1 L1
        int sub[4] = {0, 0, 0, 0};                          // forma do sub-macrobloco: 0 8x8, 1 8x4, 2 4x8, 3 4x4
        int dmask = 0;                                      // sub-macroblocos diretos
        bool ref0 = false;
        if (slice_type_ == 0) {
            shape = mbt == 0 ? 0 : mbt == 1 ? 1 : mbt == 2 ? 2 : 3;
            ref0 = mbt == 4;
            for (int i = 0; i < 4; ++i) pred[i] = 1;
        } else {
            shape = B_SHAPE[mbt];
            pred[0] = B_PRED[mbt][0]; pred[1] = B_PRED[mbt][1];
        }
        bool small = false;                                 // alguma sub-particao menor que 8x8
        if (shape == 3) {
            for (int i = 0; i < 4; ++i) {
                int s = read_sub_type();
                if (s < 0 || (slice_type_ == 0 && s > 3)) return fail("sub_mb_type invalido");
                if (slice_type_ == 0) { sub[i] = s; pred[i] = 1; }
                else if (s == 0) { dmask |= 1 << i; pred[i] = 0; }
                else { sub[i] = BSUB_SHAPE[s]; pred[i] = BSUB_PRED[s]; }
                if (sub[i] != 0 || (((dmask >> i) & 1) && !sps_cur_->direct_8x8_inference)) small = true;
            }
        }
        if (shape == 4) { m.direct16 = 1; dmask = 15; if (!sps_cur_->direct_8x8_inference) small = true; }
        const int nparts = shape == 0 ? 1 : (shape == 1 || shape == 2) ? 2 : shape == 3 ? 4 : 0;
        auto geom = [&](int p, int& x, int& y, int& w, int& h) {
            if (shape == 0) { x = 0; y = 0; w = 4; h = 4; }
            else if (shape == 1) { x = 0; y = p * 2; w = 4; h = 2; }
            else if (shape == 2) { x = p * 2; y = 0; w = 2; h = 4; }
            else { x = (p & 1) * 2; y = (p >> 1) * 2; w = 2; h = 2; }
        };
        // ref_idx (todas as particoes da lista 0, depois da lista 1)
        int refs[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};
        for (int i = 0; i < 4; ++i) if ((dmask >> i) & 1) for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) c.direct[(i >> 1) * 2 + y + 1][(i & 1) * 2 + x + 1] = 1;
        for (int l = 0; l < 2; ++l)
            for (int p = 0; p < nparts; ++p) {
                if (!((pred[p] >> l) & 1)) { refs[l][p] = -1; continue; }
                int x, y, w, h;
                geom(p, x, y, w, h);
                int r = 0;
                if (nlist_[l] > 1 && !ref0) {
                    r = read_ref(l, nlist_[l], c, x, y);
                    if (r < 0 || r >= nlist_[l]) return fail("ref_idx invalido");
                }
                refs[l][p] = r;
                // o contexto do CABAC das proximas particoes ve este indice
                for (int yy = y; yy < y + h; ++yy) for (int xx = x; xx < x + w; ++xx) c.ref[l][yy + 1][xx + 1] = static_cast<int8_t>(r);
            }
        // mvd (lista 0 de todas as particoes, depois lista 1)
        int mvd[2][4][4][2] = {};                           // [lista][particao][sub-particao][comp]
        for (int l = 0; l < 2; ++l)
            for (int p = 0; p < nparts; ++p) {
                if (!((pred[p] >> l) & 1)) continue;
                int x, y, w, h;
                geom(p, x, y, w, h);
                int np = shape == 3 ? (sub[p] == 0 ? 1 : sub[p] == 3 ? 4 : 2) : 1;
                for (int s = 0; s < np; ++s) {
                    int sx = x, sy = y, sw = w, sh = h;
                    if (shape == 3) {
                        if (sub[p] == 1) { sy = y + s; sh = 1; }
                        else if (sub[p] == 2) { sx = x + s; sw = 1; }
                        else if (sub[p] == 3) { sx = x + (s & 1); sy = y + (s >> 1); sw = sh = 1; }
                    }
                    uint8_t ax = 0, ay = 0;
                    mvd[l][p][s][0] = read_mvd(l, 0, c, sx, sy, ax);
                    mvd[l][p][s][1] = read_mvd(l, 1, c, sx, sy, ay);
                    if (mvd[l][p][s][0] == MVD_BAD || mvd[l][p][s][1] == MVD_BAD) return fail("mvd invalido");
                    set_mvd(c, m, l, sx, sy, sw, sh, ax, ay);
                }
            }
        // vetores: predicao + mvd, em ordem de particao (as diretas entram na sua vez)
        for (int l = 0; l < 2; ++l) for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) c.ref[l][y + 1][x + 1] = -2;
        Spatial sp{};
        if (shape == 4) direct(mbaddr, c, m, 15, sp);
        for (int p = 0; p < nparts; ++p) {
            if ((dmask >> p) & 1) { direct(mbaddr, c, m, 1 << p, sp); continue; }
            int x, y, w, h;
            geom(p, x, y, w, h);
            int np = shape == 3 ? (sub[p] == 0 ? 1 : sub[p] == 3 ? 4 : 2) : 1;
            for (int s = 0; s < np; ++s) {
                int sx = x, sy = y, sw = w, sh = h;
                if (shape == 3) {
                    if (sub[p] == 1) { sy = y + s; sh = 1; }
                    else if (sub[p] == 2) { sx = x + s; sw = 1; }
                    else if (sub[p] == 3) { sx = x + (s & 1); sy = y + (s >> 1); sw = sh = 1; }
                }
                for (int l = 0; l < 2; ++l) {
                    if (!((pred[p] >> l) & 1)) { set_part(c, m, l, sx, sy, sw, sh, -1, 0, 0); continue; }
                    int mvx = 0, mvy = 0;
                    mv_pred(c, l, sx, sy, sw, refs[l][p], shape == 1 || shape == 2 ? shape : 0, p, mvx, mvy);
                    mvx += mvd[l][p][s][0]; mvy += mvd[l][p][s][1];
                    if (mvx < -32768 || mvx > 32767 || mvy < -32768 || mvy > 32767) return fail("vetor fora da faixa");
                    set_part(c, m, l, sx, sy, sw, sh, refs[l][p], mvx, mvy);
                }
            }
        }
        // cbp, transform_size_8x8_flag, qp e residuo
        int cbp = read_cbp(mbaddr, m, false);
        if (cbp < 0) return fail("cbp invalido");
        m.cbp = static_cast<uint8_t>(cbp);
        if ((cbp & 15) && pps_cur_->transform8x8 && !small) m.t8 = static_cast<uint8_t>(read_t8(mbaddr));
        if (cbp) {
            int dq = read_dqp();
            if (dq == -100) return fail("mb_qp_delta invalido");
            qp_ = (qp_ + dq + 52) % 52;
            last_dqp_ = dq;
        } else last_dqp_ = 0;
        set_qp(m);
        if (!parse_residual(mbaddr, m, co)) return false;
        if (cabac_ ? cab_.err : bs_->err) return fail("macrobloco truncado");
        mc_mb(mbaddr, m);
        add_luma(mbaddr, m, co, 3, 1);
        add_chroma(mbaddr, m, co);
        m.avail = 1;
        return true;
    }

    // ---------------------------------------------------------------- desbloqueio
    void filter_edge(uint8_t* p, int step, int across, int n, int bS, int qpav, int fa, int fb, bool chroma) {
        int ia = clip3(0, 51, qpav + fa), ib = clip3(0, 51, qpav + fb);
        int alpha = ALPHA[ia], beta = BETA[ib];
        for (int k = 0; k < n; ++k) {
            uint8_t* q = p + k * step;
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
    // bS entre o bloco 4x4 pb de mp e qb de mq (8.7.2.1), com a comparacao de imagens e vetores
    // das duas listas (mesma regra do ffmpeg: pares diretos e cruzados)
    static int bs(const Mb& mp, int pb, const Mb& mq, int qb, bool mb_edge) {
        if (mp.intra || mq.intra) return mb_edge ? 4 : 3;
        if (((mp.nzd >> pb) & 1) || ((mq.nzd >> qb) & 1)) return 2;
        int p8 = (pb / 8) * 2 + (pb % 4) / 2, q8 = (qb / 8) * 2 + (qb % 4) / 2;
        int rp0 = mp.refid[0][p8], rp1 = mp.refid[1][p8], rq0 = mq.refid[0][q8], rq1 = mq.refid[1][q8];
        auto far = [](const int16_t* a, const int16_t* b) { return iabs(a[0] - b[0]) >= 4 || iabs(a[1] - b[1]) >= 4; };
        const int16_t* p0 = mp.mv[0][pb];
        const int16_t* p1 = mp.mv[1][pb];
        const int16_t* q0 = mq.mv[0][qb];
        const int16_t* q1 = mq.mv[1][qb];
        bool v = rp0 != rq0 || (rp0 != -1 && far(p0, q0));
        if (!v) v = rp1 != rq1 || far(p1, q1);
        if (!v) return 0;
        if (rp0 != rq1 || rp1 != rq0) return 1;
        return far(p0, q1) || far(p1, q0) ? 1 : 0;
    }
    void deblock_picture() {
        int mw = sps_cur_->mb_w, mh = sps_cur_->mb_h, S = cur_.w, SC = cur_.w / 2;
        for (int my = 0; my < mh; ++my)
            for (int mx = 0; mx < mw; ++mx) {
                const Mb& m = mbs_[my * mw + mx];
                if (!m.avail || m.dbk_idc == 1) continue;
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
                // luma: verticais, depois horizontais (com transformada 8x8, so as bordas 0 e 8)
                for (int e = 0; e < 4; ++e) {
                    if (m.t8 && (e & 1)) continue;
                    int qpav = e == 0 && left ? (left->qp + m.qp + 1) >> 1 : m.qp;
                    for (int r = 0; r < 4; ++r) if (bsv[e][r]) filter_edge(Y + static_cast<size_t>(r * 4) * static_cast<size_t>(S) + static_cast<size_t>(e * 4), S, 1, 4, bsv[e][r], qpav, m.dbk_a, m.dbk_b, false);
                }
                for (int e = 0; e < 4; ++e) {
                    if (m.t8 && (e & 1)) continue;
                    int qpav = e == 0 && top ? (top->qp + m.qp + 1) >> 1 : m.qp;
                    for (int r = 0; r < 4; ++r) if (bsh[e][r]) filter_edge(Y + static_cast<size_t>(e * 4) * static_cast<size_t>(S) + static_cast<size_t>(r * 4), 1, S, 4, bsh[e][r], qpav, m.dbk_a, m.dbk_b, false);
                }
                // croma: bordas 0 e 4 (bS da luma correspondente), QP de cada componente
                for (int c = 0; c < 2; ++c) {
                    uint8_t* C = c ? Vv : U;
                    int qpc = c ? m.qpc2 : m.qpc;
                    for (int e = 0; e < 2; ++e) {
                        int le = e * 2;
                        int qpav = e == 0 && left ? ((c ? left->qpc2 : left->qpc) + qpc + 1) >> 1 : qpc;
                        for (int r = 0; r < 4; ++r) if (bsv[le][r]) filter_edge(C + static_cast<size_t>(r * 2) * static_cast<size_t>(SC) + static_cast<size_t>(e * 4), SC, 1, 2, bsv[le][r], qpav, m.dbk_a, m.dbk_b, true);
                    }
                    for (int e = 0; e < 2; ++e) {
                        int le = e * 2;
                        int qpav = e == 0 && top ? ((c ? top->qpc2 : top->qpc) + qpc + 1) >> 1 : qpc;
                        for (int r = 0; r < 4; ++r) if (bsh[le][r]) filter_edge(C + static_cast<size_t>(e * 4) * static_cast<size_t>(SC) + static_cast<size_t>(r * 2), 1, SC, 2, bsh[le][r], qpav, m.dbk_a, m.dbk_b, true);
                    }
                }
            }
    }
};

// ref_idx (CAVLC te(v) / CABAC 9.3.3.1.1.6). Particao com canto (x, y) no macrobloco.
inline int Decoder::read_ref(int X, int n, const MvCache& c, int x, int y) {
    if (!cabac_) {
        if (n == 2) return bs_->bit() ? 0 : 1;
        uint32_t v = bs_->ue();
        return v > 31 ? -1 : static_cast<int>(v);
    }
    auto cond = [&](int cy, int cx) {
        int r = c.ref[X][cy][cx];
        if (r <= 0) return 0;
        return slice_type_ == 1 && c.direct[cy][cx] ? 0 : 1;
    };
    int ctx = cond(y + 1, x) + 2 * cond(y, x + 1);
    int r = 0;
    while (dec(54 + ctx)) {
        ++r;
        ctx = (ctx >> 2) + 4;
        if (r >= 32) return -1;
    }
    return r;
}
// mvd (CAVLC se(v) / CABAC UEG3 com sinal, 9.3.3.1.1.7). absv recebe |mvd| limitado a 70.
inline int Decoder::read_mvd(int X, int comp, const MvCache& c, int x, int y, uint8_t& absv) {
    if (!cabac_) {
        int v = bs_->se();
        int a = iabs(v);
        absv = static_cast<uint8_t>(a > 70 ? 70 : a);
        return (v < -32768 || v > 32767) ? MVD_BAD : v;
    }
    int amvd = c.mvd[X][y + 1][x][comp] + c.mvd[X][y][x + 1][comp];
    int base = comp ? 47 : 40;
    if (!dec(base + (amvd > 2) + (amvd > 32))) { absv = 0; return 0; }
    int mvd = 1, ctx = base + 3;
    while (mvd < 9 && dec(ctx)) { if (mvd < 4) ++ctx; ++mvd; }
    if (mvd >= 9) {
        int k = 3;
        while (cab_.bypass()) { mvd += 1 << k; if (++k > 24) return MVD_BAD; }
        while (k-- > 0) mvd += cab_.bypass() << k;
    }
    absv = static_cast<uint8_t>(mvd > 70 ? 70 : mvd);
    if (mvd > 32768) return MVD_BAD;
    return cab_.bypass() ? -mvd : mvd;
}

} // namespace h264

