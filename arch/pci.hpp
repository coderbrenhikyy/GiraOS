#pragma once
#include "../include/types.hpp"

// Enumeracao PCI generica. O acesso ao espaco de configuracao e fornecido pela
// arquitetura: portas 0xCF8/0xCFC no x86_64, ECAM (ACPI MCFG) no ARM64.
namespace pci {

struct ConfigAccess {
    virtual uint32_t read32(uint8_t, uint8_t, uint8_t, uint16_t) { return 0xFFFFFFFF; }
    virtual void write32(uint8_t, uint8_t, uint8_t, uint16_t, uint32_t) {}
};

struct Device {
    uint8_t bus = 0, dev = 0, fn = 0;
    uint16_t vendor = 0xFFFF, device = 0;
    uint8_t cls = 0, subcls = 0, progif = 0;
    uint64_t bar[6] = {};
    bool bar_io[6] = {};
};

inline uint16_t read16(ConfigAccess& a, const Device& d, uint16_t off) {
    return static_cast<uint16_t>(a.read32(d.bus, d.dev, d.fn, off & ~3) >> ((off & 2) * 8));
}

inline void decode_bars(ConfigAccess& a, Device& d) {
    for (int i = 0; i < 6; ++i) {
        uint32_t v = a.read32(d.bus, d.dev, d.fn, static_cast<uint16_t>(0x10 + i * 4));
        if (v & 1) { d.bar_io[i] = true; d.bar[i] = v & ~3u; continue; }
        uint64_t addr = v & ~0xFu;
        if (((v >> 1) & 3) == 2 && i < 5) { // BAR de 64 bits
            addr |= static_cast<uint64_t>(a.read32(d.bus, d.dev, d.fn, static_cast<uint16_t>(0x14 + i * 4))) << 32;
            d.bar[i] = addr;
            ++i;
            continue;
        }
        d.bar[i] = addr;
    }
}

// Tamanho de uma BAR de memoria (0 = BAR de I/O, ausente ou o indice e a metade alta de uma
// BAR de 64 bits). Metodo padrao: escreve 1 em todos os bits, le a mascara e devolve o valor
// original, com a decodificacao de memoria desligada no meio. So pode ser usado enquanto
// ninguem mais acessa o dispositivo (no x86_64: na montagem das tabelas de pagina, com uma CPU).
inline uint64_t mem_bar_size(ConfigAccess& a, const Device& d, int i) {
    if (i < 0 || i > 5) return 0;
    auto off = static_cast<uint16_t>(0x10 + i * 4);
    uint32_t lo = a.read32(d.bus, d.dev, d.fn, off);
    if (lo & 1) return 0;
    bool is64 = ((lo >> 1) & 3) == 2;
    if (is64 && i == 5) return 0;
    uint32_t cmd = a.read32(d.bus, d.dev, d.fn, 0x04) & 0xFFFF;      // sem os bits de status (RW1C)
    a.write32(d.bus, d.dev, d.fn, 0x04, cmd & ~0x2u);
    a.write32(d.bus, d.dev, d.fn, off, 0xFFFFFFFFu);
    uint32_t mlo = a.read32(d.bus, d.dev, d.fn, off);
    a.write32(d.bus, d.dev, d.fn, off, lo);
    uint32_t mhi = 0xFFFFFFFFu;
    if (is64) {
        auto off_hi = static_cast<uint16_t>(off + 4);
        uint32_t hi = a.read32(d.bus, d.dev, d.fn, off_hi);
        a.write32(d.bus, d.dev, d.fn, off_hi, 0xFFFFFFFFu);
        mhi = a.read32(d.bus, d.dev, d.fn, off_hi);
        a.write32(d.bus, d.dev, d.fn, off_hi, hi);
    }
    a.write32(d.bus, d.dev, d.fn, 0x04, cmd);
    uint64_t mask = (static_cast<uint64_t>(mhi) << 32) | (mlo & ~0xFu);
    if ((mlo & ~0xFu) == 0) return 0;                                  // BAR nao implementada
    return ~mask + 1;
}

// Habilita espaco de I/O, memoria e bus mastering (necessario para DMA).
inline void enable(ConfigAccess& a, const Device& d) {
    uint32_t cmd = a.read32(d.bus, d.dev, d.fn, 0x04);
    a.write32(d.bus, d.dev, d.fn, 0x04, (cmd & 0xFFFF0000u) | (cmd & 0xFFFF) | 0x7);
}

// Procura o primeiro dispositivo com a classe/subclasse pedidas.
inline bool find(ConfigAccess& a, uint8_t cls, uint8_t sub, Device& out, int max_bus = 8) {
    for (int bus = 0; bus < max_bus; ++bus)
        for (int dev = 0; dev < 32; ++dev)
            for (int fn = 0; fn < 8; ++fn) {
                uint32_t id = a.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), static_cast<uint8_t>(fn), 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                uint32_t c = a.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), static_cast<uint8_t>(fn), 0x08);
                if ((c >> 24) == cls && ((c >> 16) & 0xFF) == sub) {
                    out.bus = static_cast<uint8_t>(bus); out.dev = static_cast<uint8_t>(dev); out.fn = static_cast<uint8_t>(fn);
                    out.vendor = static_cast<uint16_t>(id); out.device = static_cast<uint16_t>(id >> 16);
                    out.cls = cls; out.subcls = sub; out.progif = static_cast<uint8_t>(c >> 8);
                    decode_bars(a, out);
                    return true;
                }
                if (fn == 0 && !((a.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), 0, 0x0C) >> 16) & 0x80)) break; // nao multifuncao
            }
    return false;
}
} // namespace pci
