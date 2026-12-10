// GiraOS Elite v1.0 — HAL do simulador hospedeiro (Linux), apenas para testes.
// Relogio virtual deterministico e entrada roteirizada.
#include "../hal.hpp"
#include "../cpu.hpp"
#include "hal_host.hpp"
#include "../../kernel/diaglog.hpp"
#include "../../kernel/cache_tune.hpp"  // [INTEGRACAO v2.2] cache::detect() no boot
#include "../gpu.hpp"  // [INTEGRACAO v2.2] gpu::detect() no boot (sem PCI no host)

namespace {
uint64_t   g_now = 0;
EventQueue g_q{};
KbLayout   g_layout = KbLayout::ABNT2;
uint64_t   g_serial_bytes = 0;
uint32_t   g_reboots = 0;
uint64_t   g_boot_writes = 0;
uint32_t   g_boot_deletes = 0;
char       g_last_boot_write[256] = "";
char       g_last_boot_delete[256] = "";
bool       g_boot_write_fail = false;
}
uint64_t host_boot_writes() { return g_boot_writes; }
uint32_t host_boot_deletes() { return g_boot_deletes; }
const char* host_last_boot_write() { return g_last_boot_write; }
const char* host_last_boot_delete() { return g_last_boot_delete; }
void     host_set_boot_write_fail(bool fail) { g_boot_write_fail = fail; }

namespace {
uint32_t* g_blt_dst = nullptr;
uint32_t  g_blt_stride = 0, g_blt_w = 0, g_blt_h = 0, g_blt_calls = 0;
uint64_t  g_blt_px = 0;
}
void     host_set_blt_target(uint32_t* buf, uint32_t stride_px, uint32_t w, uint32_t h) {
    g_blt_dst = buf; g_blt_stride = stride_px; g_blt_w = w; g_blt_h = h; g_blt_calls = 0; g_blt_px = 0;
}
uint32_t host_blt_calls()  { return g_blt_calls; }
uint64_t host_blt_pixels() { return g_blt_px; }
namespace hal {
bool fb_blt(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    // Mesmas regras do GOP.Blt: retangulo fora da tela e erro.
    if (!g_blt_dst || !buf || !w || !h || x + w > g_blt_w || y + h > g_blt_h) return false;
    for (uint32_t r = 0; r < h; ++r)
        for (uint32_t c = 0; c < w; ++c)
            g_blt_dst[static_cast<size_t>(y + r) * g_blt_stride + x + c] = buf[static_cast<size_t>(y + r) * stride_px + x + c];
    ++g_blt_calls;
    g_blt_px += static_cast<uint64_t>(w) * h;
    return true;
}
// [GPU-HD5500] Host: sem PCI/MMIO real — o bring-up nativo nao roda no
// simulador (os testes de host exercitam intel_gpu::bring_up_native_gpu()
// diretamente, com PCI/MMIO falsos). O GOP do host fica como esta.
bool gpu_try_native(BootInfo*) { return false; }
} // namespace hal

void host_push(const InputEvent& e) { while (!g_q.push(e)) {} }
void host_advance_us(uint64_t us) { g_now += us * 1000; }
uint64_t host_now_us() { return g_now / 1000; }
uint64_t host_serial_bytes() { return g_serial_bytes; }
uint32_t host_reboot_requests() { return g_reboots; }

namespace hal {
// [INTEGRACAO v2.2] Boot (host): mesmo caminho das HALs bare-metal —
// cache detectada por CPUID real + soc::tune(); GPU sem acesso PCI no
// host, entao detect() com acesso nulo registra GOP_FALLBACK quando ha
// framebuffer (o do simulador) e NONE quando nao ha.
void        init(const BootInfo& info) {
    cpu::detect(false);
    cache_tune::configure_from_detected(soc::CoreClass::BIG, cpu::features().erms, cpu::features().fsrm, 0);
    gpu::detect(nullptr, info.fb.base_addr != 0);
}
const char* boot_mode_name() { return "simulado"; }
bool        can_write_boot_volume() { return true; }
bool        write_boot_file(const char* path, const void*, size_t size) {
    if (g_boot_write_fail || !path || !*path) return false;
    kstd::strcpy_safe(g_last_boot_write, path, sizeof(g_last_boot_write));
    g_boot_writes += size;
    return true;
}
bool        delete_boot_file(const char* path) {
    if (!path || !*path) return false;
    kstd::strcpy_safe(g_last_boot_delete, path, sizeof(g_last_boot_delete));
    ++g_boot_deletes;
    return true;
}
const char* cpu_features() { return cpu::features().summary; }

// v1.3: multitarefa preemptiva ainda nao existe aqui (laco cooperativo).
bool        threads_start(const BootInfo&) { return false; }
uint32_t    thread_create(const char*, void (*)(void*), void*, bool) { return 0; }
uint32_t    thread_create_system(const char*, void (*)(void*), void*) { return 0; }
bool        input_thread_start() { return false; }
void        thread_reap() {}
void        idle() { cpu_relax(); }
const char* kernel_status() { return "simulador hospedeiro: multitarefa cooperativa"; }
// Simulador: os testes injetam dispositivos USB (ex.: dongle Bluetooth, RTL2832U).
UsbDevRecord g_host_usb[MAX_USB_RECORDS]{};
int g_host_usb_n = 0;
void* usb_bus() { return nullptr; }   // simulador: sem xHCI real
int usb_devices(UsbDevRecord* out, int cap) {
    int k = 0;
    for (; k < g_host_usb_n && k < cap; ++k) out[k] = g_host_usb[k];
    return k;
}
const char* usb_status() { return "simulador hospedeiro: sem USB"; }
nvme::Bus*  nvme_bus() { return nullptr; }
const char* nvme_status() { return "simulador hospedeiro: sem NVMe"; }
const char* arch_name()    { return "Simulador (host)"; }
const char* hw_bus_info()  { return "Entrada roteirizada"; }
const char* timer_source() { return "relogio virtual 1 GHz"; }
uint64_t    read_ticks()   { g_now += 1500; return g_now; } // cada leitura avanca 1,5 us
uint64_t    ticks_per_second() { return 1000000000ULL; }
void        cpu_relax()    { g_now += 500; }
void        serial_write(const char* s) { diaglog::capture(s); while (s && *s++) ++g_serial_bytes; }
InputEvent  poll_input()   { InputEvent e; if (g_q.pop(e)) return e; return {}; }
bool        has_mouse()    { return true; }
bool        has_keyboard() { return true; }
void        set_keyboard_layout(KbLayout l) { g_layout = l; }
KbLayout    keyboard_layout() { return g_layout; }
uint32_t    cpu_count()    { return 4; }
void        reboot(const BootInfo&)   { ++g_reboots; }
void        shutdown(const BootInfo&) { ++g_reboots; }
bool        save_settings(const BootInfo&, const PersistedSettings&) { return true; }
int         efi_add_boot_entry(const BootInfo&, const uint8_t*, size_t, bool) { return -1; }
} // namespace hal
extern "C" int getentropy(void* buf, size_t len);
namespace hal {
size_t entropy(uint8_t* out, size_t n) {                  // simulador: entropia do proprio Linux
    size_t got = 0;
    while (got < n) { size_t k = n - got > 256 ? 256 : n - got; if (getentropy(out + got, k) != 0) break; got += k; }
    return got;
}

// v2.6: sem segunda UART nesta placa (o modem celular exige COM2/USB).
bool modem_port_open() { return false; }
size_t modem_port_read(uint8_t*, size_t) { return 0; }
bool modem_port_write(const uint8_t*, size_t) { return false; }
bool kbd_leds(uint8_t) { return false; }
} // namespace hal

// ---------------------------------------------------------------- audio do simulador
// Mixer PCM virtual: consome quadros no ritmo do relogio virtual (48 kHz) e
// guarda estatisticas/assinatura para verificacao nos testes.
#include "../../kernel/audio/sink.hpp"
namespace {
class HostMixer : public audio::Sink {
public:
    const char* name() const override { return "Mixer PCM do simulador (48 kHz)"; }
    bool running() const override { return true; }
    uint64_t frames_played() const override { return consumed(); }
    uint32_t writable() override {
        uint64_t played = consumed();
        uint64_t fill = written_ > played ? written_ - played : 0;
        return fill >= 4800 ? 0 : static_cast<uint32_t>(4800 - fill);
    }
    void write(const int16_t* p, uint32_t frames) override {
        for (uint32_t i = 0; i < frames * 2; ++i) {
            int32_t v = p[i];
            uint32_t a = static_cast<uint32_t>(v < 0 ? -v : v);
            if (a > peak_) peak_ = a;
            sum_sq_ += static_cast<uint64_t>(static_cast<int64_t>(v) * v);
        }
        if (written_ < consumed()) written_ = consumed();
        written_ += frames;
        total_written_ += frames;
    }
    uint64_t consumed() const { return (g_now - start_) * 48 / 1000000; }
    uint64_t total_written_ = 0, sum_sq_ = 0;
    uint32_t peak_ = 0;
    uint64_t written_ = 0, start_ = 0;
};
HostMixer g_mixer;
}
namespace hal {
void audio_init(const BootInfo&) { g_mixer.start_ = g_now; }
audio::Sink* audio_sink() { return &g_mixer; }
const char* audio_status() { return g_mixer.name(); }
}
uint64_t host_audio_frames() { return g_mixer.total_written_; }
uint32_t host_audio_peak() { return g_mixer.peak_; }

// ---------------------------------------------------------------- rede do simulador
// virtio-net simulada (PCI falsa + virtqueues) ligada ao roteador virtual de
// arch/host/vrouter.hpp. O driver usado e o mesmo virtio_net::Driver do kernel.
#include "vnet_sim.hpp"
namespace {
vnet::Bench g_vnet;
bool g_vnet_ok = false;
bool g_vnet_tried = false;
uint64_t vnet_clock() { return g_now / 1000; }
}
namespace hal {
void net_init(const BootInfo&) {
    static constexpr uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    g_vnet_tried = true;
    g_vnet_ok = g_vnet.init(&vnet_clock, mac);
}
net::Nic* net_nic() { return g_vnet_ok ? &g_vnet.nic : nullptr; }
net::Nic* net_lan_nic() { return nullptr; }
const char* net_status() {
    if (!g_vnet_tried) return "rede nao iniciada";
    return g_vnet_ok ? "virtio-net simulada (roteador virtual do simulador)" : "falha ao iniciar a virtio-net simulada";
}
}
vnet::Bench& host_vnet() { return g_vnet; }

