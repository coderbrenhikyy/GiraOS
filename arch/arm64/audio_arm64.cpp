#if defined(__aarch64__)
// GiraOS Elite 1.0 — audio ARM64: PCIe por ECAM (tabela ACPI MCFG) e Intel HDA (MMIO).
#include "../hal.hpp"
#include "../acpi.hpp"
#include "../hda.hpp"

namespace {
struct EcamConfig : pci::ConfigAccess {
    uint64_t base = 0;
    uint8_t first = 0, last = 0;
    uint32_t read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) override {
        if (!base || b < first || b > last) return 0xFFFFFFFF;
        uint64_t a = base + ((static_cast<uint64_t>(b - first) << 20) | (static_cast<uint64_t>(d) << 15) | (static_cast<uint64_t>(f) << 12) | (o & 0xFFC));
        return *reinterpret_cast<volatile uint32_t*>(a);
    }
    void write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) override {
        if (!base || b < first || b > last) return;
        uint64_t a = base + ((static_cast<uint64_t>(b - first) << 20) | (static_cast<uint64_t>(d) << 15) | (static_cast<uint64_t>(f) << 12) | (o & 0xFFC));
        *reinterpret_cast<volatile uint32_t*>(a) = v;
    }
};
constinit EcamConfig      g_cfg{};
constinit hda::Controller g_hda{};
constinit audio::Sink*    g_sink = nullptr;
constinit char            g_status[96] = "audio nao inicializado";
} // namespace

namespace hal {
void audio_init(const BootInfo& info) {
    acpi::McfgInfo m = acpi::mcfg(info.acpi_rsdp);
    if (!m.base) { kstd::strcpy_safe(g_status, "sem ECAM PCIe (tabela MCFG ausente)", sizeof(g_status)); return; }
    g_cfg.base = m.base; g_cfg.first = m.bus_start; g_cfg.last = m.bus_end;
    pci::Device d;
    if (!pci::find(g_cfg, 0x04, 0x03, d)) { kstd::strcpy_safe(g_status, "sem controlador HDA (use -device intel-hda -device hda-output)", sizeof(g_status)); return; }
    pci::enable(g_cfg, d);
    if (g_hda.init(static_cast<uintptr_t>(d.bar[0]))) { g_sink = &g_hda; kstd::strcpy_safe(g_status, g_hda.name(), sizeof(g_status)); return; }
    kstd::strcpy_safe(g_status, "HDA: ", sizeof(g_status));
    kstd::strcat_safe(g_status, g_hda.status(), sizeof(g_status));
}
audio::Sink* audio_sink() { return g_sink; }
const char* audio_status() { return g_status; }
} // namespace hal
#endif

