#if defined(__arm__)
// GiraOS Elite v1.4 — HAL ARMv7-A (AArch32 UEFI):
//   * Architected Generic Timer via CP15 (CNTFRQ / CNTVCT);
//   * UART PL011 via ACPI SPCR, Device Tree ou padrao QEMU virt (0x09000000);
//   * Modo firmware UEFI (teclado/mouse/toque/rede SNP/gravacao de disco/GOP.Blt)
//     e modo nativo com virtio-input e virtio-net/e1000 via ECAM;
//   * Multitarefa cooperativa (preempcao por IRQ reservada a x86_64 e ARM64).
#include "../../kernel/diaglog.hpp"
#include "../hal.hpp"
#include "../acpi.hpp"
#include "../cpu.hpp"
#include "../soc.hpp"
#include "../efi_runtime.hpp"
#include "../efi_fw.hpp"
#include "../serial_decoder.hpp"
#include "../virtio_input.hpp"
#include "../virtio_rng.hpp"
#include "../net_native.hpp"

namespace {
constexpr uint32_t UART_DR = 0x00;
constexpr uint32_t UART_FR = 0x18;
constexpr uint32_t FR_RXFE = 1u << 4;
constexpr uint32_t FR_TXFF = 1u << 5;

constinit uintptr_t            g_pl011_base = 0;
constinit char                 g_bus_desc[128] = "Sem UART detectada";
constinit bool                 g_fw_mode = false;
constinit Ps2KeyboardDecoder   g_kbd{};
constinit virtio_input::Driver g_vin{};
constinit uint32_t             g_cpu_count = 1;
constinit uint64_t             g_freq = 62500000ULL;
constinit EventQueue           g_events{};
constinit SerialDecoder        g_serial{};
constinit KbLayout             g_layout = KbLayout::ABNT2;

inline volatile uint32_t& mmio32(uintptr_t addr) { return *reinterpret_cast<volatile uint32_t*>(addr); }

void drain_input() {
    uint64_t now = hal::read_ticks();
    if (g_fw_mode) { fw::poll(g_events, g_kbd, now, g_freq); return; }
    if (g_vin.count) g_vin.poll(g_kbd, g_events);
    if (!g_pl011_base) return;
    for (int i = 0; i < 32 && (mmio32(g_pl011_base + UART_FR) & FR_RXFE) == 0; ++i)
        g_serial.feed(static_cast<uint8_t>(mmio32(g_pl011_base + UART_DR) & 0xFF), now, g_events);
    g_serial.flush(now, g_freq, g_events);
}
} // namespace

namespace hal {
void init(const BootInfo& info) {
    g_fw_mode = info.boot_mode == BootMode::FIRMWARE && info.efi_system_table != 0;
    if (!g_fw_mode) asm volatile("cpsid if" ::: "memory");
    cpu::detect(false);
    soc::configure(soc::CoreClass::LITTLE, false, false, 0);

    uint32_t frq = 0;
    asm volatile("mrc p15, 0, %0, c14, c0, 0" : "=r"(frq)); // CNTFRQ
    g_freq = frq ? static_cast<uint64_t>(frq) : 62500000ULL;

    acpi::SpcrInfo sp = acpi::spcr(info.acpi_rsdp);
    if (sp.base && sp.address_space == 0 && (sp.interface_type == 0x03 || sp.interface_type == 0x0D || sp.interface_type == 0x0E)) {
        g_pl011_base = static_cast<uintptr_t>(sp.base);
        kstd::strcpy_safe(g_bus_desc, "PL011 via ACPI SPCR", sizeof(g_bus_desc));
    } else if (!info.acpi_rsdp) {
        g_pl011_base = 0x09000000U;
        kstd::strcpy_safe(g_bus_desc, "PL011 QEMU virt", sizeof(g_bus_desc));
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
        if (virtio_rng::device().init(*pa)) serial_write("[GiraOS] virtio-rng: fonte de entropia de hardware ativa\n");
        if (g_vin.init(*pa)) {
            char v[64];
            g_vin.describe(v, sizeof(v));
            kstd::strcpy_safe(g_bus_desc, v, sizeof(g_bus_desc));
        }
    }
}

const char* arch_name()      { return "ARMv7-A (32 bits)"; }
const char* hw_bus_info()    { return g_bus_desc; }
const char* timer_source()   { return "ARM Generic Timer (CP15 CNTVCT)"; }
const char* boot_mode_name() { return g_fw_mode ? "firmware UEFI" : "nativo"; }
bool        can_write_boot_volume() { return g_fw_mode && fw::can_write(); }
bool        write_boot_file(const char* path, const void* data, size_t size) { return can_write_boot_volume() && fw::write_file(path, data, size); }
bool        delete_boot_file(const char* path) { return can_write_boot_volume() && fw::delete_file(path); }
const char* cpu_features()   { return cpu::features().summary; }

uint64_t read_ticks() {
    uint32_t lo = 0, hi = 0;
    asm volatile("isb\n\tmrrc p15, 1, %0, %1, c14" : "=r"(lo), "=r"(hi) :: "memory"); // CNTVCT
    return (static_cast<uint64_t>(hi) << 32) | lo;
}
uint64_t ticks_per_second() { return g_freq; }
void     cpu_relax()        { asm volatile("yield"); }
bool     has_mouse()        { return g_fw_mode ? fw::has_pointer() : (g_vin.count > 0); }
bool     has_keyboard()     { return g_fw_mode || g_pl011_base != 0 || g_vin.count > 0; }
uint32_t cpu_count()        { return g_cpu_count; }
void     set_keyboard_layout(KbLayout l) { g_layout = l; g_kbd.set_layout(l); }
KbLayout keyboard_layout()  { return g_layout; }

bool fb_blt(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    return g_fw_mode && fw::blt(buf, stride_px, x, y, w, h);
}

void serial_write(const char* str) {
    diaglog::capture(str);   // v2.6: registro de diagnostico (tambem sem porta serial)
    if (!g_pl011_base) return;
    while (str && *str) {
        uint32_t t = 0;
        while ((mmio32(g_pl011_base + UART_FR) & FR_TXFF) && ++t < 100000U) {}
        if (*str == '\n') mmio32(g_pl011_base + UART_DR) = '\r';
        mmio32(g_pl011_base + UART_DR) = static_cast<uint32_t>(static_cast<uint8_t>(*str++));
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
int efi_add_boot_entry(const BootInfo& info, const uint8_t* o, size_t n, bool f) { return efi_rt::add_boot_entry(info, o, n, f); }

void        net_init(const BootInfo& info) { net_native::init(info, g_fw_mode); }
net::Nic*   net_nic() { return net_native::g_nic; }
net::Nic*   net_lan_nic() { return net_native::g_lan; }
const char* net_status() { return net_native::g_status; }
size_t      entropy(uint8_t* out, size_t n) { return virtio_rng::device().read(out, n); }   // [v2.5]

void         audio_init(const BootInfo&) {}
audio::Sink* audio_sink() { return nullptr; }
const char*  audio_status() { return "ARMv7-A: sem hardware de audio nativo"; }

bool        threads_start(const BootInfo&) { return false; }
uint32_t    thread_create(const char*, void (*)(void*), void*, bool) { return 0; }
uint32_t    thread_create_system(const char*, void (*)(void*), void*) { return 0; }
bool        input_thread_start() { return false; }
void        thread_reap() {}
void        idle() { asm volatile("yield"); }
const char* kernel_status() { return "ARMv7-A (AArch32): multitarefa cooperativa"; }
void* usb_bus() { return nullptr; }
int usb_devices(UsbDevRecord*, int) { return 0; }   // xHCI nativo desativado nesta arquitetura
const char* usb_status() { return g_fw_mode ? "modo firmware: USB pelo UEFI" : "ARMv7-A: xHCI nativo desativado"; }
nvme::Bus*  nvme_bus() { return nullptr; }
const char* nvme_status() { return g_fw_mode ? "modo firmware: armazenamento pelo UEFI" : "ARMv7-A: NVMe nativo desativado"; }

// v2.6: sem segunda UART nesta placa (o modem celular exige COM2/USB).
bool modem_port_open() { return false; }
size_t modem_port_read(uint8_t*, size_t) { return 0; }
bool modem_port_write(const uint8_t*, size_t) { return false; }
bool kbd_leds(uint8_t) { return false; }
} // namespace hal

// Builtins de aritmetica para PE32/ARMv7 freestanding (sem libcmt/compiler-rt).
extern "C" {

static void udivmod64_impl(uint64_t num, uint64_t den, uint64_t& q, uint64_t& r) {
    q = 0; r = 0;
    if (!den) return;
    for (int i = 63; i >= 0; --i) {
        r = (r << 1) | ((num >> i) & 1ULL);
        if (r >= den) { r -= den; q |= (1ULL << i); }
    }
}

uint64_t __rt_udiv(uint32_t den, uint32_t num) {
    uint32_t q = 0, r = 0;
    if (den) {
        for (int i = 31; i >= 0; --i) {
            r = (r << 1) | ((num >> i) & 1u);
            if (r >= den) { r -= den; q |= (1u << i); }
        }
    }
    return static_cast<uint64_t>(q) | (static_cast<uint64_t>(r) << 32);
}

uint64_t __rt_sdiv(int32_t den, int32_t num) {
    bool qn = (den < 0) != (num < 0);
    bool rn = num < 0;
    uint32_t ud = den < 0 ? (~static_cast<uint32_t>(den) + 1u) : static_cast<uint32_t>(den);
    uint32_t un = num < 0 ? (~static_cast<uint32_t>(num) + 1u) : static_cast<uint32_t>(num);
    uint64_t res = __rt_udiv(ud, un);
    uint32_t q = static_cast<uint32_t>(res);
    uint32_t r = static_cast<uint32_t>(res >> 32);
    if (qn) q = ~q + 1u;
    if (rn) r = ~r + 1u;
    return static_cast<uint64_t>(q) | (static_cast<uint64_t>(r) << 32);
}

void gira_arm32_udiv64_c(uint64_t den, uint64_t num, uint64_t* out_qr) {
    udivmod64_impl(num, den, out_qr[0], out_qr[1]);
}

void gira_arm32_sdiv64_c(int64_t den, int64_t num, uint64_t* out_qr) {
    bool qn = (den < 0) != (num < 0);
    bool rn = num < 0;
    uint64_t ud = den < 0 ? (~static_cast<uint64_t>(den) + 1ULL) : static_cast<uint64_t>(den);
    uint64_t un = num < 0 ? (~static_cast<uint64_t>(num) + 1ULL) : static_cast<uint64_t>(num);
    uint64_t q = 0, r = 0;
    udivmod64_impl(un, ud, q, r);
    if (qn) q = ~q + 1ULL;
    if (rn) r = ~r + 1ULL;
    out_qr[0] = q; out_qr[1] = r;
}

__attribute__((naked)) void __rt_udiv64() {
    asm volatile(
        "push {r4, lr}\n\t"
        "sub sp, sp, #24\n\t"
        "add r4, sp, #8\n\t"
        "str r4, [sp, #0]\n\t"
        "bl gira_arm32_udiv64_c\n\t"
        "ldrd r0, r1, [sp, #8]\n\t"
        "ldrd r2, r3, [sp, #16]\n\t"
        "add sp, sp, #24\n\t"
        "pop {r4, pc}\n\t");
}

__attribute__((naked)) void __rt_sdiv64() {
    asm volatile(
        "push {r4, lr}\n\t"
        "sub sp, sp, #24\n\t"
        "add r4, sp, #8\n\t"
        "str r4, [sp, #0]\n\t"
        "bl gira_arm32_sdiv64_c\n\t"
        "ldrd r0, r1, [sp, #8]\n\t"
        "ldrd r2, r3, [sp, #16]\n\t"
        "add sp, sp, #24\n\t"
        "pop {r4, pc}\n\t");
}

double __u64tod(uint64_t v) {
    uint32_t hi = static_cast<uint32_t>(v >> 32);
    uint32_t lo = static_cast<uint32_t>(v);
    return static_cast<double>(hi) * 4294967296.0 + static_cast<double>(lo);
}
double __i64tod(int64_t v) {
    if (v < 0) return -__u64tod(~static_cast<uint64_t>(v) + 1ULL);
    return __u64tod(static_cast<uint64_t>(v));
}
float __u64tos(uint64_t v) { return static_cast<float>(__u64tod(v)); }
float __i64tos(int64_t v)  { return static_cast<float>(__i64tod(v)); }

uint64_t __dtou64(double d) {
    if (!(d > 0.0)) return 0;
    if (d >= 18446744073709551616.0) return ~0ULL;
    uint32_t hi = static_cast<uint32_t>(d / 4294967296.0);
    double rem = d - static_cast<double>(hi) * 4294967296.0;
    uint32_t lo = rem > 0.0 ? static_cast<uint32_t>(rem) : 0u;
    return (static_cast<uint64_t>(hi) << 32) | lo;
}
int64_t __dtoi64(double d) {
    if (d < 0.0) return static_cast<int64_t>(~__dtou64(-d) + 1ULL);
    return static_cast<int64_t>(__dtou64(d));
}
uint64_t __stou64(float f) { return __dtou64(static_cast<double>(f)); }
int64_t  __stoi64(float f) { return __dtoi64(static_cast<double>(f)); }

} // extern "C"
#endif


// v2.6: ponto de entrada ARMv7. O AAVMF32 (edk2 ArmVirtQemu ARM) entrega o
// controle com a FPU desligada (CPACR.cp10/cp11 = 0, FPEXC.EN = 0), e o clang
// emite VFP (vpush d8-d9) ja no prologo de efi_main -> "Undefined OpCode
// Exception". Este trampolim liga cp10/cp11 e FPEXC.EN usando so r12 (r0/r1 =
// ImageHandle/SystemTable ficam intactos) e salta para efi_main.
__asm__(
    ".section .text,\"xr\"\n"
    ".globl efi_main_arm32\n"
    ".p2align 2\n"
    ".thumb\n"
    ".thumb_func\n"
    "efi_main_arm32:\n"
    "    mrc p15, 0, r12, c1, c0, 2\n"
    "    orr r12, r12, #0x00F00000\n"
    "    mcr p15, 0, r12, c1, c0, 2\n"
    "    isb\n"
    "    mov r12, #0x40000000\n"
    "    vmsr fpexc, r12\n"
    "    b.w efi_main\n");
