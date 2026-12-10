// GiraOS Elite 1.0 — ponto de entrada do kernel e laco principal.
#include "diaglog.hpp"
#include "flight_persist.hpp"
#include "kernel.hpp"
#include "fat.hpp"
#include "../net/net.hpp"
#include "../net/tls.hpp"
#include "../net/router.hpp"
#include "../net/giralink/agent.hpp"          // v4.5 L1: GiraAgent (servico do kernel)
#include "../net/giralink/http_transport.hpp" // v4.5 L1: transporte mailbox p/ api.github.com
#include "media/hub.hpp"
#include "audio/tap.hpp"
#include "cache_tune.hpp"  // [INTEGRACAO v2.2] log do tune de cache/soc no boot
#include "../arch/gpu.hpp"  // [INTEGRACAO v2.2] log da GPU detectada no boot
#include "../arch/intel_hd5500.hpp"  // [GPU-HD5500] attach do driver nativo ao compositor
#include "photo/catalog_store.hpp"  // [INTEGRACAO v2.2] restaura presets de radio
#include "persist_journal.hpp"      // [GIRA-28] WAL persistente conectado ao backend de disco
#include "pmm.hpp"                  // [Fase 1] Alocador de paginas fisicas
#include "vmm.hpp"                  // [Fase 1] Tabelas de pagina 4 niveis W^X
#include "page_fault.hpp"           // [Fase 1] Tratamento de page fault e fixups
#include "process.hpp"              // [Fase 1] Tabela de processos de usuario
#include "ring3_launch.hpp"         // [P-RING3-1] Primeiro processo Ring 3 / EL0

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
constinit pf::FixupTable     g_pf_fixups{};
constinit proc::ProcessTable g_proc_table{};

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

// ---- v4.5 GiraLink L1: adaptadores de producao do agente -----------------
// O agente nao conhece Stack/FAT/compositor: so as interfaces de agent.hpp.
// device_id padrao "gira-5558-01" (exemplo do PROTOCOL.md para o Inspiron
// 5558); o instalador pode gravar outro em /gira/device_id.txt. O repo da
// caixa de correio vem de /gira/mailbox_repo.txt ("owner/repo") — o nome do
// repo privado nao existe em nenhuma especificacao e nao e inventado aqui.
namespace giralink_prod {
struct Clock : giralink::AgentClock {
    uint64_t now_ms() const override {
        int64_t e = net::stack().epoch_now();
        if (e <= 0) return 0;  // sem relogio (R3): o agente nao tenta TLS
        return static_cast<uint64_t>(e) * 1000;  // granularidade de 1 s: basta p/ poll 3 s / TTL 10 min
    }
    // F7: refinamento do relogio a partir do Date: da ultima resposta TLS
    // validada (o transporte so preenche last_date_ apos DONE com cadeia
    // validada). Regras: SO anda para frente, SO como refinamento do RTC
    // (nunca como unica fonte — se o RTC estiver zerado, epoch_now() e 0
    // e o agente nem tenta TLS, entao nao ha Date: para refinar), e SO
    // dentro de uma janela plausivel (apos 2020-01-01). Se o RTC estiver
    // errado e nao houver resposta TLS valida, o agente fica em BACKOFF —
    // fail-closed documentado (L1-CORRECOES.md, F7): RTC errado sem rede
    // = sem GiraLink, sem NTP no dispositivo.
    void refine_epoch(int64_t date_epoch_ms) override {
        if (date_epoch_ms < 1577836800000LL) return;  // antes de 2020: lixo
        int64_t cur = net::stack().epoch_now();
        int64_t date_s = date_epoch_ms / 1000;
        if (cur > 0 && date_s <= cur) return;  // nunca andar para tras
        if (cur <= 0) return;                  // sem RTC, sem refinamento
        net::stack().set_epoch_base(date_s - static_cast<int64_t>(net::stack().now_us() / net::Stack::SEC));
    }
    uint64_t uptime_ms() const override {
        uint64_t f = g_loop.freq ? g_loop.freq : 1;
        uint64_t t = hal::read_ticks();
        return t < g_loop.start ? 0 : (t - g_loop.start) * 1000 / f;
    }
};
struct Net : giralink::AgentNet {
    bool link_up() const override { return net::stack().link(); }
    bool has_ip() const override { return net::stack().ip() != 0; }
    void ip_str(char* out, size_t cap) const override { net::format_ip(net::stack().ip(), out, cap); }
    const char* net_name() const override { return net::stack().up() ? "ethernet" : "none"; }
    uint32_t procs() const override { return static_cast<uint32_t>(g_sched.active_count()); }
};
struct Store : giralink::AgentStore {
    bool read(const char* path, void* buf, size_t cap, size_t& len) override {
        len = 0;
        fat32::Volume& v = fat32::native_disk_volume();
        if (!v.is_mounted()) return false;
        size_t out = 0;
        if (!v.read_file(path, buf, cap, out)) return false;
        len = out;
        return true;
    }
    bool write(const char* path, const void* data, size_t len) override {
        fat32::Volume& v = fat32::native_disk_volume();
        if (!v.is_mounted()) return false;
        return v.write_file(path, data, len);
    }
    bool append(const char* path, const void* data, size_t len) override {
        fat32::Volume& v = fat32::native_disk_volume();
        if (!v.is_mounted()) return false;
        return v.append_file(path, data, len);
    }
    bool exists(const char* path) override {
        fat32::Volume& v = fat32::native_disk_volume();
        return v.is_mounted() && v.exists(path);
    }
    bool remove(const char* path) override {
        fat32::Volume& v = fat32::native_disk_volume();
        if (!v.is_mounted()) return false;
        return v.delete_file(path);
    }
    bool rename(const char* from, const char* to) override {
        fat32::Volume& v = fat32::native_disk_volume();
        if (!v.is_mounted()) return false;
        return v.rename(from, to);
    }
    // F13: escrita atomica temp+rename+backup. O Volume::rename recusa
    // sobrescrever um destino existente, entao: grava <path>.tmp, move o
    // atual para <path>.bak, move o tmp para <path> e apaga o backup. Se
    // cair energia no meio, o load tenta <path> e depois <path>.bak — a
    // identidade antiga sobrevive; um torn write nunca deixa o arquivo
    // rasgado como unico exemplar.
    bool write_atomic(const char* path, const void* data, size_t len) override {
        fat32::Volume& v = fat32::native_disk_volume();
        if (!v.is_mounted()) return false;
        char tmp[80], bak[80];
        tmp[0] = 0; bak[0] = 0;
        kstd::strcpy_safe(tmp, path, sizeof(tmp));
        kstd::strcat_safe(tmp, ".tmp", sizeof(tmp));
        kstd::strcpy_safe(bak, path, sizeof(bak));
        kstd::strcat_safe(bak, ".bak", sizeof(bak));
        if (!v.write_file(tmp, data, len)) return false;
        bool had_old = v.exists(path);
        if (had_old && !v.rename(path, bak)) { v.delete_file(tmp); return false; }
        if (!v.rename(tmp, path)) {
            if (had_old) v.rename(bak, path);  // restaura o original
            v.delete_file(tmp);
            return false;
        }
        if (had_old) v.delete_file(bak);
        return true;
    }
};
struct Shot : giralink::AgentShot {
    bool pixels(const uint32_t*& px, int32_t& w, int32_t& h) override {
        Compositor& g = g_gfx;
        if (!g.backbuffer()) return false;
        px = g.backbuffer();
        w = static_cast<int32_t>(g.width());
        h = static_cast<int32_t>(g.height());
        return w > 0 && h > 0;
    }
};
bool entropy_fill(void* out, size_t n) { return crypto::rng().fill_long_term_key(out, n); }
} // namespace giralink_prod

constinit giralink_prod::Clock g_gl_clock{};
constinit giralink_prod::Net g_gl_net{};
constinit giralink_prod::Store g_gl_store{};
constinit giralink_prod::Shot g_gl_shot{};
giralink::HttpMailboxTransport g_gl_transport{net::stack(), "", ""};
giralink::Agent g_gl_agent{&g_gl_clock, &g_gl_net, &g_gl_store, &g_gl_transport, &g_gl_shot,
                           giralink_prod::entropy_fill, "gira-5558-01"};
bool g_gl_ready = false;

void giralink_init(const BootInfo* bi) {
    if (bi && (bi->cfg_flags & CFG_GIRALINK_OFF)) {
        g_gl_agent.set_enabled(false);
        hal::serial_write("[GiraOS Elite] GiraLink: desligado (gira_link=off)\n");
        return;
    }
    if (!g_gl_agent.init()) {
        // [N2-RNG] Causa comum e esperada: sem fonte de entropia de hardware
        // (RDSEED/RDRAND/RNDR/virtio-rng/EFI_RNG) a politica T-16 RECUSA gerar
        // a chave X25519 de longa duracao. Fail-closed, mas com motivo visivel.
        if (crypto::rng().strength() != crypto::Rng::Strength::HARDWARE)
            hal::serial_write("[GiraOS Elite] GiraLink: identidade adiada (sem entropia de hardware; chave de longa duracao recusada por politica)\n");
        else if (!fat32::native_disk_volume().is_mounted())
            // [N2] Sem volume gravavel a chave nao tem onde morar: recusa em vez
            // de manter uma identidade so na RAM (mudaria a cada boot).
            hal::serial_write("[GiraOS Elite] GiraLink: identidade adiada (nenhum disco gravavel para guardar a chave)\n");
        else
            hal::serial_write("[GiraOS Elite] GiraLink: falha ao iniciar identidade (gravacao recusada pelo volume)\n");
        return;
    }
    if (!g_gl_agent.repo_configured())
        hal::serial_write("[GiraOS Elite] GiraLink: sem /gira/mailbox_repo.txt (owner/repo) — aguardando configuracao\n");
    g_gl_ready = true;
    hal::serial_write("[GiraOS Elite] GiraLink: agente iniciado\n");
}

namespace flightlog_prod {
inline bool data_ready() noexcept {
    fat32::Volume& v = fat32::native_data_volume();
    return v.is_mounted() && v.device() && !v.device()->read_only;
}
inline bool boot_fat_ready() noexcept {
    fat32::Volume& v = fat32::native_boot_volume();
    return v.is_mounted() && v.device() && !v.device()->read_only;
}
inline bool mk_data(void*, const char* dir) {
    if (!data_ready()) return false;
    fat32::Volume& v = fat32::native_data_volume();
    return v.exists(dir) ? true : v.mkdir(dir);
}
inline bool ex_data(void*, const char* path) {
    return data_ready() && fat32::native_data_volume().exists(path);
}
inline bool rd_data(void*, const char* path, void* out, size_t cap, size_t& out_len) {
    out_len = 0;
    return data_ready() && fat32::native_data_volume().read_file(path, out, cap, out_len);
}
inline bool wr_data(void*, const char* path, const void* data, size_t len) {
    return data_ready() && fat32::native_data_volume().write_file(path, data, len);
}
inline bool mk_boot(void*, const char* dir) {
    if (!boot_fat_ready()) return false;
    fat32::Volume& v = fat32::native_boot_volume();
    return v.exists(dir) ? true : v.mkdir(dir);
}
inline bool wr_boot(void*, const char* path, const void* data, size_t len) {
    if (boot_fat_ready()) {
        fat32::Volume& bv = fat32::native_boot_volume();
        if (&bv == &fat32::native_data_volume()) return true; // ja gravado em GiraOS Data
        return bv.write_file(path, data, len);
    }
    if (hal::can_write_boot_volume()) return hal::write_boot_file(path, data, len);
    return false;
}
inline bool is_esp(void* ctx) {
    const BootInfo* bi = static_cast<const BootInfo*>(ctx);
    if (bi && bi->cfg_dualboot) return true;
    return boot_fat_ready() && fat32::native_boot_volume().exists("EFI/Microsoft/Boot/bootmgfw.efi");
}
inline void fl_blk(void*) { block::manager().flush_all(); }
inline void on_shutdown(const char* reason) { (void)flightlog::flush_now(reason ? reason : "shutdown", false); }

inline void register_backend(const BootInfo* bi) {
    flightlog::PersistBackend pb{};
    pb.ctx = const_cast<BootInfo*>(bi);
    pb.mkdir_data = mk_data;
    pb.exists_data = ex_data;
    pb.read_data = rd_data;
    pb.write_data = wr_data;
    pb.mkdir_boot = mk_boot;
    pb.write_boot = wr_boot;
    pb.is_shared_esp = is_esp;
    pb.flush_block = fl_blk;
    flightlog::register_persist_backend(pb);
    flightlog::set_shutdown_flush_cb(on_shutdown);
}
} // namespace flightlog_prod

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
#if defined(__x86_64__)
    // [GPU-HD5500] Tenta o modo nativo da HD 5500 (modeset eDP + backlight).
    // Em sucesso reescreve bi->fb com o modo nativo; em falha bi->fb fica
    // intacto (GOP) e o boot segue — nunca tela preta por decisao de software.
    (void)hal::gpu_try_native(bi);
#endif
    // v2.6: carimbo [s.ms] em cada linha do registro de diagnostico
    diaglog::set_clock([]() -> uint64_t {
        static uint64_t t0 = 0;
        const uint64_t tps = hal::ticks_per_second();
        if (!tps) return 0;
        const uint64_t t = hal::read_ticks();
        if (!t0) t0 = t;
        const uint64_t d = t - t0;
        return (d / tps) * 1000 + (d % tps) * 1000 / tps;
    });
    flightlog::set_clock_us([]() -> uint64_t {
        static uint64_t t0 = 0;
        const uint64_t tps = hal::ticks_per_second();
        if (!tps) return 0;
        const uint64_t t = hal::read_ticks();
        if (!t0) t0 = t;
        const uint64_t d = t - t0;
        return (d / tps) * 1000000ULL + (d % tps) * 1000000ULL / tps;
    });
    {
        char bn[192] = "";
        kstd::strcpy_safe(bn, bi->smbios_maker[0] ? bi->smbios_maker : "PC", sizeof(bn));
        kstd::strcat_safe(bn, " ", sizeof(bn));
        kstd::strcat_safe(bn, bi->smbios_product[0] ? bi->smbios_product : "Generico", sizeof(bn));
        kstd::strcat_safe(bn, " | ", sizeof(bn));
        kstd::strcat_safe(bn, hal::arch_name(), sizeof(bn));
        kstd::strcat_safe(bn, " | ", sizeof(bn));
        kstd::strcat_safe(bn, hal::boot_mode_name(), sizeof(bn));
        flightlog::set_machine_banner(bn);
        flightlog::log_kv(flightlog::Level::INFO, flightlog::Cat::BOOT,
                          "kernel_init iniciado — Caixa-Preta ativa desde o boot",
                          "modo", hal::boot_mode_name(), "arch", hal::arch_name());
    }
    serial_banner(*bi);

    if (bi->settings_loaded) g_settings.load(bi->saved_settings);
    else if ((bi->cfg_flags & CFG_KB_MASK) == CFG_KB_US) g_settings.kb_layout = 1;      // giraos.cfg: teclado=us
    else if ((bi->cfg_flags & CFG_KB_MASK) == CFG_KB_ABNT2) g_settings.kb_layout = 0;
    if (!bi->settings_loaded && bi->cfg_tz_valid) g_settings.tz_offset_min = bi->cfg_tz_min;   // v2.6: giraos.cfg: fuso=-180
    hal::set_keyboard_layout(g_settings.kb_layout == 1 ? KbLayout::US : KbLayout::ABNT2);

    g_mm.init(*bi);
    // [Fase 1] Inicializa PMM sem colidir com g_mm, sela fixups de #PF e inicia ProcessTable.
    if (g_mm.heap_cap() > 0) {
        const uint64_t avail = g_mm.heap_cap() - g_mm.heap_used();
        const uint64_t pmm_bytes = (avail > (64ULL << 20)) ? (16ULL << 20)
                                 : (avail > (8ULL << 20) ? (4ULL << 20)
                                 : (avail > (2ULL << 20) ? (1ULL << 20) : 0ULL));
        void* pmm_arena = pmm_bytes ? g_mm.alloc(pmm_bytes, pmm::PAGE_SIZE, false) : nullptr;
        if (pmm_arena) {
            pmm::global_pmm().init_raw(
                reinterpret_cast<uint64_t>(pmm_arena),
                static_cast<size_t>(pmm_bytes),
                pmm_arena);
        }
    } else {
        pmm::global_pmm().init_from_boot_info(*bi);
    }
    g_pf_fixups.seal();
    // [P-RING3-1 Passo 1] Callback de escrita de producao: o stdout do
    // primeiro processo e espelhado na serial (hal::serial_write) e o
    // relogio do kernel alimenta CLOCK_MS (sem ele, CLOCK_MS retorna EPERM).
    // O mesmo relogio alimenta o watchdog do lancador (10 s sem EXIT).
    auto clock_ms_fn = []() -> uint64_t {
        const uint64_t tps = hal::ticks_per_second();
        return tps ? (hal::read_ticks() * 1000ULL) / tps : 0ULL;
    };
    ring3::register_process_table(&g_proc_table, hal::serial_write, clock_ms_fn);
    g_proc_table.init(&pmm::global_pmm(), ring3::serial_mirror_write_cb, nullptr,
                      clock_ms_fn);
    // v1.8.1: copia do BOOTX64.EFI em execucao (EfiLoaderData, fora do heap) para o instalador.
    installer::boot_image() = {reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(bi->boot_efi_image)),
                               static_cast<size_t>(bi->boot_efi_size)};
    g_gfx.init(bi->fb, g_mm);
#if defined(__x86_64__)
    // [GPU-HD5500] Driver ligado no boot: o present() passa a levar o
    // backbuffer a tela pelo driver (blt_upload, CPU) e o cursor vira o de
    // hardware. Se o attach falhar (fb divergente), o compositor segue no
    // caminho GOP/SIMD de sempre — e a recusa e LOGADA na serial (G-13),
    // para o diagnostico no 5558 real nao ficar as cegas.
    if (intel_gpu::hd5500().ready()) {
        if (!g_gfx.attach_gpu_driver(&intel_gpu::hd5500()))
            hal::serial_write("[GiraOS] GPU HD 5500: attach recusado (framebuffer/modo divergente) — GOP/SIMD\n");
        else if (!g_gfx.enable_hw_cursor())
            hal::serial_write("[GiraOS] GPU HD 5500: cursor de hardware indisponivel (sem RAM baixa ou acima de 4 GiB) — cursor por software\n");
    }
#endif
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
    // [GIRA-28] Conecta SilentPersistStore ao primeiro volume de bloco gravavel real e faz replay no boot.
    {
        persist::store().mount_rw();
        block::Device* wal_dev = nullptr;
        const size_t wal_bytes = sizeof(persist::WalRecord) * persist::MAX_WAL_RECS;
        const uint64_t wal_sectors = ((wal_bytes + 511u) / 512u) * 2u;
        for (int i = 0; i < block::manager().count(); ++i) {
            block::Device* d = block::manager().get(i);
            if (d && d->active && !d->read_only && d->sector_bytes == 512u && d->sector_count > wal_sectors + 4096u) {
                wal_dev = d;
                break;
            }
        }
        uint64_t wal_lba = 0;
        if (wal_dev) {
            // [R3-B1] Valida contra ultima particao GPT antes de anexar o WAL (nunca sobrescreve particao)
            fat32::PartitionInfo parts[16]{};
            const int nparts = fat32::read_partitions(*wal_dev, parts, 16);
            uint64_t max_part_end = 0;
            for (int pi = 0; pi < nparts; ++pi) {
                const uint64_t pe = parts[pi].start_lba + parts[pi].sector_count;
                if (pe > max_part_end) max_part_end = pe;
            }
            if (!persist::compute_safe_wal_lba(wal_dev->sector_count, wal_sectors, max_part_end, wal_lba)) {
                wal_dev = nullptr;
                hal::serial_write("[GiraOS Elite] AVISO: Regiao WAL colide com particao GPT ou disco pequeno — operando em RAM segura\n");
            }
        }
        if (wal_dev) {
            auto wal_wr = [](void* ctx, uint64_t lba, const void* buf, size_t bytes) -> bool {
                auto* dev = static_cast<block::Device*>(ctx);
                if (!dev || !buf) return false;
                const uint32_t secs = static_cast<uint32_t>((bytes + 511u) / 512u);
                const uint32_t full = static_cast<uint32_t>(bytes / 512u);
                const uint8_t* p = static_cast<const uint8_t*>(buf);
                if (full > 0 && !dev->write(lba, full, p)) return false;
                if (secs > full) {
                    uint8_t tail[512]{};
                    memcpy(tail, p + static_cast<size_t>(full) * 512u, bytes - static_cast<size_t>(full) * 512u);
                    if (!dev->write(lba + full, 1u, tail)) return false;
                }
                return true;
            };
            auto wal_rd = [](void* ctx, uint64_t lba, void* buf, size_t bytes) -> bool {
                auto* dev = static_cast<block::Device*>(ctx);
                if (!dev || !buf) return false;
                const uint32_t secs = static_cast<uint32_t>((bytes + 511u) / 512u);
                const uint32_t full = static_cast<uint32_t>(bytes / 512u);
                uint8_t* p = static_cast<uint8_t*>(buf);
                if (full > 0 && !dev->read(lba, full, p)) return false;
                if (secs > full) {
                    uint8_t tail[512]{};
                    if (!dev->read(lba + full, 1u, tail)) return false;
                    memcpy(p + static_cast<size_t>(full) * 512u, tail, bytes - static_cast<size_t>(full) * 512u);
                }
                return true;
            };
            auto wal_fl = [](void* ctx) -> bool {
                auto* dev = static_cast<block::Device*>(ctx);
                return dev ? dev->flush() : false;
            };
            persist::store().attach_disk_backend(wal_dev, wal_lba, wal_wr, wal_fl, wal_rd);
            const uint32_t rec = persist::store().recover_from_disk();
            char pmsg[96] = "[GiraOS Elite] Persistencia WAL: disco anexado (";
            kstd::strcat_safe(pmsg, wal_dev->name, sizeof(pmsg));
            kstd::strcat_safe(pmsg, "), replay=", sizeof(pmsg));
            kstd::cat_u64(pmsg, rec, sizeof(pmsg));
            kstd::strcat_safe(pmsg, "\n", sizeof(pmsg));
            hal::serial_write(pmsg);
        } else {
            hal::serial_write("[GiraOS Elite] AVISO: Persistencia WAL operando em RAM (nenhum disco gravavel montado)\n");
        }
    }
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
                net::tls::user_anchors().add(copy, n.size_bytes);
                kfree(copy); // user_anchors().add() ja faz copia propria (P-03)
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
    // v4.5 GiraLink L1: agente remoto (depois de RNG, relogio, rede e FS).
    giralink_init(bi);
    // [P-RING3-1 Passo 4] Primeiro processo Ring 3/EL0 numa thread dedicada,
    // apos threads_start() e sem gate de desbloqueio da tela. Falha em
    // qualquer sub-passo -> linha na serial, boot segue (nunca panico).
    ring3::start_first_process(hal::thread_create);
    // v4.7.1: conecta persistencia automatica da Caixa-Preta e grava o boot inteiro no disco
    flightlog_prod::register_backend(bi);
    {
        auto pr = flightlog::persist_boot_ready();
        flightlog::log_kv(pr.data_ok || pr.boot_ok ? flightlog::Level::INFO : flightlog::Level::WARN,
                          flightlog::Cat::BOOT, "Persistencia inicial da Caixa-Preta",
                          "giraos_data", pr.data_ok ? "ok" : "indisponivel",
                          "boot_vol", pr.boot_ok ? "ok" : "indisponivel");
    }
    g_loop.window_start = hal::read_ticks();
}

namespace {
// Falhas isoladas pelo nucleo: registradas uma vez na serial (o tratador de
// interrupcao nao escreve na serial; quem escreve e a thread da interface).
void report_isolated_faults() {
    for (size_t idx = 0; idx < kt::MAX_THREADS; ++idx) {
        kt::Thread s{};
        {
            kt::Guard g;
            auto& th = kt::sys().th[idx];
            if (th.st != kt::St::FAULTED || th.reported) continue;
            s = th;
            th.reported = 1;
        }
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
        flightlog::log_fault(hal::arch_name(), s.fault_vec, kt::vector_name(s.fault_vec),
                             s.fault_rip, s.fault_addr, s.fault_err,
                             static_cast<uint32_t>(s.last_cpu < 0 ? 0 : s.last_cpu), s.name, false);
    }
}
} // namespace

// Tela de panico (chamada pela arquitetura com tudo parado). Usa so o
// compositor ja iniciado; se falhar de novo, o texto ja saiu pela serial.
void kernel_panic_screen(const char* text) {
    static uint32_t once = 0;
    if (__atomic_exchange_n(&once, 1u, __ATOMIC_ACQ_REL)) return;
    flightlog::record_panic_text(text);
    (void)flightlog::persist_emergency_panic();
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
        router::global().poll(now_us);   // v2.6: NAT/DHCP da Ancoragem (no-op se parado)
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
        if (g_gl_ready) {                                 // v4.5 GiraLink L1: uma bomba por quadro
            uint64_t m0 = hal::read_ticks();
            g_gl_agent.step();
            uint64_t m1 = hal::read_ticks();
            L.busy += m1 - m0;
            g_sched.account(TaskScheduler::SVC_GIRALINK, m1 - m0);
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
            const uint64_t r_ms = L.freq ? ((r1 - r0) * 1000ULL) / L.freq : 0ULL;
            if (r_ms >= 80ULL) {
                flightlog::log_frame_stall(r_ms, "compositor_frame", g_desktop.focused_window(), g_stats.fps);
            }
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
            // [P-RING3-1, correcao P1-1 hon] Watchdog do primeiro processo:
            // 10 s sem EXIT -> KILLED (TIMEOUT) + linha na serial.
            const uint64_t tps = hal::ticks_per_second();
            ring3::watchdog_check(tps ? (hal::read_ticks() * 1000ULL) / tps : 0ULL);
        }
        // arredonda ao mais proximo: 60 oportunidades em 1,004 s sao 60 FPS, nao 59
        g_stats.fps = static_cast<uint32_t>((L.slots * L.freq + elapsed / 2) / elapsed);
        g_stats.redraw_fps = static_cast<uint32_t>((L.frames * L.freq + elapsed / 2) / elapsed);
        g_stats.frame_us = L.frames ? static_cast<uint32_t>((L.render_ticks * 1000000ULL / L.freq) / L.frames) : 0;
        g_sched.account(TaskScheduler::SVC_IDLE, idle_ticks);
        g_sched.roll_window(elapsed);
        power::manager().tick(static_cast<int64_t>(now / (L.freq ? L.freq : 1)));   // v1.9: estimativa + alertas
        g_desktop.on_second();
        // v4.8: resumo de desempenho no log de voo a cada 10 s (categoria PERF): quadro e CPU juntos, para ver no log do
        // notebook se os poucos FPS vem do desenho ou da CPU presa por PROCHOT/limite de energia.
        {
            static uint32_t perf_sec = 0;
            if (++perf_sec >= 10) {
                perf_sec = 0;
                char l[220]; l[0] = 0;
                auto num = [&](const char* k, uint64_t v, const char* u = "") { kstd::strcat_safe(l, k, sizeof l); kstd::cat_u64(l, v, sizeof l); kstd::strcat_safe(l, u, sizeof l); };
                num("fps=", g_stats.fps); num(" redesenhos/s=", g_stats.redraw_fps); num(" quadro_us=", g_stats.frame_us);
                num(" linhas_vram=", g_stats.present_rows); num(" cpu=", g_stats.cpu_pct_x10 / 10, "%");
                if (intelpm::manager().cpu().supported) {
                    const intelpm::Status ps = intelpm::manager().read();
                    if (ps.ok) {
                        num(" cpu_mhz=", static_cast<uint64_t>(ps.freq_eff_mhz));
                        if (ps.temp_c >= 0) num(" temp=", static_cast<uint64_t>(ps.temp_c), "C");
                        kstd::strcat_safe(l, ps.prochot_now ? " PROCHOT=ATIVO" : " PROCHOT=nao", sizeof l);
                        kstd::strcat_safe(l, ps.bd_prochot ? " bdprochot=obedece" : " bdprochot=ignora", sizeof l);
                        kstd::strcat_safe(l, ps.turbo_disabled ? " turbo=off" : " turbo=on", sizeof l);
                    }
                }
                flightlog::log(flightlog::Level::INFO, flightlog::Cat::PERF, l);
            }
        }
        // v4.8: NIC USB (ancoragem do celular) entra depois do boot. A pilha so olhava a placa do boot: troca quando a
        // atual nao tem link (o attach() reinicia o DHCP) e volta para ela se o celular sair.
        {
            usb_tether::UsbTetheringDriver& un = usb_tether::driver();
            auto& st = net::stack();
            if (un.link_up() && st.nic() != &un && (!st.nic() || !st.nic()->link_up())) {
                st.attach(&un);
                hal::serial_write("[GiraOS Elite] Rede: ancoragem USB ativa; pedindo DHCP ao celular\n");
            } else if (!un.link_up() && st.nic() == &un) {
                st.attach(hal::net_nic());
                hal::serial_write("[GiraOS Elite] Rede: ancoragem USB removida; voltando para a placa do boot\n");
            }
        }
        // v4.7.1: gravacao automatica periodica (5 s) ou urgente (1 s apos erro/anomalia).
        // Aqui a chamada roda no maximo 1 vez a cada 5 s: cada gravacao e sincrona (~1,2 MB pela FAT
        // + flush) e um quadro com render >= 250 ms ja gera ERROR, que forcaria uma gravacao por segundo.
        // shortcut: urgente pode atrasar ate 5 s; upgrade = gravacao incremental em flight_persist.hpp.
        {
            static uint32_t persist_sec = 0;
            if (++persist_sec >= 5) {
                persist_sec = 0;
                const uint64_t up_ms = L.freq ? ((now - L.start) * 1000ULL) / L.freq : 0ULL;
                (void)flightlog::persist_tick(up_ms);
            }
        }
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
// v4.5 GiraLink L1: acesso do Goose ao estado do agente (so leitura, exceto kill).
const giralink::AgentStatus& kernel_giralink_status() { return g_gl_agent.status(); }
void kernel_giralink_kill() { g_gl_agent.kill_switch(); }
void kernel_giralink_enable() { g_gl_agent.set_enabled(true); }
bool kernel_giralink_ready() { return g_gl_ready; }
OmniFS&             kernel_fs()         { return g_fs; }
Console&            kernel_console()    { return g_console; }
SystemStats&        kernel_stats()      { return g_stats; }
const DiskImportResult& kernel_disk_import() { return g_disk; }
MemoryManager&      kernel_mm()         { return g_mm; }
pmm::PhysicalMemoryManager& kernel_pmm()       { return pmm::global_pmm(); }
proc::ProcessTable&         kernel_procs()     { return g_proc_table; }
pf::FixupTable&             kernel_pf_fixups() { return g_pf_fixups; }
pf::FaultResult kernel_dispatch_page_fault(const pf::FaultContext& ctx) {
    if (ctx.from_user && ctx.pid != 0u) {
        return g_proc_table.handle_user_fault(ctx.pid, ctx);
    }
    return pf::handle_fault(ctx, &g_pf_fixups);
}
bool kernel_verify_process_wx(uint32_t pid) {
    size_t checked = 0;
    return g_proc_table.verify_process_wx(pid, &checked);
}
audio::Player&      kernel_player()     { return g_player; }
Settings&           kernel_settings()   { return g_settings; }

extern "C" void kernel_main(BootInfo* boot_info) {
    if (!boot_info || boot_info->magic != 0x474952414F53454CULL) {
        while (true) hal::cpu_relax();
    }
    kernel_init(boot_info);
    while (true) kernel_step();
}
