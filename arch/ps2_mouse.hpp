#pragma once
#include "hal.hpp"

// Decodificador de pacotes PS/2 de 3 bytes com sincronizacao pelo bit 3,
// sinal de 9 bits (bits 4/5 do byte de flags) e descarte de overflow.
class Ps2MouseDecoder {
public:
    void feed(uint8_t b, EventQueue& out) {
        if (cycle_ == 0 && !(b & 0x08)) return; // fora de sincronia: aguarda byte de flags
        pkt_[cycle_++] = b;
        if (cycle_ < 3) return;
        cycle_ = 0;
        uint8_t flags = pkt_[0];
        if (flags & 0xC0) return; // overflow X/Y
        int32_t dx = static_cast<int32_t>(pkt_[1]) - ((flags & 0x10) ? 256 : 0);
        int32_t dy = static_cast<int32_t>(pkt_[2]) - ((flags & 0x20) ? 256 : 0);
        InputEvent e;
        e.type    = InputEvent::Type::MOUSE;
        e.buttons = flags & 0x07;
        e.dx      = dx;
        e.dy      = -dy; // PS/2: Y positivo para cima
        out.push(e);
    }
    void reset() { cycle_ = 0; }

private:
    uint8_t cycle_ = 0;
    uint8_t pkt_[3]{};
};

