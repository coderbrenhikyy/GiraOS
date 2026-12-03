#pragma once
// v1.3: categoria do dispositivo e adaptacao da interface.
//
// O GiraOS so sabe o que o firmware e os drivers contam: tamanho do quadro em
// pixels (GOP), escala da interface, rotacao escolhida e se ja chegou algum
// evento de TOQUE (digitalizador HID ou virtio). Nao ha EDID (tamanho fisico
// em polegadas), bateria nem acelerometro, entao a categoria e uma estimativa
// declarada como tal, e a rotacao automatica por sensor nao existe: a rotacao
// e escolhida em Ajustes > Aparencia, no terminal ("tela girar 90") ou no
// giraos.cfg ("rotacao=90").
#include "../include/types.hpp"

namespace devc {

enum class Kind : uint8_t { COMPUTER = 0, PORTRAIT_MONITOR, TABLET, PHONE };

struct State {
    bool    touch_seen = false;  // algum evento de toque desde o boot
    uint8_t kind = 0;            // ultima Kind calculada pelo desktop (para o terminal)
};
inline State& state() {
    static State s;
    return s;
}

// w, h: tamanho logico em pontos (pixels / escala da interface).
inline Kind classify(int32_t w, int32_t h, bool touch) {
    int32_t s = w < h ? w : h;
    if (touch) return s < 700 ? Kind::PHONE : Kind::TABLET;
    return h > w ? Kind::PORTRAIT_MONITOR : Kind::COMPUTER;
}

inline const char* name(Kind k) {
    switch (k) {
        case Kind::PHONE: return "celular (toque, tela estreita)";
        case Kind::TABLET: return "tablet (toque)";
        case Kind::PORTRAIT_MONITOR: return "monitor em retrato";
        default: return "computador (mouse e teclado)";
    }
}

// Adaptacoes: em celular as janelas abrem maximizadas (modo compacto); com
// toque, alvos maiores no Dock e nos botoes das janelas.
inline bool force_compact(Kind k) { return k == Kind::PHONE; }
inline bool touch_targets(Kind k) { return k == Kind::PHONE || k == Kind::TABLET; }

inline const char* rotation_name(int q) {
    switch (q & 3) { case 1: return "90 graus"; case 2: return "180 graus"; case 3: return "270 graus"; default: return "0 graus"; }
}

} // namespace devc
