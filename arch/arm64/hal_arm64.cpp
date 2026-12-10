#if defined(__aarch64__)
// GiraOS Elite v1.0 — HAL ARM64: Generic Timer, UART PL011 (ACPI SPCR ou
// Device Tree), virtio-input (teclado/tablet), deteccao ARMv8.x/ARMv9.x e
// "modo firmware" (teclado/mouse USB pelos Boot Services — Raspberry Pi 4/5,
// placas ARM com UEFI/U-Boot).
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
#include "../xhci.hpp"
#include "../nvme.hpp"
#include "../ahci.hpp"
#include "../../kernel/fat32_rw.hpp"
#include "../net_native.hpp"
#include "../../kernel/kthread.hpp"
#include "../../kernel/cache_tune.hpp"  // [INTEGRACAO v2.2] cache::detect() no boot
#include "cache_el1_boot.hpp"          // [FASE 1.1 v2.3] leitura EL1 no boot
#include "../gpu.hpp"  // [INTEGRACAO v2.2] gpu::detect()/enumerate() no boot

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
static char g_boot_cache_report[giraos_arm64_boot::kCacheBootReportBytes]{};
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
void early_traps(const BootInfo& bi);   // kernel_arm64.cpp
void init(const BootInfo& info) {
    g_fw_mode = info.boot_mode == BootMode::FIRMWARE && info.efi_system_table != 0;
    // Modo nativo: mascara IRQ/FIQ/SError/Debug (sem vetores proprios).
    // Modo firmware: o timer e o USB do firmware dependem de IRQs.
    if (!g_fw_mode) asm volatile("msr daifset, #0xf" ::: "memory");
    early_traps(info);   // v1.13: excecao precoce vira panico legivel (ESR/ELR/FAR)
    asm volatile("dsb sy\n\tisb" ::: "memory");
    cpu::detect(false);
    {
        // [INTEGRACAO v2.2] Boot: cache L1/L2/L3 detectada por MRS/CTR +
        // soc::tune() aplicado de uma vez (cache_tune::configure_from_detected).
        // Se a deteccao falhar, o tune cai para os defaults seguros.
        // [cache-l1l2l3, Passo 8 / GAP-14] Ordem invertida: primeiro
        // detecta+aplica o tune (UMA vez), depois gera o relatorio a
        // partir da topologia ja detectada. Antes o relatorio detectava
        // de novo e o configure detectava outra vez.
        uint32_t zva = (info.dczid & 0x10) ? 0u : (4u << (info.dczid & 0xF));
        cache_tune::configure_from_detected(soc::core_class((info.midr >> 24) & 0xFF, (info.midr >> 4) & 0xFFF), false, false, zva);
        giraos_arm64_boot::giraos_cache_arm64_boot(g_boot_cache_report, sizeof(g_boot_cache_report));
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
        // [INTEGRACAO v2.2] Modo firmware: sem acesso PCI direto; a GPU e
        // o framebuffer GOP do firmware (detect com acesso nulo).
        gpu::detect(nullptr, info.fb.base_addr != 0);
        return;
    }
    if (pci::ConfigAccess* pa = pci::system_access(info)) {
        // [INTEGRACAO v2.2] Boot: enumeracao real da GPU por PCI (com
        // fallback GOP quando nao ha GPU PCI). gpu::detect() preenche
        // gpu::info(); a lista completa fica em gpu::enumerate().
        gpu::detect(pa, info.fb.base_addr != 0);
        {
            char gl[160];
            gpu::format_gpu(gl, sizeof gl);
            if (g_boot_cache_report[0]) { serial_write("[GiraOS] "); serial_write(g_boot_cache_report); serial_write("\n"); }
            serial_write("[GiraOS] GPU: ");
            serial_write(gl);
            serial_write("\n");
        }
        if (virtio_rng::device().init(*pa)) serial_write("[GiraOS] virtio-rng: fonte de entropia de hardware ativa\n");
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
        if (int nd = g_usb.register_disks()) {            // v2.5: armazenamento USB (Bulk-Only)
            serial_write("[GiraOS] USB armazenamento: ");
            char t[4] = {static_cast<char>('0' + nd), 0, 0, 0};
            serial_write(t);
            serial_write(nd == 1 ? " disco registrado (usb0)\n" : " discos registrados\n");
        }
        g_nvme.init(*pa);       // v1.3: NVMe nativo (disco PCIe)
        serial_write("[GiraOS] NVMe nativo: ");
        serial_write(g_nvme.desc);
        serial_write("\n");
        for (int i = 0; i < g_nvme.n; ++i) {
            if (!g_nvme.c[i].ready()) continue;
            char nm[16] = "nvme0";
            nm[4] = static_cast<char>('0' + i);
            auto rd_fn = [](void* ctx, uint64_t lba, uint32_t cnt, void* buf) -> bool {
                return static_cast<nvme::Controller*>(ctx)->read(lba, cnt, buf);
            };
            auto wr_fn = [](void* ctx, uint64_t lba, uint32_t cnt, const void* buf) -> bool {
                return static_cast<nvme::Controller*>(ctx)->write(lba, cnt, buf);
            };
            auto fl_fn = [](void* ctx) -> bool { return static_cast<nvme::Controller*>(ctx)->flush();
            };
            block::manager().register_device(
                nm, g_nvme.c[i].model, g_nvme.c[i].serial, block::BusType::NVME,
                g_nvme.c[i].lba_bytes ? g_nvme.c[i].lba_bytes : 512,
                g_nvme.c[i].blocks, false, false, false,
                &g_nvme.c[i], rd_fn, wr_fn, fl_fn);
        }
        ahci::bus().init(*pa, false, 0);
        serial_write("[GiraOS] AHCI/SATA nativo: ");
        serial_write(ahci::bus().desc);
        serial_write("\n");
        fat32::BootPartId bid{};
        bid.sig_type = info.boot_part_sig_type;
        memcpy(bid.sig, info.boot_part_sig, 16);
        bid.start_lba = info.boot_part_start;
        bid.size_sectors = info.boot_part_size;
        if (fat32::auto_mount_native_boot(bid)) {
            serial_write("[GiraOS] Persistencia nativa FAT32 R/W: ativa (ESP de boot)\n");
        } else if (block::manager().boot_device()) {
            serial_write("[GiraOS] Disco de boot identificado e protegido (volume nao FAT32: persistencia pelo firmware)\n");
        } else if (bid.sig_type) {
            serial_write("[GiraOS] Persistencia nativa: particao de boot nao encontrada entre os discos nativos\n");
        }
        if (info.data_part_valid && fat32::auto_mount_native_data(info.data_part_sig)) {
            serial_write("[GiraOS] /disco nativo: particao GiraOS Data montada\n");
        }
        if (g_usb.n) kstd::strcat_safe(g_bus_desc, " + USB xHCI", sizeof(g_bus_desc));
    }
}

const char* boot_mode_name()  { return g_fw_mode ? "firmware UEFI" : "nativo"; }
void* usb_bus() { return g_usb.n ? &g_usb : nullptr; }
int usb_devices(UsbDevRecord* out, int cap) {
    int k = 0;
    for (int c = 0; c < g_usb.n; ++c) {
        const xhci::Controller& x = g_usb.c[c];
        for (int i = 0; i < x.n_usb_info; ++i) {
            const auto& u = x.usb_info[i];
            int nif = u.nif ? u.nif : 1;
            for (int f = 0; f < nif && k < cap; ++f) {
                UsbDevRecord& r = out[k++];
                r.vid = u.vid; r.pid = u.pid; r.dev_class = u.cls; r.dev_sub = u.sub; r.dev_proto = u.proto;
                r.if_class = u.nif ? u.ifc[f][0] : 0; r.if_sub = u.nif ? u.ifc[f][1] : 0; r.if_proto = u.nif ? u.ifc[f][2] : 0;
                r.if_num = static_cast<uint8_t>(f); r.reserved = 0;
            }
        }
    }
    return k;
}

const char* usb_status() {
    static char buf[320];
    if (g_fw_mode) return "modo firmware: o USB e do driver do UEFI";
    g_usb.status(buf, sizeof(buf));
    return buf;
}
nvme::Bus* nvme_bus() { return (!g_fw_mode && g_nvme.n) ? &g_nvme : nullptr; }
const char* nvme_status() { return g_fw_mode ? "modo firmware: o disco NVMe e do driver do UEFI" : g_nvme.desc; }
bool can_write_boot_volume()  { return (g_fw_mode && fw::can_write()) || (!g_fw_mode && fat32::native_boot_ready()); }
bool write_boot_file(const char* path, const void* data, size_t size) {
    if (g_fw_mode) return fw::can_write() && fw::write_file(path, data, size);
    return fat32::native_boot_write(path, data, size);
}
bool delete_boot_file(const char* path) {
    if (g_fw_mode) return fw::can_write() && fw::delete_file(path);
    return fat32::native_boot_delete(path);
}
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

const char* arm64_cache_report() { return g_boot_cache_report; }
void serial_write(const char* str) {
    diaglog::capture(str);   // v2.6: registro de diagnostico (tambem sem porta serial)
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

void reboot(const BootInfo& info)   { block::manager().flush_all(); efi_rt::reset(info, EfiResetCold); }
void shutdown(const BootInfo& info) { block::manager().flush_all(); efi_rt::reset(info, EfiResetShutdown); }
bool save_settings(const BootInfo& info, const PersistedSettings& s) { return efi_rt::save_settings(info, s); }
int efi_add_boot_entry(const BootInfo& info, const uint8_t* o, size_t n, bool f) { return efi_rt::add_boot_entry(info, o, n, f); }

void      net_init(const BootInfo& info) { net_native::init(info, g_fw_mode); }
net::Nic* net_nic() { return net_native::g_nic; }
net::Nic*   net_lan_nic() { return net_native::g_lan; }
const char* net_status() { return net_native::g_status; }
size_t entropy(uint8_t* out, size_t n) {
    if (!cpu::features().rndr) return virtio_rng::device().read(out, n);   // [v2.5] virtio-rng
    size_t got = 0;
    while (got < n) {
        uint64_t v = 0, ok = 0;
        for (int tries = 0; tries < 16 && !ok; ++tries)
            asm volatile("mrs %0, s3_3_c2_c4_0\n\tcset %1, ne" : "=r"(v), "=r"(ok) :: "cc");   // RNDR: Z=1 = falhou
        if (!ok) return got + virtio_rng::device().read(out + got, n - got);
        for (int i = 0; i < 8 && got < n; ++i) out[got++] = static_cast<uint8_t>(v >> (8 * i));
    }
    return got;
}

// v2.6: sem segunda UART nesta placa (o modem celular exige COM2/USB).
bool modem_port_open() { return false; }
size_t modem_port_read(uint8_t*, size_t) { return 0; }
bool modem_port_write(const uint8_t*, size_t) { return false; }
bool kbd_leds(uint8_t) { return false; }
} // namespace hal
#endif

