#pragma once
// GiraOS Elite v4.7 — Wi-Fi nativo do Dell Inspiron 15 5558: acha o QCA9565 (168C:0036) no PCI, sobe o radio
// (arch/qca9565: PLL, tabelas reais do AR9565, sintetizador, EDMA) e liga o radio ao driver de protocolo
// (net/wifi_qca95xx_pcie.hpp: varredura, WPA2/WPA3/WPS, DHCP) pelo RadioTransport.
// O driver de protocolo recebe um MMIO mudo: quem programa o chip e so arch/qca9565 (os registradores que ele
// tocava eram de um modelo antigo e resetariam o chip ja configurado).
// LIMITE: nunca executado no notebook; calibracao, potencia da EEPROM e espurio ainda nao portados
// (docs/BOARD-v4_7-wifi-bt.md W6..W8). Mapeamento identidade da BAR, como em arch/net_native.hpp.
#include "pci_access.hpp"
#include "hal.hpp"
#include "qca9565/radio.hpp"
#include "../net/wifi_qca95xx_pcie.hpp"

namespace qca_native {

inline constinit qca9565::DmaArena g_arena{};   // .bss alinhada a 4 KiB (descritores e buffers de DMA)
inline qca9565::Qca9565Radio& radio() { static qca9565::Qca9565Radio r; return r; }
inline const char* g_status = "QCA9565 nao procurado";

inline void udelay(void*, uint32_t us) {
    const uint64_t tps = hal::ticks_per_second();
    const uint64_t end = hal::read_ticks() + (tps / 1000000u + 1u) * us;
    while (hal::read_ticks() < end) hal::cpu_relax();
}

inline bool init(pci::ConfigAccess& pa) {
    pci::Device dev{};
    bool found = false;
    pci::for_each(pa, [&](const pci::Device& c) {
        if (wifi_qca95xx::Qca95xxPcieDriver::is_supported_pci(c.vendor, c.device)) { dev = c; found = true; return false; }
        return true;
    });
    if (!found) { g_status = "QCA9565 nao encontrado no PCI"; return false; }
    pci::enable(pa, dev);
    uintptr_t base = 0;
    for (int i = 0; i < 6 && !base; ++i)
        if (!dev.bar_io[i] && dev.bar[i] >= 0x10000ULL) base = static_cast<uintptr_t>(dev.bar[i]);
    if (!base) { g_status = "QCA9565 sem BAR de memoria"; return false; }
    qca9565::HalIo io{};
    io.ctx = reinterpret_cast<void*>(base);
    io.rd32 = +[](void* c, uint32_t r) -> uint32_t { return *reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uintptr_t>(c) + r); };
    io.wr32 = +[](void* c, uint32_t r, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(reinterpret_cast<uintptr_t>(c) + r) = v; };
    io.udelay = &udelay;
    if (!radio().init(io, &g_arena)) { g_status = "QCA9565: o radio nao subiu (reset/PLL/tabelas)"; return false; }
    wifi_qca95xx::MmioOps mute{};   // ver o cabecalho: o protocolo nao toca no chip
    mute.rd32 = +[](void*, uint32_t) -> uint32_t { return 0u; };
    mute.wr32 = +[](void*, uint32_t, uint32_t) {};
    auto& drv = wifi_qca95xx::qca9565();
    if (!drv.init_pci(dev.vendor, dev.device, pci::read16(pa, dev, 0x2C), pci::read16(pa, dev, 0x2E),
                      pci::read8(pa, dev, 0x08), mute, radio().mac())) {
        g_status = "QCA9565: MAC da OTP invalido";
        return false;
    }
    radio().bind_to_driver<wifi_qca95xx::RadioTransport>(drv);
    g_status = "QCA9565 pronto (radio nativo)";
    return true;
}

} // namespace qca_native
