#pragma once
// GiraOS Design Language 4.1 — Paleta Autoral "Cata-vento":
// Neutros em grafite azulado (superficies elevadas com hierarquia clara),
// superficies translucidas GiraOS e 8 cores de destaque autorais com
// contraste WCAG AA (>= 4.5:1) garantido matematicamente.
#include "../include/types.hpp"
#include "gfont.hpp"

struct Color { uint8_t r, g, b, a; };

constexpr Color rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return {r, g, b, a}; }
constexpr Color with_alpha(Color c, uint8_t a) { return {c.r, c.g, c.b, a}; }
inline Color mix(Color x, Color y, uint32_t t /*0..255*/) {
    auto l = [t](uint8_t a, uint8_t b) { return static_cast<uint8_t>((a * (255 - t) + b * t + 127) / 255); };
    return {l(x.r, y.r), l(x.g, y.g), l(x.b, y.b), l(x.a, y.a)};
}
inline Color lighten(Color c, uint32_t t) { return mix(c, rgba(255, 255, 255, c.a), t); }
inline Color darken(Color c, uint32_t t) { return mix(c, rgba(0, 0, 0, c.a), t); }

using gfont::Font;
using gfont::Weight;

// Escala tipografica (tamanhos a 100%; o desktop multiplica pela escala da UI).
namespace Type {
constexpr Font caption   {11, Weight::REGULAR, false};
constexpr Font caption_med {12, Weight::MEDIUM, false};   // v4.5: rotulo de botao apertado (escala alta)
constexpr Font body      {13, Weight::REGULAR, false};
constexpr Font body_med  {13, Weight::MEDIUM, false};
constexpr Font body_bold {13, Weight::SEMIBOLD, false};
constexpr Font subtitle  {15, Weight::SEMIBOLD, false};
constexpr Font title     {20, Weight::SEMIBOLD, false};
constexpr Font title_lg  {28, Weight::SEMIBOLD, false};
constexpr Font display   {72, Weight::LIGHT, false};
constexpr Font mono      {13, Weight::REGULAR, true};
} // namespace Type

struct Theme {
    bool  dark = true;
    Color accent, accent_hover, accent_text, on_accent, accent_soft;
    Color bg, window, window_alt, sidebar, titlebar_tint, card, card_hover, input, menu_tint, dock_tint, bar_tint;
    Color hover, press, selected;
    Color border, border_strong, divider, focus_ring;
    Color text, text2, text3;
    Color shadow;
    Color red, orange, yellow, green, teal, blue, purple, pink;
    Color term_bg, term_text, code_bg;
};

// Paleta autoral "Cata-vento" (GiraOS Design Language 4.1).
// Todas as 8 cores de destaque possuem contraste WCAG AA (>= 4.5:1) com ON_ACCENT:
//   cores claras (Ciano Brisa, Esmeralda, Ambar Sol, Coral) usam texto escuro #0D1117;
//   cores escuras (Indigo Cata-vento, Violeta, Ardosia, Carmim) usam texto branco #FFFFFF.
namespace Accents {
constexpr Color ON_DARK_INK  = {13, 17, 23, 255};     // #0D1117 — texto escuro sobre destaques claros
constexpr Color ON_LIGHT_INK = {255, 255, 255, 255};  // #FFFFFF — texto claro sobre destaques escuros

constexpr Color LIST[8] = {
    {62,  99,  221, 255},  // 0: Indigo Cata-vento (#3E63DD) — contraste 5.21:1 c/ branco
    {36,  184, 198, 255},  // 1: Ciano Brisa       (#24B8C6) — contraste 7.88:1 c/ escuro
    {46,  184, 114, 255},  // 2: Esmeralda         (#2EB872) — contraste 7.40:1 c/ escuro
    {229, 152, 28,  255},  // 3: Ambar Sol         (#E5981C) — contraste 7.97:1 c/ escuro
    {224, 92,  74,  255},  // 4: Coral             (#E05C4A) — contraste 5.23:1 c/ escuro
    {132, 74,  214, 255},  // 5: Violeta           (#844AD6) — contraste 5.34:1 c/ branco
    {86,  106, 134, 255},  // 6: Ardosia           (#566A86) — contraste 5.52:1 c/ branco
    {196, 46,  82,  255},  // 7: Carmim            (#C42E52) — contraste 5.44:1 c/ branco
};

constexpr Color ON_ACCENT[8] = {
    ON_LIGHT_INK,  // Indigo Cata-vento
    ON_DARK_INK,   // Ciano Brisa
    ON_DARK_INK,   // Esmeralda
    ON_DARK_INK,   // Ambar Sol
    ON_DARK_INK,   // Coral
    ON_LIGHT_INK,  // Violeta
    ON_LIGHT_INK,  // Ardosia
    ON_LIGHT_INK,  // Carmim
};

constexpr const char* NAMES[8] = {
    "indigo", "ciano", "esmeralda", "ambar", "coral", "violeta", "ardosia", "carmim"
};

inline Color on_accent(uint8_t idx) { return ON_ACCENT[idx % 8]; }
} // namespace Accents

inline Theme make_theme(bool dark, uint8_t accent_idx) {
    Theme t;
    t.dark = dark;
    uint8_t idx = accent_idx % 8;
    Color a = Accents::LIST[idx];
    t.accent    = a;
    t.on_accent = Accents::ON_ACCENT[idx];

    // Cores semanticas alinhadas a paleta Cata-vento
    t.red    = rgba(224, 92, 74);    // Coral
    t.orange = rgba(229, 152, 28);   // Ambar Sol
    t.yellow = rgba(235, 196, 62);   // Ouro Brisa
    t.green  = rgba(46, 184, 114);   // Esmeralda
    t.teal   = rgba(36, 184, 198);   // Ciano Brisa
    t.blue   = rgba(62, 99, 221);    // Indigo Cata-vento
    t.purple = rgba(132, 74, 214);   // Violeta
    t.pink   = rgba(196, 46, 82);    // Carmim

    if (dark) {
        // Grafite azulado Cata-vento: hierarquia clara de superficies elevadas
        t.accent_hover = lighten(a, 36);
        t.accent_text  = lighten(a, 85);  // >= 5.65:1 sobre window (#141A24)
        t.accent_soft  = with_alpha(a, 56);
        t.bg           = rgba(13, 17, 23);        // #0D1117 — nivel 0 (base)
        t.window       = rgba(20, 26, 36);        // #141A24 — nivel 1 (janela)
        t.window_alt   = rgba(26, 34, 48);        // #1A2230 — nivel 1b (alternado)
        t.sidebar      = rgba(24, 31, 44, 215);   // Superficie Translucida lateral
        t.titlebar_tint= rgba(20, 26, 36, 210);   // Superficie Translucida titulo
        t.card         = rgba(33, 43, 59);        // #212B3B — nivel 2 (cartao)
        t.card_hover   = rgba(42, 54, 74);        // #2A364A — nivel 3 (hover)
        t.input        = rgba(16, 21, 30);        // #10151E — campo rebaixado
        t.menu_tint    = rgba(28, 36, 50, 205);   // Superficie Translucida menu
        t.dock_tint    = rgba(26, 34, 48, 165);   // Superficie Translucida doca
        t.bar_tint     = rgba(15, 20, 28, 170);   // Superficie Translucida barra
        t.hover        = rgba(237, 242, 248, 18);
        t.press        = rgba(237, 242, 248, 10);
        t.selected     = with_alpha(a, 72);
        t.border       = rgba(190, 210, 235, 28);
        t.border_strong= rgba(190, 210, 235, 56);
        t.divider      = rgba(190, 210, 235, 18);
        t.focus_ring   = with_alpha(lighten(a, 36), 215);
        t.text         = rgba(237, 242, 248);     // #EDF2F8 — 15.51:1 sobre window (AAA)
        t.text2        = rgba(166, 181, 200);     // #A6B5C8 — 8.37:1 sobre window (AAA)
        t.text3        = rgba(148, 164, 186);     // #94A4BA — >= 4.85:1 sobre card_hover e 6.95:1 sobre window (AA)
        t.shadow       = rgba(4, 7, 12, 130);
        t.term_bg      = rgba(11, 15, 21);
        t.term_text    = rgba(224, 232, 242);
        t.code_bg      = rgba(16, 21, 30);
    } else {
        // Nuvem azulada Cata-vento: modo claro com superficies elevadas
        t.accent_hover = darken(a, 28);
        t.accent_text  = darken(a, 95);   // >= 5.23:1 sobre window (#F7FAFD)
        t.accent_soft  = with_alpha(a, 40);
        t.bg           = rgba(233, 239, 246);     // #E9EFF6 — nivel 0
        t.window       = rgba(247, 250, 253);     // #F7FAFD — nivel 1
        t.window_alt   = rgba(239, 244, 250);     // #EFF4FA — nivel 1b
        t.sidebar      = rgba(231, 238, 246, 220);
        t.titlebar_tint= rgba(238, 244, 250, 215);
        t.card         = rgba(255, 255, 255);     // #FFFFFF — nivel 2
        t.card_hover   = rgba(237, 243, 250);     // #EDF3FA — nivel 3
        t.input        = rgba(255, 255, 255);
        t.menu_tint    = rgba(244, 248, 252, 205);
        t.dock_tint    = rgba(247, 250, 253, 165);
        t.bar_tint     = rgba(242, 247, 252, 170);
        t.hover        = rgba(19, 27, 38, 14);
        t.press        = rgba(19, 27, 38, 24);
        t.selected     = with_alpha(a, 52);
        t.border       = rgba(19, 27, 38, 28);
        t.border_strong= rgba(19, 27, 38, 56);
        t.divider      = rgba(19, 27, 38, 20);
        t.focus_ring   = with_alpha(darken(a, 24), 215);
        t.text         = rgba(19, 27, 38);        // #131B26 — 16.53:1 sobre window (AAA)
        t.text2        = rgba(67, 83, 104);       // #435368 — 7.49:1 sobre window (AAA)
        t.text3        = rgba(88, 104, 125);      // #58687D — 5.43:1 sobre window (AA)
        t.shadow       = rgba(13, 17, 23, 72);
        t.term_bg      = rgba(247, 250, 253);
        t.term_text    = rgba(26, 34, 48);
        t.code_bg      = rgba(242, 246, 251);
    }
    return t;
}

// Paleta de compatibilidade (v0.4) — remapeada para a paleta autoral Cata-vento.
namespace Palette {
constexpr Color OLED_BLACK   = {13,  17,  23,  255};
constexpr Color GLASS_DARK   = {20,  26,  36,  235};
constexpr Color GLASS_CARD   = {33,  43,  59,  245};
constexpr Color GLASS_HOVER  = {42,  54,  74,  235};
constexpr Color GLASS_SEL    = {46,  68,  112, 240};
constexpr Color GLASS_BORDER = {56,  70,  94,  255};
constexpr Color TITLE_BAR    = {20,  26,  36,  250};
constexpr Color ACCENT_CYAN  = {36,  184, 198, 255};
constexpr Color ACCENT_AMBER = {229, 152, 28,  255};
constexpr Color ACCENT_GREEN = {46,  184, 114, 255};
constexpr Color ACCENT_RED   = {224, 92,  74,  255};
constexpr Color ACCENT_VIOLET= {132, 74,  214, 255};
constexpr Color ACCENT_PINK  = {196, 46,  82,  255};
constexpr Color TEXT_PRIMARY = {237, 242, 248, 255};
constexpr Color TEXT_MUTED   = {166, 181, 200, 255};
constexpr Color TEXT_DIM     = {135, 151, 173, 255};
constexpr Color SHADOW       = {4,   7,   12,  255};
inline Color accent(uint8_t idx) { return Accents::LIST[idx % 8]; }
inline const char* accent_name(uint8_t idx) { return Accents::NAMES[idx % 8]; }
} // namespace Palette
