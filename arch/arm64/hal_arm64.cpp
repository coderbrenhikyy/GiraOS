#if defined(__aarch64__)
// GiraOS Elite v1.0 — HAL ARM64: Generic Timer, UART PL011 (ACPI SPCR ou
// Device Tree), virtio-input (teclado/tablet), deteccao ARMv8.x/ARMv9.x e
// "modo firmware" (teclado/mouse USB pelos Boot Services — Raspberry Pi 4/5,
// placas ARM com UEFI/U-Boot).
#include "../hal.hpp"
#include "../acpi.hpp"
#include "../cpu.hpp"
#include "../soc.hpp"
#include "../efi_runtime.hpp"
#include "../efi_fw.hpp"
#include "../serial_decoder.hpp"
#include "../virtio_input.hpp"
#include "../xhci.hpp"
#include "../nvme.hpp"
#include "../net_native.hpp"
#include "../../kernel/kthread.hpp"

namespace {
constexpr uint32_t UART_DR = 0x00;
constexpr uint32_t UART_FR = 0x18;
constexpr uint32_t FR_RXFE = 1u << 4;
constexpr uint32_t FR_TXFF = 1u << 5;

constinit uintptr_t     g_pl011_base  = 0;
constinit char          g_bus_desc[128] = "Sem UART detectada";
constinit bool          g_fw_mode     = false;
constinit Ps2KeyboardDecoder   g_kbd{};
constinit virtio_input::Driver g_vin{};
constinit xhci::Bus           g_usb{};
constinit nvme::Bus           g_nvme{};
constinit uint32_t      g_cpu_count   = 0;
constinit uint64_t      g_freq        = 0;
constinit EventQueue    g_events{};
constinit SerialDecoder g_serial{};
constinit KbLayout      g_layout      = KbLayout::ABNT2;   // pedido da interface; quem le a entrada aplica
// v1.3: com o nucleo preemptivo a entrada e lida pela thread "Entrada" a cada
// 2 ms (ver hal_x86.cpp: teclas se perdiam quando um quadro da interface demorava).
constinit bool          g_input_thread = false;

inline volatile uint32_t& mmio32(uintptr_t addr) { return *reinterpret_cast<volatile uint32_t*>(addr); }

uint32_t be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

bool list_contains(const char* data, uint32_t len, const char* needle) {
    // Propriedade "compatible" e uma lista de strings terminadas em NUL.
    uint32_t i = 0;
    while (i < len) {
        const char* s = data + i;
        uint32_t slen = 0;
        while (i + slen < len && s[slen]) ++slen;
        if (kstd::strlen(needle) <= slen) {
            for (uint32_t k = 0; k + kstd::strlen(needle) <= slen; ++k) {
                if (memcmp(s + k, needle, kstd::strlen(needle)) == 0) return true;
            }
        }
        i += slen + 1;
    }
    return false;
}

bool prop_is(const char* name, const char* want) { return kstd::streq(name, want); }

// Parser FDT: procura no "arm,pl011" habilitado e le "reg" respeitando o
// #address-cells do no pai (v0.3 assumia sempre 2 celulas e ignorava "status").
// Limitacao: nao traduz "ranges" (enderecos de barramento, ex.: Raspberry Pi).
uintptr_t detect_pl011_from_dtb(uint64_t dtb_addr) {
    if (dtb_addr == 0 || (dtb_addr & 0x3) != 0) return 0;
    const auto* hdr = reinterpret_cast<const uint8_t*>(dtb_addr);
    if (be32(hdr) != 0xD00DFEEDU) return 0;

    uint32_t totalsize   = be32(hdr + 4);
    uint32_t off_struct  = be32(hdr + 8);
    uint32_t off_strings = be32(hdr + 12);
    uint32_t size_strings = be32(hdr + 32);
    if (totalsize < 40 || totalsize > (64u << 20) || off_struct >= totalsize || off_strings >= totalsize) return 0;

    const uint8_t* sb = hdr + off_struct;
    const char*    strs = reinterpret_cast<const char*>(hdr + off_strings);
    uint32_t max_off = totalsize - off_struct;

    constexpr int MAX_DEPTH = 16;
    uint32_t addr_cells[MAX_DEPTH + 1];
    addr_cells[0] = 2;
    int depth = 0;
    bool is_pl011 = false, disabled = false;
    uint64_t reg = 0;

    uint32_t pos = 0;
    while (pos + 4 <= max_off) {
        uint32_t token = be32(sb + pos);
        pos += 4;
        if (token == 1) { // BEGIN_NODE
            while (pos < max_off && sb[pos] != 0) ++pos;
            pos = (pos + 4) & ~3U;
            if (depth < MAX_DEPTH) { ++depth; addr_cells[depth] = 2; }
            is_pl011 = false; disabled = false; reg = 0;
        } else if (token == 2) { // END_NODE
            if (is_pl011 && !disabled && reg != 0) return static_cast<uintptr_t>(reg);
            is_pl011 = false; disabled = false; reg = 0;
            if (depth > 0) --depth;
        } else if (token == 3) { // PROP
            if (pos + 8 > max_off) break;
            uint32_t len = be32(sb + pos);
            uint32_t nameoff = be32(sb + pos + 4);
            pos += 8;
            if (len > max_off || pos + len > max_off) break;
            const char* name = (nameoff < size_strings) ? strs + nameoff : "";
            const uint8_t* val = sb + pos;
            const char* cval = reinterpret_cast<const char*>(val);
            if (prop_is(name, "compatible") && list_contains(cval, len, "pl011")) is_pl011 = true;
            else if (prop_is(name, "status") && len >= 4 && memcmp(cval, "okay", 4) != 0 && memcmp(cval, "ok", 2) != 0) disabled = true;
            else if (prop_is(name, "#address-cells") && len == 4 && depth < MAX_DEPTH) addr_cells[depth] = be32(val);
            else if (prop_is(name, "reg") && depth >= 1) {
                uint32_t cells = addr_cells[depth - 1];
                if (cells == 1 && len >= 4) reg = be32(val);
                else if (cells == 2 && len >= 8) reg = (static_cast<uint64_t>(be32(val)) << 32) | be32(val + 4);
            }
            pos = (pos + len + 3) & ~3U;
        } else if (token == 4) {
            continue;
        } else {
            break; // END ou token invalido
        }
    }
    return 0;
}

void drain_uart() {
    KbLayout want;
    __atomic_load(&g_layout, &want, __ATOMIC_ACQUIRE);
    if (g_kbd.layout() != want) g_kbd.set_layout(want);
    uint64_t now = hal::read_ticks();
    if (g_fw_mode) { fw::poll(g_events, g_kbd, now, g_freq); return; }
    if (g_vin.count) g_vin.poll(g_kbd, g_events);
    if (g_usb.n) g_usb.poll(g_events, g_kbd, g_freq ? now / (g_freq / 1000 ? g_freq / 1000 : 1) : 0);
    if (g_pl011_base == 0) return;
    for (int i = 0; i < 32 && (mmio32(g_pl011_base + UART_FR) & FR_RXFE) == 0; ++i) {
        g_serial.feed(static_cast<uint8_t>(mmio32(g_pl011_base + UART_DR) & 0xFF), now, g_events);
    }
    g_serial.flush(now, g_freq, g_events);
}

void input_thread_main(void*) {
    const uint64_t step = g_freq / 500 ? g_freq / 500 : 1;   // 2 ms
    for (;;) {
        drain_uart();
        kt::sleep_until(hal::read_ticks() + step);
    }
}
} // namespace

namespace hal {
void init(const BootInfo& info) {
    g_fw_mode = info.boot_mode == BootMode::FIRMWARE && info.efi_system_table != 0;
    // Modo nativo: mascara IRQ/FIQ/SError/Debug (sem vetores proprios).
    // Modo firmware: o timer e o USB do firmware dependem de IRQs.
    if (!g_fw_mode) asm volatile("msr daifset, #0xf" ::: "memory");
    asm volatile("dsb sy\n\tisb" ::: "memory");
    cpu::detect(false);
    {
        uint32_t zva = (info.dczid & 0x10) ? 0u : (4u << (info.dczid & 0xF));
        soc::configure(soc::core_class((info.midr >> 24) & 0xFF, (info.midr >> 4) & 0xFFF), false, false, zva);
    }
    uint64_t frq = 0;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(frq));
    g_freq = frq ? frq : 62500000ULL;

    // 1. ACPI SPCR — AAVMF/QEMU virt expoe ACPI e esconde o DTB por padrao,
    //    o que deixava a v0.3 sem UART (e sem teclado) no comando de exemplo.
    acpi::SpcrInfo sp = acpi::spcr(info.acpi_rsdp);
    if (sp.base != 0 && sp.address_space == 0 &&
        (sp.interface_type == 0x03 || sp.interface_type == 0x0D || sp.interface_type == 0x0E)) {
        g_pl011_base = static_cast<uintptr_t>(sp.base);
        kstd::strcpy_safe(g_bus_desc, "PL011 via ACPI SPCR @", sizeof(g_bus_desc));
    }
    // 2. Device Tree.
    if (g_pl011_base == 0) {
        g_pl011_base = detect_pl011_from_dtb(info.dtb_addr);
        if (g_pl011_base) kstd::strcpy_safe(g_bus_desc, "PL011 via Device Tree @", sizeof(g_bus_desc));
    }
    // 3. Sem nenhuma tabela: assume a maquina QEMU virt.
    if (g_pl011_base == 0 && info.dtb_addr == 0 && info.acpi_rsdp == 0) {
        g_pl011_base = 0x09000000ULL;
        kstd::strcpy_safe(g_bus_desc, "PL011 QEMU virt @", sizeof(g_bus_desc));
    }
    if (g_pl011_base) {
        char hex[20];
        kstd::u64_to_hex(g_pl011_base, hex);
        kstd::strcat_safe(g_bus_desc, hex, sizeof(g_bus_desc));
    }

    g_cpu_count = acpi::madt_cpu_count(info.acpi_rsdp);
    if (info.settings_loaded) g_layout = info.saved_settings.kb_layout == 1 ? KbLayout::US : KbLayout::ABNT2;
    g_kbd.set_layout(g_layout);

    if (g_fw_mode) {
        fw::init(info);
        char tmp[128];
        kstd::strcpy_safe(tmp, fw::describe(), sizeof(tmp));
        if (g_pl011_base) { kstd::strcat_safe(tmp, " + ", sizeof(tmp)); kstd::strcat_safe(tmp, g_bus_desc, sizeof(tmp)); }
        kstd::strcpy_safe(g_bus_desc, tmp, sizeof(g_bus_desc));
        if (fw::diagnostic()[0]) { serial_write("[GiraOS] HID USB: "); serial_write(fw::diagnostic()); serial_write("\n"); }
        return;
    }
    if (pci::ConfigAccess* pa = pci::system_access(info)) {
        if (g_vin.init(*pa)) {
            char v[64];
            g_vin.describe(v, sizeof(v));
            char tmp[128];
            kstd::strcpy_safe(tmp, v, sizeof(tmp));
            kstd::strcat_safe(tmp, " + ", sizeof(tmp));
            kstd::strcat_safe(tmp, g_bus_desc, sizeof(tmp));
            kstd::strcpy_safe(g_bus_desc, tmp, sizeof(g_bus_desc));
        }
        g_usb.init(*pa);        // v1.3: xHCI nativo (teclado/mouse/tablet/toque/controle USB)
        serial_write("[GiraOS] xHCI nativo: ");
        serial_write(g_usb.desc);
        serial_write("\n");
        g_nvme.init(*pa);       // v1.3: NVMe nativo (disco PCIe)
        serial_write("[GiraOS] NVMe nativo: ");
        serial_write(g_nvme.desc);
        serial_write("\n");
        if (g_usb.n) kstd::strcat_safe(g_bus_desc, " + USB xHCI", sizeof(g_bus_desc));
    }
}

const char* boot_mode_name()  { return g_fw_mode ? "firmware UEFI" : "nativo"; }
const char* usb_status() {
    static char buf[320];
    if (g_fw_mode) return "modo firmware: o USB e do driver do UEFI";
    g_usb.status(buf, sizeof(buf));
    return buf;
}
nvme::Bus* nvme_bus() { return (!g_fw_mode && g_nvme.n) ? &g_nvme : nullptr; }
const char* nvme_status() { return g_fw_mode ? "modo firmware: o disco NVMe e do driver do UEFI" : g_nvme.desc; }
bool can_write_boot_volume()  { return g_fw_mode && fw::can_write(); }
bool write_boot_file(const char* path, const void* data, size_t size) { return can_write_boot_volume() && fw::write_file(path, data, size); }
bool delete_boot_file(const char* path) { return can_write_boot_volume() && fw::delete_file(path); }
const char* cpu_features()    { return cpu::features().summary; }

// v1.3: threads_start/thread_create/thread_reap/idle/kernel_status ficam em
// arch/arm64/kernel_arm64.cpp (GIC, timer virtual, troca de contexto e PSCI).

const char* arch_name()    { return "ARM64 (AArch64)"; }
const char* hw_bus_info()  { return g_bus_desc; }
const char* timer_source() { return "Generic Timer (CNTFRQ_EL0)"; }

uint64_t read_ticks() {
    uint64_t cnt = 0;
    asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(cnt) :: "memory");
    return cnt;
}

uint64_t ticks_per_second() { return g_freq; }
void     cpu_relax()        { asm volatile("yield"); }
bool     has_mouse()        { return g_fw_mode ? fw::has_pointer() : (g_vin.count > 0 || g_usb.count(&xhci::Controller::mice) + g_usb.count(&xhci::Controller::tablets) + g_usb.count(&xhci::Controller::touches) + g_usb.count(&xhci::Controller::pads) > 0); }
bool     has_keyboard()     { return g_fw_mode || g_pl011_base != 0 || g_vin.count > 0 || g_usb.count(&xhci::Controller::keyboards) > 0; }
uint32_t cpu_count()        { return g_cpu_count; }
void     set_keyboard_layout(KbLayout l) {                  // serial envia UTF-8 pronto
    __atomic_store(&g_layout, &l, __ATOMIC_RELEASE);
    if (!g_input_thread) g_kbd.set_layout(l);
}
KbLayout keyboard_layout()  { KbLayout l; __atomic_load(&g_layout, &l, __ATOMIC_ACQUIRE); return l; }

bool input_thread_start() {
    if (g_fw_mode || !kt::available() || g_input_thread) return g_input_thread;
    g_input_thread = true;
    if (!thread_create_system("Entrada", input_thread_main, nullptr)) { g_input_thread = false; return false; }
    return true;
}

bool fb_blt(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    return g_fw_mode && fw::blt(buf, stride_px, x, y, w, h);
}

void serial_write(const char* str) {
    if (g_pl011_base == 0) return;
    while (str && *str) {
        uint32_t timeout = 0;
        while ((mmio32(g_pl011_base + UART_FR) & FR_TXFF) && ++timeout < 100000U) {}
        if (*str == '\n') mmio32(g_pl011_base + UART_DR) = '\r';
        mmio32(g_pl011_base + UART_DR) = static_cast<uint32_t>(static_cast<uint8_t>(*str++));
    }
}

InputEvent poll_input() {
    InputEvent e;
    if (g_events.pop(e)) return e;
    if (g_input_thread) return {};
    drain_uart();
    if (g_events.pop(e)) return e;
    return {};
}

void reboot(const BootInfo& info)   { efi_rt::reset(info, EfiResetCold); }
void shutdown(const BootInfo& info) { efi_rt::reset(info, EfiResetShutdown); }
bool save_settings(const BootInfo& info, const PersistedSettings& s) { return efi_rt::save_settings(info, s); }

void      net_init(const BootInfo& info) { net_native::init(info, g_fw_mode); }
net::Nic* net_nic() { return net_native::g_nic; }
const char* net_status() { return net_native::g_status; }
size_t entropy(uint8_t* out, size_t n) {
    if (!cpu::features().rndr) return 0;
    size_t got = 0;
    while (got < n) {
        uint64_t v = 0, ok = 0;
        for (int tries = 0; tries < 16 && !ok; ++tries)
            asm volatile("mrs %0, s3_3_c2_c4_0\n\tcset %1, ne" : "=r"(v), "=r"(ok) :: "cc");   // RNDR: Z=1 = falhou
        if (!ok) return got;
        for (int i = 0; i < 8 && got < n; ++i) out[got++] = static_cast<uint8_t>(v >> (8 * i));
    }
    return got;
}
} // namespace hal
#endif
