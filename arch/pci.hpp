#pragma once
#include "../include/types.hpp"

// Enumeracao PCI generica + suporte a capacidades MSI / MSI-X (v1.8).
// O acesso ao espaco de configuracao e fornecido pela arquitetura:
// portas 0xCF8/0xCFC no x86_64, ECAM (ACPI MCFG) no ARM64.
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

inline uint8_t read8(ConfigAccess& a, const Device& d, uint16_t off) {
    return static_cast<uint8_t>(a.read32(d.bus, d.dev, d.fn, off & ~3) >> ((off & 3) * 8));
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

inline uint64_t mem_bar_size(ConfigAccess& a, const Device& d, int i) {
    if (i < 0 || i > 5) return 0;
    auto off = static_cast<uint16_t>(0x10 + i * 4);
    uint32_t lo = a.read32(d.bus, d.dev, d.fn, off);
    if (lo & 1) return 0;
    bool is64 = ((lo >> 1) & 3) == 2;
    if (is64 && i == 5) return 0;
    uint32_t cmd = a.read32(d.bus, d.dev, d.fn, 0x04) & 0xFFFF;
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
    if ((mlo & ~0xFu) == 0) return 0;
    return ~mask + 1;
}

// Habilita espaco de I/O, memoria e bus mastering (necessario para DMA).
inline void enable(ConfigAccess& a, const Device& d) {
    uint32_t cmd = a.read32(d.bus, d.dev, d.fn, 0x04);
    a.write32(d.bus, d.dev, d.fn, 0x04, (cmd & 0xFFFF0000u) | (cmd & 0xFFFF) | 0x7);
}

// Percorre a lista encadeada de capacidades PCI (Capability ID: 0x05=MSI, 0x11=MSI-X).
inline uint8_t find_cap(ConfigAccess& a, const Device& d, uint8_t cap_id) {
    uint16_t status = read16(a, d, 0x06);
    if (!(status & (1u << 4))) return 0; // sem lista de capacidades
    uint8_t ptr = static_cast<uint8_t>(read8(a, d, 0x34) & 0xFCu);
    for (int guard = 0; guard < 48 && ptr >= 0x40; ++guard) {
        uint32_t reg = a.read32(d.bus, d.dev, d.fn, ptr);
        if ((reg & 0xFFu) == cap_id) return ptr;
        ptr = static_cast<uint8_t>(((reg >> 8) & 0xFCu));
    }
    return 0;
}

// Configura MSI (Capability 0x05) direcionado a LAPIC/GIC ITS (x86_64: 0xFEE00000 | (apic_id << 12)).
inline bool enable_msi(ConfigAccess& a, const Device& d, uint64_t msg_addr, uint16_t msg_data) {
    uint8_t cap = find_cap(a, d, 0x05);
    if (!cap) return false;
    uint32_t hdr = a.read32(d.bus, d.dev, d.fn, cap);
    uint16_t ctrl = static_cast<uint16_t>(hdr >> 16);
    bool is64 = (ctrl & (1u << 7)) != 0;
    a.write32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 4), static_cast<uint32_t>(msg_addr & 0xFFFFFFFFu));
    if (is64) {
        a.write32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 8), static_cast<uint32_t>(msg_addr >> 32));
        a.write32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 12), msg_data);
    } else {
        a.write32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 8), msg_data);
    }
    // Desabilita INTx legado (bit 10 de Command) e habilita MSI (bit 0 de Message Control, 1 vetor).
    uint32_t cmd = a.read32(d.bus, d.dev, d.fn, 0x04);
    a.write32(d.bus, d.dev, d.fn, 0x04, (cmd & 0xFFFF0000u) | ((cmd & 0xFFFFu) | (1u << 10)));
    ctrl = static_cast<uint16_t>((ctrl & ~(0x7u << 4)) | 1u); // Multiple Message Enable = 0 (1 vetor), Enable = 1
    a.write32(d.bus, d.dev, d.fn, cap, (hdr & 0xFFFFu) | (static_cast<uint32_t>(ctrl) << 16));
    return true;
}

// Configura entrada 0 de MSI-X (Capability 0x11) quando MSI classico nao estiver disponivel.
inline bool enable_msix(ConfigAccess& a, const Device& d, uint64_t msg_addr, uint32_t msg_data) {
    uint8_t cap = find_cap(a, d, 0x11);
    if (!cap) return false;
    uint32_t hdr = a.read32(d.bus, d.dev, d.fn, cap);
    uint32_t tbl = a.read32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 4));
    uint8_t bir = static_cast<uint8_t>(tbl & 0x7u);
    uint32_t off = tbl & ~0x7u;
    if (bir >= 6 || d.bar_io[bir] || !d.bar[bir]) return false;
    auto* entry = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(d.bar[bir] + off));
    entry[0] = static_cast<uint32_t>(msg_addr & 0xFFFFFFFFu);
    entry[1] = static_cast<uint32_t>(msg_addr >> 32);
    entry[2] = msg_data;
    entry[3] = 0; // unmask entrada 0
    uint32_t cmd = a.read32(d.bus, d.dev, d.fn, 0x04);
    a.write32(d.bus, d.dev, d.fn, 0x04, (cmd & 0xFFFF0000u) | ((cmd & 0xFFFFu) | (1u << 10)));
    uint16_t ctrl = static_cast<uint16_t>(hdr >> 16);
    ctrl = static_cast<uint16_t>((ctrl & ~(1u << 14)) | (1u << 15)); // Function Mask=0, MSI-X Enable=1
    a.write32(d.bus, d.dev, d.fn, cap, (hdr & 0xFFFFu) | (static_cast<uint32_t>(ctrl) << 16));
    return true;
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
                if (fn == 0 && !((a.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), 0, 0x0C) >> 16) & 0x80)) break;
            }
    return false;
}

} // namespace pci

