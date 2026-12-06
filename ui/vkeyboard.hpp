#pragma once
// Teclado virtual completo para touch-screen — GiraOS Elite v2.1.
// Freestanding: so "../include/types.hpp". Logica pura (layout, mapeamento
// tecla->caractere, acentos mortos, Shift/Caps/AltGr): quem desenha as
// teclas e o DesktopEnvironment; quem entrega os caracteres e o campo de
// texto em foco (ver INTEGRACAO.md, ganchos de foco).
//
// Deteccao automatica de touch: o teclado SO aparece quando ha toque
// detectado (devc::state().touch_seen, alimentado por InputEvent.source==1
// em DesktopEnvironment::handle_mouse()) ou quando um campo de texto
// recebe foco num dispositivo touch. Ver should_show() e os ganchos
// on_text_field_focus() / note_touch_event() documentados abaixo.
//
// Layout pt-BR (ABNT2): letras, numeros, simbolos, acentos mortos
// (´ ` ^ ~ ¨) com composicao (´+a=á, ~+a=ã, `+a=à, ^+a=â, ¨+u=ü),
// cedilha direta (ç) e AltGr, navegacao (setas, Home/End, PgUp/PgDn,
// Tab, Esc), Shift (um toque), Caps, Backspace/Delete, Enter.
#include "../include/types.hpp"

namespace vkeyboard {

enum class Special : uint8_t {
    NONE = 0,
    SHIFT, CAPS, ALTGR,
    BACKSPACE, DELETE_KEY, ENTER, TAB, ESC, SPACE,
    LEFT, RIGHT, UP, DOWN, HOME, END, PGUP, PGDN,
    TO_SYMBOLS, TO_LETTERS, HIDE,
    DEAD_ACUTE, DEAD_GRAVE, DEAD_CIRC, DEAD_TILDE, DEAD_DIAERESIS
};

enum class Layer : uint8_t { LETTERS = 0, SYMBOLS = 1 };

struct KeyDef {
    uint32_t cp = 0;            // caractere base (0 = tecla especial)
    Special  special = Special::NONE;
    const char* label = "";     // rotulo desenhado na tecla
    uint8_t  width = 1;         // largura em unidades (1 = normal)
};

// Acentos mortos (codepoints que o teclado emite como "pendente").
inline constexpr uint32_t DEAD_ACUTE = 0x00B4;   // ´
inline constexpr uint32_t DEAD_GRAVE = 0x0060;   // `
inline constexpr uint32_t DEAD_CIRC = 0x005E;    // ^
inline constexpr uint32_t DEAD_TILDE = 0x007E;   // ~
inline constexpr uint32_t DEAD_DIAERESIS = 0x00A8;  // ¨

// Composicao acento-morto + base -> caractere acentuado (0 = sem composicao).
// Cobre as vogais pt-BR (minusculas e maiusculas) e o n com til.
inline uint32_t compose(uint32_t dead, uint32_t base) {
    struct Row { uint32_t dead, base, out; };
    static constexpr Row TABLE[] = {
        {DEAD_ACUTE, 'a', 0x00E1}, {DEAD_ACUTE, 'e', 0x00E9}, {DEAD_ACUTE, 'i', 0x00ED}, {DEAD_ACUTE, 'o', 0x00F3}, {DEAD_ACUTE, 'u', 0x00FA},
        {DEAD_ACUTE, 'A', 0x00C1}, {DEAD_ACUTE, 'E', 0x00C9}, {DEAD_ACUTE, 'I', 0x00CD}, {DEAD_ACUTE, 'O', 0x00D3}, {DEAD_ACUTE, 'U', 0x00DA},
        {DEAD_GRAVE, 'a', 0x00E0}, {DEAD_GRAVE, 'e', 0x00E8}, {DEAD_GRAVE, 'i', 0x00EC}, {DEAD_GRAVE, 'o', 0x00F2}, {DEAD_GRAVE, 'u', 0x00F9},
        {DEAD_GRAVE, 'A', 0x00C0}, {DEAD_GRAVE, 'E', 0x00C8}, {DEAD_GRAVE, 'I', 0x00CC}, {DEAD_GRAVE, 'O', 0x00D2}, {DEAD_GRAVE, 'U', 0x00D9},
        {DEAD_CIRC, 'a', 0x00E2}, {DEAD_CIRC, 'e', 0x00EA}, {DEAD_CIRC, 'i', 0x00EE}, {DEAD_CIRC, 'o', 0x00F4}, {DEAD_CIRC, 'u', 0x00FB},
        {DEAD_CIRC, 'A', 0x00C2}, {DEAD_CIRC, 'E', 0x00CA}, {DEAD_CIRC, 'I', 0x00CE}, {DEAD_CIRC, 'O', 0x00D4}, {DEAD_CIRC, 'U', 0x00DB},
        {DEAD_TILDE, 'a', 0x00E3}, {DEAD_TILDE, 'o', 0x00F5}, {DEAD_TILDE, 'n', 0x00F1},
        {DEAD_TILDE, 'A', 0x00C3}, {DEAD_TILDE, 'O', 0x00D5}, {DEAD_TILDE, 'N', 0x00D1},
        {DEAD_DIAERESIS, 'a', 0x00E4}, {DEAD_DIAERESIS, 'e', 0x00EB}, {DEAD_DIAERESIS, 'i', 0x00EF}, {DEAD_DIAERESIS, 'o', 0x00F6}, {DEAD_DIAERESIS, 'u', 0x00FC},
        {DEAD_DIAERESIS, 'A', 0x00C4}, {DEAD_DIAERESIS, 'E', 0x00CB}, {DEAD_DIAERESIS, 'I', 0x00CF}, {DEAD_DIAERESIS, 'O', 0x00D6}, {DEAD_DIAERESIS, 'U', 0x00DC},
    };
    for (const Row& r : TABLE) if (r.dead == dead && r.base == base) return r.out;
    return 0;
}

// Maiuscula de um caractere (ASCII + vogais acentuadas pt-BR).
inline uint32_t to_upper_cp(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    switch (cp) {
        case 0x00E1: return 0x00C1; case 0x00E0: return 0x00C0; case 0x00E2: return 0x00C2; case 0x00E3: return 0x00C3; case 0x00E4: return 0x00C4;
        case 0x00E9: return 0x00C9; case 0x00E8: return 0x00C8; case 0x00EA: return 0x00CA; case 0x00EB: return 0x00CB;
        case 0x00ED: return 0x00CD; case 0x00EC: return 0x00CC; case 0x00EE: return 0x00CE; case 0x00EF: return 0x00CF;
        case 0x00F3: return 0x00D3; case 0x00F2: return 0x00D2; case 0x00F4: return 0x00D4; case 0x00F5: return 0x00D5; case 0x00F6: return 0x00D6;
        case 0x00FA: return 0x00DA; case 0x00F9: return 0x00D9; case 0x00FB: return 0x00DB; case 0x00FC: return 0x00DC;
        case 0x00E7: return 0x00C7; case 0x00F1: return 0x00D1;
        default: return cp;
    }
}

// Shift sobre a fileira de numeros (ABNT2): 1! 2@ 3# 4$ 5% 6¨ 7& 8* 9( 0).
inline uint32_t shift_digit(uint32_t cp) {
    switch (cp) {
        case '1': return '!'; case '2': return '@'; case '3': return '#'; case '4': return '$';
        case '5': return '%'; case '6': return DEAD_DIAERESIS; case '7': return '&'; case '8': return '*';
        case '9': return '('; case '0': return ')';
        default: return cp;
    }
}

// AltGr (ABNT2, subconjunto documentado): q/ w? e€ 2@ 3# 5% 0° aª oº.
inline uint32_t altgr_map(uint32_t cp) {
    switch (cp) {
        case 'q': return '/'; case 'w': return '?'; case 'e': return 0x20AC;  // euro
        case '2': return '@'; case '3': return '#'; case '5': return '%'; case '0': return 0x00B0;
        case 'a': return 0x00AA; case 'o': return 0x00BA; case 'c': return 0x00E7;   // c cedilha
        case 'm': return 0x00B5;
        default: return 0;
    }
}

// ---- layout: fileiras de teclas por camada ----
// width 2 = tecla larga (Shift, Espaco). A fileira de navegacao (indice 5)
// e igual nas duas camadas.
namespace detail {
inline constexpr KeyDef L0[] = {
    {'1', Special::NONE, "1"}, {'2', Special::NONE, "2"}, {'3', Special::NONE, "3"},
    {'4', Special::NONE, "4"}, {'5', Special::NONE, "5"}, {'6', Special::NONE, "6"},
    {'7', Special::NONE, "7"}, {'8', Special::NONE, "8"}, {'9', Special::NONE, "9"},
    {'0', Special::NONE, "0"}, {0, Special::BACKSPACE, "Apagar", 2},
};
inline constexpr KeyDef L1[] = {
    {'q', Special::NONE, "q"}, {'w', Special::NONE, "w"}, {'e', Special::NONE, "e"},
    {'r', Special::NONE, "r"}, {'t', Special::NONE, "t"}, {'y', Special::NONE, "y"},
    {'u', Special::NONE, "u"}, {'i', Special::NONE, "i"}, {'o', Special::NONE, "o"},
    {'p', Special::NONE, "p"}, {0, Special::DEAD_ACUTE, "\xC2\xB4"}, {'[', Special::NONE, "["},
    {']', Special::NONE, "]"},
};
inline constexpr KeyDef L2[] = {
    {'a', Special::NONE, "a"}, {'s', Special::NONE, "s"}, {'d', Special::NONE, "d"},
    {'f', Special::NONE, "f"}, {'g', Special::NONE, "g"}, {'h', Special::NONE, "h"},
    {'j', Special::NONE, "j"}, {'k', Special::NONE, "k"}, {'l', Special::NONE, "l"},
    {0x00E7, Special::NONE, "\xC3\xA7"}, {0, Special::DEAD_TILDE, "~"}, {0, Special::DEAD_CIRC, "^"},
    {0, Special::ENTER, "Enter", 2},
};
inline constexpr KeyDef L3[] = {
    {0, Special::SHIFT, "Shift", 2}, {'z', Special::NONE, "z"}, {'x', Special::NONE, "x"},
    {'c', Special::NONE, "c"}, {'v', Special::NONE, "v"}, {'b', Special::NONE, "b"},
    {'n', Special::NONE, "n"}, {'m', Special::NONE, "m"}, {',', Special::NONE, ","},
    {'.', Special::NONE, "."}, {0, Special::DEAD_GRAVE, "`"}, {0, Special::DEAD_DIAERESIS, "\xC2\xA8"},
};
inline constexpr KeyDef L4[] = {
    {0, Special::TO_SYMBOLS, "S\xC3\xAD" "mb."}, {0, Special::ALTGR, "AltGr"},
    {' ', Special::SPACE, "Espa\xC3\xA7o", 4}, {0, Special::LEFT, "\xE2\x86\x90"},
    {0, Special::RIGHT, "\xE2\x86\x92"}, {0, Special::HIDE, "Ocultar", 2},
};
inline constexpr KeyDef NAV[] = {
    {0, Special::ESC, "Esc"}, {0, Special::TAB, "Tab"}, {0, Special::CAPS, "Caps"},
    {0, Special::HOME, "Home"}, {0, Special::END, "End"}, {0, Special::PGUP, "PgUp"},
    {0, Special::PGDN, "PgDn"}, {0, Special::UP, "\xE2\x86\x91"}, {0, Special::DOWN, "\xE2\x86\x93"},
    {0, Special::DELETE_KEY, "Del"},
};
inline constexpr KeyDef S0[] = {
    {'!', Special::NONE, "!"}, {'@', Special::NONE, "@"}, {'#', Special::NONE, "#"},
    {'$', Special::NONE, "$"}, {'%', Special::NONE, "%"}, {'&', Special::NONE, "&"},
    {'*', Special::NONE, "*"}, {'(', Special::NONE, "("}, {')', Special::NONE, ")"},
    {'=', Special::NONE, "="}, {0, Special::BACKSPACE, "Apagar", 2},
};
inline constexpr KeyDef S1[] = {
    {'-', Special::NONE, "-"}, {'_', Special::NONE, "_"}, {'+', Special::NONE, "+"},
    {'/', Special::NONE, "/"}, {'\\', Special::NONE, "\\"}, {'|', Special::NONE, "|"},
    {':', Special::NONE, ":"}, {';', Special::NONE, ";"}, {'"', Special::NONE, "\""},
    {'\'', Special::NONE, "'"}, {'?', Special::NONE, "?"}, {'<', Special::NONE, "<"},
    {'>', Special::NONE, ">"},
};
inline constexpr KeyDef S2[] = {
    {'{', Special::NONE, "{"}, {'}', Special::NONE, "}"}, {'[', Special::NONE, "["},
    {']', Special::NONE, "]"}, {0x20AC, Special::NONE, "\xE2\x82\xAC"}, {0x00A3, Special::NONE, "\xC2\xA3"},
    {0x00A5, Special::NONE, "\xC2\xA5"}, {0x00A2, Special::NONE, "\xC2\xA2"}, {0x00A7, Special::NONE, "\xC2\xA7"},
    {0x00B0, Special::NONE, "\xC2\xB0"}, {0x00B1, Special::NONE, "\xC2\xB1"}, {0x00D7, Special::NONE, "\xC3\x97"},
    {0, Special::ENTER, "Enter", 2},
};
inline constexpr KeyDef S3[] = {
    {0, Special::SHIFT, "Shift", 2}, {0x00F7, Special::NONE, "\xC3\xB7"}, {0x2260, Special::NONE, "\xE2\x89\xA0"},
    {0x221A, Special::NONE, "\xE2\x88\x9A"}, {0x03C0, Special::NONE, "\xCF\x80"}, {0x221E, Special::NONE, "\xE2\x88\x9E"},
    {0x00B9, Special::NONE, "\xC2\xB9"}, {0x00B2, Special::NONE, "\xC2\xB2"}, {0x00B3, Special::NONE, "\xC2\xB3"},
    {0x00AA, Special::NONE, "\xC2\xAA"}, {0x00BA, Special::NONE, "\xC2\xBA"}, {0, Special::DEAD_ACUTE, "\xC2\xB4"},
};
inline constexpr KeyDef S4[] = {
    {0, Special::TO_LETTERS, "ABC"}, {0, Special::ALTGR, "AltGr"},
    {' ', Special::SPACE, "Espa\xC3\xA7o", 4}, {0, Special::LEFT, "\xE2\x86\x90"},
    {0, Special::RIGHT, "\xE2\x86\x92"}, {0, Special::HIDE, "Ocultar", 2},
};
} // namespace detail

inline constexpr int ROW_COUNT = 6;

// Fileira r (0..5) da camada; devolve o ponteiro e a quantidade de teclas.
inline const KeyDef* row(Layer layer, int r, int& n) {
    if (r == 5) { n = 10; return detail::NAV; }
    if (layer == Layer::LETTERS) {
        switch (r) {
            case 0: n = 11; return detail::L0;
            case 1: n = 13; return detail::L1;
            case 2: n = 13; return detail::L2;
            case 3: n = 12; return detail::L3;
            default: n = 6; return detail::L4;
        }
    }
    switch (r) {
        case 0: n = 11; return detail::S0;
        case 1: n = 13; return detail::S1;
        case 2: n = 13; return detail::S2;
        case 3: n = 12; return detail::S3;
        default: n = 6; return detail::S4;
    }
}

// ---- decisao de exibicao (deteccao automatica de touch) ----
// touch_mode segue Settings.touch_mode: 0 automatico, 1 sempre, 2 nunca.
// touch_seen vem de devc::state().touch_seen (qualquer InputEvent com
// source==1 desde o boot). focused = um campo de texto tem o foco.
inline bool should_show(bool touch_seen, uint8_t touch_mode, bool text_field_focused) {
    if (!text_field_focused) return false;
    if (touch_mode == 2) return false;
    if (touch_mode == 1) return true;
    return touch_seen;   // automatico: so aparece se ja houve toque
}

// ---- maquina de estados do teclado ----
struct Output {
    enum class Type : uint8_t { NONE = 0, CHAR, ACTION };
    Type    type = Type::NONE;
    uint32_t cp = 0;     // CHAR: caractere (UTF-32); ACTION: sem uso
    uint32_t cp2 = 0;    // CHAR: 2o caractere (acento morto sem composicao)
    Special action = Special::NONE;
};

class Keyboard {
public:
    void reset() {
        layer_ = Layer::LETTERS;
        shift_ = false; caps_ = false; altgr_ = false; dead_ = 0;
    }
    Layer layer() const { return layer_; }
    bool shift() const { return shift_; }
    bool caps() const { return caps_; }
    bool altgr() const { return altgr_; }
    uint32_t dead_pending() const { return dead_; }

    // Pressionar uma tecla do layout. Caracteres saem como CHAR (cp/cp2);
    // navegacao e edicao saem como ACTION para o app/campo tratar.
    Output press(const KeyDef& k) {
        Output o{};
        switch (k.special) {
            case Special::SHIFT: shift_ = !shift_; return o;
            case Special::CAPS: caps_ = !caps_; shift_ = false; return o;
            case Special::ALTGR: altgr_ = !altgr_; return o;
            case Special::TO_SYMBOLS: layer_ = Layer::SYMBOLS; return o;
            case Special::TO_LETTERS: layer_ = Layer::LETTERS; return o;
            case Special::DEAD_ACUTE: return dead_press(DEAD_ACUTE);
            case Special::DEAD_GRAVE: return dead_press(DEAD_GRAVE);
            case Special::DEAD_CIRC: return dead_press(DEAD_CIRC);
            case Special::DEAD_TILDE: return dead_press(DEAD_TILDE);
            case Special::DEAD_DIAERESIS: return dead_press(DEAD_DIAERESIS);
            case Special::SPACE:
                o.type = Output::Type::CHAR; o.cp = ' ';
                clear_transient(); return o;
            case Special::BACKSPACE: case Special::DELETE_KEY: case Special::ENTER:
            case Special::TAB: case Special::ESC: case Special::LEFT: case Special::RIGHT:
            case Special::UP: case Special::DOWN: case Special::HOME: case Special::END:
            case Special::PGUP: case Special::PGDN: case Special::HIDE:
                o.type = Output::Type::ACTION; o.action = k.special;
                clear_transient(); return o;
            case Special::NONE: break;
        }
        // Tecla de caractere.
        uint32_t cp = k.cp;
        if (altgr_) {
            uint32_t m = altgr_map(cp);
            if (m) cp = m;
        } else if (cp >= '0' && cp <= '9' && shift_) {
            cp = shift_digit(cp);
        } else if (shift_ || caps_) {
            cp = to_upper_cp(cp);
        }
        if (dead_) {
            uint32_t composed = compose(dead_, cp);
            o.type = Output::Type::CHAR;
            if (composed) { o.cp = composed; }
            else { o.cp = dead_; o.cp2 = cp; }   // sem composicao: emite os dois
            dead_ = 0;
        } else {
            o.type = Output::Type::CHAR; o.cp = cp;
        }
        clear_transient();
        return o;
    }

    // Equivalente de uma tecla fisica (Key) para quem roteia eventos: o
    // desktop pode alimentar o teclado virtual com o teclado fisico e
    // vice-versa. Devolve true se a tecla pertence ao teclado virtual.
    static bool is_navigation(Special s) {
        switch (s) {
            case Special::LEFT: case Special::RIGHT: case Special::UP: case Special::DOWN:
            case Special::HOME: case Special::END: case Special::PGUP: case Special::PGDN:
            case Special::TAB: case Special::ESC: return true;
            default: return false;
        }
    }

private:
    Output dead_press(uint32_t dead) {
        Output o{};
        if (dead_ == dead) {   // acento morto duas vezes: emite o acento
            o.type = Output::Type::CHAR; o.cp = dead;
            dead_ = 0;
        } else if (dead_) {    // troca de acento: emite o anterior pendente
            o.type = Output::Type::CHAR; o.cp = dead_;
            dead_ = dead;
        } else {
            dead_ = dead;      // fica pendente ate a proxima tecla
        }
        return o;
    }
    void clear_transient() {
        if (shift_) shift_ = false;   // Shift de um toque so
        altgr_ = false;
    }

    Layer    layer_ = Layer::LETTERS;
    bool     shift_ = false;
    bool     caps_ = false;
    bool     altgr_ = false;
    uint32_t dead_ = 0;
};

// ---- ganchos de foco (para o DesktopEnvironment; ver INTEGRACAO.md) ----
// on_text_field_focus(true)  -> chamar quando um campo de texto (terminal,
//   busca, notas, editor, URL) recebe o foco; (false) quando perde.
// note_touch_event()         -> chamar quando chega InputEvent.source == 1;
//   alimenta devc::state().touch_seen e should_show() passa a liberar o
//   teclado em modo automatico.
// O teclado virtual e desenhado como overlay na parte inferior da tela;
// os toques sobre ele viram press(KeyDef) e nunca chegam aos apps.
struct FocusHook {
    bool text_field_focused = false;
    bool touch_seen = false;
    void on_text_field_focus(bool focused) { text_field_focused = focused; }
    void note_touch_event() { touch_seen = true; }
    bool visible(uint8_t touch_mode) const {
        return should_show(touch_seen, touch_mode, text_field_focused);
    }
};

} // namespace vkeyboard
