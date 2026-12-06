#pragma once
// Acesso ao espaco de configuracao PCI por plataforma (v1.0):
//   x86_64 -> portas 0xCF8/0xCFC;  ARM64/ARMv7 -> ECAM da tabela ACPI MCFG
//   (ou da Device Tree no QEMU virt sem ACPI).
#include "pci.hpp"
#include "acpi.hpp"
#include "../include/boot_info.hpp"

namespace pci {

#if defined(__x86_64__)
struct PortAccess : ConfigAccess {
    static void outl(uint16_t p, uint32_t v) { asm volatile("outl %0, %1" :: "a"(v), "Nd"(p)); }
    static uint32_t inl(uint16_t p) { uint32_t v; asm volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
    uint32_t read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) override {
        outl(0xCF8, 0x80000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(d) << 11) | (static_cast<uint32_t>(f) << 8) | (o & 0xFC));
        return inl(0xCFC);
    }
    void write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) override {
        outl(0xCF8, 0x80000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(d) << 11) | (static_cast<uint32_t>(f) << 8) | (o & 0xFC));
        outl(0xCFC, v);
    }
};
#endif

struct EcamAccess : ConfigAccess {
    uint64_t base = 0;
    uint8_t first = 0, last = 0;
    uintptr_t addr(uint8_t b, uint8_t d, uint8_t f, uint16_t o) const {
        return static_cast<uintptr_t>(base + ((static_cast<uint64_t>(b - first) << 20) | (static_cast<uint64_t>(d) << 15) |
                                              (static_cast<uint64_t>(f) << 12) | (o & 0xFFC)));
    }
    uint32_t read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) override {
        if (!base || b < first || b > last) return 0xFFFFFFFF;
        return *reinterpret_cast<volatile uint32_t*>(addr(b, d, f, o));
    }
    void write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) override {
        if (!base || b < first || b > last) return;
        *reinterpret_cast<volatile uint32_t*>(addr(b, d, f, o)) = v;
    }
};

// Instancia unica por plataforma (nullptr se nao houver PCI acessivel).
inline ConfigAccess* system_access(const BootInfo& info) {
#if defined(__x86_64__) && !defined(__linux__) && !defined(__APPLE__)
    (void)info;
    static constinit PortAccess port{};
    return &port;
#elif (defined(__aarch64__) || defined(__arm__) || defined(__riscv)) && !defined(__linux__) && !defined(__APPLE__)
    static constinit EcamAccess ecam{};
    if (!ecam.base) {
        acpi::McfgInfo m = acpi::mcfg(info.acpi_rsdp);
        if (!m.base) return nullptr;
        ecam.base = m.base; ecam.first = m.bus_start; ecam.last = m.bus_end;
    }
    return &ecam;
#else
    (void)info;
    return nullptr;
#endif
}

// Percorre todas as funcoes PCI presentes (ate max_bus barramentos).
template <typename F>
inline void for_each(ConfigAccess& a, F&& fn, int max_bus = 16) {
    for (int bus = 0; bus < max_bus; ++bus)
        for (int dev = 0; dev < 32; ++dev)
            for (int func = 0; func < 8; ++func) {
                auto b = static_cast<uint8_t>(bus), d = static_cast<uint8_t>(dev), f = static_cast<uint8_t>(func);
                uint32_t id = a.read32(b, d, f, 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (func == 0) break; continue; }
                Device dv;
                dv.bus = b; dv.dev = d; dv.fn = f;
                dv.vendor = static_cast<uint16_t>(id);
                dv.device = static_cast<uint16_t>(id >> 16);
                uint32_t c = a.read32(b, d, f, 0x08);
                dv.cls = static_cast<uint8_t>(c >> 24); dv.subcls = static_cast<uint8_t>(c >> 16); dv.progif = static_cast<uint8_t>(c >> 8);
                decode_bars(a, dv);
                fn(dv);
                if (func == 0 && !((a.read32(b, d, 0, 0x0C) >> 16) & 0x80)) break; // nao multifuncao
            }
}
} // namespace pci

