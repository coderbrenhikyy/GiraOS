#pragma once
// GiraOS Elite v1.11: pos-processamento de exibicao (Luz Noturna, filtros de cor e lupa).
//
// Atua so na copia para a tela: o backbuffer continua com as cores reais, entao capturas de
// tela, testes de pixel e o redesenho parcial nao mudam. Tudo em inteiros (Q8), sem float.
//
//  * Luz noturna: fator por canal interpolado na curva do corpo negro (Tanner Helland,
//    normalizada para 6500 K = branco). Intensidade s em [0,100] -> T = 6500 - 38 s (2700 K em 100).
//  * Filtros: tons de cinza (luma Rec. 709), cores invertidas, alto contraste (ganho 1,5 em
//    torno de 128) e correcao para deuteranopia (daltonizacao: erro da simulacao redistribuido).
//  * Lupa: amostragem por vizinho mais proximo com passo Q16 e origem que segue o ponteiro.
#include "../include/types.hpp"

namespace dfx {

enum Filter : uint8_t { NONE = 0, GRAY = 1, INVERT = 2, CONTRAST = 3, DEUTAN = 4, FILTER_COUNT = 5 };

inline const char* filter_name(uint8_t f) {
    switch (f) {
        case GRAY: return "Tons de cinza";
        case INVERT: return "Cores invertidas";
        case CONTRAST: return "Alto contraste";
        case DEUTAN: return "Correção vermelho/verde";
        default: return "Nenhum";
    }
}

inline int32_t clamp255(int32_t v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

// Temperatura de cor alvo em kelvin para a intensidade s (0..100).
inline int32_t night_kelvin(uint8_t s) { return 6500 - 38 * static_cast<int32_t>(s > 100 ? 100 : s); }

// Fatores Q8 (256 = 1,0) dos canais verde e azul na temperatura t (2700..6500 K).
// Pontos de Tanner Helland normalizados por 6500 K (255,254,250):
//   6500 K (1, 1, 1) . 5500 K (1, .929, .896) . 4500 K (1, .862, .744) . 3500 K (1, .772, .548) . 2700 K (1, .665, .348)
inline void night_gains(int32_t t, int32_t& g, int32_t& b) {
    static const int32_t K[5] = {2700, 3500, 4500, 5500, 6500};
    static const int32_t G[5] = {170, 198, 221, 238, 256};
    static const int32_t B[5] = {89, 140, 190, 229, 256};
    if (t <= K[0]) { g = G[0]; b = B[0]; return; }
    if (t >= K[4]) { g = G[4]; b = B[4]; return; }
    int i = 0;
    while (t > K[i + 1]) ++i;
    int32_t span = K[i + 1] - K[i], d = t - K[i];
    g = G[i] + (G[i + 1] - G[i]) * d / span;
    b = B[i] + (B[i + 1] - B[i]) * d / span;
}

class Processor {
public:
    // Reconstroi as tabelas. Retorna true se algo mudou (o chamador invalida a copia da tela).
    bool configure(uint8_t night, uint8_t filter) {
        if (night > 100) night = 100;
        if (filter >= FILTER_COUNT) filter = NONE;
        bool changed = night != night_ || filter != filter_ || !built_;
        night_ = night; filter_ = filter; built_ = true;
        int32_t gg = 256, gb = 256;
        if (night_) night_gains(night_kelvin(night_), gg, gb);
        for (int32_t x = 0; x < 256; ++x) {
            int32_t v = x;
            if (filter_ == INVERT) v = 255 - x;
            else if (filter_ == CONTRAST) v = clamp255(((x - 128) * 3) / 2 + 128);
            lut_r_[x] = static_cast<uint8_t>(v);
            lut_g_[x] = static_cast<uint8_t>((v * gg + 128) >> 8);
            lut_b_[x] = static_cast<uint8_t>((v * gb + 128) >> 8);
        }
        return changed;
    }
    bool color_active() const { return night_ != 0 || filter_ != NONE; }
    uint8_t night() const { return night_; }
    uint8_t filter() const { return filter_; }

    uint32_t apply(uint32_t v) const {
        int32_t r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
        if (filter_ == GRAY) {
            int32_t y = (54 * r + 183 * g + 19 * b + 128) >> 8;   // Rec. 709: 0,2126 / 0,7152 / 0,0722
            r = g = b = y;
        } else if (filter_ == DEUTAN) {
            // simulacao deuteranope (aprox. RGB): [.625 .375 0; .7 .3 0; 0 .3 .7]
            int32_t sr = (160 * r + 96 * g) >> 8, sg = (179 * r + 77 * g) >> 8, sb = (77 * g + 179 * b) >> 8;
            int32_t er = r - sr, eg = g - sg, eb = b - sb;
            // correcao: [0 0 0; .7 1 0; .7 0 1] * erro
            int32_t ng = g + ((179 * er) >> 8) + eg, nb = b + ((179 * er) >> 8) + eb;
            g = clamp255(ng); b = clamp255(nb);
        }
        return 0xFF000000u | (static_cast<uint32_t>(lut_r_[r]) << 16) | (static_cast<uint32_t>(lut_g_[g]) << 8) | lut_b_[b];
    }
    void apply_row(const uint32_t* src, uint32_t* dst, uint32_t n) const {
        for (uint32_t i = 0; i < n; ++i) dst[i] = apply(src[i]);
    }

private:
    uint8_t lut_r_[256]{}, lut_g_[256]{}, lut_b_[256]{};
    uint8_t night_ = 0, filter_ = NONE;
    bool    built_ = false;
};

// Lupa: zoom z em Q8 (256 = 1x .. 1024 = 4x). O ponto sob o ponteiro (cx, cy) fica fixo na tela:
//   origem = c - c / z  =>  tela(c) = origem + c / z = c.
// v1.12: interpolacao bilinear em inteiros. fx, fy em [0, 256): peso do vizinho da direita/de baixo.
// Canais R e B andam juntos na mascara 0x00FF00FF (cada um cabe em 16 bits sem transbordar:
// 255 * 256 = 65280 < 65536), G sozinho em 0x0000FF00.
inline uint32_t lerp_px(uint32_t a, uint32_t b, uint32_t f) {
    uint32_t nf = 256 - f;
    uint32_t rb = (((a & 0x00FF00FFu) * nf + (b & 0x00FF00FFu) * f) >> 8) & 0x00FF00FFu;
    uint32_t g  = (((a & 0x0000FF00u) * nf + (b & 0x0000FF00u) * f) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb | g;
}
inline uint32_t bilinear(uint32_t p00, uint32_t p10, uint32_t p01, uint32_t p11, uint32_t fx, uint32_t fy) {
    return lerp_px(lerp_px(p00, p10, fx), lerp_px(p01, p11, fx), fy);
}

struct Zoom {
    int32_t q8 = 256;
    bool active() const { return q8 > 256; }
    static int32_t origin(int32_t c, int32_t extent, int32_t q8) {
        int32_t view = static_cast<int32_t>((static_cast<int64_t>(extent) << 8) / q8);   // largura visivel na fonte
        int32_t o = c - static_cast<int32_t>((static_cast<int64_t>(c) << 8) / q8);
        if (o < 0) o = 0;
        if (o > extent - view) o = extent - view;
        return o;
    }
};

}  // namespace dfx

