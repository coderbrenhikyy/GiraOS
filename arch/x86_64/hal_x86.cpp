#if defined(__x86_64__)
// GiraOS Elite v1.0 — HAL x86_64: TSC calibrado, PS/2 8042 (teclado+mouse),
// virtio-input, UART COM1 com decodificador ANSI, ACPI MADT, reset via
// UEFI/8042 e "modo firmware" (entrada USB pelos Boot Services).
#include "../../kernel/diaglog.hpp"
#include "../hal.hpp"
#include "../acpi.hpp"
#include "../acpi_ec.hpp"
#include "../cpu.hpp"
#include "../soc.hpp"
#include "../efi_runtime.hpp"
#include "../efi_fw.hpp"
#include "../ps2_keyboard.hpp"
#include "../ps2_mouse.hpp"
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
#include "../gpu.hpp"  // [INTEGRACAO v2.2] gpu::detect()/enumerate() no boot
#include "../intel_hd5500.hpp"       // [GPU-HD5500] BroadwellGpu (driver nativo HD 5500)
#include "../intel_hd5500_boot.hpp"  // [GPU-HD5500] bring-up nativo com fallback GOP
#include "../inspiron5558_backlight_hotkeys.hpp"  // [GPU-HD5500] backlight PWM (mesma base MMIO)
#include "../pci_access.hpp"         // [GPU-HD5500] pci::system_access()
#include "../qca9565_native.hpp"     // [v4.7] Wi-Fi nativo do Dell 5558 (QCA9565)

namespace {
constexpr uint16_t COM1 = 0x3F8;

inline void outb(uint16_t port, uint8_t val) { asm volatile("outb %0, %1" : : "a"(val), "Nd"(port)); }
inline void outw(uint16_t port, uint16_t val) { asm volatile("outw %0, %1" : : "a"(val), "Nd"(port)); }
inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

inline uint64_t rdtsc_ordered() {
    uint32_t lo, hi;
    asm volatile("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

constinit uint64_t           g_tsc_freq     = 2400000000ULL;
constinit const char*        g_timer_src    = "padrao 2.4 GHz";
constinit bool               g_has_i8042    = false;
constinit bool               g_has_mouse    = false;
constinit bool               g_has_serial   = false;
constinit uint32_t           g_cpu_count    = 0;
constinit EventQueue         g_events{};
constinit Ps2KeyboardDecoder g_kbd{};
constinit xhci::Bus           g_usb{};
constinit nvme::Bus           g_nvme{};
constinit Ps2MouseDecoder    g_mouse{};
constinit SerialDecoder      g_serial{};
constinit char               g_bus_desc[96] = "";
constinit bool               g_fw_mode      = false;
constinit virtio_input::Driver g_vin{};
// v1.3: com o nucleo preemptivo a entrada e lida pela thread "Entrada" (a cada
// 2 ms) e nao mais pelo laco da interface. Achado no video de demonstracao: com
// um quadro longo (Pipo + menu Iniciar desfocado no QEMU sem KVM) o 8042 so era
// lido a cada quadro, a fila do controlador transbordava e teclas sumiam
// ("navegador" chegou como "navegadr" e a busca nao achou nada).
constinit bool               g_input_thread = false;
// Layout pedido pela interface; quem le a entrada aplica (o decodificador e da thread de entrada).
constinit uint8_t            g_layout_want  = static_cast<uint8_t>(KbLayout::ABNT2);

bool wait_i8042_write() {
    for (int i = 0; i < 100000; ++i) {
        uint8_t st = inb(0x64);
        if (st == 0xFF) return false;
        if ((st & 0x02) == 0) return true;
        asm volatile("pause");
    }
    return false;
}

bool wait_i8042_read() {
    for (int i = 0; i < 100000; ++i) {
        uint8_t st = inb(0x64);
        if (st == 0xFF) return false;
        if (st & 0x01) return true;
        asm volatile("pause");
    }
    return false;
}

void i8042_cmd(uint8_t cmd) { if (wait_i8042_write()) outb(0x64, cmd); }
void i8042_data(uint8_t d) { if (wait_i8042_write()) outb(0x60, d); }

void i8042_flush() {
    for (int i = 0; i < 64 && (inb(0x64) & 0x01); ++i) (void)inb(0x60);
}

// Envia byte ao mouse (porta auxiliar) e aguarda ACK 0xFA.
bool mouse_send(uint8_t b) {
    i8042_cmd(0xD4);
    i8042_data(b);
    for (int tries = 0; tries < 4; ++tries) {
        if (!wait_i8042_read()) return false;
        uint8_t r = inb(0x60);
        if (r == 0xFA) return true;
        if (r == 0xFE) return false;
    }
    return false;
}

void init_ps2_controller() {
    if (inb(0x64) == 0xFF) { g_has_i8042 = false; return; } // barramento flutuante: sem 8042
    g_has_i8042 = true;

    i8042_cmd(0xAD); // desativa porta 1
    i8042_cmd(0xA7); // desativa porta 2
    i8042_flush();

    i8042_cmd(0x20);
    uint8_t cfg = wait_i8042_read() ? inb(0x60) : 0x45;
    // CORRECAO v0.4: a v0.3 ATIVAVA as IRQs 1/12 sem IDT propria (risco de
    // excecao no vetor do firmware). Aqui operamos em polling puro.
    cfg &= static_cast<uint8_t>(~0x03);  // IRQ1/IRQ12 desligadas
    cfg &= static_cast<uint8_t>(~0x30);  // clocks das duas portas ligados
    cfg |= 0x40;                         // traducao para scancode set 1
    i8042_cmd(0x60);
    i8042_data(cfg);

    i8042_cmd(0xAE); // ativa teclado
    i8042_cmd(0xA8); // ativa porta auxiliar (mouse)
    i8042_flush();

    g_has_mouse = mouse_send(0xF6) && mouse_send(0xF4); // padroes + streaming
    i8042_flush();
    g_mouse.reset();
}

void init_serial() {
    outb(COM1 + 7, 0x5A); // registrador de rascunho: detecta a UART
    if (inb(COM1 + 7) != 0x5A) { g_has_serial = false; return; }
    g_has_serial = true;
    outb(COM1 + 1, 0x00); // sem interrupcoes
    outb(COM1 + 3, 0x80); // DLAB
    outb(COM1 + 0, 0x01); // divisor 1 = 115200 baud
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); // 8N1
    outb(COM1 + 2, 0xC7); // FIFO 14 bytes
    outb(COM1 + 4, 0x03); // DTR + RTS
}

uint64_t pit_calibrate() {
    // PIT canal 2, modo 0, ~50 ms (59659 ticks a 1.193182 MHz).
    constexpr uint16_t PIT_TICKS = 59659;
    uint8_t gate = inb(0x61);
    outb(0x61, static_cast<uint8_t>((gate & 0xFC) | 0x01)); // gate alto, alto-falante off
    outb(0x43, 0xB0);
    outb(0x42, static_cast<uint8_t>(PIT_TICKS & 0xFF));
    outb(0x42, static_cast<uint8_t>(PIT_TICKS >> 8));

    uint64_t t0 = rdtsc_ordered();
    uint32_t guard = 0;
    while ((inb(0x61) & 0x20) == 0 && ++guard < 20000000U) asm volatile("pause");
    uint64_t t1 = rdtsc_ordered();
    outb(0x61, gate);

    if (guard >= 20000000U || t1 <= t0) return 0;
    uint64_t hz = ((t1 - t0) * 1193182ULL) / PIT_TICKS;
    return (hz >= 200000000ULL && hz <= 10000000000ULL) ? hz : 0;
}

void calibrate_tsc_frequency() {
    uint32_t max_leaf = 0, ebx = 0, ecx = 0, edx = 0;
    asm volatile("cpuid" : "=a"(max_leaf), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0), "c"(0));

    // 1. CPUID 0x15 com cristal informado: valor exato.
    if (max_leaf >= 0x15) {
        uint32_t denom = 0, numer = 0, crystal_hz = 0;
        asm volatile("cpuid" : "=a"(denom), "=b"(numer), "=c"(crystal_hz), "=d"(edx) : "a"(0x15), "c"(0));
        if (denom != 0 && numer != 0 && crystal_hz != 0) {
            uint64_t hz = (static_cast<uint64_t>(crystal_hz) * numer) / denom;
            if (hz >= 200000000ULL && hz <= 10000000000ULL) { g_tsc_freq = hz; g_timer_src = "CPUID 0x15 (cristal)"; return; }
        }
    }
    // 2. Medicao real contra o PIT (mais confiavel que a frequencia nominal).
    if (uint64_t hz = pit_calibrate()) { g_tsc_freq = hz; g_timer_src = "PIT canal 2 (50 ms)"; return; }
    // 3. CPUID 0x16: frequencia base nominal.
    if (max_leaf >= 0x16) {
        uint32_t base_mhz = 0, max_mhz = 0, bus_mhz = 0;
        asm volatile("cpuid" : "=a"(base_mhz), "=b"(max_mhz), "=c"(bus_mhz), "=d"(edx) : "a"(0x16), "c"(0));
        if (base_mhz >= 200 && base_mhz <= 10000) { g_tsc_freq = static_cast<uint64_t>(base_mhz) * 1000000ULL; g_timer_src = "CPUID 0x16 (nominal)"; return; }
    }
}

void drain_hardware() {
    KbLayout want = static_cast<KbLayout>(__atomic_load_n(&g_layout_want, __ATOMIC_ACQUIRE));
    if (g_kbd.layout() != want) g_kbd.set_layout(want);
    uint64_t now = rdtsc_ordered();
    if (g_fw_mode) {
        fw::poll(g_events, g_kbd, now, g_tsc_freq);
        return;
    }
    if (g_vin.count) g_vin.poll(g_kbd, g_events);
    if (g_usb.n) g_usb.poll(g_events, g_kbd, g_tsc_freq ? now / (g_tsc_freq / 1000 ? g_tsc_freq / 1000 : 1) : 0);
    // UART COM1
    if (g_has_serial) {
        for (int i = 0; i < 32; ++i) {
            uint8_t lsr = inb(COM1 + 5);
            if (lsr == 0xFF || !(lsr & 0x01)) break;
            g_serial.feed(inb(COM1), now, g_events);
        }
        g_serial.flush(now, g_tsc_freq, g_events);
    }
    // 8042: bit 5 do status separa bytes do mouse (porta auxiliar) e do teclado.
    if (g_has_i8042) {
        for (int i = 0; i < 64; ++i) {
            uint8_t st = inb(0x64);
            if (st == 0xFF || !(st & 0x01)) break;
            uint8_t data = inb(0x60);
            if (st & 0x20) g_mouse.feed(data, g_events);
            else if (data != 0xFA) g_kbd.feed(data, g_events);   // 0xFA = ACK (ex.: comando de LEDs)
        }
    }
}

void input_thread_main(void*) {
    const uint64_t step = g_tsc_freq / 500 ? g_tsc_freq / 500 : 1;   // 2 ms
    for (;;) {
        drain_hardware();
        kt::sleep_until(rdtsc_ordered() + step);
    }
}
} // namespace

namespace hal {
void init(const BootInfo& info) {
    g_fw_mode = info.boot_mode == BootMode::FIRMWARE && info.efi_system_table != 0;
    // Modo nativo: sem IDT propria, interrupcoes desligadas e operacao por polling.
    // Modo firmware: as interrupcoes do firmware (timer/USB) precisam continuar.
    if (!g_fw_mode) asm volatile("cli");
    init_serial();
    acpiec::ops() = acpiec::Ops{inb, outb};   // EC: somente leitura (relatorio e comando `ec`)
    calibrate_tsc_frequency();
    cpu::detect(true);
    // [INTEGRACAO v2.2] Boot: cache L1/L2/L3 detectada por CPUID + soc::tune()
    // aplicado de uma vez (cache_tune::configure_from_detected). Se a
    // deteccao falhar, o tune cai para os defaults seguros (sem crash).
    cache_tune::configure_from_detected(soc::CoreClass::BIG, cpu::features().erms, cpu::features().fsrm, 0);
    g_cpu_count = acpi::madt_cpu_count(info.acpi_rsdp);
    if (info.settings_loaded) {
        KbLayout l = info.saved_settings.kb_layout == 1 ? KbLayout::US : KbLayout::ABNT2;
        g_kbd.set_layout(l);
        g_layout_want = static_cast<uint8_t>(l);
    }

    if (g_fw_mode) {
        fw::init(info);
        g_has_mouse = fw::has_pointer();
        kstd::strcpy_safe(g_bus_desc, fw::describe(), sizeof(g_bus_desc));
        if (fw::diagnostic()[0]) { serial_write("[GiraOS] HID USB: "); serial_write(fw::diagnostic()); serial_write("\n"); }
        // [INTEGRACAO v2.2] Modo firmware: sem acesso PCI direto; a GPU e
        // o framebuffer GOP do firmware (detect com acesso nulo).
        gpu::detect(nullptr, info.fb.base_addr != 0);
        return;
    }
    init_ps2_controller();
    if (pci::ConfigAccess* pa = pci::system_access(info)) {
        // [INTEGRACAO v2.2] Boot: enumeracao real da GPU por PCI (com
        // fallback GOP quando nao ha GPU PCI). gpu::detect() preenche
        // gpu::info(); a lista completa fica em gpu::enumerate().
        gpu::detect(pa, info.fb.base_addr != 0);
        {
            char gl[160];
            gpu::format_gpu(gl, sizeof gl);
            serial_write("[GiraOS] GPU: ");
            serial_write(gl);
            serial_write("\n");
        }
        g_vin.init(*pa);
        if (virtio_rng::device().init(*pa)) serial_write("[GiraOS] virtio-rng: fonte de entropia de hardware ativa\n");
        g_usb.init(*pa);        // v1.3: xHCI nativo (teclado/mouse/tablet/toque/controle USB)
        serial_write("[GiraOS] xHCI nativo: ");
        serial_write(g_usb.desc);
        serial_write("\n");
        qca_native::init(*pa);   // v4.7: Wi-Fi QCA9565 nativo (Dell 5558); sem a placa, so registra o motivo
        serial_write("[GiraOS] Wi-Fi: ");
        serial_write(qca_native::g_status);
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
        // v1.8: registra discos NVMe na camada unificada de blocos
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
            auto fl_fn = [](void* ctx) -> bool { return static_cast<nvme::Controller*>(ctx)->flush(); };
            block::manager().register_device(
                nm, g_nvme.c[i].model, g_nvme.c[i].serial, block::BusType::NVME,
                g_nvme.c[i].lba_bytes ? g_nvme.c[i].lba_bytes : 512,
                g_nvme.c[i].blocks, false, false, false,
                &g_nvme.c[i], rd_fn, wr_fn, fl_fn);
        }
        // v1.8: controlador AHCI/SATA nativo com suporte a MSI
        ahci::bus().init(*pa, true, 0xFEE00000ULL);
        serial_write("[GiraOS] AHCI/SATA nativo: ");
        serial_write(ahci::bus().desc);
        serial_write("\n");
        // v1.8: monta FAT32 R/W nativo no volume de boot (elimina Split-Brain)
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
    }
    kstd::strcpy_safe(g_bus_desc, g_has_i8042 ? "PS/2 8042" : "Sem 8042", sizeof(g_bus_desc));
    if (g_has_i8042) kstd::strcat_safe(g_bus_desc, g_has_mouse ? " (tecl.+mouse)" : " (teclado)", sizeof(g_bus_desc));
    if (g_vin.count) {
        char v[64];
        g_vin.describe(v, sizeof(v));
        kstd::strcat_safe(g_bus_desc, " + ", sizeof(g_bus_desc));
        kstd::strcat_safe(g_bus_desc, v, sizeof(g_bus_desc));
        g_has_mouse = true;
    }
    if (g_usb.n) {
        kstd::strcat_safe(g_bus_desc, " + USB xHCI", sizeof(g_bus_desc));
        if (g_usb.count(&xhci::Controller::mice) + g_usb.count(&xhci::Controller::tablets) + g_usb.count(&xhci::Controller::touches) +
            g_usb.count(&xhci::Controller::pads)) g_has_mouse = true;
    }
    kstd::strcat_safe(g_bus_desc, g_has_serial ? " + COM1 115200" : " + sem UART", sizeof(g_bus_desc));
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

const char* arch_name()    { return "x86_64 (AMD64)"; }
const char* hw_bus_info()  { return g_bus_desc; }
const char* timer_source() { return g_timer_src; }
uint64_t    read_ticks()   { return rdtsc_ordered(); }
uint64_t    ticks_per_second() { return g_tsc_freq; }
void        cpu_relax()    { asm volatile("pause"); }
bool        has_mouse()    { return g_has_mouse; }
bool        has_keyboard() { return g_fw_mode || g_has_i8042 || g_has_serial || g_vin.has_kbd || g_vin.count || g_usb.count(&xhci::Controller::keyboards); }
uint32_t    cpu_count()    { return g_cpu_count; }
void        set_keyboard_layout(KbLayout l) {
    __atomic_store_n(&g_layout_want, static_cast<uint8_t>(l), __ATOMIC_RELEASE);
    if (!g_input_thread) g_kbd.set_layout(l);          // sem a thread de entrada a interface e dona do decodificador
}
KbLayout    keyboard_layout() { return static_cast<KbLayout>(__atomic_load_n(&g_layout_want, __ATOMIC_ACQUIRE)); }

// Chamado pela interface depois de threads_start(). Daqui em diante so a
// thread "Entrada" toca nos decodificadores e nos dispositivos de entrada.
bool input_thread_start() {
    if (g_fw_mode || !kt::available() || g_input_thread) return g_input_thread;
    g_input_thread = true;                             // a interface para de ler antes de a thread existir
    if (!thread_create_system("Entrada", input_thread_main, nullptr)) { g_input_thread = false; return false; }
    return true;
}

bool fb_blt(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    return g_fw_mode && fw::blt(buf, stride_px, x, y, w, h);
}

// [GPU-HD5500] Espera ocupada por TSC para a prova de clock do pipe (F-02):
// o contador de quadros so muda a cada vblank (~16,7 ms a 60 Hz). O bring-up
// le o contador, espera em passos de 5 ms e aceita na primeira mudanca.
static void gpu_wait_ms(uint32_t ms) {
    const uint64_t tps = g_tsc_freq;
    if (tps == 0) return;
    const uint64_t start = rdtsc_ordered();
    const uint64_t ticks = (tps * static_cast<uint64_t>(ms)) / 1000;
    while (rdtsc_ordered() - start < ticks) asm volatile("pause");
}

// [GPU-HD5500] Bring-up nativo da HD 5500. So no modo nativo (no modo firmware
// o PCI/MMIO sao do UEFI e o GOP fica como esta). O contexto MMIO e estatico:
// o singleton hd5500() guarda o ponteiro para ele enquanto o driver existir.
// Em qualquer falha, bi->fb fica intacto (GOP) e o motivo vai para a serial.
bool gpu_try_native(BootInfo* bi) {
    if (!bi || g_fw_mode) return false;
    pci::ConfigAccess* pa = pci::system_access(*bi);
    if (!pa) return false;
    static intel_gpu::Bar0MmioCtx s_gpu_mmio{};
    intel_gpu::NativeGpuBringup r = intel_gpu::bring_up_native_gpu(
        *pa, bi->fb, &s_gpu_mmio, &intel_gpu::make_bar0_mmio,
        intel_gpu::hd5500(), inspiron_panel::panel(), &gpu_wait_ms);
    serial_write("[GiraOS] GPU HD 5500 nativa: ");
    serial_write(intel_gpu::native_gpu_result_str(r.result));
    serial_write("\n");
    if (r.result != intel_gpu::NativeGpuResult::OK) return false;
    bi->fb = r.native_fb;
    if (r.backlight_ready) serial_write("[GiraOS] Backlight PWM HD 5500: ativo (mesma base MMIO)\n");
    else serial_write("[GiraOS] Backlight PWM HD 5500: indisponivel (video nativo segue sem controle de brilho)\n");
    return true;
}

void serial_write(const char* str) {
    diaglog::capture(str);   // v2.6: registro de diagnostico (tambem sem porta serial)
    if (!g_has_serial) return;
    while (str && *str) {
        uint32_t timeout = 0;
        while ((inb(COM1 + 5) & 0x20) == 0 && ++timeout < 100000U) asm volatile("pause");
        if (*str == '\n') outb(COM1, '\r');
        outb(COM1, static_cast<uint8_t>(*str++));
    }
}

InputEvent poll_input() {
    InputEvent e;
    if (g_events.pop(e)) return e;
    if (g_input_thread) return {};
    drain_hardware();
    if (g_events.pop(e)) return e;
    return {};
}

void reboot(const BootInfo& info) {
    flightlog::notify_shutdown("hal::reboot");
    block::manager().flush_all();
    efi_rt::reset(info, EfiResetCold);
    if (g_fw_mode) return;
    if (g_has_i8042) { i8042_cmd(0xFE); }          // pulso de reset do 8042
    outb(0xCF9, 0x06);                                 // reset PCI (chipset)
    struct [[gnu::packed]] { uint16_t limit; uint64_t base; } null_idt{0, 0};
    asm volatile("lidt %0\n\tint3" : : "m"(null_idt)); // triple fault (ultimo recurso)
}

void shutdown(const BootInfo& info) {
    flightlog::notify_shutdown("hal::shutdown");
    block::manager().flush_all();
    efi_rt::reset(info, EfiResetShutdown);
    if (g_fw_mode) return;
    outw(0x604, 0x2000);  // QEMU (PIIX4/ICH9 ACPI)
    outw(0xB004, 0x2000); // Bochs/QEMU legado
}

bool save_settings(const BootInfo& info, const PersistedSettings& s) { return efi_rt::save_settings(info, s); }
int efi_add_boot_entry(const BootInfo& info, const uint8_t* o, size_t n, bool f) { return efi_rt::add_boot_entry(info, o, n, f); }

void      net_init(const BootInfo& info) { net_native::init(info, g_fw_mode); }
net::Nic* net_nic() { return net_native::g_nic; }
net::Nic*   net_lan_nic() { return net_native::g_lan; }
const char* net_status() { return net_native::g_status; }
size_t entropy(uint8_t* out, size_t n) {
    const cpu::Features& f = cpu::features();
    size_t got = 0;
    while (got < n) {
        uint64_t v = 0;
        unsigned char ok = 0;
        for (int tries = 0; tries < 16 && !ok; ++tries) {           // RDSEED pode faltar momentaneamente
            if (f.rdseed) asm volatile("rdseed %0; setc %1" : "=r"(v), "=qm"(ok) :: "cc");
            else if (f.rdrand) asm volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok) :: "cc");
            else return got + virtio_rng::device().read(out + got, n - got);   // [v2.5] virtio-rng
        }
        if (!ok) return got;
        for (int i = 0; i < 8 && got < n; ++i) out[got++] = static_cast<uint8_t>(v >> (8 * i));
    }
    return got;
}

// v2.6: COM2 (0x2F8) para o modem celular. Detecta pela memoria de rascunho,
// 115200 8N1, FIFO; leitura nao bloqueante (o Modem AT faz polling).
namespace { constexpr uint16_t COM2 = 0x2F8; int g_com2 = -1; }
bool modem_port_open() {
    if (g_com2 >= 0) return g_com2 == 1;
    outb(COM2 + 7, 0xA5);
    if (inb(COM2 + 7) != 0xA5) { g_com2 = 0; return false; }
    outb(COM2 + 1, 0x00); outb(COM2 + 3, 0x80); outb(COM2 + 0, 0x01); outb(COM2 + 1, 0x00);
    outb(COM2 + 3, 0x03); outb(COM2 + 2, 0xC7); outb(COM2 + 4, 0x03);   // DTR + RTS
    g_com2 = 1; return true;
}
size_t modem_port_read(uint8_t* out, size_t cap) {
    if (g_com2 != 1) return 0;
    size_t n = 0;
    while (n < cap && (inb(COM2 + 5) & 0x01)) out[n++] = inb(COM2);
    return n;
}
bool modem_port_write(const uint8_t* d, size_t n) {
    if (g_com2 != 1) return false;
    for (size_t i = 0; i < n; ++i) {
        uint32_t spin = 0;
        while (!(inb(COM2 + 5) & 0x20)) { if (++spin > 2000000) return false; }
        outb(COM2, d[i]);
    }
    return true;
}

// v2.6: LEDs do teclado (bit0 Scroll, bit1 Num, bit2 Caps) — usados pela
// Lanterna como sinalizador fisico (SOS/Morse). O ACK 0xFA e descartado no dreno.
bool kbd_leds(uint8_t mask) {
    if (!g_has_i8042 || !wait_i8042_write()) return false;
    outb(0x60, 0xED);
    if (!wait_i8042_write()) return false;
    outb(0x60, static_cast<uint8_t>(mask & 7));
    return true;
}
} // namespace hal
#endif

