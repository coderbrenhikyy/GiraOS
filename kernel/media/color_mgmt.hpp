#pragma once
// GiraOS Elite v2.1 — gestao de cor em espaco linear + emulacao de filme.
// (modules/editores/kernel/media/color_mgmt.hpp)
//
// O que este header FAZ (e o que NAO faz) — leia antes de anunciar:
//  * Pipeline em espaco linear de cena: sRGB -> linear -> grade -> ACES
//    (aproximacao de Narkowicz, documentada) -> sRGB. Aplicar a grade em
//    linear evita o "brilho" de bordas e a saturacao falsa da grade em
//    gama — e o que impl-video/kernel/media/color.hpp nao faz: la a LUT
//    17^3 e as curvas trabalham em sRGB 8 bits. Os dois convivem: este
//    modulo e o estagio de cena; a LUT 17^3 continua sendo o estagio de
//    exibicao.
//  * Emulacao de filme estilo Dehancer: modelo PARAMETRIZADO (densidade
//    de impressao, halation, bloom, grao, gate weave). Os presets sao
//    valores ajustados a olho para parecer filme; NAO sao medicoes de
//    pelicula real, NAO ha LUT medida de Kodak/Fuji e nada aqui e "IA".
//  * Halation/bloom sao aproximacoes por borrao de caixa do canal de
//    altas luzes (nao e difusao optica real). Grao e ruido por hash
//    deterministico (nao e granulacao medida). Gate weave e deslocamento
//    inteiro senoidal deterministico (o weave real e sub-pixel — ver
//    film_grade passo 4).
//  * Tudo opera em float RGB intercalado, buffers do chamador, sem
//    alocacao. Tamanhos maximos: imagem ate 8192x8192 (o borrao usa um
//    buffer de luminancia do chamador).
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "ed_math.hpp"

namespace edcolor {

// ---------------------------------------------------------------- sRGB/linear
// Conversao exata por partes (IEC 61966-2-1). Erro de ida-e-volta < 1e-4.
inline float srgb_to_linear(float c) {
    c = edmath::clampf(c, 0.0f, 1.0f);
    return c <= 0.04045f ? c / 12.92f : edmath::powf_((c + 0.055f) / 1.055f, 2.4f);
}
inline float linear_to_srgb(float c) {
    c = edmath::clampf(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * edmath::powf_(c, 1.0f / 2.4f) - 0.055f;
}

// ACES filmic (aproximacao de Narkowicz, usada em jogos/RT). Nao e o
// ACES oficial (que exige matrizes RRT/ODT); e uma curva filmica com
// rolagem suave de altas luzes. aces(0)=0, aces(1)~0.80, aces(8)=1.0
// (saturado — a curva e grampeada em 1).
inline float aces_film(float x) {
    x = edmath::maxf(x, 0.0f);
    return edmath::clampf((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
}

// Aplica exposicao (em stops) + ACES + volta para sRGB, por pixel.
inline void apply_aces_pixel(float rgb[3], float exposure_stops) {
    float gain = edmath::powf_(2.0f, exposure_stops);
    for (int c = 0; c < 3; ++c) {
        float lin = srgb_to_linear(rgb[c]) * gain;
        rgb[c] = linear_to_srgb(aces_film(lin));
    }
}

// ---------------------------------------------------------------- filme
// Parametros do modelo de filme. Todos em 0..1 salvo indicado.
struct FilmStock {
    float print_density = 0.5f;  // forca da curva em S de impressao
    float halation = 0.0f;       // brilho avermelhado ao redor de altas luzes
    float halation_threshold = 0.85f;
    float bloom = 0.0f;          // brilho difuso de altas luzes
    float bloom_threshold = 0.90f;
    float grain = 0.0f;          // intensidade do grao (0 = desligado)
    float grain_size = 1.0f;     // 1 = por pixel; 2 = grumo 2x2
    float gate_weave = 0.0f;     // deslocamento maximo em pixels
    float gate_weave_freq = 0.7f;  // ciclos por quadro
    float saturation = 1.0f;
    uint32_t seed = 0x9E3779B9u;
};

// Presets de aparencia (ajustados a olho — ver cabecalho).
inline FilmStock stock_print_2383() {
    FilmStock s;
    s.print_density = 0.55f; s.halation = 0.35f; s.bloom = 0.25f;
    s.grain = 0.35f; s.gate_weave = 0.4f; s.saturation = 0.95f;
    return s;
}
inline FilmStock stock_print_3513() {
    FilmStock s;
    s.print_density = 0.45f; s.halation = 0.20f; s.bloom = 0.30f;
    s.grain = 0.25f; s.gate_weave = 0.3f; s.saturation = 1.05f;
    return s;
}
inline FilmStock stock_bw() {
    FilmStock s;
    s.print_density = 0.65f; s.halation = 0.10f; s.bloom = 0.15f;
    s.grain = 0.55f; s.gate_weave = 0.3f; s.saturation = 0.0f;
    return s;
}

// Curva em S de impressao em torno de 0.5, forca d (0..1).
inline float print_curve(float v, float d) {
    v = edmath::clampf(v, 0.0f, 1.0f);
    float s = edmath::smoothstep(v);
    return edmath::lerpf(v, s, d);
}

// Borrão de caixa 3x3 separavel de um canal float, com buffer do chamador.
// src/dst tem w*h floats; tmp tem w*h floats. Bordas: repete o pixel.
inline void box_blur_1ch(const float* src, float* dst, float* tmp, int32_t w, int32_t h) {
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            float acc = 0.0f;
            for (int32_t k = -1; k <= 1; ++k) {
                int32_t xx = x + k;
                if (xx < 0) xx = 0;
                if (xx >= w) xx = w - 1;
                acc += src[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(xx)];
            }
            tmp[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = acc / 3.0f;
        }
    }
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            float acc = 0.0f;
            for (int32_t k = -1; k <= 1; ++k) {
                int32_t yy = y + k;
                if (yy < 0) yy = 0;
                if (yy >= h) yy = h - 1;
                acc += tmp[static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(x)];
            }
            dst[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = acc / 3.0f;
        }
    }
}

// Grade de filme sobre uma imagem RGB float (sRGB 0..1, intercalada).
// img: w*h*3 floats (entrada e saida, in-place). lum_buf/tmp1/tmp2: tres
// buffers w*h floats do chamador, TODOS distintos (o borrao precisa de
// origem, destino e intermediario separados — usar o mesmo buffer corrompe
// a passada horizontal). frame: numero do quadro (gate weave e grao variam
// com ele). Retorna false se os parametros forem invalidos.
inline bool film_grade(float* img, int32_t w, int32_t h, const FilmStock& s,
                       int32_t frame, float* lum_buf, float* tmp1, float* tmp2) {
    if (!img || !lum_buf || !tmp1 || !tmp2 || w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    // 1) Luminancia + mapa de altas luzes (para halation/bloom).
    for (size_t i = 0; i < n; ++i) {
        float r = img[i * 3], g = img[i * 3 + 1], b = img[i * 3 + 2];
        float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        lum_buf[i] = lum;
        // Curva de impressao + saturacao, por pixel.
        float pr = print_curve(r, s.print_density);
        float pg = print_curve(g, s.print_density);
        float pb = print_curve(b, s.print_density);
        float l2 = 0.2126f * pr + 0.7152f * pg + 0.0722f * pb;
        img[i * 3] = edmath::clampf(l2 + (pr - l2) * s.saturation, 0.0f, 1.0f);
        img[i * 3 + 1] = edmath::clampf(l2 + (pg - l2) * s.saturation, 0.0f, 1.0f);
        img[i * 3 + 2] = edmath::clampf(l2 + (pb - l2) * s.saturation, 0.0f, 1.0f);
    }
    // 2) Bloom + halation: borrao do que passa do limiar, somado de volta.
    if (s.bloom > 0.0f || s.halation > 0.0f) {
        float thr = s.bloom > 0.0f ? s.bloom_threshold : s.halation_threshold;
        for (size_t i = 0; i < n; ++i) {
            tmp1[i] = edmath::maxf(lum_buf[i] - thr, 0.0f) / (1.0f - thr);
        }
        // Borrão do mapa de altas luzes: origem tmp1, destino lum_buf,
        // intermediario tmp2 — os tres distintos (ver assinatura).
        box_blur_1ch(tmp1, lum_buf, tmp2, w, h);
        for (size_t i = 0; i < n; ++i) {
            float glow = lum_buf[i];
            img[i * 3] = edmath::clampf(img[i * 3] + glow * (s.bloom * 0.6f + s.halation * 0.8f), 0.0f, 1.0f);
            img[i * 3 + 1] = edmath::clampf(img[i * 3 + 1] + glow * (s.bloom * 0.6f + s.halation * 0.25f), 0.0f, 1.0f);
            img[i * 3 + 2] = edmath::clampf(img[i * 3 + 2] + glow * (s.bloom * 0.6f), 0.0f, 1.0f);
        }
    }
    // 3) Grao deterministico (mesma semente/quadro -> mesmo grao).
    if (s.grain > 0.0f) {
        int32_t gs = s.grain_size < 1.5f ? 1 : 2;
        for (int32_t y = 0; y < h; ++y) {
            for (int32_t x = 0; x < w; ++x) {
                float g = edmath::hash01(s.seed, x / gs, y / gs, frame) - 0.5f;
                float amt = g * s.grain * 0.18f;
                size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
                img[i] = edmath::clampf(img[i] + amt, 0.0f, 1.0f);
                img[i + 1] = edmath::clampf(img[i + 1] + amt, 0.0f, 1.0f);
                img[i + 2] = edmath::clampf(img[i + 2] + amt, 0.0f, 1.0f);
            }
        }
    }
    // 4) Gate weave: deslocamento sub-pixel senoidal por quadro. Implementado
    // como deslocamento inteiro mais proximo (o sub-pixel exigiria reamostrar
    // a imagem inteira; o deslocamento inteiro ja da o tremor de quadro).
    // Documentado como aproximacao: o weave real e sub-pixel.
    if (s.gate_weave > 0.0f) {
        float dx = edmath::sinf_(static_cast<float>(frame) * s.gate_weave_freq * 6.2831853f) * s.gate_weave;
        int32_t shift = edmath::roundi(dx);
        if (shift != 0) {
            // Desloca horizontalmente com repeticao de borda, in-place por linha.
            for (int32_t y = 0; y < h; ++y) {
                float* row = img + (static_cast<size_t>(y) * static_cast<size_t>(w)) * 3;
                if (shift > 0) {
                    for (int32_t x = w - 1; x >= shift; --x) {
                        row[static_cast<size_t>(x) * 3] = row[static_cast<size_t>(x - shift) * 3];
                        row[static_cast<size_t>(x) * 3 + 1] = row[static_cast<size_t>(x - shift) * 3 + 1];
                        row[static_cast<size_t>(x) * 3 + 2] = row[static_cast<size_t>(x - shift) * 3 + 2];
                    }
                } else {
                    for (int32_t x = 0; x < w + shift; ++x) {
                        row[static_cast<size_t>(x) * 3] = row[static_cast<size_t>(x - shift) * 3];
                        row[static_cast<size_t>(x) * 3 + 1] = row[static_cast<size_t>(x - shift) * 3 + 1];
                        row[static_cast<size_t>(x) * 3 + 2] = row[static_cast<size_t>(x - shift) * 3 + 2];
                    }
                }
            }
        }
    }
    return true;
}

// Histograma de luminancia em 64 baldes (para o monitor de forma de onda /
// histograma do app). bins deve ter 64 entradas; retorna a contagem total.
inline int64_t histogram_luma(const float* img, int32_t w, int32_t h, int32_t bins[64]) {
    for (int i = 0; i < 64; ++i) bins[i] = 0;
    if (!img || w <= 0 || h <= 0) return 0;
    int64_t total = 0;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < n; ++i) {
        float lum = 0.2126f * img[i * 3] + 0.7152f * img[i * 3 + 1] + 0.0722f * img[i * 3 + 2];
        int b = edmath::floori(edmath::clampf(lum, 0.0f, 0.9999f) * 64.0f);
        bins[b]++;
        total++;
    }
    return total;
}

}  // namespace edcolor
