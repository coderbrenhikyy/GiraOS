#pragma once
// GiraOS Elite v2.4 (T-32) — IOMMU (deteccao VT-d/AMD-Vi/SMMU) e reducao de superficie DMA.
// Regra T-32: sem IOMMU default-deny ativo, DESLIGAR Bus-Master (PCI Command bit 2) de todo
// dispositivo PCI que NAO esteja vinculado a um driver ativo, impedindo DMA arbitrario sobre o kernel.
#include "pci_access.hpp"
#include "acpi.hpp"

namespace iommu {

enum class Kind : uint8_t {
    NONE = 0,
    INTEL_VTD,   // ACPI DMAR
    AMD_VI,      // ACPI IVRS
    ARM_SMMU     // ACPI IORT
};

struct State {
    Kind     kind = Kind::NONE;
    bool     default_deny_active = false;
    uint32_t unbound_busmaster_disabled = 0;
    uint32_t bound_devices = 0;
};

inline State& state() {
    static constinit State s{};
    return s;
}

// Detecta presenca de tabelas ACPI de IOMMU (DMAR / IVRS / IORT).
inline Kind detect_from_acpi(uint64_t rsdp_addr) {
    State& s = state();
    s.kind = Kind::NONE;
    s.default_deny_active = false;
    if (!rsdp_addr) return Kind::NONE;
    if (acpi::find_table(rsdp_addr, "DMAR")) s.kind = Kind::INTEL_VTD;
    else if (acpi::find_table(rsdp_addr, "IVRS")) s.kind = Kind::AMD_VI;
    else if (acpi::find_table(rsdp_addr, "IORT")) s.kind = Kind::ARM_SMMU;
    return s.kind;
}

// [T-32] Mitigacao obrigatoria quando IOMMU default-deny nao esta ativo:
// percorre todos os dispositivos PCI enumerados e desliga o bit Bus-Master (CMD bit 2 = 0x0004)
// em qualquer dispositivo cujo predicado is_bound(dev) retorne false (e que nao seja ponte/host).
template <typename IsBoundFn>
inline uint32_t disable_unbound_bus_master(pci::ConfigAccess& pa, IsBoundFn&& is_bound) {
    State& s = state();
    s.unbound_busmaster_disabled = 0;
    s.bound_devices = 0;
    pci::for_each_cached(pa, [&](const pci::Device& d) {
        // Nao desliga bridges PCI-PCI/Host (classe 0x06) para nao isolar barramentos filhos.
        if (d.cls == 0x06) return;
        if (is_bound(d)) {
            ++s.bound_devices;
            return;
        }
        uint32_t cmd_sts = pa.read32(d.bus, d.dev, d.fn, 0x04);
        uint16_t cmd = static_cast<uint16_t>(cmd_sts & 0xFFFFu);
        if (cmd & 0x0004u) { // Bus Master Enable ativo em dispositivo sem driver!
            uint16_t new_cmd = static_cast<uint16_t>(cmd & ~0x0004u);
            // Bits 31..16 sao PCI Status (RW1C): escrever 0 preserva bits pendentes.
            pa.write32(d.bus, d.dev, d.fn, 0x04, static_cast<uint32_t>(new_cmd));
            if ((pa.read32(d.bus, d.dev, d.fn, 0x04) & 0x0004u) == 0u) {
                ++s.unbound_busmaster_disabled;
            }
        }
    });
    return s.unbound_busmaster_disabled;
}

} // namespace iommu
