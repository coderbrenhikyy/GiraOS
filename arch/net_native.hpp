#pragma once
// Descoberta da placa de rede (compartilhado por x86_64 e ARM64).
//  * modo nativo: driver virtio-net proprio;
//  * modo firmware: o UEFI continua ativo e o driver de rede DELE e dono da
//    placa (mexer nas filas ao mesmo tempo corromperia os dois lados); o
//    GiraOS usa a interface SNP do firmware (efi_snp.hpp), o que tambem
//    cobre placas reais com driver UEFI (UNDI) que o modo nativo nao tem.
#include "virtio_net.hpp"
#include "e1000.hpp"
#include "efi_snp.hpp"
#include "pci_access.hpp"

namespace net_native {

inline constinit virtio_net::Driver g_vnet{};
inline constinit virtio_net::Rings  g_rings{};      // toda zero: vai para a .bss
inline constinit e1000::Driver      g_e1000{};
inline constinit e1000::Rings       g_e1000_rings{};
inline constinit efi_snp::Nic       g_snp{};
inline constinit bool               g_ok = false;
inline constinit net::Nic*          g_nic = nullptr;
inline constinit const char*        g_status = "rede nao iniciada";

inline void init(const BootInfo& info, bool fw_mode) {
    if (fw_mode) {
        g_ok = g_snp.attach(info, g_status);
        if (g_ok) g_nic = &g_snp;
        return;
    }
    pci::ConfigAccess* pa = pci::system_access(info);
    if (!pa) { g_status = "sem acesso ao barramento PCI"; return; }
    if (g_vnet.attach(*pa, g_rings)) {
        g_ok = true;
        g_nic = &g_vnet;
        g_status = g_vnet.name();
        return;
    }
    if (g_e1000.attach(*pa, g_e1000_rings)) {
        g_ok = true;
        g_nic = &g_e1000;
        g_status = g_e1000.name();
        return;
    }
    g_ok = false;
    g_nic = nullptr;
    g_status = "nenhuma placa virtio-net ou Intel e1000/e1000e encontrada no PCI";
}

} // namespace net_native

