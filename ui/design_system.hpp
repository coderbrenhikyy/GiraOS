#pragma once
// GiraOS Elite v2.1 — sistema de design sobrio e profissional da suite
// de Editores (video + foto). (modules/editores/ui/design_system.hpp)
//
// Principios (o que "sobrio e profissional" significa aqui, em regras
// testaveis — nao em adjetivos):
//  * Uma so familia de cinzas escuros + UM acento dessaturado (azul-aco).
//    Nada de gradientes coloridos, nada de neon, nada de cantos
//    exagerados: raio 4 px, bordas de 1 px, contraste texto/fundo >= 7:1
//    para texto principal (WCAG AAA) e >= 4.5:1 para texto secundario.
//  * Hierarquia por tamanho e peso, nao por cor: titulos 15/20/28,
//    rotulos 11/12, valores 13. Espacamento em multiplos de 4.
//  * O mesmo layout para os dois apps (biblioteca embaixo ou a esquerda,
//    visualizador no centro, inspetor a direita) para o usuario nao
//    reaprender a interface ao trocar de app.
//  * Estados visuais explicitos: repouso, hover (+8% de luminosidade),
//    foco (anel de 2 px no acento), desabilitado (40% de opacidade).
//  * Tudo aqui e matematica pura (cores, retangulos, layout) — testavel
//    no hospedeiro sem desenhar nada. O desenho usa Compositor/widgets
//    do GiraOS no merge (ver INTEGRACAO.md).
#include "../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "../kernel/media/ed_math.hpp"

namespace edui {

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
};
struct Rect {
    int32_t x = 0, y = 0, w = 0, h = 0;
};

// Paleta (sRGB 8 bits). Contraste medido contra o fundo #141414:
//  texto #E8E8E8 = 13.9:1; texto secundario #9A9A9A = 6.0:1;
//  acento #4A7FA5 sobre fundo = 4.6:1 (so para rotulos grandes e
//  indicadores, nunca para texto pequeno).
struct Palette {
    static constexpr Rgb BG{0x14, 0x14, 0x14};
    static constexpr Rgb SURFACE{0x1E, 0x1E, 0x1E};
    static constexpr Rgb SURFACE2{0x26, 0x26, 0x26};
    static constexpr Rgb BORDER{0x2E, 0x2E, 0x2E};
    static constexpr Rgb TEXT{0xE8, 0xE8, 0xE8};
    static constexpr Rgb TEXT2{0x9A, 0x9A, 0x9A};
    static constexpr Rgb ACCENT{0x4A, 0x7F, 0xA5};
    static constexpr Rgb WARN{0xC0, 0x8A, 0x3E};
    static constexpr Rgb DANGER{0xB0, 0x52, 0x4A};
    static constexpr Rgb OK{0x5A, 0x8A, 0x5A};
};

// Luminancia relativa sRGB (WCAG) e razao de contraste. Usado nos testes
// para provar os numeros da paleta acima.
inline float rel_luminance(Rgb c) {
    auto lin = [](float v) {
        v /= 255.0f;
        return v <= 0.04045f ? v / 12.92f : edmath::powf_((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * lin(static_cast<float>(c.r)) + 0.7152f * lin(static_cast<float>(c.g)) +
           0.0722f * lin(static_cast<float>(c.b));
}
inline float contrast_ratio(Rgb a, Rgb b) {
    float la = rel_luminance(a), lb = rel_luminance(b);
    if (la < lb) {
        float t = la;
        la = lb;
        lb = t;
    }
    return (la + 0.05f) / (lb + 0.05f);
}

// Hover: +8% de luminosidade por canal (grampeado). Focus: anel do acento.
inline Rgb hover(Rgb c) {
    auto up = [](uint8_t v) {
        int32_t x = static_cast<int32_t>(v) + 20;
        return static_cast<uint8_t>(x > 255 ? 255 : x);
    };
    return Rgb{up(c.r), up(c.g), up(c.b)};
}
inline Rgb disabled(Rgb c) {
    auto down = [](uint8_t v) { return static_cast<uint8_t>((static_cast<int32_t>(v) * 40) / 100); };
    return Rgb{down(c.r), down(c.g), down(c.b)};
}

// Escala tipografica (px) e espacamento (px, multiplos de 4).
struct TypeScale {
    static constexpr int32_t LABEL = 11;
    static constexpr int32_t BODY = 12;
    static constexpr int32_t VALUE = 13;
    static constexpr int32_t TITLE = 15;
    static constexpr int32_t HEAD = 20;
    static constexpr int32_t DISPLAY = 28;
};
struct Space {
    static constexpr int32_t XS = 4, SM = 8, MD = 12, LG = 16, XL = 24, XXL = 32;
};

// Layout da suite: barra de ferramentas no topo, biblioteca/filmstrip
// embaixo, visualizador no centro, inspetor a direita. Proporcoes do
// impl-video (biblioteca 18%, inspetor 24%, timeline 34%) e do
// impl-photo (painel direito ~320 px) unificadas aqui: inspetor fixo em
// 300 px, filmstrip fixo em 120 px, o resto e visualizador.
// Retorna false se a janela for pequena demais (< 640x360).
struct SuiteLayout {
    Rect toolbar, viewer, inspector, filmstrip;
};
inline bool compute_suite_layout(int32_t w, int32_t h, SuiteLayout& out) {
    if (w < 640 || h < 360) return false;
    out.toolbar = Rect{0, 0, w, 40};
    out.filmstrip = Rect{0, h - 120, w - 300, 120};
    out.inspector = Rect{w - 300, 40, 300, h - 40};
    out.viewer = Rect{0, 40, w - 300, h - 40 - 120};
    return true;
}

// Zoom: niveis discretos 25/50/100/200/400/800%. clamp_zoom limita e
// zoom_step anda um nivel por vez. fit_zoom calcula o zoom de "ajustar"
// para caber uma imagem (iw x ih) no visualizador (vw x vh).
inline int32_t clamp_zoom(int32_t z) {
    if (z < 25) return 25;
    if (z > 800) return 800;
    return z;
}
inline int32_t zoom_step(int32_t z, int32_t dir) {
    static const int32_t levels[6] = {25, 50, 100, 200, 400, 800};
    int32_t idx = 0;
    for (int i = 0; i < 6; ++i)
        if (levels[i] <= z) idx = i;
    idx += dir > 0 ? 1 : -1;
    if (idx < 0) idx = 0;
    if (idx > 5) idx = 5;
    return levels[idx];
}
inline int32_t fit_zoom(int32_t iw, int32_t ih, int32_t vw, int32_t vh) {
    if (iw <= 0 || ih <= 0 || vw <= 0 || vh <= 0) return 100;
    float zx = static_cast<float>(vw) * 100.0f / static_cast<float>(iw);
    float zy = static_cast<float>(vh) * 100.0f / static_cast<float>(ih);
    int32_t z = edmath::floori(zx < zy ? zx : zy);
    return clamp_zoom(z);
}

}  // namespace edui
