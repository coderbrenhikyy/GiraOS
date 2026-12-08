#pragma once
#include "../include/types.hpp"

// Leitor ACPI minimo e defensivo (somente leitura, identidade fisica).
// Usado para: SPCR (UART do console no ARM64/SBSA) e MADT (contagem de CPUs).
namespace acpi {

inline uint32_t rd32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
inline uint64_t rd64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }

// [T-12] Diagnostico e limites de regiao mapeada para validacao segura de tabelas ACPI.
struct Diag {
    uint64_t rejected_tables = 0;
    uint64_t rejected_rsdp   = 0;
    uint64_t rejected_sdt    = 0;
    uint64_t valid_tables    = 0;
    uint64_t map_lo          = 0;
    uint64_t map_hi          = ~0ULL; // limite exclusivo (ou ~0ULL = sem teto)
};

inline Diag& diag() {
    static Diag d{};
    return d;
}

inline void set_mapped_bounds(uint64_t lo, uint64_t hi) {
    diag().map_lo = lo;
    diag().map_hi = hi;
}

inline bool range_ok(uint64_t addr, uint64_t len) {
    if (addr == 0 || len == 0) return false;
    if (addr > ~0ULL - len) return false;
    const Diag& d = diag();
    if (addr < d.map_lo) return false;
    if (d.map_hi != ~0ULL && (addr + len) > d.map_hi) return false;
    return true;
}

inline bool checksum_ok(const uint8_t* p, uint32_t len) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; ++i) sum = static_cast<uint8_t>(sum + p[i]);
    return sum == 0;
}

// [T-12] Valida RSDP (v1=20 B, v2=36 B) e XSDT/RSDT com checksum e limites antes de ler entradas.
inline bool resolve_sdt(uint64_t rsdp_addr, const uint8_t*& out_hdr, uint32_t& out_len, uint32_t& out_entry_size) {
    out_hdr = nullptr; out_len = 0; out_entry_size = 4;
    if (!range_ok(rsdp_addr, 20)) { ++diag().rejected_rsdp; return false; }
    const auto* rsdp = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(rsdp_addr));
    if (memcmp(rsdp, "RSD PTR ", 8) != 0 || !checksum_ok(rsdp, 20)) { ++diag().rejected_rsdp; return false; }

    uint8_t revision = rsdp[15];
    uint64_t sdt = 0;
    uint32_t entry_size = 4;
    if (revision >= 2) {
        if (!range_ok(rsdp_addr, 36)) { ++diag().rejected_rsdp; return false; }
        uint32_t rlen = rd32(rsdp + 20);
        if (rlen < 36 || rlen > 4096 || !range_ok(rsdp_addr, rlen) || !checksum_ok(rsdp, rlen)) {
            ++diag().rejected_rsdp;
            return false;
        }
        uint64_t xsdt = rd64(rsdp + 24);
        if (xsdt != 0) { sdt = xsdt; entry_size = 8; }
        else sdt = rd32(rsdp + 16);
    } else {
        sdt = rd32(rsdp + 16);
    }
    if (!range_ok(sdt, 36)) { ++diag().rejected_sdt; return false; }
    const auto* hdr = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(sdt));
    uint32_t len = rd32(hdr + 4);
    if (len < 36 || len > (1u << 20) || !range_ok(sdt, len) || !checksum_ok(hdr, len)) {
        ++diag().rejected_sdt;
        return false;
    }
    out_hdr = hdr;
    out_len = len;
    out_entry_size = entry_size;
    return true;
}

inline const uint8_t* validate_table(uint64_t addr, uint32_t& out_len) {
    out_len = 0;
    if (!range_ok(addr, 36)) { ++diag().rejected_tables; return nullptr; }
    const auto* t = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(addr));
    uint32_t tlen = rd32(t + 4);
    if (tlen < 36 || tlen > (1u << 20) || !range_ok(addr, tlen) || !checksum_ok(t, tlen)) {
        ++diag().rejected_tables;
        return nullptr;
    }
    ++diag().valid_tables;
    out_len = tlen;
    return t;
}

// Retorna o cabecalho da tabela com a assinatura pedida (ou nullptr).
inline const uint8_t* find_table(uint64_t rsdp_addr, const char sig[4]) {
    const uint8_t* hdr = nullptr;
    uint32_t len = 0, entry_size = 4;
    if (!resolve_sdt(rsdp_addr, hdr, len, entry_size)) return nullptr;

    for (uint32_t off = 36; off + entry_size <= len; off += entry_size) {
        uint64_t addr = (entry_size == 8) ? rd64(hdr + off) : rd32(hdr + off);
        if (addr == 0) continue;
        uint32_t tlen = 0;
        const uint8_t* t = validate_table(addr, tlen);
        if (!t) continue;
        if (memcmp(t, sig, 4) == 0) return t;
    }
    return nullptr;
}

// MADT: conta processadores efetivamente habilitados (bit 0 = Enabled),
// deduplicando IDs (LAPIC/x2APIC no x86, GICC no ARM) e ignorando entradas
// apenas "online capable" (bit 1 sem bit 0) ou IDs de broadcast.
inline uint32_t madt_cpu_count(uint64_t rsdp_addr) {
    const uint8_t* madt = find_table(rsdp_addr, "APIC");
    if (!madt) return 0;
    uint32_t len = rd32(madt + 4);
    if (len < 44) return 0;
    uint64_t seen[256]{};
    uint32_t seen_n = 0;
    uint32_t count = 0;
    auto add_unique = [&](uint64_t key) {
        for (uint32_t j = 0; j < seen_n; ++j) {
            if (seen[j] == key) return;
        }
        if (seen_n < 256) seen[seen_n++] = key;
        ++count;
    };
    for (uint32_t off = 44; off + 2 <= len;) {
        uint8_t type = madt[off];
        uint8_t elen = madt[off + 1];
        if (elen < 2 || off + elen > len) break;
        if (type == 0 && elen >= 8 && (rd32(madt + off + 4) & 0x1u)) {           // Local APIC habilitado
            uint32_t id = madt[off + 3];
            if (id != 0xFFu) add_unique(id);
        } else if (type == 9 && elen >= 16 && (rd32(madt + off + 8) & 0x1u)) {   // x2APIC habilitado
            uint32_t id = rd32(madt + off + 4);
            if (id != 0xFFFFFFFFu) add_unique(id);
        } else if (type == 0x0B && elen >= 16 && (rd32(madt + off + 12) & 0x1u)) { // GICC habilitado
            uint64_t key = (elen >= 76) ? rd64(madt + off + 68) : static_cast<uint64_t>(rd32(madt + off + 8));
            add_unique(key);
        }
        off += elen;
    }
    return count;
}

// MADT (x86): IDs unicos dos LAPICs habilitados (tipos 0 e 9), na ordem da tabela.
// Deduplica IDs repetidos (evita INIT/SIPI duplo derrubar nucleo ja ligado),
// ignora IDs de broadcast (0xFF/0xFFFFFFFF) e entradas so "online capable" (bit 1 sem bit 0).
inline uint32_t madt_apic_ids(uint64_t rsdp_addr, uint32_t* ids, uint32_t max) {
    if (!ids || max == 0) return 0;
    const uint8_t* madt = find_table(rsdp_addr, "APIC");
    if (!madt) return 0;
    uint32_t len = rd32(madt + 4), n = 0;
    if (len < 44) return 0;
    auto push_unique = [&](uint32_t apic_id) {
        for (uint32_t j = 0; j < n; ++j) {
            if (ids[j] == apic_id) return;
        }
        ids[n++] = apic_id;
    };
    for (uint32_t off = 44; off + 2 <= len && n < max;) {
        uint8_t type = madt[off];
        uint8_t elen = madt[off + 1];
        if (elen < 2 || off + elen > len) break;
        if (type == 0 && elen >= 8 && (rd32(madt + off + 4) & 0x1u)) {
            uint32_t id = madt[off + 3];
            if (id != 0xFFu) push_unique(id);
        } else if (type == 9 && elen >= 16 && (rd32(madt + off + 8) & 0x1u)) {
            uint32_t id = rd32(madt + off + 4);
            if (id != 0xFFFFFFFFu) push_unique(id);
        }
        off += elen;
    }
    return n;
}

// MADT (x86): enderecos MMIO dos IOAPICs (tipo 1).
inline uint32_t madt_ioapics(uint64_t rsdp_addr, uint64_t* addrs, uint32_t max) {
    if (!addrs || max == 0) return 0;
    const uint8_t* madt = find_table(rsdp_addr, "APIC");
    if (!madt) return 0;
    uint32_t len = rd32(madt + 4), n = 0;
    if (!addrs || max == 0 || len < 44) return 0;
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
            uint64_t mp = rd64(e + 68);
            bool dup = false;
            for (uint32_t j = 0; j < g.ncpu; ++j) {
                if (g.mpidr[j] == mp) { dup = true; break; }
            }
            if (!dup && g.ncpu < 16) g.mpidr[g.ncpu++] = mp;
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

// Itera por todas as tabelas ACPI validas do RSDT/XSDT (com checksum e limites).
template <typename Fn>
inline void for_each_table(uint64_t rsdp_addr, Fn&& fn) {
    const uint8_t* hdr = nullptr;
    uint32_t len = 0, entry_size = 4;
    if (!resolve_sdt(rsdp_addr, hdr, len, entry_size)) return;
    for (uint32_t off = 36; off + entry_size <= len; off += entry_size) {
        uint64_t addr = (entry_size == 8) ? rd64(hdr + off) : rd32(hdr + off);
        if (addr == 0) continue;
        uint32_t tlen = 0;
        const uint8_t* t = validate_table(addr, tlen);
        if (t) fn(t, tlen);
    }
}

// v1.5: Informacoes de energia da FADT (FACP) e DSDT.
struct FadtPowerInfo {
    bool     valid = false;
    uint8_t  pm_profile = 0;       // 1=Desktop, 2=Mobile, 3=Workstation, 8=Tablet
    bool     hw_reduced = false;   // bit 20 de FADT.Flags
    uint32_t pm1a_cnt = 0;
    uint32_t pm1b_cnt = 0;
    uint64_t dsdt_addr = 0;
};

inline FadtPowerInfo fadt_power(uint64_t rsdp_addr) {
    FadtPowerInfo r;
    const uint8_t* f = find_table(rsdp_addr, "FACP");
    if (!f) return r;
    uint32_t len = rd32(f + 4);
    if (len < 72) return r;
    r.valid = true;
    r.pm_profile = f[45];
    r.pm1a_cnt = rd32(f + 64);
    r.pm1b_cnt = rd32(f + 68);
    if (len >= 116) r.hw_reduced = (rd32(f + 112) & (1u << 20)) != 0;
    uint64_t dsdt = rd32(f + 40);
    if (len >= 148) {
        uint64_t xdsdt = rd64(f + 140);
        if (xdsdt) dsdt = xdsdt;
    }
    r.dsdt_addr = dsdt;
    return r;
}

// v1.5: ECDT (Embedded Controller Boot Resources Table) — somente leitura.
struct EcdtInfo {
    bool     valid = false;
    uint8_t  cmd_space = 0;   // 0=MMIO, 1=SystemIO
    uint8_t  data_space = 0;
    uint64_t cmd_addr = 0;
    uint64_t data_addr = 0;
};

inline EcdtInfo ecdt(uint64_t rsdp_addr) {
    EcdtInfo r;
    const uint8_t* t = find_table(rsdp_addr, "ECDT");
    if (!t || rd32(t + 4) < 60) return r;
    r.valid = true;
    r.cmd_space  = t[36];
    r.cmd_addr   = rd64(t + 40);
    r.data_space = t[48];
    r.data_addr  = rd64(t + 52);
    return r;
}

// v1.5: Varredura somente-leitura de AML (DSDT/SSDT) por dispositivos reais de energia:
//   PNP0C0A (Control Method Battery), ACPI0002 (Smart Battery),
//   ACPI0003 (AC Adapter), PNP0C09 (Embedded Controller), PNP0C0D (Lid Switch).
struct PowerDevices {
    uint8_t battery_count = 0;
    uint8_t disabled_count = 0;      // v1.8: dispositivos com _STA == 0 (stubs de desktop) ignorados
    bool    has_ac_adapter = false;
    bool    has_ec = false;
    bool    has_lid = false;
    bool    has_smart_battery = false;
    bool    scanned_aml = false;
    bool    used_scope_parser = false;
};

namespace aml_detail {
    // Decodifica PkgLength conforme ACPI Spec 20.2.4. Retorna bytes consumidos (0 se invalido).
    inline size_t decode_pkg_len(const uint8_t* p, size_t avail, uint32_t& pkg_len) {
        if (!p || avail == 0) return 0;
        uint8_t lead = p[0];
        uint8_t extra = static_cast<uint8_t>(lead >> 6);
        if (extra == 0) {
            pkg_len = static_cast<uint32_t>(lead & 0x3F);
            return 1;
        }
        if (avail < static_cast<size_t>(1 + extra)) return 0;
        uint32_t v = static_cast<uint32_t>(lead & 0x0F);
        for (uint8_t i = 0; i < extra; ++i) {
            v |= static_cast<uint32_t>(p[1 + i]) << (4 + 8 * i);
        }
        pkg_len = v;
        return static_cast<size_t>(1 + extra);
    }

    // Pula um NameString AML simples (RootChar/ParentPrefix + Seg/Dual/MultiName).
    inline size_t skip_name_string(const uint8_t* p, size_t avail) {
        size_t i = 0;
        while (i < avail && (p[i] == 0x5C || p[i] == 0x5E)) ++i; // '\' ou '^'
        if (i >= avail) return avail;
        if (p[i] == 0x00) return i + 1;                          // NullName
        if (p[i] == 0x2E) return (i + 9 <= avail) ? i + 9 : avail; // DualNamePrefix + 8 bytes
        if (p[i] == 0x2F) {                                      // MultiNamePrefix + count
            if (i + 2 > avail) return avail;
            size_t cnt = p[i + 1];
            size_t end = i + 2 + cnt * 4;
            return end <= avail ? end : avail;
        }
        return (i + 4 <= avail) ? i + 4 : avail;                 // NameSeg (4 bytes)
    }

    // Avalia constante inteira AML (ZeroOp, OneOp, Byte/Word/DWord/QWordPrefix).
    inline bool eval_const_int(const uint8_t* p, size_t avail, uint64_t& val, size_t& consumed) {
        if (!p || avail == 0) return false;
        uint8_t op = p[0];
        if (op == 0x00) { val = 0; consumed = 1; return true; }
        if (op == 0x01) { val = 1; consumed = 1; return true; }
        if (op == 0xFF) { val = 0xFFFFFFFFFFFFFFFFull; consumed = 1; return true; }
        if (op == 0x0A && avail >= 2) { val = p[1]; consumed = 2; return true; }
        if (op == 0x0B && avail >= 3) { val = static_cast<uint64_t>(p[1]) | (static_cast<uint64_t>(p[2]) << 8); consumed = 3; return true; }
        if (op == 0x0C && avail >= 5) { val = rd32(p + 1); consumed = 5; return true; }
        if (op == 0x0E && avail >= 9) { val = rd64(p + 1); consumed = 9; return true; }
        return false;
    }

    enum class HidKind : uint8_t { NONE = 0, BATTERY, SMART_BATTERY, AC_ADAPTER, EC, LID };

    inline HidKind match_hid_value(const uint8_t* p, size_t avail) {
        if (!p || avail < 2) return HidKind::NONE;
        static constexpr uint8_t EISA_BAT[4] = {0x41, 0xD0, 0x0C, 0x0A};
        static constexpr uint8_t EISA_EC[4]  = {0x41, 0xD0, 0x0C, 0x09};
        static constexpr uint8_t EISA_LID[4] = {0x41, 0xD0, 0x0C, 0x0D};
        if (p[0] == 0x0C && avail >= 5) { // DWordPrefix (EISA ID)
            if (memcmp(p + 1, EISA_BAT, 4) == 0) return HidKind::BATTERY;
            if (memcmp(p + 1, EISA_EC, 4) == 0)  return HidKind::EC;
            if (memcmp(p + 1, EISA_LID, 4) == 0) return HidKind::LID;
        } else if (p[0] == 0x0D) { // StringPrefix
            if (avail >= 8 && memcmp(p + 1, "PNP0C0A", 7) == 0) return HidKind::BATTERY;
            if (avail >= 8 && memcmp(p + 1, "PNP0C09", 7) == 0) return HidKind::EC;
            if (avail >= 8 && memcmp(p + 1, "PNP0C0D", 7) == 0) return HidKind::LID;
            if (avail >= 9 && memcmp(p + 1, "ACPI0003", 8) == 0) return HidKind::AC_ADAPTER;
            if (avail >= 9 && memcmp(p + 1, "ACPI0002", 8) == 0) return HidKind::SMART_BATTERY;
        }
        return HidKind::NONE;
    }

    inline void record_hid(HidKind k, PowerDevices& out) {
        switch (k) {
            case HidKind::BATTERY:       if (out.battery_count < 8) ++out.battery_count; break;
            case HidKind::SMART_BATTERY: out.has_smart_battery = true; if (out.battery_count < 8) ++out.battery_count; break;
            case HidKind::AC_ADAPTER:    out.has_ac_adapter = true; break;
            case HidKind::EC:            out.has_ec = true; break;
            case HidKind::LID:           out.has_lid = true; break;
            default: break;
        }
    }

    // Analisa o corpo de um DeviceOp (0x5B 0x82), respeitando escopos aninhados e _STA.
    inline void parse_device_scope(const uint8_t* body, size_t len, PowerDevices& out, int depth) {
        if (!body || len < 4 || depth > 12) return;
        size_t pos = skip_name_string(body, len);
        HidKind hid = HidKind::NONE;
        bool has_const_sta = false;
        uint64_t sta_val = 0x0F; // ACPI Spec 6.3.7: _STA ausente implica dispositivo presente e funcional (0x0F)

        for (size_t i = pos; i < len;) {
            // DeviceOp aninhado: 0x5B 0x82 PkgLength NameString ObjectList
            if (i + 3 <= len && body[i] == 0x5B && body[i + 1] == 0x82) {
                uint32_t plen = 0;
                size_t pb = decode_pkg_len(body + i + 2, len - (i + 2), plen);
                if (pb > 0 && plen >= pb && i + 2 + plen <= len) {
                    parse_device_scope(body + i + 2 + pb, plen - pb, out, depth + 1);
                    i += 2 + plen;
                    continue;
                }
            }
            // NameOp (0x08) _HID ou _STA
            if (body[i] == 0x08 && i + 6 <= len) {
                if (memcmp(body + i + 1, "_HID", 4) == 0) {
                    HidKind k = match_hid_value(body + i + 5, len - (i + 5));
                    if (k != HidKind::NONE) hid = k;
                    i += 5;
                    continue;
                }
                if (memcmp(body + i + 1, "_STA", 4) == 0) {
                    uint64_t v = 0; size_t c = 0;
                    if (eval_const_int(body + i + 5, len - (i + 5), v, c)) {
                        has_const_sta = true;
                        sta_val = v;
                        i += 5 + c;
                        continue;
                    }
                }
            }
            // MethodOp (0x14) PkgLength _STA Flags Body -> verifica Return(Const) direto
            if (body[i] == 0x14 && i + 7 <= len) {
                uint32_t mlen = 0;
                size_t mb = decode_pkg_len(body + i + 1, len - (i + 1), mlen);
                if (mb > 0 && mlen >= mb + 5 && i + 1 + mlen <= len) {
                    const uint8_t* mbody = body + i + 1 + mb;
                    size_t mavail = mlen - mb;
                    if (memcmp(mbody, "_STA", 4) == 0 && mavail >= 6) {
                        // mbody[4] = MethodFlags; procura ReturnOp (0xA4) no inicio do metodo
                        const uint8_t* code = mbody + 5;
                        size_t clen = mavail - 5;
                        if (clen >= 2 && code[0] == 0xA4) {
                            uint64_t v = 0; size_t c = 0;
                            if (eval_const_int(code + 1, clen - 1, v, c)) {
                                has_const_sta = true;
                                sta_val = v;
                            }
                        }
                    }
                    i += 1 + mlen;
                    continue;
                }
            }
            ++i;
        }

        if (hid != HidKind::NONE) {
            // Bit 0 de _STA = presente; se _STA constante indicar ausente (0), ignora stub de desktop
            if (has_const_sta && (sta_val & 0x01u) == 0) {
                if (out.disabled_count < 32) ++out.disabled_count;
            } else {
                record_hid(hid, out);
            }
        }
    }
} // namespace aml_detail

// v1.8: Parser estrutural de escopos AML (DeviceOp 0x5B 0x82 + PkgLength + _HID + _STA).
// Evita falsos positivos em desktops cujo DSDT declara stubs PNP0C0A/PNP0C09 com _STA == 0.
inline void scan_aml_power(const uint8_t* aml, size_t len, PowerDevices& out) {
    if (!aml || len < 4) return;
    out.scanned_aml = true;
    bool found_device_op = false;
    for (size_t i = 0; i + 3 <= len;) {
        if (aml[i] == 0x5B && aml[i + 1] == 0x82) {
            uint32_t plen = 0;
            size_t pb = aml_detail::decode_pkg_len(aml + i + 2, len - (i + 2), plen);
            if (pb > 0 && plen >= pb && i + 2 + plen <= len) {
                found_device_op = true;
                out.used_scope_parser = true;
                aml_detail::parse_device_scope(aml + i + 2 + pb, plen - pb, out, 0);
                i += 2 + plen;
                continue;
            }
        }
        ++i;
    }
    if (found_device_op) return;

    // Fallback compativel apenas para fragmentos AML sinteticos sem DeviceOp.
    static constexpr uint8_t EISA_BAT[4] = {0x41, 0xD0, 0x0C, 0x0A};
    static constexpr uint8_t EISA_EC[4]  = {0x41, 0xD0, 0x0C, 0x09};
    static constexpr uint8_t EISA_LID[4] = {0x41, 0xD0, 0x0C, 0x0D};
    for (size_t i = 0; i + 4 <= len; ++i) {
        if (aml[i] == 0x41 && aml[i + 1] == 0xD0 && aml[i + 2] == 0x0C) {
            if (memcmp(aml + i, EISA_BAT, 4) == 0 && out.battery_count < 8) { ++out.battery_count; i += 3; continue; }
            if (memcmp(aml + i, EISA_EC, 4) == 0) { out.has_ec = true; i += 3; continue; }
            if (memcmp(aml + i, EISA_LID, 4) == 0) { out.has_lid = true; i += 3; continue; }
        }
        if (i + 7 <= len && aml[i] == 'P' && aml[i + 1] == 'N' && aml[i + 2] == 'P') {
            if (memcmp(aml + i, "PNP0C0A", 7) == 0 && out.battery_count < 8) { ++out.battery_count; i += 6; continue; }
            if (memcmp(aml + i, "PNP0C09", 7) == 0) { out.has_ec = true; i += 6; continue; }
            if (memcmp(aml + i, "PNP0C0D", 7) == 0) { out.has_lid = true; i += 6; continue; }
        }
        if (i + 8 <= len && aml[i] == 'A' && aml[i + 1] == 'C' && aml[i + 2] == 'P' && aml[i + 3] == 'I') {
            if (memcmp(aml + i, "ACPI0003", 8) == 0) { out.has_ac_adapter = true; i += 7; continue; }
            if (memcmp(aml + i, "ACPI0002", 8) == 0) { out.has_smart_battery = true; if (out.battery_count < 8) ++out.battery_count; i += 7; continue; }
        }
    }
}

inline PowerDevices scan_power_devices(uint64_t rsdp_addr) {
    PowerDevices out{};
    if (!rsdp_addr) return out;
    FadtPowerInfo fp = fadt_power(rsdp_addr);
    if (fp.valid && fp.dsdt_addr) {
        uint32_t dlen = 0;
        const uint8_t* d = validate_table(fp.dsdt_addr, dlen);
        if (d && memcmp(d, "DSDT", 4) == 0 && dlen > 36) {
            scan_aml_power(d + 36, dlen - 36, out);
        }
    }
    for_each_table(rsdp_addr, [&](const uint8_t* t, uint32_t tlen) {
        if (memcmp(t, "SSDT", 4) == 0 && tlen > 36) scan_aml_power(t + 36, tlen - 36, out);
    });
    if (ecdt(rsdp_addr).valid) out.has_ec = true;
    return out;
}

} // namespace acpi

