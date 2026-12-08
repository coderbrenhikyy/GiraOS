#pragma once
// Descoberta da placa de rede (compartilhado por x86_64 e ARM64).
//  * modo nativo: driver virtio-net proprio;
//  * modo firmware: o UEFI continua ativo e o driver de rede DELE e dono da
//    placa (mexer nas filas ao mesmo tempo corromperia os dois lados); o
//    GiraOS usa a interface SNP do firmware (efi_snp.hpp), o que tambem
//    cobre placas reais com driver UEFI (UNDI) que o modo nativo nao tem.
#include "virtio_net.hpp"
#include "e1000.hpp"
#include "../net/rtl8168.hpp"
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
// v2.6: segunda placa = LAN do roteador (Ancoragem). Mesma familia de driver
// com skip=1 ou, se a primeira for virtio, a primeira e1000.
inline constinit virtio_net::Driver g_vnet_lan{};
inline constinit virtio_net::Rings  g_rings_lan{};
inline constinit e1000::Driver      g_e1000_lan{};
inline constinit e1000::Rings       g_e1000_rings_lan{};
inline constinit net::Nic*          g_lan = nullptr;

inline void init_lan(pci::ConfigAccess& pa) {
    if (g_nic == &g_vnet) {
        if (g_vnet_lan.attach(pa, g_rings_lan, 1)) g_lan = &g_vnet_lan;
        else if (g_e1000_lan.attach(pa, g_e1000_rings_lan, 0)) g_lan = &g_e1000_lan;
    } else if (g_nic == &g_e1000) {
        if (g_e1000_lan.attach(pa, g_e1000_rings_lan, 1)) g_lan = &g_e1000_lan;
    }
}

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
        init_lan(*pa);
        return;
    }
    if (g_e1000.attach(*pa, g_e1000_rings)) {
        g_ok = true;
        g_nic = &g_e1000;
        g_status = g_e1000.name();
        init_lan(*pa);
        return;
    }
    // Sondagem Realtek RTL810xE (10EC:8136, Dell Inspiron 15 5558) / RTL8168 (10EC:8168)
    pci::Device rdev{};
    bool found_rtl = false;
    pci::for_each(*pa, [&](const pci::Device& cand) {
        if (rtl8168::RealtekNic::is_supported_pci(cand.vendor, cand.device)) {
            rdev = cand; found_rtl = true; return false;
        }
        return true;
    });
    if (found_rtl) {
        pci::enable(*pa, rdev);
        uintptr_t mmio_base = 0;
        for (int bi = 0; bi < 6; ++bi) {
            if (!rdev.bar_io[bi] && rdev.bar[bi] >= 0x10000ULL) { mmio_base = static_cast<uintptr_t>(rdev.bar[bi]); break; }
        }
        if (mmio_base) {
            rtl8168::MmioOps ops{};
            ops.ctx = reinterpret_cast<void*>(mmio_base);
            ops.rd8  = +[](void* c, uint32_t r) -> uint8_t  { return *reinterpret_cast<volatile uint8_t*>(reinterpret_cast<uintptr_t>(c) + r); };
            ops.wr8  = +[](void* c, uint32_t r, uint8_t v)  { *reinterpret_cast<volatile uint8_t*>(reinterpret_cast<uintptr_t>(c) + r) = v; };
            ops.rd32 = +[](void* c, uint32_t r) -> uint32_t { return *reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uintptr_t>(c) + r); };
            ops.wr32 = +[](void* c, uint32_t r, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uintptr_t>(c) + r) = v; };
            auto& rn = rtl8168::nic();
            if (rn.init(rdev.vendor, rdev.device, ops, 0, 0)) {
                g_ok = true;
                g_nic = &rn;
                g_status = rn.name();
                return;
            }
        }
    }
    g_ok = false;
    g_nic = nullptr;
    g_status = "nenhuma placa virtio-net, Intel e1000/e1000e ou Realtek RTL8136/8168 encontrada no PCI";
}

} // namespace net_native

