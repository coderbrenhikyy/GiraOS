#pragma once
// v1.3 / v1.4: categoria do dispositivo e adaptacao automatica da interface.
//
// Combina sinais reais de hardware (SMBIOS tipo 3 Chassi + ACPI FADT PM_Profile
// via arch/hw_detect.hpp) com tamanho logico da tela (GOP) e eventos de toque
// recebidos (HID USB / virtio-input). Quando nao ha acelerometro nem EDID,
// declara honestamente a base da classificacao e mantem a rotacao manual.
#include "../include/types.hpp"

namespace devc {

enum class Kind : uint8_t {
    COMPUTER = 0, PORTRAIT_MONITOR, TABLET, PHONE, NOTEBOOK, TV, HYBRID
};

struct State {
    bool    touch_seen = false;  // algum evento de toque desde o boot
    uint8_t kind = 0;            // ultima Kind calculada pelo desktop (para o terminal)
    uint8_t hw_hint = 0;         // dica de hardware (0=auto, 1=desktop, 2=notebook, 3=tablet, 4=phone, 5=tv, 6=hybrid)
};
inline State& state() {
    static State s;
    return s;
}

// w, h: tamanho logico em pontos (pixels / escala da interface).
inline Kind classify(int32_t w, int32_t h, bool touch, uint8_t hw_hint = 0) {
    int32_t s = w < h ? w : h;
    if (hw_hint == 4) return Kind::PHONE;
    if (hw_hint == 5) return Kind::TV;
    if (hw_hint == 6) return touch ? Kind::HYBRID : Kind::NOTEBOOK;
    if (hw_hint == 3) return Kind::TABLET;
    if (touch) return s < 700 ? Kind::PHONE : Kind::TABLET;
    if (hw_hint == 2) return Kind::NOTEBOOK;
    return h > w ? Kind::PORTRAIT_MONITOR : Kind::COMPUTER;
}

inline const char* name(Kind k) {
    switch (k) {
        case Kind::PHONE:            return "celular (toque, tela estreita)";
        case Kind::TABLET:           return "tablet (toque)";
        case Kind::PORTRAIT_MONITOR: return "monitor em retrato";
        case Kind::NOTEBOOK:         return "notebook (teclado, touchpad e economia)";
        case Kind::TV:               return "televisão (controle remoto / 10-foot UI)";
        case Kind::HYBRID:           return "híbrido (alternância toque + desktop)";
        default:                     return "computador (mouse e teclado)";
    }
}

// Adaptacoes: celular abre janelas maximizadas (modo compacto); toque/tablet/hibrido
// aumentam alvos do Dock e botoes; TV amplia legibilidade para distancia.
inline bool force_compact(Kind k) { return k == Kind::PHONE; }
inline bool touch_targets(Kind k) { return k == Kind::PHONE || k == Kind::TABLET || k == Kind::HYBRID; }
inline bool tv_mode(Kind k) { return k == Kind::TV; }

inline const char* rotation_name(int q) {
    switch (q & 3) { case 1: return "90 graus"; case 2: return "180 graus"; case 3: return "270 graus"; default: return "0 graus"; }
}

} // namespace devc

