#pragma once
#include "../include/types.hpp"

// Leitor ACPI minimo e defensivo (somente leitura, identidade fisica).
// Usado para: SPCR (UART do console no ARM64/SBSA) e MADT (contagem de CPUs).
namespace acpi {

inline uint32_t rd32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
inline uint64_t rd64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }

inline bool checksum_ok(const uint8_t* p, uint32_t len) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; ++i) sum = static_cast<uint8_t>(sum + p[i]);
    return sum == 0;
}

// Retorna o cabecalho da tabela com a assinatura pedida (ou nullptr).
inline const uint8_t* find_table(uint64_t rsdp_addr, const char sig[4]) {
    if (rsdp_addr == 0) return nullptr;
    const auto* rsdp = reinterpret_cast<const uint8_t*>(rsdp_addr);
    if (memcmp(rsdp, "RSD PTR ", 8) != 0) return nullptr;
    if (!checksum_ok(rsdp, 20)) return nullptr;

    uint8_t revision = rsdp[15];
    uint64_t sdt = 0;
    uint32_t entry_size = 4;
    if (revision >= 2 && rd64(rsdp + 24) != 0) {
        sdt = rd64(rsdp + 24);   // XSDT
        entry_size = 8;
    } else {
        sdt = rd32(rsdp + 16);   // RSDT
    }
    if (sdt == 0) return nullptr;
    const auto* hdr = reinterpret_cast<const uint8_t*>(sdt);
    uint32_t len = rd32(hdr + 4);
    if (len < 36 || len > (1u << 20)) return nullptr;

    for (uint32_t off = 36; off + entry_size <= len; off += entry_size) {
        uint64_t addr = (entry_size == 8) ? rd64(hdr + off) : rd32(hdr + off);
        if (addr == 0) continue;
        const auto* t = reinterpret_cast<const uint8_t*>(addr);
        if (memcmp(t, sig, 4) == 0) {
            uint32_t tlen = rd32(t + 4);
            if (tlen >= 36 && tlen <= (1u << 20)) return t;
        }
    }
    return nullptr;
}

// MADT: conta processadores habilitados (LAPIC/x2APIC no x86, GICC no ARM).
inline uint32_t madt_cpu_count(uint64_t rsdp_addr) {
    const uint8_t* madt = find_table(rsdp_addr, "APIC");
    if (!madt) return 0;
    uint32_t len = rd32(madt + 4);
    uint32_t count = 0;
    for (uint32_t off = 44; off + 2 <= len;) {
        uint8_t type = madt[off];
        uint8_t elen = madt[off + 1];
        if (elen < 2 || off + elen > len) break;
        if (type == 0 && elen >= 8 && (rd32(madt + off + 4) & 0x3)) ++count;        // Local APIC
        else if (type == 9 && elen >= 16 && (rd32(madt + off + 8) & 0x3)) ++count;  // x2APIC
        else if (type == 0x0B && elen >= 16 && (rd32(madt + off + 12) & 0x1)) ++count; // GICC
        off += elen;
    }
    return count;
}

// MADT (x86): IDs dos LAPICs habilitados (tipos 0 e 9), na ordem da tabela.
// Entradas so "online capable" (bit 1 sem o bit 0) ficam de fora: nao estao
// presentes no boot. Retorna quantos IDs foram gravados.
inline uint32_t madt_apic_ids(uint64_t rsdp_addr, uint32_t* ids, uint32_t max) {
    const uint8_t* madt = find_table(rsdp_addr, "APIC");
    if (!madt) return 0;
    uint32_t len = rd32(madt + 4), n = 0;
    for (uint32_t off = 44; off + 2 <= len && n < max;) {
        uint8_t type = madt[off];
        uint8_t elen = madt[off + 1];
        if (elen < 2 || off + elen > len) break;
        if (type == 0 && elen >= 8 && (rd32(madt + off + 4) & 0x1)) ids[n++] = madt[off + 3];
        else if (type == 9 && elen >= 16 && (rd32(madt + off + 8) & 0x1)) ids[n++] = rd32(madt + off + 4);
        off += elen;
    }
    return n;
}

// MADT (x86): enderecos MMIO dos IOAPICs (tipo 1).
inline uint32_t madt_ioapics(uint64_t rsdp_addr, uint64_t* addrs, uint32_t max) {
    const uint8_t* madt = find_table(rsdp_addr, "APIC");
    if (!madt) return 0;
    uint32_t len = rd32(madt + 4), n = 0;
    for (uint32_t off = 44; off + 2 <= len && n < max;) {
        uint8_t type = madt[off];
        uint8_t elen = madt[off + 1];
        if (elen < 2 || off + elen > len) break;
        if (type == 1 && elen >= 12) addrs[n++] = rd32(madt + off + 4);
        off += elen;
    }
    return n;
}

// v1.3 (ARM64): controlador de interrupcoes GIC pela MADT (tipos 0x0B GICC,
// 0x0C GICD e 0x0E GICR). version: 2 ou 3 (0 = sem GICD na tabela).
struct GicInfo {
    uint32_t version = 0;
    uint64_t gicd = 0;          // distribuidor
    uint64_t gicc = 0;          // interface de CPU (GICv2, MMIO)
    uint64_t gicr = 0;          // faixa dos redistribuidores (GICv3)
    uint32_t gicr_len = 0;
    uint32_t ncpu = 0;
    uint64_t mpidr[16] = {};    // MPIDR de cada GICC habilitada, na ordem da tabela
};
inline GicInfo madt_gic(uint64_t rsdp_addr) {
    GicInfo g;
    const uint8_t* madt = find_table(rsdp_addr, "APIC");
    if (!madt) return g;
    uint32_t len = rd32(madt + 4);
    for (uint32_t off = 44; off + 2 <= len;) {
        uint8_t type = madt[off], elen = madt[off + 1];
        if (elen < 2 || off + elen > len) break;
        const uint8_t* e = madt + off;
        if (type == 0x0B && elen >= 76 && (rd32(e + 12) & 1)) {
            if (!g.gicc) g.gicc = rd64(e + 32);
            if (!g.gicr && rd64(e + 60)) g.gicr = rd64(e + 60);     // GICR por CPU (sem entrada 0x0E)
            if (g.ncpu < 16) g.mpidr[g.ncpu++] = rd64(e + 68);
        } else if (type == 0x0C && elen >= 24) {
            g.gicd = rd64(e + 8);
            g.version = e[20];
        } else if (type == 0x0E && elen >= 16) {
            g.gicr = rd64(e + 4);
            g.gicr_len = rd32(e + 12);
        }
        off += elen;
    }
    if (g.gicd && g.version == 0) g.version = g.gicr ? 3 : 2;      // "nao especificado" na tabela
    if (g.version >= 3 && !g.gicr) g.version = 0;
    return g;
}

// FADT: ARM_BOOT_ARCH (offset 129): bit 0 PSCI disponivel, bit 1 usa HVC (senao SMC).
inline uint16_t fadt_arm_boot_flags(uint64_t rsdp_addr) {
    const uint8_t* f = find_table(rsdp_addr, "FACP");
    if (!f || rd32(f + 4) < 131) return 0;
    return static_cast<uint16_t>(f[129] | (f[130] << 8));
}

// GTDT: interrupcao (GSIV) do timer virtual da EL1 (padrao 27).
inline uint32_t gtdt_virtual_timer_gsiv(uint64_t rsdp_addr) {
    const uint8_t* t = find_table(rsdp_addr, "GTDT");
    if (!t || rd32(t + 4) < 72) return 27;
    uint32_t v = rd32(t + 64);
    return v ? v : 27;
}

struct SpcrInfo {
    uint64_t base = 0;
    uint8_t  interface_type = 0xFF; // 0x03 = PL011, 0x0D/0x0E = SBSA
    uint8_t  address_space = 0;     // 0 = MMIO, 1 = I/O
};

inline SpcrInfo spcr(uint64_t rsdp_addr) {
    SpcrInfo r;
    const uint8_t* t = find_table(rsdp_addr, "SPCR");
    if (!t || rd32(t + 4) < 52) return r;
    r.interface_type = t[36];
    r.address_space  = t[40];
    r.base           = rd64(t + 44);
    return r;
}
// MCFG: base ECAM do segmento 0 (espaco de configuracao PCIe mapeado em memoria).
struct McfgInfo { uint64_t base = 0; uint8_t bus_start = 0, bus_end = 0; };
inline McfgInfo mcfg(uint64_t rsdp_addr) {
    McfgInfo r;
    const uint8_t* t = find_table(rsdp_addr, "MCFG");
    if (!t) return r;
    uint32_t len = rd32(t + 4);
    if (len >= 44 + 16) { r.base = rd64(t + 44); r.bus_start = t[54]; r.bus_end = t[55]; }
    return r;
}
} // namespace acpi
