#pragma once
// Tema visual do GiraOS Elite 1.0 ("GiraGlass"): tokens de cor para os modos
// escuro e claro, 8 cores de destaque e a escala tipografica.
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

namespace Accents {
constexpr Color LIST[8] = {
    {10, 132, 255, 255},  // azul
    {255, 159, 10, 255},  // ambar
    {48, 209, 88, 255},   // verde
    {175, 82, 222, 255},  // violeta
    {255, 55, 135, 255},  // rosa
    {50, 200, 210, 255},  // ciano
    {255, 69, 58, 255},   // vermelho
    {142, 142, 147, 255}, // grafite
};
constexpr const char* NAMES[8] = {"azul", "ambar", "verde", "violeta", "rosa", "ciano", "vermelho", "grafite"};
} // namespace Accents

inline Theme make_theme(bool dark, uint8_t accent_idx) {
    Theme t;
    t.dark = dark;
    Color a = Accents::LIST[accent_idx % 8];
    t.accent = a;
    t.red = rgba(255, 69, 58); t.orange = rgba(255, 159, 10); t.yellow = rgba(255, 214, 10);
    t.green = rgba(48, 209, 88); t.teal = rgba(64, 200, 224); t.blue = rgba(10, 132, 255);
    t.purple = rgba(175, 82, 222); t.pink = rgba(255, 55, 135);
    if (dark) {
        t.accent_hover = lighten(a, 40);
        t.accent_text  = lighten(a, 70);
        t.on_accent    = rgba(255, 255, 255);
        t.accent_soft  = with_alpha(a, 56);
        t.bg           = rgba(18, 18, 22);
        t.window       = rgba(28, 28, 32);
        t.window_alt   = rgba(34, 34, 39);
        t.sidebar      = rgba(36, 36, 42, 210);
        t.titlebar_tint= rgba(30, 30, 36, 205);
        t.card         = rgba(44, 44, 50);
        t.card_hover   = rgba(54, 54, 62);
        t.input        = rgba(22, 22, 26);
        t.menu_tint    = rgba(38, 38, 44, 196);
        t.dock_tint    = rgba(40, 40, 46, 150);
        t.bar_tint     = rgba(24, 24, 28, 150);
        t.hover        = rgba(255, 255, 255, 18);
        t.press        = rgba(255, 255, 255, 10);
        t.selected     = with_alpha(a, 70);
        t.border       = rgba(255, 255, 255, 24);
        t.border_strong= rgba(255, 255, 255, 48);
        t.divider      = rgba(255, 255, 255, 16);
        t.focus_ring   = with_alpha(lighten(a, 30), 200);
        t.text         = rgba(242, 242, 247);
        t.text2        = rgba(174, 174, 182);
        t.text3        = rgba(118, 118, 126);
        t.shadow       = rgba(0, 0, 0, 120);
        t.term_bg      = rgba(14, 14, 18);
        t.term_text    = rgba(226, 228, 234);
        t.code_bg      = rgba(24, 24, 29);
    } else {
        t.accent_hover = darken(a, 30);
        t.accent_text  = darken(a, 50);
        t.on_accent    = rgba(255, 255, 255);
        t.accent_soft  = with_alpha(a, 40);
        t.bg           = rgba(236, 236, 241);
        t.window       = rgba(250, 250, 252);
        t.window_alt   = rgba(243, 243, 246);
        t.sidebar      = rgba(232, 232, 238, 215);
        t.titlebar_tint= rgba(240, 240, 245, 210);
        t.card         = rgba(255, 255, 255);
        t.card_hover   = rgba(244, 244, 248);
        t.input        = rgba(255, 255, 255);
        t.menu_tint    = rgba(246, 246, 250, 200);
        t.dock_tint    = rgba(250, 250, 252, 150);
        t.bar_tint     = rgba(246, 246, 250, 160);
        t.hover        = rgba(0, 0, 0, 14);
        t.press        = rgba(0, 0, 0, 22);
        t.selected     = with_alpha(a, 52);
        t.border       = rgba(0, 0, 0, 26);
        t.border_strong= rgba(0, 0, 0, 52);
        t.divider      = rgba(0, 0, 0, 18);
        t.focus_ring   = with_alpha(a, 200);
        t.text         = rgba(28, 28, 32);
        t.text2        = rgba(92, 92, 100);
        t.text3        = rgba(140, 140, 148);
        t.shadow       = rgba(0, 0, 0, 70);
        t.term_bg      = rgba(250, 250, 252);
        t.term_text    = rgba(36, 38, 44);
        t.code_bg      = rgba(252, 252, 254);
    }
    return t;
}

// Paleta legada (v0.4) — mantida para os modulos que ainda a usam.
namespace Palette {
constexpr Color OLED_BLACK   = {0,   0,   0,   255};
constexpr Color GLASS_DARK   = {28,  28,  34,  235};
constexpr Color GLASS_CARD   = {38,  38,  44,  245};
constexpr Color GLASS_HOVER  = {54,  54,  64,  235};
constexpr Color GLASS_SEL    = {40,  62,  96,  240};
constexpr Color GLASS_BORDER = {64,  64,  74,  255};
constexpr Color TITLE_BAR    = {30,  30,  36,  250};
constexpr Color ACCENT_CYAN  = {50,  200, 210, 255};
constexpr Color ACCENT_AMBER = {255, 159, 10,  255};
constexpr Color ACCENT_GREEN = {48,  209, 88,  255};
constexpr Color ACCENT_RED   = {255, 69,  58,  255};
constexpr Color ACCENT_VIOLET= {175, 82,  222, 255};
constexpr Color ACCENT_PINK  = {255, 55,  135, 255};
constexpr Color TEXT_PRIMARY = {242, 242, 247, 255};
constexpr Color TEXT_MUTED   = {174, 174, 182, 255};
constexpr Color TEXT_DIM     = {118, 118, 126, 255};
constexpr Color SHADOW       = {0,   0,   0,   255};
inline Color accent(uint8_t idx) { return Accents::LIST[idx % 8]; }
inline const char* accent_name(uint8_t idx) { return Accents::NAMES[idx % 8]; }
} // namespace Palette

