#pragma once
#include "hal.hpp"

// Decodificador de teclado PS/2 (scancode set 1, traducao 8042 ativa).
// Layouts ABNT2 (padrao) e US, Shift/Caps/Ctrl/Alt/AltGr, prefixo E0,
// e teclas mortas para acentuacao do Portugues (´ ` ~ ^ ¨).
class Ps2KeyboardDecoder {
public:
    void set_layout(KbLayout l) { layout_ = l; dead_ = 0; }
    KbLayout layout() const { return layout_; }

    void feed(uint8_t sc, EventQueue& out) {
        if (skip_ > 0) { --skip_; return; }
        if (sc == 0xE0) { e0_ = true; return; }
        if (sc == 0xE1) { skip_ = 5; return; } // Pause/Break: ignora sequencia inteira
        if (sc == 0x00 || sc == 0xFA || sc == 0xFE || sc == 0xFF) { e0_ = false; return; }

        bool release = (sc & 0x80) != 0;
        uint8_t code = sc & 0x7F;
        bool ext = e0_;
        e0_ = false;

        // Modificadores
        if (ext && (code == 0x5B || code == 0x5C)) { // Super (Windows/Command)
            if (!release) { super_ = true; super_alone_ = true; }
            else { super_ = false; if (super_alone_) out.push(make_key(Key::SUPER)); super_alone_ = false; }
            return;
        }
        if (!release) super_alone_ = false;
        if (code == 0x2A || code == 0x36) { if (!ext) shift_ = !release; return; }
        if (code == 0x1D) { ctrl_ = !release; return; }
        if (code == 0x38) { if (ext) altgr_ = !release; else alt_ = !release; return; }
        if (code == 0x3A) { if (!release) caps_ = !caps_; return; }
        if (release) {   // soltar: so as teclas de jogo (setas, espaco, Enter, Z X A D W S)
            Key k = Key::NONE;
            uint32_t cp = 0;
            if (ext) k = code == 0x48 ? Key::UP : code == 0x4B ? Key::LEFT : code == 0x4D ? Key::RIGHT : code == 0x50 ? Key::DOWN : Key::NONE;
            else switch (code) {
                case 0x39: k = Key::CHAR; cp = ' '; break;
                case 0x1C: k = Key::ENTER; break;
                case 0x2C: k = Key::CHAR; cp = 'z'; break;
                case 0x2D: k = Key::CHAR; cp = 'x'; break;
                case 0x1E: k = Key::CHAR; cp = 'a'; break;
                case 0x20: k = Key::CHAR; cp = 'd'; break;
                case 0x11: k = Key::CHAR; cp = 'w'; break;
                case 0x1F: k = Key::CHAR; cp = 's'; break;
                default: break;
            }
            if (k != Key::NONE) { InputEvent e = make_key(k, 0, cp); e.released = 1; out.push(e); }
            return;
        }

        uint8_t mods = static_cast<uint8_t>((shift_ ? Mod::SHIFT : 0) | (ctrl_ ? Mod::CTRL : 0) | (alt_ ? Mod::ALT : 0) | (super_ ? Mod::SUPER : 0));

        if (ext) {
            switch (code) {
                case 0x1C: out.push(make_key(Key::ENTER, mods)); return;
                case 0x47: out.push(make_key(Key::HOME, mods)); return;
                case 0x48: out.push(make_key(Key::UP, mods)); return;
                case 0x49: out.push(make_key(Key::PGUP, mods)); return;
                case 0x4B: out.push(make_key(Key::LEFT, mods)); return;
                case 0x4D: out.push(make_key(Key::RIGHT, mods)); return;
                case 0x4F: out.push(make_key(Key::END, mods)); return;
                case 0x50: out.push(make_key(Key::DOWN, mods)); return;
                case 0x51: out.push(make_key(Key::PGDN, mods)); return;
                case 0x53: out.push(make_key(Key::DEL, mods)); return;
                case 0x52: out.push(make_key(Key::INSERT, mods)); return;
                case 0x35: emit_char('/', mods, out); return;
                default: return;
            }
        }

        switch (code) {
            case 0x01: dead_ = 0; out.push(make_key(Key::ESC, mods)); return;
            case 0x0E: out.push(make_key(Key::BACKSPACE, mods)); return;
            case 0x0F: out.push(make_key(Key::TAB, mods)); return;
            case 0x1C: out.push(make_key(Key::ENTER, mods)); return;
            case 0x3B: out.push(make_key(Key::F1, mods)); return;
            case 0x3C: out.push(make_key(Key::F2, mods)); return;
            case 0x3D: out.push(make_key(Key::F3, mods)); return;
            case 0x3E: out.push(make_key(Key::F4, mods)); return;
            case 0x3F: out.push(make_key(Key::F5, mods)); return;
            case 0x40: out.push(make_key(Key::F6, mods)); return;
            case 0x41: out.push(make_key(Key::F7, mods)); return;
            case 0x42: out.push(make_key(Key::F8, mods)); return;
            case 0x43: out.push(make_key(Key::F9, mods)); return;
            case 0x44: out.push(make_key(Key::F10, mods)); return;
            case 0x57: out.push(make_key(Key::F11, mods)); return;
            case 0x58: out.push(make_key(Key::F12, mods)); return;
            default: break;
        }

        // AltGr no ABNT2: AltGr+Q = '/', AltGr+W = '?'
        if (altgr_ && layout_ == KbLayout::ABNT2) {
            if (code == 0x10) { emit_char('/', mods, out); return; }
            if (code == 0x11) { emit_char('?', mods, out); return; }
            return;
        }

        uint32_t cp = lookup(code);
        if (cp == 0) return;

        if (cp >= DEAD_BASE) {
            if (dead_ != 0) { // duas mortas seguidas: emite a primeira como caractere
                emit_char(dead_standalone(dead_), mods, out);
                dead_ = 0;
                if (cp == last_dead_key_) return;
            }
            dead_ = cp;
            last_dead_key_ = cp;
            return;
        }
        emit_char(cp, mods, out);
    }

    static uint32_t compose(uint32_t dead, uint32_t base) {
        struct Map { uint32_t dead, base, out; };
        static constexpr Map table[] = {
            {DEAD_ACUTE, 'a', 0xE1}, {DEAD_ACUTE, 'e', 0xE9}, {DEAD_ACUTE, 'i', 0xED}, {DEAD_ACUTE, 'o', 0xF3}, {DEAD_ACUTE, 'u', 0xFA},
            {DEAD_ACUTE, 'A', 0xC1}, {DEAD_ACUTE, 'E', 0xC9}, {DEAD_ACUTE, 'I', 0xCD}, {DEAD_ACUTE, 'O', 0xD3}, {DEAD_ACUTE, 'U', 0xDA},
            {DEAD_ACUTE, 'c', 0xE7}, {DEAD_ACUTE, 'C', 0xC7},
            {DEAD_GRAVE, 'a', 0xE0}, {DEAD_GRAVE, 'A', 0xC0},
            {DEAD_TILDE, 'a', 0xE3}, {DEAD_TILDE, 'o', 0xF5}, {DEAD_TILDE, 'A', 0xC3}, {DEAD_TILDE, 'O', 0xD5},
            {DEAD_CIRC,  'a', 0xE2}, {DEAD_CIRC,  'e', 0xEA}, {DEAD_CIRC,  'o', 0xF4},
            {DEAD_CIRC,  'A', 0xC2}, {DEAD_CIRC,  'E', 0xCA}, {DEAD_CIRC,  'O', 0xD4},
            {DEAD_DIAER, 'u', 0xFC}, {DEAD_DIAER, 'U', 0xDC},
        };
        for (const auto& m : table) {
            if (m.dead == dead && m.base == base) return m.out;
        }
        return 0;
    }

private:
    static constexpr uint32_t DEAD_BASE  = 0xF000;
    static constexpr uint32_t DEAD_ACUTE = 0xF001;
    static constexpr uint32_t DEAD_GRAVE = 0xF002;
    static constexpr uint32_t DEAD_TILDE = 0xF003;
    static constexpr uint32_t DEAD_CIRC  = 0xF004;
    static constexpr uint32_t DEAD_DIAER = 0xF005;

    static uint32_t dead_standalone(uint32_t d) {
        switch (d) {
            case DEAD_ACUTE: return '\'';
            case DEAD_GRAVE: return '`';
            case DEAD_TILDE: return '~';
            case DEAD_CIRC:  return '^';
            default:         return '"';
        }
    }

    void emit_char(uint32_t cp, uint8_t mods, EventQueue& out) {
        if (dead_ != 0) {
            uint32_t d = dead_;
            dead_ = 0;
            if (cp == ' ') { out.push(make_key(Key::CHAR, mods, dead_standalone(d))); return; }
            uint32_t c = compose(d, cp);
            if (c) { out.push(make_key(Key::CHAR, mods, c)); return; }
            out.push(make_key(Key::CHAR, mods, dead_standalone(d)));
        }
        if ((mods & Mod::CTRL) && cp >= 'A' && cp <= 'Z') cp += 32;
        out.push(make_key(Key::CHAR, mods, cp));
    }

    uint32_t lookup(uint8_t code) const {
        static constexpr char LETTERS_Q[] = "qwertyuiop";  // 0x10..0x19
        static constexpr char LETTERS_A[] = "asdfghjkl";   // 0x1E..0x26
        static constexpr char LETTERS_Z[] = "zxcvbnm";     // 0x2C..0x32
        bool abnt = (layout_ == KbLayout::ABNT2);

        char letter = 0;
        if (code >= 0x10 && code <= 0x19) letter = LETTERS_Q[code - 0x10];
        else if (code >= 0x1E && code <= 0x26) letter = LETTERS_A[code - 0x1E];
        else if (code >= 0x2C && code <= 0x32) letter = LETTERS_Z[code - 0x2C];
        if (letter) {
            bool upper = shift_ != caps_;
            return upper ? static_cast<uint32_t>(letter - 32) : static_cast<uint32_t>(letter);
        }
        if (abnt && code == 0x27) return (shift_ != caps_) ? 0xC7u : 0xE7u; // Ç / ç

        if (code >= 0x02 && code <= 0x0B) {
            static constexpr char DIG[]     = "1234567890";
            static constexpr char SHIFT_US[] = "!@#$%^&*()";
            if (!shift_) return static_cast<uint32_t>(DIG[code - 0x02]);
            if (abnt && code == 0x07) return DEAD_DIAER; // Shift+6 = ¨
            return static_cast<uint32_t>(SHIFT_US[code - 0x02]);
        }
        if (code == 0x39) return ' ';
        if (code >= 0x47 && code <= 0x53) { // teclado numerico (NumLock ligado)
            static constexpr char KP[] = "789-456+1230.";
            return static_cast<uint32_t>(KP[code - 0x47]);
        }
        if (code == 0x37) return '*';

        struct Pair { uint8_t code; uint32_t normal, shifted; };
        static constexpr Pair US[] = {
            {0x0C, '-', '_'}, {0x0D, '=', '+'}, {0x1A, '[', '{'}, {0x1B, ']', '}'},
            {0x27, ';', ':'}, {0x28, '\'', '"'}, {0x29, '`', '~'}, {0x2B, '\\', '|'},
            {0x33, ',', '<'}, {0x34, '.', '>'}, {0x35, '/', '?'}, {0x56, '\\', '|'},
        };
        static constexpr Pair BR[] = {
            {0x0C, '-', '_'}, {0x0D, '=', '+'}, {0x1A, DEAD_ACUTE, DEAD_GRAVE}, {0x1B, '[', '{'},
            {0x28, DEAD_TILDE, DEAD_CIRC}, {0x29, '\'', '"'}, {0x2B, ']', '}'},
            {0x33, ',', '<'}, {0x34, '.', '>'}, {0x35, ';', ':'}, {0x56, '\\', '|'}, {0x73, '/', '?'},
        };
        const Pair* tbl = abnt ? BR : US;
        size_t n = abnt ? sizeof(BR) / sizeof(BR[0]) : sizeof(US) / sizeof(US[0]);
        for (size_t i = 0; i < n; ++i) {
            if (tbl[i].code == code) return shift_ ? tbl[i].shifted : tbl[i].normal;
        }
        return 0;
    }

    KbLayout layout_        = KbLayout::ABNT2;
    bool     e0_            = false;
    bool     shift_         = false;
    bool     ctrl_          = false;
    bool     alt_           = false;
    bool     altgr_         = false;
    bool     caps_          = false;
    bool     super_         = false;
    bool     super_alone_   = false;
    uint8_t  skip_          = 0;
    uint32_t dead_          = 0;
    uint32_t last_dead_key_ = 0;
};

