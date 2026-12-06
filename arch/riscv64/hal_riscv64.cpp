#if defined(__riscv) && (__riscv_xlen == 64)
// GiraOS Elite v1.4 — HAL RISC-V 64 (RV64GC):
//   * Contador monotono via CSR rdtime (tipicamente 10 MHz no QEMU virt);
//   * UART NS16550A (ACPI SPCR ou 0x10000000 padrao QEMU virt);
//   * Modo firmware UEFI (EDK2 RISCV_VIRT: entrada, rede SNP, disco e GOP.Blt)
//     e modo nativo com virtio-input e virtio-net/e1000 via ECAM;
//   * Multitarefa cooperativa (preempcao por IRQ reservada a x86_64 e ARM64).
#include "../hal.hpp"
#include "../acpi.hpp"
#include "../cpu.hpp"
#include "../soc.hpp"
#include "../efi_runtime.hpp"
#include "../efi_fw.hpp"
#include "../serial_decoder.hpp"
#include "../virtio_input.hpp"
#include "../net_native.hpp"

namespace {
constexpr uintptr_t UART_DEFAULT = 0x10000000ULL; // QEMU virt NS16550A
constexpr uintptr_t UART_RBR_THR = 0;
constexpr uintptr_t UART_LSR     = 5;
constexpr uint8_t   LSR_DR       = 0x01;
constexpr uint8_t   LSR_THRE     = 0x20;

constinit uintptr_t            g_uart_base = 0;
constinit char                 g_bus_desc[128] = "Sem UART detectada";
constinit bool                 g_fw_mode = false;
constinit Ps2KeyboardDecoder   g_kbd{};
constinit virtio_input::Driver g_vin{};
constinit uint32_t             g_cpu_count = 1;
constinit uint64_t             g_freq = 10000000ULL; // 10 MHz padrao QEMU virt
constinit EventQueue           g_events{};
constinit SerialDecoder        g_serial{};
constinit KbLayout             g_layout = KbLayout::ABNT2;

inline volatile uint8_t& mmio8(uintptr_t addr) { return *reinterpret_cast<volatile uint8_t*>(addr); }

void drain_input() {
    uint64_t now = hal::read_ticks();
    if (g_fw_mode) { fw::poll(g_events, g_kbd, now, g_freq); return; }
    if (g_vin.count) g_vin.poll(g_kbd, g_events);
    if (!g_uart_base) return;
    for (int i = 0; i < 32 && (mmio8(g_uart_base + UART_LSR) & LSR_DR); ++i)
        g_serial.feed(mmio8(g_uart_base + UART_RBR_THR), now, g_events);
    g_serial.flush(now, g_freq, g_events);
}
} // namespace

namespace hal {
void init(const BootInfo& info) {
    g_fw_mode = info.boot_mode == BootMode::FIRMWARE && info.efi_system_table != 0;
    cpu::detect(false);
    soc::configure(soc::CoreClass::MID, false, false, 0);

    acpi::SpcrInfo sp = acpi::spcr(info.acpi_rsdp);
    if (sp.base && sp.address_space == 0) {
        g_uart_base = static_cast<uintptr_t>(sp.base);
        kstd::strcpy_safe(g_bus_desc, "NS16550A via ACPI SPCR", sizeof(g_bus_desc));
    } else {
        g_uart_base = UART_DEFAULT;
        kstd::strcpy_safe(g_bus_desc, "NS16550A QEMU virt @0x10000000", sizeof(g_bus_desc));
    }

    uint32_t n = acpi::madt_cpu_count(info.acpi_rsdp);
    g_cpu_count = n ? n : 1;
    if (info.settings_loaded) g_layout = info.saved_settings.kb_layout == 1 ? KbLayout::US : KbLayout::ABNT2;
    g_kbd.set_layout(g_layout);

    if (g_fw_mode) {
        fw::init(info);
        kstd::strcpy_safe(g_bus_desc, fw::describe(), sizeof(g_bus_desc));
        return;
    }
    if (pci::ConfigAccess* pa = pci::system_access(info)) {
        if (g_vin.init(*pa)) {
            char v[64];
            g_vin.describe(v, sizeof(v));
            kstd::strcpy_safe(g_bus_desc, v, sizeof(g_bus_desc));
        }
    }
}

const char* arch_name()      { return "RISC-V 64 (RV64GC)"; }
const char* hw_bus_info()    { return g_bus_desc; }
const char* timer_source()   { return "RISC-V CSR rdtime (10 MHz)"; }
const char* boot_mode_name() { return g_fw_mode ? "firmware UEFI" : "nativo"; }
bool        can_write_boot_volume() { return g_fw_mode && fw::can_write(); }
bool        write_boot_file(const char* path, const void* data, size_t size) { return can_write_boot_volume() && fw::write_file(path, data, size); }
bool        delete_boot_file(const char* path) { return can_write_boot_volume() && fw::delete_file(path); }
const char* cpu_features()   { return "RV64GC (IMAFDC)"; }

uint64_t read_ticks() {
    uint64_t t = 0;
    asm volatile("rdtime %0" : "=r"(t) :: "memory");
    return t;
}
uint64_t ticks_per_second() { return g_freq; }
void     cpu_relax()        { asm volatile("nop"); }
bool     has_mouse()        { return g_fw_mode ? fw::has_pointer() : (g_vin.count > 0); }
bool     has_keyboard()     { return g_fw_mode || g_uart_base != 0 || g_vin.count > 0; }
uint32_t cpu_count()        { return g_cpu_count; }
void     set_keyboard_layout(KbLayout l) { g_layout = l; g_kbd.set_layout(l); }
KbLayout keyboard_layout()  { return g_layout; }

bool fb_blt(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    return g_fw_mode && fw::blt(buf, stride_px, x, y, w, h);
}

void serial_write(const char* str) {
    if (!g_uart_base) return;
    while (str && *str) {
        uint32_t t = 0;
        while (!(mmio8(g_uart_base + UART_LSR) & LSR_THRE) && ++t < 100000U) {}
        if (*str == '\n') mmio8(g_uart_base + UART_RBR_THR) = '\r';
        mmio8(g_uart_base + UART_RBR_THR) = static_cast<uint8_t>(*str++);
    }
}

InputEvent poll_input() {
    InputEvent e;
    if (g_events.pop(e)) return e;
    drain_input();
    if (g_events.pop(e)) return e;
    return {};
}

void reboot(const BootInfo& info)   { efi_rt::reset(info, EfiResetCold); }
void shutdown(const BootInfo& info) { efi_rt::reset(info, EfiResetShutdown); }
bool save_settings(const BootInfo& info, const PersistedSettings& s) { return efi_rt::save_settings(info, s); }

void        net_init(const BootInfo& info) { net_native::init(info, g_fw_mode); }
net::Nic*   net_nic() { return net_native::g_nic; }
const char* net_status() { return net_native::g_status; }
size_t      entropy(uint8_t*, size_t) { return 0; }

void         audio_init(const BootInfo&) {}
audio::Sink* audio_sink() { return nullptr; }
const char*  audio_status() { return "RISC-V 64: sem hardware de audio nativo"; }

bool        threads_start(const BootInfo&) { return false; }
uint32_t    thread_create(const char*, void (*)(void*), void*, bool) { return 0; }
uint32_t    thread_create_system(const char*, void (*)(void*), void*) { return 0; }
bool        input_thread_start() { return false; }
void        thread_reap() {}
void        idle() { asm volatile("nop"); }
const char* kernel_status() { return "RISC-V 64 (RV64GC): multitarefa cooperativa"; }
int usb_devices(UsbDevRecord*, int) { return 0; }   // xHCI nativo desativado nesta arquitetura
const char* usb_status() { return g_fw_mode ? "modo firmware: USB pelo UEFI" : "RISC-V 64: xHCI nativo desativado"; }
nvme::Bus*  nvme_bus() { return nullptr; }
const char* nvme_status() { return g_fw_mode ? "modo firmware: armazenamento pelo UEFI" : "RISC-V 64: NVMe nativo desativado"; }
} // namespace hal
#endif

