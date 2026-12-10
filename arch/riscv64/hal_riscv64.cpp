#if defined(__riscv) && (__riscv_xlen == 64)
// GiraOS Elite v1.4 — HAL RISC-V 64 (RV64GC):
//   * Contador monotono via CSR rdtime (tipicamente 10 MHz no QEMU virt);
//   * UART NS16550A (ACPI SPCR ou 0x10000000 padrao QEMU virt);
//   * Modo firmware UEFI (EDK2 RISCV_VIRT: entrada, rede SNP, disco e GOP.Blt)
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
#include "../net_native.hpp"
#include "../../kernel/system.hpp"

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

// ---------------------------------------------------------------------------
// [v2.5] Boot direto pelo OpenSBI (QEMU virt / placas com SBI): o ELF comeca em
// _start (0x80200000) com a0 = hartid e a1 = DTB. Aqui nao ha UEFI: montamos o
// BootInfo a partir do DTB (memoria) e ligamos o video pelo ramfb do QEMU
// (fw_cfg "etc/ramfb"). Entrada: UART NS16550A (teclado pelo terminal serial).
// ---------------------------------------------------------------------------
extern "C" char __kernel_end[];
extern "C" void kernel_main(BootInfo* boot_info);

namespace rvboot {
constinit BootInfo g_bi{};

inline uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
inline uint64_t be64(const uint8_t* p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }

// Le o primeiro no /memory@... do DTB (#address-cells = #size-cells = 2 no virt).
bool fdt_memory(uintptr_t dtb, uint64_t& base, uint64_t& size) {
    const uint8_t* h = reinterpret_cast<const uint8_t*>(dtb);
    if (!dtb || be32(h) != 0xD00DFEEDu) return false;
    uint32_t total = be32(h + 4), off_struct = be32(h + 8), off_str = be32(h + 12);
    if (total > (16u << 20)) return false;
    const uint8_t* p = h + off_struct;
    const uint8_t* end = h + total;
    int depth = 0;
    bool in_mem = false;
    while (p + 4 <= end) {
        uint32_t tok = be32(p); p += 4;
        if (tok == 1) {                                      // BEGIN_NODE
            const char* name = reinterpret_cast<const char*>(p);
            size_t n = 0; while (p + n < end && p[n]) ++n;
            ++depth;
            if (depth == 2) in_mem = n >= 6 && kstd::starts_with(name, "memory");
            p += (n + 4) & ~size_t(3);
        } else if (tok == 2) {                               // END_NODE
            if (depth == 2) in_mem = false;
            --depth;
        } else if (tok == 3) {                               // PROP
            uint32_t len = be32(p), nameoff = be32(p + 4); p += 8;
            const char* pn = reinterpret_cast<const char*>(h + off_str + nameoff);
            if (in_mem && kstd::streq(pn, "reg") && len >= 16) { base = be64(p); size = be64(p + 8); return size != 0; }
            p += (len + 3) & ~uint32_t(3);
        } else if (tok == 4) {                               // NOP
        } else break;                                        // END (9) ou corrompido
    }
    return false;
}

// fw_cfg MMIO do QEMU virt (RISC-V): dados +0, seletor +8, DMA +16 (big-endian).
constexpr uintptr_t FWCFG = 0x10100000ULL;
struct [[gnu::packed]] FwDma { uint32_t control, length; uint64_t address; };
struct [[gnu::packed]] RamFbCfg { uint64_t addr; uint32_t fourcc, flags, width, height, stride; };
inline uint32_t bswap32(uint32_t v) { return __builtin_bswap32(v); }
inline uint64_t bswap64(uint64_t v) { return __builtin_bswap64(v); }

bool fwcfg_dma(uint32_t control, void* buf, uint32_t len) {
    alignas(16) static FwDma d;
    d.control = bswap32(control);
    d.length = bswap32(len);
    d.address = bswap64(reinterpret_cast<uintptr_t>(buf));
    asm volatile("fence rw, rw" ::: "memory");
    uint64_t a = bswap64(reinterpret_cast<uintptr_t>(&d));
    *reinterpret_cast<volatile uint64_t*>(FWCFG + 16) = a;
    for (int i = 0; i < 10000000; ++i) {
        asm volatile("fence rw, rw" ::: "memory");
        uint32_t c = bswap32(*reinterpret_cast<volatile uint32_t*>(&d.control));
        if ((c & ~1u) == 0) return (c & 1u) == 0;
    }
    return false;
}

bool ramfb_setup(uint64_t fb, uint32_t w, uint32_t h) {
    // "QEMU" na chave 0 confirma o fw_cfg
    *reinterpret_cast<volatile uint16_t*>(FWCFG + 8) = __builtin_bswap16(0);
    char sig[4];
    for (char& c : sig) c = static_cast<char>(*reinterpret_cast<volatile uint8_t*>(FWCFG));
    if (sig[0] != 'Q' || sig[1] != 'E' || sig[2] != 'M' || sig[3] != 'U') return false;
    // diretorio de arquivos (chave 0x19): contagem BE32 + entradas de 64 bytes
    *reinterpret_cast<volatile uint16_t*>(FWCFG + 8) = __builtin_bswap16(0x19);
    uint8_t cnt[4];
    for (uint8_t& b : cnt) b = *reinterpret_cast<volatile uint8_t*>(FWCFG);
    uint32_t n = be32(cnt);
    uint16_t sel = 0;
    for (uint32_t i = 0; i < n && i < 256; ++i) {
        uint8_t e[64];
        for (uint8_t& b : e) b = *reinterpret_cast<volatile uint8_t*>(FWCFG);
        if (kstd::streq(reinterpret_cast<const char*>(e + 8), "etc/ramfb")) { sel = static_cast<uint16_t>((e[4] << 8) | e[5]); break; }
    }
    if (!sel) return false;
    alignas(16) static RamFbCfg cfg;
    cfg.addr = bswap64(fb);
    cfg.fourcc = bswap32(0x34325258u);                       // 'XR24' = XRGB8888 (memoria: B,G,R,X)
    cfg.flags = 0;
    cfg.width = bswap32(w);
    cfg.height = bswap32(h);
    cfg.stride = bswap32(w * 4);
    return fwcfg_dma((uint32_t(sel) << 16) | 0x08u | 0x10u, &cfg, sizeof(cfg));   // SELECT | WRITE
}

extern "C" [[gnu::used, gnu::no_stack_protector]] void rv_sbi_main(uint64_t hartid, uint64_t dtb) {
    (void)hartid;
    BootInfo& bi = g_bi;
    bi.magic = 0x474952414F53454CULL;
    bi.arch = CpuArch::RISCV64;
    bi.boot_mode = BootMode::NATIVE;
    kstd::strcpy_safe(bi.firmware_vendor, "OpenSBI (sem UEFI)", sizeof(bi.firmware_vendor));
    kstd::strcpy_safe(bi.cpu_vendor, "RISC-V", sizeof(bi.cpu_vendor));
    bi.dtb_addr = dtb;
    bi.kernel_image_base = 0x80200000ULL;
    bi.kernel_image_size = reinterpret_cast<uintptr_t>(__kernel_end) - 0x80200000ULL;
    uint64_t mbase = 0x80000000ULL, msize = 512ULL << 20;
    fdt_memory(dtb, mbase, msize);
    uint64_t mend = mbase + msize;
    // framebuffer no topo da RAM (abaixo do DTB, que o OpenSBI poe perto do fim)
    constexpr uint32_t W = 1280, H = 800;
    uint64_t fbsz = uint64_t(W) * H * 4;
    uint64_t top = (dtb && dtb > mbase && dtb < mend) ? (dtb & ~0xFFFFFULL) : mend;
    uint64_t fb = (top - fbsz) & ~0xFFFFFULL;
    if (ramfb_setup(fb, W, H)) {
        bi.fb.base_addr = fb;
        bi.fb.size_bytes = fbsz;
        bi.fb.width = W; bi.fb.height = H; bi.fb.pixels_per_scanline = W;
        bi.fb.pixel_order = PixelOrder::BGRX;
        bi.gop_mode_count = 1;
        top = fb;
    }
    {   // RTC Goldfish da placa virt (0x101000): nanossegundos desde 1970
        volatile uint32_t* rtc = reinterpret_cast<volatile uint32_t*>(0x101000ULL);
        uint64_t lo = rtc[0]; uint64_t hi = rtc[1];
        int64_t t = static_cast<int64_t>(((hi << 32) | lo) / 1000000000ULL);
        if (t > 1600000000LL) {
            wallclock::DateTime d = wallclock::from_epoch(t);
            bi.boot_time = {static_cast<uint16_t>(d.year), static_cast<uint8_t>(d.month), static_cast<uint8_t>(d.day),
                            static_cast<uint8_t>(d.hour), static_cast<uint8_t>(d.minute), static_cast<uint8_t>(d.second), 1, 0};
        }
    }
    uint64_t start = 0x80200000ULL;
    bi.regions[0] = {start, (top - start) / 4096, 7, 1};    // EfiConventionalMemory
    bi.region_count = 1;
    bi.total_ram_bytes = msize;
    bi.usable_ram_bytes = top - start;
    uint64_t sp; asm volatile("mv %0, sp" : "=r"(sp));
    bi.boot_stack_ptr = sp;
    kernel_main(&bi);
    while (true) asm volatile("wfi");
}
} // namespace rvboot

// Ponto de entrada do ELF (OpenSBI salta aqui em S-mode).
asm(R"(
    .section .text.boot, "ax"
    .global _start
_start:
    .option push
    .option norelax
    la   gp, __global_pointer$
    .option pop
    la   sp, __stack_top
    la   t0, __bss_start
    la   t1, __bss_end
1:  bgeu t0, t1, 2f
    sd   zero, 0(t0)
    addi t0, t0, 8
    j    1b
2:  call rv_sbi_main
3:  wfi
    j    3b
    .text
)");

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
    diaglog::capture(str);   // v2.6: registro de diagnostico (tambem sem porta serial)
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
int efi_add_boot_entry(const BootInfo& info, const uint8_t* o, size_t n, bool f) { return efi_rt::add_boot_entry(info, o, n, f); }

void        net_init(const BootInfo& info) { net_native::init(info, g_fw_mode); }
net::Nic*   net_nic() { return net_native::g_nic; }
net::Nic*   net_lan_nic() { return net_native::g_lan; }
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
void* usb_bus() { return nullptr; }
int usb_devices(UsbDevRecord*, int) { return 0; }   // xHCI nativo desativado nesta arquitetura
const char* usb_status() { return g_fw_mode ? "modo firmware: USB pelo UEFI" : "RISC-V 64: xHCI nativo desativado"; }
nvme::Bus*  nvme_bus() { return nullptr; }
const char* nvme_status() { return g_fw_mode ? "modo firmware: armazenamento pelo UEFI" : "RISC-V 64: NVMe nativo desativado"; }

// v2.6: sem segunda UART nesta placa (o modem celular exige COM2/USB).
bool modem_port_open() { return false; }
size_t modem_port_read(uint8_t*, size_t) { return 0; }
bool modem_port_write(const uint8_t*, size_t) { return false; }
bool kbd_leds(uint8_t) { return false; }
} // namespace hal
#endif

