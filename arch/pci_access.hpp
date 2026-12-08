#pragma once
// Acesso ao espaco de configuracao PCI por plataforma (v1.0):
//   x86_64 -> portas 0xCF8/0xCFC;  ARM64/ARMv7 -> ECAM da tabela ACPI MCFG
//   (ou da Device Tree no QEMU virt sem ACPI).
#include "pci.hpp"
#include "../kernel/spinlock.hpp"
#include "acpi.hpp"
#include "fdt.hpp"
#include "../include/boot_info.hpp"

namespace pci {

#if defined(__x86_64__)
struct PortAccess : ConfigAccess {
    gira::Spinlock lock_{};
    static void outl(uint16_t p, uint32_t v) { asm volatile("outl %0, %1" :: "a"(v), "Nd"(p)); }
    static uint32_t inl(uint16_t p) { uint32_t v; asm volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
    uint32_t read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) override {
        gira::IrqSpinGuard g(lock_);
        outl(0xCF8, 0x80000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(d) << 11) | (static_cast<uint32_t>(f) << 8) | (o & 0xFC));
        return inl(0xCFC);
    }
    void write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) override {
        gira::IrqSpinGuard g(lock_);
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

// v2.6: atribuicao minima de BARs de memoria (so as que estao zeradas) a
// partir de uma janela MEM32 — usada quando nenhum firmware enumerou o PCI.
// Cada BAR recebe um endereco alinhado ao proprio tamanho; I/O e ignorado
// (a placa virt nao mapeia porta de I/O util). Retorna quantas BARs atribuiu.
inline uint32_t assign_bars(ConfigAccess& a, uint64_t win, uint64_t win_size, uint8_t buses = 4) {
    uint64_t next = win, lim = win + win_size;
    uint32_t assigned = 0;
    for (uint8_t b = 0; b < buses; ++b)
        for (uint8_t d = 0; d < 32; ++d)
            for (uint8_t f = 0; f < 8; ++f) {
                uint32_t id = a.read32(b, d, f, 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (f == 0) break; continue; }
                uint32_t hdr = (a.read32(b, d, f, 0x0C) >> 16) & 0xFF;
                if ((hdr & 0x7F) == 0) {
                    for (uint16_t i = 0; i < 6; ++i) {
                        uint16_t off = static_cast<uint16_t>(0x10 + i * 4);
                        uint32_t orig = a.read32(b, d, f, off);
                        if (orig & 1) continue;                                  // I/O
                        bool is64 = ((orig >> 1) & 3) == 2 && i < 5;
                        uint32_t orig_hi = is64 ? a.read32(b, d, f, off + 4) : 0;
                        a.write32(b, d, f, off, 0xFFFFFFFFu);
                        uint32_t lo = a.read32(b, d, f, off) & ~0xFu;
                        uint32_t hi_mask = 0xFFFFFFFFu;
                        if (is64) { a.write32(b, d, f, off + 4, 0xFFFFFFFFu); hi_mask = a.read32(b, d, f, off + 4); }
                        uint64_t mask = is64 ? ((uint64_t(hi_mask) << 32) | lo) : (0xFFFFFFFF00000000ULL | lo);
                        uint64_t size = (lo == 0 && (!is64 || hi_mask == 0)) ? 0 : (~mask + 1);   // BAR nao implementada -> 0
                        uint64_t cur = (uint64_t(orig_hi) << 32) | (orig & ~0xFu);
                        if (size && cur == 0) {
                            uint64_t addr = (next + size - 1) & ~(size - 1);
                            if (addr + size <= lim) { cur = addr; next = addr + size; ++assigned; }
                        }
                        a.write32(b, d, f, off, static_cast<uint32_t>(cur) | (orig & 0xFu));
                        if (is64) { a.write32(b, d, f, off + 4, static_cast<uint32_t>(cur >> 32)); ++i; }
                    }
                    uint32_t cmd = a.read32(b, d, f, 0x04);
                    a.write32(b, d, f, 0x04, (cmd & 0xFFFFu) | 0x6u);   // MEM + bus master
                }
                if (f == 0 && !(hdr & 0x80)) break;
            }
    return assigned;
}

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
        if (m.base) {
            ecam.base = m.base; ecam.first = m.bus_start; ecam.last = m.bus_end;
        } else {
            // v2.6: sem ACPI (AAVMF32 no ARMv7, OpenSBI no RISC-V) -> ECAM da Device Tree.
            fdt::PciHost ph = fdt::pci_host(static_cast<uintptr_t>(info.dtb_addr));
            if (!ph.ok()) return nullptr;
#if defined(__arm__)
            if ((ph.ecam_base >> 32) != 0) return nullptr;    // sem LPAE no kernel de 32 bits
#endif
            ecam.base = ph.ecam_base; ecam.first = ph.bus_first; ecam.last = ph.bus_last;
            // Sem UEFI ninguem programou as BARs: distribui a janela MEM32 da DT.
            if (ph.mmio32_size && ph.mmio32_cpu == ph.mmio32_pci) assign_bars(ecam, ph.mmio32_pci, ph.mmio32_size);
        }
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

// [T-28] Cache de enumeracao PCI de passagem unica: evita 2.048 leituras redundantes por driver.
struct BusSnapshot {
    static constexpr size_t MAX_DEVS = 128;
    Device devs[MAX_DEVS]{};
    size_t count = 0;
    bool   scanned = false;

    void scan_once(ConfigAccess& pa, bool force = false) {
        if (scanned && !force) return;
        count = 0;
        for (int bus = 0; bus < 8 && count < MAX_DEVS; ++bus) {
            for (int dev = 0; dev < 32 && count < MAX_DEVS; ++dev) {
                for (int fn = 0; fn < 8 && count < MAX_DEVS; ++fn) {
                    uint32_t id = pa.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), static_cast<uint8_t>(fn), 0);
                    if ((id & 0xFFFFu) == 0xFFFFu) { if (fn == 0) break; continue; }
                    uint32_t cc = pa.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), static_cast<uint8_t>(fn), 0x08);
                    Device d{};
                    d.bus = static_cast<uint8_t>(bus); d.dev = static_cast<uint8_t>(dev); d.fn = static_cast<uint8_t>(fn);
                    d.vendor = static_cast<uint16_t>(id & 0xFFFFu);
                    d.device = static_cast<uint16_t>(id >> 16);
                    d.cls = static_cast<uint8_t>(cc >> 24);
                    d.subcls = static_cast<uint8_t>((cc >> 16) & 0xFFu);
                    d.progif = static_cast<uint8_t>((cc >> 8) & 0xFFu);
                    devs[count++] = d;
                    if (fn == 0 && !((pa.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), 0, 0x0C) >> 16) & 0x80u)) break;
                }
            }
        }
        scanned = true;
    }
};

inline BusSnapshot& cached_bus() {
    static constinit BusSnapshot s{};
    return s;
}

template <typename Fn>
inline void for_each_cached(ConfigAccess& pa, Fn&& fn) {
    BusSnapshot& s = cached_bus();
    s.scan_once(pa);
    for (size_t i = 0; i < s.count; ++i) fn(s.devs[i]);
}
} // namespace pci

