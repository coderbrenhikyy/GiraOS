// GiraOS Elite v2.1 — Benchmarks de desempenho (módulo desempenho-estresse).
// Código freestanding: só <cstdint>/<cstddef>/<cstring>, sem std::,
// sem alocação. O relógio é injetado pelo harness (host) via ponteiro
// de função, para o mesmo código medir no host_sim e no boot real.
// Honestidade: o upscaler aqui é cúbico (Catmull-Rom), NÃO Lanczos-3 —
// o Lanczos-3 com IBP já existe no módulo editores (upscale2.hpp) e é
// medido lá; aqui medimos o custo relativo cúbico vs. bilinear, que é
// o que decide se o MINIMO aguenta o pipeline de foto.
#pragma once
#include "../include/types.hpp"  // [INTEGRACAO-M3/fusao] ver perf_profiler.hpp; memcpy e o do kernel (types.hpp)
#include "../arch/hash_accel.hpp"  // [FASE2-R2 dedup Nota 7] CRC-32/IEEE canonico

namespace perf {

using RelogioNs = uint64_t (*)();  // nanossegundos monotônicos

struct Medida {
    double media_ns = 0;   // média por repetição
    double min_ns = 0;
    double max_ns = 0;
    uint64_t bytes = 0;    // bytes processados por repetição
    double gb_s() const {
        return media_ns > 0 ? (double)bytes / media_ns : 0.0;  // B/ns = GB/s
    }
};

// memcpy em blocos: mede o custo de copiar n bytes, reps vezes.
// Retorna a média; min/max mostram a variância (host compartilhado).
inline Medida bench_memcpy(uint8_t* dst, const uint8_t* src, size_t n,
                           int reps, RelogioNs agora) {
    Medida m{};
    m.bytes = (uint64_t)n;
    double soma = 0;
    m.min_ns = 1e18;
    m.max_ns = 0;
    for (int r = 0; r < reps; ++r) {
        uint64_t t0 = agora();
        memcpy(dst, src, n);
        uint64_t t1 = agora();
        double d = (double)(t1 - t0);
        soma += d;
        if (d < m.min_ns) m.min_ns = d;
        if (d > m.max_ns) m.max_ns = d;
    }
    m.media_ns = soma / reps;
    return m;
}

// Cópia em blocos de `bloco` bytes (tamanho derivado da L2 — ver
// bloco_copia_bytes()). Em CPU com prefetch, bloco errado custa até
// 2x; o teste prova o tamanho certo por perfil, não o afirma.
inline Medida bench_copia_blocos(uint8_t* dst, const uint8_t* src, size_t n,
                                 size_t bloco, int reps, RelogioNs agora) {
    Medida m{};
    m.bytes = (uint64_t)n;
    double soma = 0;
    m.min_ns = 1e18;
    m.max_ns = 0;
    for (int r = 0; r < reps; ++r) {
        uint64_t t0 = agora();
        size_t off = 0;
        while (off < n) {
            size_t c = n - off < bloco ? n - off : bloco;
            memcpy(dst + off, src + off, c);
            off += c;
        }
        uint64_t t1 = agora();
        double d = (double)(t1 - t0);
        soma += d;
        if (d < m.min_ns) m.min_ns = d;
        if (d > m.max_ns) m.max_ns = d;
    }
    m.media_ns = soma / reps;
    return m;
}

// ---------------------------------------------------------- compositor
// present_linear: varre o quadro inteiro (w*h pixels).
// present_dirty_tiles: só os ladrilhos (tile_w x tile_h) tocados por
// pelo menos um retângulo sujo. Devolve pixels tocados; o harness mede
// o tempo de cada caminho. O módulo gpu já provou que o ganho está em
// não varrer — aqui medimos o mesmo em 3 resoluções e 3 perfis.
struct Retangulo {
    uint32_t x0, y0, x1, y1;  // [x0,x1) x [y0,y1)
};

inline uint64_t present_linear_pixels(uint32_t w, uint32_t h) {
    return (uint64_t)w * h;
}

inline uint64_t present_dirty_tiles_pixels(uint32_t w, uint32_t h,
                                           uint32_t tile_w, uint32_t tile_h,
                                           const Retangulo* rects, size_t n) {
    uint32_t tiles_x = (w + tile_w - 1) / tile_w;
    uint32_t tiles_y = (h + tile_h - 1) / tile_h;
    // Mapa de ladrilhos sujos: no máximo 4096 ladrilhos (limite do
    // módulo gpu — telas maiores que isso recusam o caminho rápido).
    if (tiles_x * tiles_y > 4096) return present_linear_pixels(w, h);
    uint64_t tocados = 0;
    for (uint32_t ty = 0; ty < tiles_y; ++ty) {
        for (uint32_t tx = 0; tx < tiles_x; ++tx) {
            uint32_t x0 = tx * tile_w, y0 = ty * tile_h;
            uint32_t x1 = x0 + tile_w < w ? x0 + tile_w : w;
            uint32_t y1 = y0 + tile_h < h ? y0 + tile_h : h;
            bool sujo = false;
            for (size_t i = 0; i < n && !sujo; ++i) {
                if (rects[i].x0 < x1 && rects[i].x1 > x0 &&
                    rects[i].y0 < y1 && rects[i].y1 > y0)
                    sujo = true;
            }
            if (sujo) tocados += (uint64_t)(x1 - x0) * (y1 - y0);
        }
    }
    return tocados;
}

// Escreve um quadro de teste (gradiente + ruído determinístico) no
// framebuffer, para o benchmark de present não medir buffer zerado
// (que o compilador pode otimizar para memset).
inline void encher_quadro(uint32_t* fb, uint32_t w, uint32_t h) {
    uint32_t s = 0x1234567u;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            s = s * 1664525u + 1013904223u;
            fb[(size_t)y * w + x] = (x * 257u) ^ (y * 511u) ^ (s >> 8);
        }
    }
}

// ------------------------------------------------------------- upscaler
// Bilinear 2x (referência) e cúbico Catmull-Rom 2x, em tons de cinza.
// Uma iteração IBP (retroprojeção): reduz a saída 2x (média 2x2),
// compara com a entrada e soma o erro ao resultado.
inline uint8_t amostra(const uint8_t* img, int w, int h, int x, int y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= w) x = w - 1;
    if (y >= h) y = h - 1;
    return img[(size_t)y * (size_t)w + (size_t)x];
}

inline void upscale_bilinear2(const uint8_t* src, int w, int h,
                              uint8_t* dst) {
    for (int y = 0; y < h * 2; ++y) {
        for (int x = 0; x < w * 2; ++x) {
            int sx = x / 2, sy = y / 2;
            int fx = (x % 2) * 128, fy = (y % 2) * 128;
            int a = amostra(src, w, h, sx, sy);
            int b = amostra(src, w, h, sx + 1, sy);
            int c = amostra(src, w, h, sx, sy + 1);
            int d = amostra(src, w, h, sx + 1, sy + 1);
            int v = ((a * (256 - fx) + b * fx) * (256 - fy) +
                     (c * (256 - fx) + d * fx) * fy) >> 16;
            dst[(size_t)y * (size_t)(w * 2) + (size_t)x] = (uint8_t)v;
        }
    }
}

inline void upscale_cubico2(const uint8_t* src, int w, int h, uint8_t* dst) {
    // Catmull-Rom separável, em inteiros (pesos /256). O kernel é
    // [-1, 9, 9, -1]/16 no ponto médio — exato para o caso 2x.
    for (int y = 0; y < h * 2; ++y) {
        for (int x = 0; x < w * 2; ++x) {
            int sx = x / 2, sy = y / 2;
            int px = x % 2, py = y % 2;
            int v;
            if (px == 0 && py == 0) {
                v = amostra(src, w, h, sx, sy);
            } else if (px == 1 && py == 0) {
                int a = amostra(src, w, h, sx - 1, sy);
                int b = amostra(src, w, h, sx, sy);
                int c = amostra(src, w, h, sx + 1, sy);
                int d = amostra(src, w, h, sx + 2, sy);
                v = (-a + 9 * b + 9 * c - d + 8) / 16;
            } else if (px == 0 && py == 1) {
                int a = amostra(src, w, h, sx, sy - 1);
                int b = amostra(src, w, h, sx, sy);
                int c = amostra(src, w, h, sx, sy + 1);
                int d = amostra(src, w, h, sx, sy + 2);
                v = (-a + 9 * b + 9 * c - d + 8) / 16;
            } else {
                // Média dos dois eixos (aproximação separável documentada).
                int a = amostra(src, w, h, sx - 1, sy);
                int b = amostra(src, w, h, sx, sy);
                int c = amostra(src, w, h, sx + 1, sy);
                int d = amostra(src, w, h, sx + 2, sy);
                int hx = (-a + 9 * b + 9 * c - d + 8) / 16;
                a = amostra(src, w, h, sx, sy - 1);
                b = amostra(src, w, h, sx, sy);
                c = amostra(src, w, h, sx, sy + 1);
                d = amostra(src, w, h, sx, sy + 2);
                int hy = (-a + 9 * b + 9 * c - d + 8) / 16;
                v = (hx + hy) / 2;
            }
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            dst[(size_t)y * (size_t)(w * 2) + (size_t)x] = (uint8_t)v;
        }
    }
}

// MSE entre duas imagens (o harness converte para PSNR com log10).
inline double mse(const uint8_t* a, const uint8_t* b, size_t n) {
    double soma = 0;
    for (size_t i = 0; i < n; ++i) {
        double d = (double)a[i] - (double)b[i];
        soma += d * d;
    }
    return n ? soma / (double)n : 0.0;
}

// ------------------------------------------------------------------ ACES
// Aproximação de Narkowicz (polinômio, sem trig): a mesma do módulo
// editores. Entrada linear [0, ~16], saída [0,1].
inline float aces_fit(float x) {
    if (x < 0) x = 0;
    float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
    return (x * (a * x + b)) / (x * (c * x + d) + e);
}

inline void bench_aces(float* px, size_t n) {
    for (size_t i = 0; i < n; ++i) px[i] = aces_fit(px[i]);
}

// --------------------------------------------------------------- hash
inline uint64_t fnv1a(const uint8_t* p, size_t n, uint64_t h) {
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

// [FASE2-R2 dedup Nota 7] Tabela e rotina delegam ao CRC-32/IEEE canonico
// (`arch/hash_accel.hpp`, tabelas constexpr). `crc32()` continua o
// algoritmo escalar byte-a-byte por tabela — o numero de continuidade
// "IEEE escalar (tabela, v2.1)" dos benchmarks; `t` e mantido por
// compatibilidade de API e preenchido a partir da tabela canonica.
inline void crc32_tabela(uint32_t t[256]) {
    for (uint32_t i = 0; i < 256; ++i) t[i] = hashaccel::IEEE_TABLES.t[0][i];
}

inline uint32_t crc32(const uint8_t* p, size_t n, const uint32_t t[256]) {
    (void)t;
    return hashaccel::crc32_ieee_byte_update(0, p, n);
}

}  // namespace perf
