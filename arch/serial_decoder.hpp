#pragma once
#include "hal.hpp"

// Decodificador de terminal serial: sequencias ANSI/VT100 (setas, Home/End,
// PgUp/PgDn, Delete, F1-F12, modificadores), UTF-8 multibyte e teclas Ctrl.
// Corrige o bug da v0.3, onde W/A/S/D eram sequestradas para mover o cursor
// (impossibilitando digitar 's' e 'd') e ESC das setas travava a sessao.
class SerialDecoder {
public:
    void feed(uint8_t b, uint64_t now, EventQueue& out) {
        switch (state_) {
            case State::GROUND: ground(b, now, out); break;
            case State::ESC:
                if (b == '[') { state_ = State::CSI; param_count_ = 0; params_[0] = params_[1] = 0; have_digit_ = false; }
                else if (b == 'O') { state_ = State::SS3; }
                else { // Alt+tecla
                    state_ = State::GROUND;
                    InputEvent e = translate_ground(b);
                    e.mods |= Mod::ALT;
                    if (e.type != InputEvent::Type::NONE) out.push(e);
                }
                break;
            case State::CSI:
                if (b >= '0' && b <= '9') {
                    if (param_count_ == 0) param_count_ = 1;
                    params_[param_count_ - 1] = params_[param_count_ - 1] * 10 + (b - '0');
                    have_digit_ = true;
                } else if (b == ';') {
                    if (param_count_ == 0) param_count_ = 1;
                    if (param_count_ < 2) { ++param_count_; params_[param_count_ - 1] = 0; }
                } else {
                    finish_csi(b, out);
                    state_ = State::GROUND;
                }
                break;
            case State::SS3:
                state_ = State::GROUND;
                switch (b) {
                    case 'P': out.push(make_key(Key::F1)); break;
                    case 'Q': out.push(make_key(Key::F2)); break;
                    case 'R': out.push(make_key(Key::F3)); break;
                    case 'S': out.push(make_key(Key::F4)); break;
                    case 'H': out.push(make_key(Key::HOME)); break;
                    case 'F': out.push(make_key(Key::END)); break;
                    case 'A': out.push(make_key(Key::UP)); break;
                    case 'B': out.push(make_key(Key::DOWN)); break;
                    case 'C': out.push(make_key(Key::RIGHT)); break;
                    case 'D': out.push(make_key(Key::LEFT)); break;
                    default: break;
                }
                break;
            case State::UTF8:
                if ((b & 0xC0) != 0x80) { state_ = State::GROUND; ground(b, now, out); break; }
                cp_ = (cp_ << 6) | (b & 0x3F);
                if (--utf8_left_ == 0) {
                    state_ = State::GROUND;
                    out.push(make_key(Key::CHAR, 0, cp_));
                }
                break;
        }
    }

    // ESC isolado: so e emitido apos um curto silencio (~30 ms).
    void flush(uint64_t now, uint64_t tps, EventQueue& out) {
        if (state_ == State::ESC && now - esc_time_ > tps / 32) {
            state_ = State::GROUND;
            out.push(make_key(Key::ESC));
        }
    }

private:
    enum class State : uint8_t { GROUND, ESC, CSI, SS3, UTF8 };

    static InputEvent translate_ground(uint8_t b) {
        if (b == '\r' || b == '\n') return make_key(Key::ENTER);
        if (b == '\t') return make_key(Key::TAB);
        if (b == 8 || b == 127) return make_key(Key::BACKSPACE);
        if (b >= 1 && b <= 26) return make_key(Key::CHAR, Mod::CTRL, static_cast<uint32_t>('a' + b - 1));
        if (b >= 0x20 && b < 0x7F) return make_key(Key::CHAR, 0, b);
        return {};
    }

    void ground(uint8_t b, uint64_t now, EventQueue& out) {
        if (b == 0x1B) { state_ = State::ESC; esc_time_ = now; return; }
        if (b == '\n' && last_was_cr_) { last_was_cr_ = false; return; } // CRLF -> um ENTER
        last_was_cr_ = (b == '\r');
        if ((b & 0xE0) == 0xC0) { state_ = State::UTF8; cp_ = b & 0x1F; utf8_left_ = 1; return; }
        if ((b & 0xF0) == 0xE0) { state_ = State::UTF8; cp_ = b & 0x0F; utf8_left_ = 2; return; }
        if ((b & 0xF8) == 0xF0) { state_ = State::UTF8; cp_ = b & 0x07; utf8_left_ = 3; return; }
        InputEvent e = translate_ground(b);
        if (e.type != InputEvent::Type::NONE) out.push(e);
    }

    void finish_csi(uint8_t final_b, EventQueue& out) {
        uint8_t mods = 0;
        if (param_count_ >= 2) {
            uint32_t m = params_[1] > 0 ? params_[1] - 1 : 0;
            if (m & 1) mods |= Mod::SHIFT;
            if (m & 2) mods |= Mod::ALT;
            if (m & 4) mods |= Mod::CTRL;
        }
        Key k = Key::NONE;
        switch (final_b) {
            case 'A': k = Key::UP; break;
            case 'B': k = Key::DOWN; break;
            case 'C': k = Key::RIGHT; break;
            case 'D': k = Key::LEFT; break;
            case 'H': k = Key::HOME; break;
            case 'F': k = Key::END; break;
            case 'Z': k = Key::TAB; mods |= Mod::SHIFT; break;
            case '~':
                switch (have_digit_ ? params_[0] : 0) {
                    case 1: case 7: k = Key::HOME; break;
                    case 3: k = Key::DEL; break;
                    case 4: case 8: k = Key::END; break;
                    case 5: k = Key::PGUP; break;
                    case 6: k = Key::PGDN; break;
                    case 11: k = Key::F1; break;
                    case 12: k = Key::F2; break;
                    case 13: k = Key::F3; break;
                    case 14: k = Key::F4; break;
                    case 15: k = Key::F5; break;
                    case 17: k = Key::F6; break;
                    case 18: k = Key::F7; break;
                    case 19: k = Key::F8; break;
                    case 20: k = Key::F9; break;
                    case 21: k = Key::F10; break;
                    case 23: k = Key::F11; break;
                    case 24: k = Key::F12; break;
                    default: break;
                }
                break;
            default: break;
        }
        if (k != Key::NONE) out.push(make_key(k, mods));
    }

    State    state_       = State::GROUND;
    uint64_t esc_time_    = 0;
    uint32_t params_[2]   = {0, 0};
    uint32_t param_count_ = 0;
    bool     have_digit_  = false;
    bool     last_was_cr_ = false;
    uint32_t cp_          = 0;
    uint32_t utf8_left_   = 0;
};

