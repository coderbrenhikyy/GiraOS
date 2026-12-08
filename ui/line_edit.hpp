#pragma once
// Campo de texto de uma linha (UTF-8), compartilhado pelos apps v2.6
// (Clima, Contatos, Telefone, Mensagens, Ancoragem).
#include "../arch/hal.hpp"
#include "../include/types.hpp"

template <int N>
struct LineEdit {
    char buf[N]{};
    int  len = 0;
    bool focus = false;

    void set(const char* s) { kstd::strcpy_safe(buf, s, N); len = static_cast<int>(kstd::strlen(buf)); }
    void clear() { volatile char* p = buf; for (int i = 0; i < N; ++i) p[i] = 0; len = 0; }
    // Retorna: 0 = ignorada, 1 = editou, 2 = ENTER, 3 = ESC.
    // `aceita` filtra caracteres (nullptr = todos imprimiveis).
    int key(const InputEvent& ev, bool (*aceita)(uint32_t) = nullptr) {
        if (!focus) return 0;
        if (ev.key == Key::ESC) { focus = false; return 3; }
        if (ev.key == Key::ENTER) return 2;
        if (ev.key == Key::BACKSPACE) {
            if (len > 0) {
                --len;
                while (len > 0 && (static_cast<uint8_t>(buf[len]) & 0xC0) == 0x80) --len;
                buf[len] = 0;
            }
            return 1;
        }
        if (ev.key == Key::CHAR && !(ev.mods & Mod::CTRL) && ev.cp >= 0x20 && (!aceita || aceita(ev.cp))) {
            char u[5]; int n = kstd::utf8_encode(ev.cp, u);
            if (len + n < N - 1) { for (int i = 0; i < n; ++i) buf[len++] = u[i]; buf[len] = 0; }
            return 1;
        }
        return 1;   // com foco, o campo consome as demais teclas
    }
};
