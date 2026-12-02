#pragma once
// Descoberta da placa de rede no modo nativo (compartilhado por x86_64 e ARM64).
// No modo firmware o UEFI continua ativo e o driver de rede DELE (SNP) e dono
// da virtio-net: mexer nas filas ao mesmo tempo corromperia os dois lados.
// O uso do SNP do firmware ainda nao foi implementado.
#include "virtio_net.hpp"
#include "pci_access.hpp"

namespace net_native {

inline constinit virtio_net::Driver g_vnet{};
inline constinit virtio_net::Rings  g_rings{};      // toda zero: vai para a .bss
inline constinit bool               g_ok = false;
inline constinit const char*        g_status = "rede nao iniciada";

inline void init(const BootInfo& info, bool fw_mode) {
    if (fw_mode) { g_status = "modo firmware: rede nativa indisponivel (SNP do UEFI ainda nao suportado)"; return; }
    pci::ConfigAccess* pa = pci::system_access(info);
    if (!pa) { g_status = "sem acesso ao barramento PCI"; return; }
    g_ok = g_vnet.attach(*pa, g_rings);
    g_status = g_ok ? g_vnet.name() : "nenhuma virtio-net encontrada no PCI";
}

} // namespace net_native
