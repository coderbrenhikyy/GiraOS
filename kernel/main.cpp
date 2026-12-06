// GiraOS Elite 1.0 — ponto de entrada do kernel e laco principal.
#include "kernel.hpp"
#include "fat.hpp"
#include "../net/net.hpp"
#include "../net/tls.hpp"
#include "media/hub.hpp"
#include "audio/tap.hpp"
#include "cache_tune.hpp"  // [INTEGRACAO v2.2] log do tune de cache/soc no boot
#include "../arch/gpu.hpp"  // [INTEGRACAO v2.2] log da GPU detectada no boot
#include "photo/catalog_store.hpp"  // [INTEGRACAO v2.2] restaura presets de radio

namespace {
constinit MemoryManager      g_mm{};
constinit TaskScheduler      g_sched{};
constinit OmniFS             g_fs{};
constinit Compositor         g_gfx{};
constinit Console            g_console{};
constinit Settings           g_settings{};
constinit SystemStats        g_stats{};
constinit DesktopEnvironment g_desktop{};
constinit DiskImportResult   g_disk{};
constinit audio::Player      g_player{};

struct LoopState {
    BootInfo* info = nullptr;
    uint64_t freq = 1;
    uint64_t start = 0;
    uint64_t frame_interval = 1;
    uint64_t next_frame = 0;
    uint64_t window_start = 0;
    uint64_t busy = 0;
    uint64_t frames = 0;
    uint64_t slots = 0;       // oportunidades de quadro atendidas na janela
    uint64_t render_ticks = 0;
    uint64_t last_second = 0;
    uint32_t net_ip = 0;      // ultimo estado da rede registrado na serial
    bool     net_up = false;
};
constinit LoopState g_loop{};

void serial_banner(const BootInfo& bi) {
    hal::serial_write("\n[" GIRAOS_NOME "] Arquitetura: ");
    hal::serial_write(hal::arch_name());
    hal::serial_write("\n[" GIRAOS_NOME "] CPU: ");
    hal::serial_write(bi.cpu_vendor);
    hal::serial_write("\n[" GIRAOS_NOME "] Contador: ");
    hal::serial_write(hal::timer_source());
    hal::serial_write("\n[" GIRAOS_NOME "] Entrada: ");
    hal::serial_write(hal::hw_bus_info());
    hal::serial_write("\n[" GIRAOS_NOME "] Modo: ");
    hal::serial_write(hal::boot_mode_name());
    hal::serial_write(" (");
    hal::serial_write(boot_mode_reason_str(bi.boot_mode_reason));
    hal::serial_write(")");
    hal::serial_write("\n[" GIRAOS_NOME "] Terminal serial ativo: setas, F1-F4 e UTF-8 suportados.\n");
}
} // namespace

void kernel_init(BootInfo* bi) {
    hal::init(*bi);
    serial_banner(*bi);

    if (bi->settings_loaded) g_settings.load(bi->saved_settings);
    else if ((bi->cfg_flags & CFG_KB_MASK) == CFG_KB_US) g_settings.kb_layout = 1;      // giraos.cfg: teclado=us
    else if ((bi->cfg_flags & CFG_KB_MASK) == CFG_KB_ABNT2) g_settings.kb_layout = 0;
    hal::set_keyboard_layout(g_settings.kb_layout == 1 ? KbLayout::US : KbLayout::ABNT2);

    g_mm.init(*bi);
    // v1.8.1: copia do BOOTX64.EFI em execucao (EfiLoaderData, fora do heap) para o instalador.
    installer::boot_image() = {reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(bi->boot_efi_image)),
                               static_cast<size_t>(bi->boot_efi_size)};
    g_gfx.init(bi->fb, g_mm);
    if (bi->fb.base_addr == 0 && bi->fb.blt_gop) {
        g_gfx.set_blt(&hal::fb_blt);   // virtio-gpu e afins: imagem por GOP.Blt (modo firmware)
        hal::serial_write("[GiraOS Elite] Video: GOP.Blt (sem framebuffer linear)\n");
    }
    // KHeap recebe a arena restante (16 MiB ficam para rascunho dos testes de estresse).
    {
        uint64_t avail = g_mm.heap_cap() - g_mm.heap_used();
        uint64_t give = avail > (48ULL << 20) ? avail - (16ULL << 20) : avail / 2;
        void* arena = g_mm.alloc(give, 64, false);
        if (arena) kheap().init(arena, give);
    }
    hal::audio_init(*bi);
    hal::serial_write("[GiraOS Elite] Audio: ");
    hal::serial_write(hal::audio_status());
    hal::serial_write("\n");
    hal::net_init(*bi);
    net::stack().attach(hal::net_nic());           // inicia o DHCP se houver placa
    hal::serial_write("[GiraOS Elite] Rede: ");
    hal::serial_write(hal::net_status());
    hal::serial_write("\n");
    g_sched.init();
    g_fs.init(*bi, hal::arch_name(), hal::hw_bus_info());
    // [INTEGRACAO v2.2] Boot: cache/soc e GPU ja foram detectados em
    // hal::init(); aqui so o registro no log serial. Os formatadores tem
    // fallback ("nao detectados" / "nenhuma"), entao nunca falha nem
    // inventa hardware quando a deteccao nao encontrou nada.
    {
        char tl[160];
        cache_tune::format_tune(tl, sizeof tl);
        hal::serial_write("[GiraOS Elite] Cache/soc: ");
        hal::serial_write(tl);
        hal::serial_write("\n");
        char gl[160];
        gpu::format_gpu(gl, sizeof gl);
        hal::serial_write("[GiraOS Elite] GPU: ");
        hal::serial_write(gl);
        hal::serial_write("\n");
    }
    // v1.13: todo o audio passa pelo Tap (voz do Narrador + captura para a gravacao em MP4)
    audio::tap().attach(hal::audio_sink());
    audio::Sink* out_sink = hal::audio_sink() ? static_cast<audio::Sink*>(&audio::tap()) : nullptr;
    g_player.init(&g_fs, out_sink);
    media::hub().init(&g_player, out_sink);   // v1.9: radio e TV pela Internet
    g_disk = import_boot_disk(*bi, g_fs);
    // Gerador aleatorio criptografico: RDSEED/RDRAND/RNDR + semente do EFI_RNG + jitter.
    crypto::rng().seed_hardware(bi->rng_seed, bi->rng_seed_len);
    hal::serial_write("[GiraOS Elite] Aleatoriedade: ");
    hal::serial_write(crypto::rng().status());
    hal::serial_write("\n");
    // Relogio de parede para a validade dos certificados TLS (UTC = local + fuso do EFI).
    {
        int64_t e = wallclock::boot_epoch(bi->boot_time);
        if (e && bi->boot_time.efi_timezone != 2047) e += static_cast<int64_t>(bi->boot_time.efi_timezone) * 60;
        net::stack().set_epoch_base(e);
        // v1.9: carimbos FAT32 em hora local (o RTC do PC guarda hora local; o UTC do TLS
        // volta a ela pelo mesmo fuso do EFI). Sem fuso conhecido, usa o UTC.
        static int16_t s_tz = bi->boot_time.efi_timezone;
        fat32::set_clock([]() -> int64_t {
            int64_t u = net::stack().epoch_now();
            if (!u) return 0;
            return s_tz != 2047 ? u - static_cast<int64_t>(s_tz) * 60 : u;
        });
    }
    // Raizes TLS adicionadas pelo usuario: /disco/certificados/*.der (copiadas para memoria propria).
    {
        int dir = g_fs.resolve("/disco/certificados", OmniFS::ROOT);
        if (dir >= 0) {
            kvec<int> kids;
            g_fs.children_of(dir, kids);
            for (size_t i = 0; i < kids.size; ++i) {
                const OmniNode& n = g_fs.node(kids[i]);
                if (n.is_dir || !archive::ends_with_ci(n.name, ".der") || !n.size_bytes || n.size_bytes > 16384) continue;
                uint8_t* copy = static_cast<uint8_t*>(kmalloc(n.size_bytes));
                if (!copy) continue;
                memcpy(copy, n.content, n.size_bytes);
                if (!net::tls::user_anchors().add(copy, n.size_bytes)) kfree(copy);
            }
            kids.release();
        }
    }
    hal::serial_write("[GiraOS Elite] /disco: ");
    char num[24];
    kstd::u64_to_str(g_disk.files, num); hal::serial_write(num); hal::serial_write(" arquivos, ");
    kstd::u64_to_str(g_disk.bytes >> 10, num); hal::serial_write(num); hal::serial_write(" KiB importados do volume de boot\n");
    power::manager().init(*bi, &g_settings);
    hal::serial_write("[GiraOS Elite] Energia: ");
    hal::serial_write(power::manager().snapshot().status_text);
    hal::serial_write(" · perfil ");
    hal::serial_write(power::profile_name(power::manager().profile()));
    hal::serial_write("\n");
    g_console.set_mirror_serial(true);
    g_desktop.init(*bi, g_mm, g_sched, g_fs, g_settings, g_stats, g_console, g_gfx, &g_player);
    // [INTEGRACAO v2.2] Restaura os presets de radio FM salvos em /disco
    // (persistidos pelo comando `radio fm salvar`). Sem arquivo salvo, o
    // gerente segue com os presets vazios — sem erro e sem inventar nada.
    {
        int n = persist::load_radio_presets(g_fs, g_desktop.shell().radio_fm_manager().presets);
        if (n > 0) {
            char nb[96] = "[GiraOS Elite] Radio: ";
            char tmp[16];
            tmp[0] = '\0';
            kstd::cat_u64(tmp, static_cast<uint64_t>(n), sizeof(tmp));
            kstd::strcat_safe(nb, tmp, sizeof(nb));
            kstd::strcat_safe(nb, " preset(s) restaurado(s) de /disco\n", sizeof(nb));
            hal::serial_write(nb);
        }
    }

    g_loop.info = bi;
    g_loop.freq = hal::ticks_per_second();
    if (g_loop.freq == 0) g_loop.freq = 1;
    g_loop.start = hal::read_ticks();
    uint32_t hz = power::manager().target_frame_hz();
    g_loop.frame_interval = g_loop.freq >= hz ? g_loop.freq / hz : 1;
    g_loop.next_frame = g_loop.start;
    g_loop.window_start = g_loop.start;

    // v1.3: interrupcoes, preempcao e SMP (x86_64 nativo). Daqui em diante este
    // fluxo e a "thread 0" (interface) e os workers do ps viram threads reais.
    bool pre = hal::threads_start(*bi);
    hal::serial_write("[GiraOS Elite] Nucleo: ");
    hal::serial_write(hal::kernel_status());
    hal::serial_write(pre ? "\n" : " (laco cooperativo)\n");
    if (pre && hal::input_thread_start()) hal::serial_write("[GiraOS Elite] Entrada: thread propria a cada 2 ms\n");
    g_loop.window_start = hal::read_ticks();
}

namespace {
// Falhas isoladas pelo nucleo: registradas uma vez na serial (o tratador de
// interrupcao nao escreve na serial; quem escreve e a thread da interface).
void report_isolated_faults() {
    for (auto& th : kt::sys().th) {
        if (th.st != kt::St::FAULTED || th.reported) continue;
        kt::Thread s;
        if (!kt::snapshot(th.id, s)) continue;
        th.reported = 1;
        char m[256], h[24];
        kstd::strcpy_safe(m, "[GiraOS Elite] Falha isolada: thread '", sizeof(m));
        kstd::strcat_safe(m, s.name, sizeof(m));
        kstd::strcat_safe(m, "' (id ", sizeof(m)); kstd::cat_u64(m, s.id, sizeof(m));
        kstd::strcat_safe(m, ", CPU ", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(s.last_cpu < 0 ? 0 : s.last_cpu), sizeof(m));
        kstd::strcat_safe(m, "): ", sizeof(m)); kstd::strcat_safe(m, kt::vector_name(s.fault_vec), sizeof(m));
        kstd::u64_to_hex(s.fault_rip, h, 1); kstd::strcat_safe(m, s.fault_vec >= 0x100 ? " em PC " : " em RIP ", sizeof(m)); kstd::strcat_safe(m, h, sizeof(m));
        if (s.fault_vec == 14 || s.fault_vec == 8 || s.fault_vec == 0x121 || s.fault_vec == 0x125) {
            kstd::u64_to_hex(s.fault_addr, h, 1); kstd::strcat_safe(m, ", endereco ", sizeof(m)); kstd::strcat_safe(m, h, sizeof(m));
            if (s.fault_addr >= s.stack_lo - 4096 && s.fault_addr < s.stack_lo) kstd::strcat_safe(m, " (pagina de guarda: estouro de pilha)", sizeof(m));
        }
        kstd::u64_to_hex(s.fault_err, h, 1); kstd::strcat_safe(m, ", codigo ", sizeof(m)); kstd::strcat_safe(m, h, sizeof(m));
        kstd::strcat_safe(m, ". O resto do sistema segue.\n", sizeof(m));
        hal::serial_write(m);
    }
}
} // namespace

// Tela de panico (chamada pela arquitetura com tudo parado). Usa so o
// compositor ja iniciado; se falhar de novo, o texto ja saiu pela serial.
void kernel_panic_screen(const char* text) {
    static uint32_t once = 0;
    if (__atomic_exchange_n(&once, 1u, __ATOMIC_ACQ_REL)) return;
    Compositor& g = g_gfx;
    if (!g.width() || !g.height()) return;
    g.reset_clip();
    g.fill_rect(0, 0, static_cast<int32_t>(g.width()), static_cast<int32_t>(g.height()), Color{0x3A, 0x0A, 0x0E, 0xFF});
    int32_t y = 32;
    char line[160];
    for (const char* p = text; *p;) {
        size_t n = 0;
        while (p[n] && p[n] != '\n' && n + 1 < sizeof(line)) { line[n] = p[n]; ++n; }
        line[n] = '\0';
        int32_t big = g.width() >= 1600 ? 2 : 1;   // telas grandes: texto maior
        g.text(32, y, line, y == 32 ? Color{0xFF, 0xD0, 0xD0, 0xFF} : Color{0xF2, 0xF2, 0xF2, 0xFF}, y == 32 ? 2 * big : big);
        y += y == 32 ? 40 * big : 20 * big;
        p += n;
        if (*p == '\n') ++p;
    }
    g.present();
}

void kernel_step() {
    LoopState& L = g_loop;

    // 1. Entrada (custo contabilizado ao DriverEntrada somente quando ha eventos).
    uint64_t t0 = hal::read_ticks();
    int events = 0;
    for (; events < 64; ++events) {
        InputEvent ev = hal::poll_input();
        if (ev.type == InputEvent::Type::NONE) break;
        g_desktop.handle_input(ev);
    }
    uint64_t t1 = hal::read_ticks();
    bool worked = events > 0;   // houve trabalho nesta volta? (senao a thread 0 dorme ate o proximo tick)
    if (events) { L.busy += t1 - t0; g_sched.account(TaskScheduler::SVC_INPUT, t1 - t0); }

    // 1b. Rede: quadros recebidos e temporizadores (ARP/DHCP/DNS) em microssegundos.
    {
        uint64_t el = t1 - L.start;
        uint64_t now_us = el / L.freq * 1000000ULL + (el % L.freq) * 1000000ULL / L.freq;
        if (net::stack().poll(now_us)) { L.busy += hal::read_ticks() - t1; worked = true; }
    }

    // 2. Quadro a 60 Hz (ou 30 Hz em Economia de Energia): workers cooperativos + composicao sob demanda.
    {
        uint32_t hz = power::manager().target_frame_hz();
        L.frame_interval = L.freq >= hz ? L.freq / hz : 1;
    }
    if (t1 >= L.next_frame) {
        L.next_frame += L.frame_interval;
        if (L.next_frame <= t1) L.next_frame = t1 + L.frame_interval; // sem rajadas apos atrasos

        uint64_t uptime = (t1 - L.start) / L.freq;
        g_stats.uptime_sec = uptime;
        g_fs.set_time(uptime);
        g_desktop.tick(((t1 - L.start) * 1000) / L.freq);

        uint64_t a0 = hal::read_ticks();
        if (g_player.pump()) { uint64_t a1 = hal::read_ticks(); L.busy += a1 - a0; }
        if (media::hub().active()) {                       // v1.9: radio/TV ao vivo (rede -> decodificador -> DMA)
            uint64_t el = t1 - L.start;
            uint64_t us = (el / L.freq) * 1000000ULL + ((el % L.freq) * 1000000ULL) / L.freq;
            uint64_t m0 = hal::read_ticks();
            media::hub().poll(net::stack(), us);
            L.busy += hal::read_ticks() - m0;
        }
        if (!kt::available()) {
            uint64_t budget = L.freq / 500; // ate 2 ms por quadro para os workers (modo cooperativo)
            uint64_t used = g_sched.run_workers(budget);
            L.busy += used;
        }

        ++L.slots;
        if (g_desktop.wants_frame()) {
            uint64_t r0 = hal::read_ticks();
            g_desktop.frame(g_gfx);
            uint64_t r1 = hal::read_ticks();
            L.busy += r1 - r0;
            L.render_ticks += r1 - r0;
            g_sched.account(TaskScheduler::SVC_COMPOSITOR, r1 - r0);
            ++L.frames;
            ++g_stats.frames_total;
            worked = true;
        }
    }

    // 3. Janela de telemetria de 1 s.
    uint64_t now = hal::read_ticks();
    uint64_t elapsed = now - L.window_start;
    if (elapsed >= L.freq) {
        // Mudancas de endereco (DHCP) vao para a serial: diagnostico sem tela.
        {
            net::Stack& ns = net::stack();
            if (ns.up() != L.net_up || ns.ip() != L.net_ip) {
                L.net_up = ns.up();
                L.net_ip = ns.ip();
                char m[160], a[20];
                if (L.net_up) {
                    kstd::strcpy_safe(m, "[GiraOS Elite] Rede: IPv4 ", sizeof(m));
                    net::format_ip(ns.ip(), a, sizeof(a)); kstd::strcat_safe(m, a, sizeof(m));
                    kstd::strcat_safe(m, "/", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(net::mask_prefix(ns.mask()) < 0 ? 0 : net::mask_prefix(ns.mask())), sizeof(m));
                    kstd::strcat_safe(m, " gateway ", sizeof(m)); net::format_ip(ns.gateway(), a, sizeof(a)); kstd::strcat_safe(m, a, sizeof(m));
                    kstd::strcat_safe(m, " DNS ", sizeof(m)); net::format_ip(ns.dns(), a, sizeof(a)); kstd::strcat_safe(m, a, sizeof(m));
                    kstd::strcat_safe(m, ns.dhcp_state() == net::DhcpState::OFF ? " (manual)\n" : " (DHCP)\n", sizeof(m));
                } else kstd::strcpy_safe(m, "[GiraOS Elite] Rede: sem endereco IP\n", sizeof(m));
                hal::serial_write(m);
            }
        }
        uint64_t busy = kstd::min_u64(L.busy, elapsed);
        g_stats.cpu_pct_x10 = static_cast<uint32_t>((busy * 1000) / elapsed);
        uint64_t idle_ticks = elapsed - busy;
        if (kt::available()) {
            // preemptivo: CPU% = media das CPUs online (100% - tempo das threads ociosas)
            kt::roll_window(now);
            g_stats.cpu_pct_x10 = kt::system_busy_x10();
            idle_ticks = elapsed * (1000 - kstd::min_u64(g_stats.cpu_pct_x10, 1000)) / 1000;
            report_isolated_faults();
        }
        // arredonda ao mais proximo: 60 oportunidades em 1,004 s sao 60 FPS, nao 59
        g_stats.fps = static_cast<uint32_t>((L.slots * L.freq + elapsed / 2) / elapsed);
        g_stats.redraw_fps = static_cast<uint32_t>((L.frames * L.freq + elapsed / 2) / elapsed);
        g_stats.frame_us = L.frames ? static_cast<uint32_t>((L.render_ticks * 1000000ULL / L.freq) / L.frames) : 0;
        g_sched.account(TaskScheduler::SVC_IDLE, idle_ticks);
        g_sched.roll_window(elapsed);
        power::manager().tick(static_cast<int64_t>(now / (L.freq ? L.freq : 1)));   // v1.9: estimativa + alertas
        g_desktop.on_second();
        L.window_start = now;
        L.busy = 0;
        L.frames = 0;
        L.slots = 0;
        L.render_ticks = 0;
    }

    // Preemptivo: sem trabalho, a thread 0 dorme ate o proximo tick (<= 1 ms) e as
    // outras threads usam a CPU 0; com trabalho (rajada de rede, entrada) segue direto.
    if (worked && kt::available()) hal::cpu_relax();
    else hal::idle();
}

Compositor&         kernel_compositor() { return g_gfx; }
DesktopEnvironment& kernel_desktop()    { return g_desktop; }
TaskScheduler&      kernel_scheduler()  { return g_sched; }
OmniFS&             kernel_fs()         { return g_fs; }
Console&            kernel_console()    { return g_console; }
SystemStats&        kernel_stats()      { return g_stats; }
const DiskImportResult& kernel_disk_import() { return g_disk; }
MemoryManager&      kernel_mm()         { return g_mm; }
audio::Player&      kernel_player()     { return g_player; }
Settings&           kernel_settings()   { return g_settings; }

extern "C" void kernel_main(BootInfo* boot_info) {
    if (!boot_info || boot_info->magic != 0x474952414F53454CULL) {
        while (true) hal::cpu_relax();
    }
    kernel_init(boot_info);
    while (true) kernel_step();
}

