#pragma once
// Leitor minimo de Flattened Device Tree (v2.6).
// Usado quando o firmware entrega so a DT (AAVMF32 no ARMv7, OpenSBI no
// RISC-V): localiza o controlador PCIe ECAM generico e a janela MMIO de 32
// bits para as BARs. Supoe #address-cells = #size-cells = 2 no pai do no
// PCIe (verdade na placa "virt" do QEMU para ARM e RISC-V); outros valores
// sao rejeitados em vez de lidos errado.
#include <stdint.h>
#include <stddef.h>

namespace fdt {

inline uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
inline uint64_t be64(const uint8_t* p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }

inline bool str_eq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

// "compatible" e uma lista de strings separadas por NUL.
inline bool compat_has(const uint8_t* v, uint32_t len, const char* want) {
    uint32_t i = 0;
    while (i < len) {
        const char* s = reinterpret_cast<const char*>(v + i);
        uint32_t n = 0;
        while (i + n < len && v[i + n]) ++n;
        if (n && str_eq(s, want)) return true;
        i += n + 1;
    }
    return false;
}

struct PciHost {
    uint64_t ecam_base = 0, ecam_size = 0;
    uint8_t  bus_first = 0, bus_last = 0;
    uint64_t mmio32_cpu = 0, mmio32_pci = 0, mmio32_size = 0;   // janela MEM32
    bool ok() const { return ecam_base && ecam_size; }
};

inline bool valid(const uint8_t* h) { return h && be32(h) == 0xD00DFEEDu && be32(h + 4) <= (16u << 20); }

inline PciHost pci_host(uintptr_t dtb) {
    PciHost out{};
    const uint8_t* h = reinterpret_cast<const uint8_t*>(dtb);
    if (!dtb || !valid(h)) return out;
    uint32_t total = be32(h + 4), off_struct = be32(h + 8), off_str = be32(h + 12);
    const uint8_t* p = h + off_struct;
    const uint8_t* end = h + total;
    PciHost cur{};
    bool matched = false, have_bus = false;
    auto finish = [&]() -> bool {
        if (matched && cur.ok()) {
            if (!have_bus) { cur.bus_first = 0; cur.bus_last = static_cast<uint8_t>(((cur.ecam_size >> 20) - 1) & 0xFF); }
            out = cur;
            return true;
        }
        cur = PciHost{}; matched = false; have_bus = false;
        return false;
    };
    while (p + 4 <= end) {
        uint32_t tok = be32(p); p += 4;
        if (tok == 1) {                                   // BEGIN_NODE (propriedades do pai ja lidas)
            if (finish()) return out;
            size_t n = 0; while (p + n < end && p[n]) ++n;
            p += (n + 4) & ~size_t(3);
        } else if (tok == 2) {                            // END_NODE
            if (finish()) return out;
        } else if (tok == 3) {                            // PROP
            if (p + 8 > end) break;
            uint32_t len = be32(p), nameoff = be32(p + 4); p += 8;
            if (p + len > end || off_str + nameoff >= total) break;
            const char* pn = reinterpret_cast<const char*>(h + off_str + nameoff);
            if (str_eq(pn, "compatible")) matched = compat_has(p, len, "pci-host-ecam-generic");
            else if (str_eq(pn, "reg") && len >= 16) { cur.ecam_base = be64(p); cur.ecam_size = be64(p + 8); }
            else if (str_eq(pn, "bus-range") && len >= 8) {
                cur.bus_first = static_cast<uint8_t>(be32(p)); cur.bus_last = static_cast<uint8_t>(be32(p + 4)); have_bus = true;
            } else if (str_eq(pn, "ranges")) {
                // entrada = pci(3 celulas) + cpu(2) + tamanho(2) = 28 bytes
                for (uint32_t o = 0; o + 28 <= len; o += 28) {
                    uint32_t flags = be32(p + o);
                    if (((flags >> 24) & 3) == 2 && !cur.mmio32_size) {
                        cur.mmio32_pci = be64(p + o + 4);
                        cur.mmio32_cpu = be64(p + o + 12);
                        cur.mmio32_size = be64(p + o + 20);
                    }
                }
            }
            p += (len + 3) & ~uint32_t(3);
        } else if (tok == 4) {
        } else break;                                     // END (9) ou corrompido
    }
    return out;
}

} // namespace fdt
