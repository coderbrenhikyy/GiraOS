#pragma once
// Identificacao do SoC/plataforma e perfil de otimizacao por nucleo.
//
// Fontes: a tabela SMBIOS do firmware UEFI (tipo 4 "Processor Version" e
// tipo 1 fabricante/produto) e o registrador MIDR_EL1 do nucleo de boot.
// Reconhece Qualcomm Snapdragon (Kryo/Oryon), MediaTek Dimensity/Helio/
// Kompanio, Samsung Exynos, Google Tensor, Broadcom (Raspberry Pi),
// Rockchip, NVIDIA, Apple, Ampere e afins.
//
// Observacao honesta: celulares Android tem o carregador de boot travado e
// nao executam aplicacoes UEFI; o GiraOS roda nesses SoCs quando ha firmware
// UEFI (notebooks Snapdragon X, placas de desenvolvimento, Raspberry Pi com
// UEFI da comunidade, maquinas virtuais).
#include "../include/types.hpp"

namespace soc {

enum class Vendor : uint8_t { UNKNOWN, QUALCOMM, MEDIATEK, SAMSUNG, GOOGLE, BROADCOM, ROCKCHIP, NVIDIA, APPLE, AMPERE, INTEL, AMD, VIRTUAL };
enum class CoreClass : uint8_t { UNKNOWN, LITTLE, MID, BIG };

struct Info {
    Vendor    vendor = Vendor::UNKNOWN;
    CoreClass core = CoreClass::UNKNOWN;
    char      family[48] = "";   // "Snapdragon", "Dimensity", "Exynos", "Tensor"...
};

inline char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }
inline bool has(const char* s, const char* sub) {
    if (!s || !sub || !*sub) return false;
    for (; *s; ++s) {
        const char* a = s; const char* b = sub;
        while (*a && *b && lower(*a) == lower(*b)) { ++a; ++b; }
        if (!*b) return true;
    }
    return false;
}

// Classe do nucleo pelo MIDR (implementador, parte).
inline CoreClass core_class(uint32_t impl, uint32_t part) {
    if (impl == 0x41) {
        switch (part) {
            case 0xD03: case 0xD04: case 0xD05: case 0xD46: case 0xD80: case 0xC07: return CoreClass::LITTLE;           // A53/A35/A55/A510/A520/A7
            case 0xD08: case 0xD09: case 0xD0A: case 0xD0B: case 0xD0D: case 0xD41: case 0xD47: case 0xD4D: case 0xD81: case 0xD87: return CoreClass::MID;   // A72..A725
            case 0xD44: case 0xD48: case 0xD4E: case 0xD82: case 0xD85: case 0xD40: case 0xD4F: return CoreClass::BIG;  // X1..X925, Neoverse V
            default: return CoreClass::MID;
        }
    }
    if (impl == 0x51) return part == 0x001 ? CoreClass::BIG : (part == 0x805 || part == 0x803 ? CoreClass::LITTLE : CoreClass::MID);   // Oryon / Kryo Silver / Gold
    if (impl == 0x53) return CoreClass::BIG;      // Samsung Mongoose
    if (impl == 0x61) return CoreClass::BIG;      // Apple
    return CoreClass::UNKNOWN;
}

// Classifica a partir das strings do SMBIOS e do MIDR (0 quando nao for ARM).
inline Info classify(const char* processor, const char* manufacturer, const char* product, uint32_t midr_impl, uint32_t midr_part) {
    Info in;
    struct Rule { const char* key; Vendor v; const char* family; };
    static constexpr Rule R[] = {
        {"snapdragon", Vendor::QUALCOMM, "Qualcomm Snapdragon"}, {"oryon", Vendor::QUALCOMM, "Qualcomm Snapdragon (Oryon)"},
        {"qualcomm", Vendor::QUALCOMM, "Qualcomm"}, {"kryo", Vendor::QUALCOMM, "Qualcomm Snapdragon (Kryo)"},
        {"dimensity", Vendor::MEDIATEK, "MediaTek Dimensity"}, {"kompanio", Vendor::MEDIATEK, "MediaTek Kompanio"}, {"helio", Vendor::MEDIATEK, "MediaTek Helio"},
        {"mediatek", Vendor::MEDIATEK, "MediaTek"},
        {"exynos", Vendor::SAMSUNG, "Samsung Exynos"}, {"tensor", Vendor::GOOGLE, "Google Tensor"},
        {"bcm2712", Vendor::BROADCOM, "Broadcom BCM2712 (Raspberry Pi 5)"}, {"bcm2711", Vendor::BROADCOM, "Broadcom BCM2711 (Raspberry Pi 4)"},
        {"raspberry", Vendor::BROADCOM, "Raspberry Pi"}, {"rk3588", Vendor::ROCKCHIP, "Rockchip RK3588"}, {"rockchip", Vendor::ROCKCHIP, "Rockchip"},
        {"tegra", Vendor::NVIDIA, "NVIDIA Tegra"}, {"orin", Vendor::NVIDIA, "NVIDIA Jetson Orin"}, {"ampere", Vendor::AMPERE, "Ampere Altra"},
        {"apple", Vendor::APPLE, "Apple Silicon"}, {"intel", Vendor::INTEL, "Intel"}, {"amd", Vendor::AMD, "AMD"},
        {"qemu", Vendor::VIRTUAL, "Máquina virtual (QEMU)"}, {"kvm", Vendor::VIRTUAL, "Máquina virtual (KVM)"}, {"virtualbox", Vendor::VIRTUAL, "Máquina virtual (VirtualBox)"},
        {"vmware", Vendor::VIRTUAL, "Máquina virtual (VMware)"},
    };
    const char* src[3] = {processor, product, manufacturer};
    for (const char* s : src) {
        if (!s || !*s) continue;
        for (const Rule& r : R) if (has(s, r.key)) { in.vendor = r.v; kstd::strcpy_safe(in.family, r.family, sizeof(in.family)); goto found; }
    }
    // sem SMBIOS util: pelo implementador do MIDR
    switch (midr_impl) {
        case 0x51: in.vendor = Vendor::QUALCOMM; kstd::strcpy_safe(in.family, "Qualcomm (Kryo/Oryon)", sizeof(in.family)); break;
        case 0x53: in.vendor = Vendor::SAMSUNG; kstd::strcpy_safe(in.family, "Samsung Exynos (Mongoose)", sizeof(in.family)); break;
        case 0x61: in.vendor = Vendor::APPLE; kstd::strcpy_safe(in.family, "Apple Silicon", sizeof(in.family)); break;
        case 0x4E: in.vendor = Vendor::NVIDIA; kstd::strcpy_safe(in.family, "NVIDIA", sizeof(in.family)); break;
        case 0x41: kstd::strcpy_safe(in.family, "Núcleos ARM Cortex (MediaTek, Tensor, Exynos 2200+...)", sizeof(in.family)); break;
        default: break;
    }
found:
    in.core = core_class(midr_impl, midr_part);
    return in;
}

// Perfil de otimizacao usado por memcpy/memset/zeragem do kernel.
struct Tune {
    bool     erms = false, fsrm = false;   // x86: rep movsb/stosb rapidos
    uint32_t zva = 0;                      // ARM64: bytes zerados por DC ZVA (0 = indisponivel)
    uint32_t prefetch = 256;               // distancia de pre-busca em memcpy grandes
    uint32_t rep_min = 512;                // tamanho minimo para rep movsb
    CoreClass core = CoreClass::UNKNOWN;
    // [cache-l1l2l3] Linha de base derivada da cache detectada (cache_tune::
    // apply_to_tune). Quando cache_tuned, prefetch/rep_min correntes sao
    // DELTAS sobre esta base (ver power::Manager::set_profile): o perfil
    // de energia nunca mais apaga a sintonia da cache com constantes cruas
    // (GAP-03). Sem deteccao, cache_tuned=false e valem os legados.
    uint32_t cache_prefetch = 0;           // prefetch derivado da linha de cache
    uint32_t cache_rep_min = 0;            // rep_min derivado de FSRM/L2
    bool     cache_tuned = false;          // true quando a base acima foi preenchida
};
inline Tune& tune() { static constinit Tune t{}; return t; }

inline void configure(CoreClass core, bool erms, bool fsrm, uint32_t zva) {
    Tune& t = tune();
    t.core = core; t.erms = erms; t.fsrm = fsrm; t.zva = zva;
    // nucleos pequenos (in-order) ganham com pre-busca mais curta; grandes, mais longa
    t.prefetch = core == CoreClass::LITTLE ? 128 : (core == CoreClass::BIG ? 384 : 256);
    t.rep_min = fsrm ? 64 : 512;
}

} // namespace soc

