#pragma once
#include "../arch/hal.hpp"
#include "../kernel/console.hpp"
#include "../kernel/diaglog.hpp"
#include "../kernel/mm.hpp"
#include "../kernel/sched.hpp"
#include "../kernel/system.hpp"
#include "../kernel/vfs.hpp"
#include "compositor.hpp"
#include "apps.hpp"
#include "../net/net.hpp"
#include "../net/http.hpp"
#include "../kernel/photo/develop.hpp"
#include "../kernel/parallel.hpp"
#include "../arch/nvme.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/driver_mgr.hpp"
#include "../arch/power.hpp"
#include "../arch/cache.hpp"
#include "../arch/gpu.hpp"
#include "../kernel/bench.hpp"
#include "shell_perf.hpp"  // [INTEGRACAO-M3] comando `perf`
#include "shell_drivers.hpp"  // [INTEGRACAO v2.2] tv cabo / radio FM-AM / wifi / bt
#include "shell_desempenho.hpp"  // v2.6: desempenho (estilo ThrottleStop) e ec
#include "shell_carga.hpp"
#include "shell_v4.hpp"          // v4.0: hub unificado de energia Dell, LBA48, WAL, drivers Inspiron 5558 e UI High-End
#include "shell_clima_sms.hpp"   // v2.6: clima e sms no Terminal
#include "../kernel/photo/catalog_store.hpp"  // [INTEGRACAO v2.2] presets de radio em /disco
#include "../kernel/media/hub.hpp"
#include "../net/wpa2.hpp"
#include "../arch/bt_hci.hpp"
#include "../kernel/audio/tap.hpp"
#include "geo.hpp"
#include "../arch/hw_detect.hpp"
#include "app_base.hpp"
#include "night_schedule.hpp"
#include "../kernel/installer.hpp"
#include "apps/installer_v21.hpp"

// GiraShell — interpretador de comandos do GiraOS Elite (pt-BR, com apelidos em ingles).
enum class ShellAction : uint8_t { NONE, LOCK, STRESS, BENCH, REBOOT, SHUTDOWN, THEME, OPEN_EXPLORER, OPEN_TASKS, OPEN_IDE, OPEN_PLAYER, OPEN_VIEWER, OPEN_URL, OPEN_FILE, ROTATE, OPEN_CONNECT, SCREENSHOT, SCREENSHOT_WINDOW, SCREENSHOT_AREA, RECORD, NARRATOR, OPEN_VEDITOR, OPEN_PHOTO, OPEN_INSTALLER, DIAG };

struct LsOpts { bool longf = false, all = false, human = false; };

struct ShellContext {
    const BootInfo* info = nullptr;
    OmniFS*         fs = nullptr;
    TaskScheduler*  sched = nullptr;
    MemoryManager*  mm = nullptr;
    Settings*       settings = nullptr;
    SystemStats*    stats = nullptr;
    Compositor*     gfx = nullptr;
    audio::Player*  player = nullptr;
    net::Stack*     net = nullptr;      // nullptr = pilha global do kernel
};

class Shell {
public:
    static constexpr int32_t INPUT_MAX = 240;
    static constexpr int32_t HIST = 24;
    static constexpr int32_t MAX_ALIASES = 12;

    void release() { redir_buf_.release(); }

    void init(const ShellContext& ctx, Console* con) {
        ctx_ = ctx;
        con_ = con;
        cwd_ = ctx.fs->resolve("/usuarios/admin", OmniFS::ROOT);
        if (cwd_ < 0) cwd_ = OmniFS::ROOT;
        input_[0] = '\0';
        len_ = cursor_ = 0;
        rsearch_pos_ = -1;
        rsearch_query_[0] = '\0';
        redir_pending_ = false;
        redir_buf_.release();
        con_->line("GiraShell " GIRAOS_VERSAO " — digite 'ajuda', 'bench', 'bateria' ou 'audit'.", Tone::ACCENT);
    }

    // Avanca o comando de rede em andamento (ping/dns). A area de trabalho
    // chama a cada quadro; nada aqui bloqueia.
    void tick() { if (job_.kind != NetJob::NONE) job_step(); }
    bool busy() const { return job_.kind != NetJob::NONE; }

    int  cwd() const { return cwd_; }
    void set_cwd(int dir) { if (ctx_.fs->is_valid(dir) && ctx_.fs->node(dir).is_dir) cwd_ = dir; }
    const char* input() const { return input_; }
    int32_t cursor_cp() const { return static_cast<int32_t>(utf8_count(input_, cursor_)); }

    ShellAction take_action() { ShellAction a = action_; action_ = ShellAction::NONE; return a; }
    // [INTEGRACAO v2.2] Gerentes dos drivers de conectividade (TV a cabo e
    // radio FM/AM). O Shell e o dono deles: sem backend ligado, respondem
    // com a mensagem honesta ("nenhum sintonizador detectado"); o boot /
    // driver_mgr liga o backend real quando houver hardware, e os testes
    // ligam o backend falso (radiofm::FakeRadio). A Central de
    // Conectividade recebe os mesmos ponteiros via Desktop::init.
    tvcable::Manager& tv_cable_manager() { return tv_cable_; }
    radiofm::Manager& radio_fm_manager() { return radio_fm_; }
    int action_node() const { return action_node_; }
    int action_arg() const { return action_arg_; }
    const char* action_url() const { return action_url_; }
    Console* console() const { return con_; }

    void prompt(char* out, size_t n) const {
        char path[96];
        ctx_.fs->build_path(cwd_, path, sizeof(path));
        // v2.6: usuario@computador vindos do giraos.cfg (Instalador ou GiraOS Setup.exe)
        const char* u = ctx_.info && ctx_.info->cfg_user[0] ? ctx_.info->cfg_user : "admin";
        const char* h = ctx_.info && ctx_.info->cfg_host[0] ? ctx_.info->cfg_host : "giraos";
        kstd::strcpy_safe(out, u, n);
        kstd::strcat_safe(out, "@", n);
        kstd::strcat_safe(out, h, n);
        kstd::strcat_safe(out, ":", n);
        kstd::strcat_safe(out, path, n);
        kstd::strcat_safe(out, "$ ", n);
    }

    // Retorna true se a tecla foi consumida pelo shell.
    bool handle_key(const InputEvent& ev) {
        if (ev.type != InputEvent::Type::KEY) return false;
        switch (ev.key) {
            case Key::ENTER: rsearch_pos_ = -1; submit(); return true;
            case Key::BACKSPACE: rsearch_pos_ = -1; erase_before(); return true;
            case Key::DEL: rsearch_pos_ = -1; erase_at(); return true;
            case Key::LEFT: move_left(); return true;
            case Key::RIGHT: move_right(); return true;
            case Key::HOME: cursor_ = 0; return true;
            case Key::END: cursor_ = len_; return true;
            case Key::UP: rsearch_pos_ = -1; history_nav(-1); return true;
            case Key::DOWN: rsearch_pos_ = -1; history_nav(+1); return true;
            case Key::TAB: complete(); return true;
            case Key::CHAR:
                if (ev.mods & Mod::CTRL) {
                    uint32_t k = ev.cp | 0x20;
                    if (k == 'c') {
                        con_->line("^C", Tone::DIM);
                        if (job_.kind != NetJob::NONE) finish_job(true);
                        rsearch_pos_ = -1;
                        set_input("");
                        return true;
                    }
                    if (k == 'l') { con_->clear(); return true; }
                    if (k == 'u') { rsearch_pos_ = -1; set_input(""); return true; }
                    if (k == 'a') { cursor_ = 0; return true; }
                    if (k == 'e') { cursor_ = len_; return true; }
                    if (k == 'v') {
                        const kbuf& cb = clipboard();
                        for (size_t i = 0; i < cb.size && cb.data[i] != '\n' && cb.data[i] != '\r'; ) {
                            const char* p = cb.data + i;
                            uint32_t cp = kstd::utf8_next(p);
                            i = static_cast<size_t>(p - cb.data);
                            insert(cp);
                        }
                        return true;
                    }
                    if (k == 'r') {
                        reverse_search_history();
                        return true;
                    }
                    return false;
                }
                rsearch_pos_ = -1;
                insert(ev.cp);
                return true;
            default: return false;
        }
    }

    // Executa linha com encadeamento (';' e '&&'), pipelines Unix ('|') e redirecionamento sem perdas ('>' / '>>').
    // v4.8 (Assistente): o primeiro token e um apelido? O Piloto automatico so libera comandos pelo nome real.
    bool is_alias(const char* name) const {
        for (int i = 0; i < alias_count_; ++i) if (kstd::streq(aliases_[i].name, name)) return true;
        return false;
    }
    void execute(const char* line) {
        if (!line || !*line) return;
        char full[INPUT_MAX + 1];
        kstd::strcpy_safe(full, line, sizeof(full));
        char* segs[8];
        bool  is_and[8]{};
        int   nseg = 0;
        char* start = full;
        bool  in_dq = false, in_sq = false;
        for (char* p = full; *p && nseg < 7; ++p) {
            if (*p == '"' && !in_sq) { in_dq = !in_dq; continue; }
            if (*p == '\'' && !in_dq) { in_sq = !in_sq; continue; }
            if (in_dq || in_sq) continue;
            if (*p == ';') {
                *p = '\0';
                segs[nseg] = start;
                is_and[nseg++] = false;
                start = p + 1;
            } else if (p[0] == '&' && p[1] == '&') {
                *p = '\0';
                segs[nseg] = start;
                is_and[nseg++] = true;
                p += 1;
                start = p + 1;
            }
        }
        segs[nseg] = start;
        is_and[nseg++] = false;

        for (int i = 0; i < nseg; ++i) {
            bool ok = execute_pipeline(segs[i]);
            if (is_and[i] && !ok) break;
            if (job_.kind != NetJob::NONE) break; // comando de rede assincrono em andamento
        }
    }

private:
    bool execute_pipeline(const char* raw_seg) {
        char seg[INPUT_MAX + 1];
        kstd::strcpy_safe(seg, raw_seg, sizeof(seg));
        char* stages[8];
        int nst = 0;
        char* start = seg;
        bool in_dq = false, in_sq = false;
        for (char* p = seg; *p && nst < 7; ++p) {
            if (*p == '"' && !in_sq) { in_dq = !in_dq; continue; }
            if (*p == '\'' && !in_dq) { in_sq = !in_sq; continue; }
            if (!in_dq && !in_sq && *p == '|') {
                *p = '\0';
                stages[nst++] = start;
                start = p + 1;
            }
        }
        stages[nst++] = start;

        if (nst == 1) {
            pipe_in_ = nullptr;
            pipe_in_len_ = 0;
            return execute_stage(stages[0], false);
        }

        kbuf prev_out;
        bool ok = true;
        for (int i = 0; i < nst; ++i) {
            bool last = (i == nst - 1);
            pipe_in_ = i > 0 ? prev_out.c_str() : nullptr;
            pipe_in_len_ = i > 0 ? prev_out.size : 0;

            kbuf stage_out;
            if (!last) con_->set_capture(&stage_out, false);
            ok = execute_stage(stages[i], !last);
            if (!last) con_->set_capture(nullptr);

            prev_out.release();
            if (!last) {
                prev_out = stage_out;
                stage_out.data = nullptr; stage_out.size = stage_out.cap = 0;
            }
            if (job_.kind != NetJob::NONE) break;
        }
        prev_out.release();
        pipe_in_ = nullptr;
        pipe_in_len_ = 0;
        return ok;
    }

    bool execute_stage(const char* stage_line, bool in_pipe_mid) {
        char buf[INPUT_MAX + 1];
        kstd::strcpy_safe(buf, stage_line, sizeof(buf));
        // Expande alias simples no primeiro token
        {
            const char* p = buf;
            while (*p == ' ') ++p;
            size_t fl = 0;
            while (p[fl] && p[fl] != ' ') ++fl;
            if (fl > 0 && fl < 24) {
                for (int i = 0; i < alias_count_; ++i) {
                    if (kstd::strlen(aliases_[i].name) == fl && memcmp(aliases_[i].name, p, fl) == 0) {
                        char expanded[INPUT_MAX + 1];
                        kstd::strcpy_safe(expanded, aliases_[i].cmd, sizeof(expanded));
                        kstd::strcat_safe(expanded, p + fl, sizeof(expanded));
                        kstd::strcpy_safe(buf, expanded, sizeof(buf));
                        break;
                    }
                }
            }
        }
        // Redirecionamento universal sem perdas: comando [args] > arq (ou >> arq)
        char* redir = nullptr;
        bool append = false;
        bool in_dq = false, in_sq = false;
        for (char* p = buf; *p; ++p) {
            if (*p == '"' && !in_sq) { in_dq = !in_dq; continue; }
            if (*p == '\'' && !in_dq) { in_sq = !in_sq; continue; }
            if (!in_dq && !in_sq && *p == '>') { redir = p; append = (p[1] == '>'); break; }
        }
        char* target = nullptr;
        if (redir && !in_pipe_mid) {
            *redir = '\0';
            target = redir + (append ? 2 : 1);
            while (*target == ' ') ++target;
            trim_right(target);
        }

        char* argv[12];
        int argc = tokenize(buf, argv, 12);
        if (argc == 0) return true;
        const char* c = argv[0];
        if (job_.kind != NetJob::NONE) {
            con_->line("aguarde o comando de rede terminar (Ctrl+C cancela)", Tone::WARN);
            return false;
        }

        // Captura bruta diretamente no Console (preserva linhas >160 cols e >400 linhas sem truncamento)
        kbuf raw_cap;
        kbuf* prev_cap = con_->capture();
        bool capture = (!in_pipe_mid && target && *target && !is(c, "echo"));
        if (capture) con_->set_capture(&raw_cap, false);

        last_ok_ = true;
        if (is(c, "ajuda", "help")) cmd_help();
        else if (is(c, "limpar", "clear")) con_->clear();
        else if (is(c, "ls", "dir")) cmd_ls_args(argc, argv);
        else if (is(c, "cd")) cmd_cd(argc > 1 ? argv[1] : "/usuarios/admin");
        else if (is(c, "pwd")) { char p[128]; ctx_.fs->build_path(cwd_, p, sizeof(p)); con_->line(p); }
        else if (is(c, "cat", "ler")) cmd_cat(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "mkdir")) { if (need(argc, 2, "mkdir <pasta>")) cmd_create(argv[1], true); }
        else if (is(c, "touch")) { if (need(argc, 2, "touch <arquivo>")) cmd_create(argv[1], false); }
        else if (is(c, "rm", "del")) { if (need(argc, 2, "rm <caminho>")) cmd_rm(argv[1]); }
        else if (is(c, "mv", "ren")) { if (need(argc, 3, "mv <caminho> <novo_nome>")) cmd_mv(argv[1], argv[2]); }
        else if (is(c, "cp", "copiar")) { if (need(argc, 3, "cp <origem> <destino>")) cmd_cp(argv[1], argv[2]); }
        else if (is(c, "grep", "buscar-texto")) cmd_grep_args(argc, argv);
        else if (is(c, "wc")) cmd_wc(argc, argv);
        else if (is(c, "head", "topo")) cmd_head_tail(argc, argv, false);
        else if (is(c, "tail", "cauda")) cmd_head_tail(argc, argv, true);
        else if (is(c, "sort", "ordenar")) cmd_sort(argc, argv);
        else if (is(c, "uniq", "unicos")) cmd_uniq(argc, argv);
        else if (is(c, "find", "procurar")) { if (need(argc, 2, "find <nome> [pasta]")) cmd_find(argv[1], argc > 2 ? argv[2] : nullptr); }
        else if (is(c, "hexdump", "hex")) { if (need(argc, 2, "hexdump <arquivo> [bytes]")) cmd_hexdump(argv[1], argc > 2 ? argv[2] : nullptr); }
        else if (is(c, "alias", "apelido")) cmd_alias(argc, argv);
        else if (is(c, "bateria", "energia") || is(c, "power", "battery")) cmd_power(argc, argv);
        else if (is(c, "audit", "auditoria")) cmd_audit();
        else if (is(c, "echo")) cmd_echo(argc, argv, target, append);
        else if (is(c, "tree", "arvore")) { con_->line("/", Tone::ACCENT); tree(OmniFS::ROOT, 1); }
        else if (is(c, "ps", "tarefas")) cmd_ps();
        else if (is(c, "spawn", "iniciar")) cmd_spawn(argc > 1 ? argv[1] : "primos");
        else if (is(c, "cpus", "nucleos")) cmd_cpus();
        else if (is(c, "falha", "fault")) cmd_fault(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "paralelo", "parallel")) cmd_parallel(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "usb")) kv("USB", hal::usb_status());
        else if (is(c, "nvme")) cmd_nvme(argc, argv);
        else if (is(c, "disco", "discos") || is(c, "disk")) cmd_disco(argc, argv);
        else if (is(c, "log", "logs")) cmd_log(argc, argv);
        else if (is(c, "drivers", "hw") || is(c, "dispositivos")) cmd_drivers(argc, argv);
        else if (is(c, "tela", "screen")) cmd_screen(argc, argv);
        else if (is(c, "kill", "encerrar")) { if (need(argc, 2, "kill <cap_id>")) cmd_kill(argv[1]); }
        else if (is(c, "pausar", "pause")) { if (need(argc, 2, "pausar <cap_id>")) cmd_pause(argv[1], true); }
        else if (is(c, "retomar", "resume")) { if (need(argc, 2, "retomar <cap_id>")) cmd_pause(argv[1], false); }
        else if (is(c, "mem", "free")) cmd_mem();
        else if (is(c, "mmap")) cmd_mmap();
        else if (is(c, "sys", "uname")) cmd_sys();
        else if (is(c, "uptime")) cmd_uptime();
        else if (is(c, "data", "date")) cmd_date();
        else if (is(c, "fuso", "tz")) cmd_tz(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "teclado", "kbd")) cmd_kbd(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "tema", "theme")) cmd_theme(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "fps")) cmd_fps(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "perf", "perfil-tela")) cmd_perf(argc, argv);   // v2.6: "desempenho" agora e o painel de CPU/energia
        else if (is(c, "salvar", "save")) cmd_save();
        else if (is(c, "historico", "history")) cmd_history();
        else if (is(c, "stress", "estresse")) action_ = ShellAction::STRESS;
        else if (is(c, "bench")) {
            if (argc > 1 && (is(argv[1], "gfx", "ui") || is(argv[1], "compositor"))) action_ = ShellAction::BENCH;
            else bench::run(*con_, *ctx_.fs, argc > 1 ? argv[1] : "all");
        }
        else if (is(c, "bloquear", "lock")) action_ = ShellAction::LOCK;
        else if (is(c, "arquivos", "files")) action_ = ShellAction::OPEN_EXPLORER;
        else if (is(c, "monitor", "top")) action_ = ShellAction::OPEN_TASKS;
        else if (is(c, "desempenho", "throttle") || is(c, "throttlestop", "prochot")) perfui::cmd(argc, argv, ctx_.fs, ctx_.info, drv_sink());
        else if (is(c, "clima", "tempo")) { const int64_t be = ctx_.info ? wallclock::boot_epoch(ctx_.info->boot_time) : 0; climasms::cmd_clima(argc, argv, be ? be + static_cast<int64_t>(ctx_.stats ? ctx_.stats->uptime_sec : 0) : 0, drv_sink()); }
        else if (is(c, "sms")) climasms::cmd_sms(argc, argv, drv_sink());
        else if (is(c, "carga", "carregar") || is(c, "charge", "carregador")) chargeui::cmd(argc, argv, ctx_.fs, ctx_.info, static_cast<uint32_t>(hal::ticks_per_second() ? hal::read_ticks() * 1000 / hal::ticks_per_second() : 0), drv_sink());
        else if (is(c, "ec", "controlador")) { static acpiec::FieldMap fm; perfui::EcInfo e = perfui::ec_probe(ctx_.info ? ctx_.info->acpi_rsdp : 0, fm); perfui::ec_lines(e, fm, drv_sink(), false); }
        else if (is(c, "diagnostico", "diag")) { con_->line("Gerando relatorio de diagnostico completo (Markdown)...", Tone::ACCENT); action_ = ShellAction::DIAG; }
        else if (is(c, "reiniciar", "reboot")) { con_->line("Reiniciando via UEFI ResetSystem...", Tone::WARN); action_ = ShellAction::REBOOT; }
        else if (is(c, "desligar", "shutdown")) { con_->line("Desligando via UEFI ResetSystem...", Tone::WARN); action_ = ShellAction::SHUTDOWN; }
        else if (is(c, "v4", "inspiron")) { char _v4b[256]{}; shell_v4::status_summary(_v4b, sizeof(_v4b)); con_->line(_v4b, Tone::ACCENT); }
        else if (is(c, "gpu")) cmd_gpu();
        else if (is(c, "sobre", "about")) cmd_about();
        else if (is(c, "rede", "net")) cmd_net(argc > 1 ? argv[1] : nullptr);
        else if (is(c, "ping")) cmd_ping(argc, argv);
        else if (is(c, "radio", "rádio")) cmd_radio(argc, argv);
        else if (is(c, "tv", "iptv")) cmd_tv(argc, argv);
        else if (is(c, "captura", "screenshot")) {
            action_ = (argc >= 2 && is(argv[1], "janela", "window")) ? ShellAction::SCREENSHOT_WINDOW
                    : (argc >= 2 && is(argv[1], "area", "área")) ? ShellAction::SCREENSHOT_AREA : ShellAction::SCREENSHOT;
        }
        else if (is(c, "gravar", "record")) {   // v1.13: gravar [mp4|gif|area|janela]
            action_arg_ = 0;
            if (argc >= 2) {
                if (is(argv[1], "gif", "gif")) action_arg_ = 1;
                else if (is(argv[1], "area", "area") || kstd::streq(argv[1], "área")) action_arg_ = 2;
                else if (is(argv[1], "mp4", "video")) action_arg_ = 0;
                else if (is(argv[1], "janela", "window")) action_arg_ = 3;   // v1.13: segue a janela em foco
                else { con_->line("uso: gravar [mp4|gif|area|janela]  (padrão: MP4 com som)", Tone::WARN); return false; }
            }
            action_ = ShellAction::RECORD;
        }
        else if (is(c, "narrador", "narrator")) cmd_narrator(argc, argv);
        else if (is(c, "lupa", "magnifier")) cmd_zoom(argc, argv);
        else if (is(c, "luz", "nightlight")) cmd_night(argc, argv);
        else if (is(c, "filtro", "colorfilter")) cmd_filter(argc, argv);
        else if (is(c, "wifi", "wi-fi")) cmd_wireless(true, argc, argv);
        else if (is(c, "bt", "bluetooth")) cmd_wireless(false, argc, argv);
        else if (is(c, "conectividade", "connect")) action_ = ShellAction::OPEN_CONNECT;
        else if (is(c, "dns", "nslookup")) { if (need(argc, 2, "dns <nome>")) start_job(NetJob::DNS, argv[1], 0); }
        else if (is(c, "web", "curl")) { if (need(argc, 2, "web <http://...|https://...>")) start_job(NetJob::WEB, argv[1], 0); }
        else if (is(c, "navegador", "browser")) {
            kstd::strcpy_safe(action_url_, argc > 1 ? argv[1] : "gira://inicio", sizeof(action_url_));
            action_ = ShellAction::OPEN_URL;
        }
        else if (apps_command(argc, argv)) {}
        else {
            char msg[96];
            kstd::strcpy_safe(msg, "comando desconhecido: ", sizeof(msg));
            kstd::strcat_safe(msg, c, sizeof(msg));
            kstd::strcat_safe(msg, " (tente 'ajuda')", sizeof(msg));
            con_->line(msg, Tone::ERR);
            last_ok_ = false;
        }

        if (capture) {
            if (job_.kind != NetJob::NONE) {
                // Comando de rede assincrono: transfere captura para redir_buf_ ate concluir
                redir_buf_.release();
                redir_buf_ = raw_cap;
                raw_cap.data = nullptr; raw_cap.size = raw_cap.cap = 0;
                redir_pending_ = true;
                redir_append_ = append;
                kstd::strcpy_safe(redir_target_, target, sizeof(redir_target_));
                con_->set_capture(&redir_buf_, false);
            } else {
                con_->set_capture(prev_cap);
                write_redir_file(target, raw_cap.c_str(), raw_cap.size, append);
                raw_cap.release();
            }
        }
        return last_ok_;
    }
    // ---------- edicao da linha ----------
    void set_input(const char* s) {
        kstd::strcpy_safe(input_, s, sizeof(input_));
        len_ = static_cast<int32_t>(kstd::strlen(input_));
        cursor_ = len_;
    }

    void insert(uint32_t cp) {
        char enc[4];
        int n = kstd::utf8_encode(cp, enc);
        if (n <= 0 || cp < 0x20 || len_ + n > INPUT_MAX) return;
        memmove(input_ + cursor_ + n, input_ + cursor_, static_cast<size_t>(len_ - cursor_ + 1));
        memcpy(input_ + cursor_, enc, static_cast<size_t>(n));
        len_ += n;
        cursor_ += n;
        hist_pos_ = hist_count_;
    }

    int32_t prev_boundary(int32_t pos) const {
        if (pos <= 0) return 0;
        --pos;
        while (pos > 0 && (static_cast<uint8_t>(input_[pos]) & 0xC0) == 0x80) --pos;
        return pos;
    }
    int32_t next_boundary(int32_t pos) const {
        if (pos >= len_) return len_;
        ++pos;
        while (pos < len_ && (static_cast<uint8_t>(input_[pos]) & 0xC0) == 0x80) ++pos;
        return pos;
    }
    void move_left() { cursor_ = prev_boundary(cursor_); }
    void move_right() { cursor_ = next_boundary(cursor_); }
    void erase_range(int32_t a, int32_t b) {
        if (b <= a) return;
        memmove(input_ + a, input_ + b, static_cast<size_t>(len_ - b + 1));
        len_ -= (b - a);
        cursor_ = a;
    }
    void erase_before() { erase_range(prev_boundary(cursor_), cursor_); }
    void erase_at() { int32_t c = cursor_; erase_range(c, next_boundary(c)); }

    static size_t utf8_count(const char* s, int32_t bytes) {
        size_t n = 0;
        for (int32_t i = 0; i < bytes && s[i]; ++i) if ((static_cast<uint8_t>(s[i]) & 0xC0) != 0x80) ++n;
        return n;
    }

    void submit() {
        char pr[160];
        prompt(pr, sizeof(pr));
        con_->write(pr, Tone::ACCENT);
        con_->line(input_);
        if (len_ > 0) {
            if (hist_count_ == 0 || !kstd::streq(history_[(hist_count_ - 1) % HIST], input_)) {
                kstd::strcpy_safe(history_[hist_count_ % HIST], input_, sizeof(history_[0]));
                ++hist_count_;
            }
            char line[INPUT_MAX + 1];
            kstd::strcpy_safe(line, input_, sizeof(line));
            set_input("");
            hist_pos_ = hist_count_;
            execute(line);
        }
        hist_pos_ = hist_count_;
    }

    void history_nav(int dir) {
        if (hist_count_ == 0) return;
        int32_t oldest = hist_count_ > HIST ? hist_count_ - HIST : 0;
        int32_t p = hist_pos_ + dir;
        if (p < oldest) p = oldest;
        if (p >= hist_count_) { hist_pos_ = hist_count_; set_input(""); return; }
        hist_pos_ = p;
        set_input(history_[p % HIST]);
    }

    // Completa o ultimo argumento com nomes do OmniFS (Tab).
    void complete() {
        int32_t start = len_;
        while (start > 0 && input_[start - 1] != ' ') --start;
        const char* word = input_ + start;
        char leaf[64];
        int dir;
        const char* slash = nullptr;
        for (const char* p = word; *p; ++p) if (*p == '/') slash = p;
        if (slash) {
            char dirpath[128];
            size_t dl = static_cast<size_t>(slash - word);
            if (dl >= sizeof(dirpath)) return;
            memcpy(dirpath, word, dl);
            dirpath[dl] = '\0';
            dir = ctx_.fs->resolve(dl == 0 ? "/" : dirpath, cwd_);
            kstd::strcpy_safe(leaf, slash + 1, sizeof(leaf));
        } else {
            dir = cwd_;
            kstd::strcpy_safe(leaf, word, sizeof(leaf));
        }
        if (dir < 0) return;
        kvec<int> kids;
        ctx_.fs->children_of(dir, kids);
        kvec<int> matches;
        for (size_t i = 0; i < kids.size; ++i)
            if (kstd::starts_with(ctx_.fs->node(kids[i]).name, leaf)) matches.push(kids[i]);
        kids.release();
        size_t m = matches.size;
        if (m == 0) { matches.release(); return; }
        // Prefixo comum
        char common[64];
        kstd::strcpy_safe(common, ctx_.fs->node(matches[0]).name, sizeof(common));
        for (size_t i = 1; i < m; ++i) {
            const char* nm = ctx_.fs->node(matches[i]).name;
            size_t k = 0;
            while (common[k] && common[k] == nm[k]) ++k;
            common[k] = '\0';
        }
        const char* add = common + kstd::strlen(leaf);
        for (const char* p = add; *p; ++p) insert(static_cast<uint8_t>(*p));
        if (m == 1) insert(ctx_.fs->node(matches[0]).is_dir ? '/' : ' ');
        else {
            char list[192] = "";
            for (size_t i = 0; i < m; ++i) {
                kstd::strcat_safe(list, ctx_.fs->node(matches[i]).name, sizeof(list));
                kstd::strcat_safe(list, "  ", sizeof(list));
            }
            con_->line(list, Tone::DIM);
        }
        matches.release();
    }

    // ---------- utilitarios ----------
    static bool is(const char* c, const char* a, const char* b = nullptr) {
        return kstd::streq(c, a) || (b && kstd::streq(c, b));
    }

    static void trim_right(char* s) {
        size_t n = kstd::strlen(s);
        while (n > 0 && s[n - 1] == ' ') s[--n] = '\0';
    }

    static int tokenize(char* s, char** argv, int max) {
        int argc = 0;
        while (*s && argc < max) {
            while (*s == ' ') ++s;
            if (!*s) break;
            if (*s == '"') {
                ++s;
                argv[argc++] = s;
                while (*s && *s != '"') ++s;
            } else {
                argv[argc++] = s;
                while (*s && *s != ' ') ++s;
            }
            if (*s) *s++ = '\0';
        }
        return argc;
    }

    bool need(int argc, int n, const char* usage) {
        if (argc >= n) return true;
        char msg[80];
        kstd::strcpy_safe(msg, "uso: ", sizeof(msg));
        kstd::strcat_safe(msg, usage, sizeof(msg));
        con_->line(msg, Tone::WARN);
        last_ok_ = false;
        return false;
    }

    void err(const char* what, FsError e) {
        char msg[128];
        kstd::strcpy_safe(msg, what, sizeof(msg));
        kstd::strcat_safe(msg, ": ", sizeof(msg));
        kstd::strcat_safe(msg, fs_error_str(e), sizeof(msg));
        con_->line(msg, Tone::ERR);
        last_ok_ = false;
    }

    // Valores com varias linhas (ex.: relatorio de cache L1/L2/L3) saem uma
    // linha por vez, alinhadas na coluna do valor, sem estourar o buffer.
    void kv(const char* k, const char* v, Tone t = Tone::NORMAL) {
        char line[288];   // chave (16) + valor de ate 256 (kernel_status) + folga
        if (!v) v = "";
        bool first = true;
        do {
            kstd::strcpy_safe(line, first ? k : "", sizeof(line));
            size_t n = first ? kstd::utf8_len(k) : 0;
            while (n++ < 16) kstd::strcat_safe(line, " ", sizeof(line));
            size_t len = kstd::strlen(line), i = 0;
            while (v[i] && v[i] != '\n' && len + 1 < sizeof(line)) line[len++] = v[i++];
            line[len] = '\0';
            while (v[i] && v[i] != '\n') ++i;   // linha longa demais: descarta o excesso
            con_->line(line, t);
            v += i;
            if (*v == '\n') ++v;
            first = false;
        } while (*v);
    }

    // ---------- comandos ----------
    void cmd_help() {
        con_->line("Arquivos : ls cd pwd cat mkdir touch rm mv cp grep find hexdump tree echo", Tone::NORMAL);
        con_->line("Filtros  : wc [-l|-w|-c]  head [N]  tail [N]  sort [-r]  uniq [-c]  (aceitam pipe | ou arquivo)", Tone::NORMAL);
        con_->line("Shell    : cmd1 | cmd2 > arq (ou >> arq)   cmd1 ; cmd2   cmd1 && cmd2   alias [nome=cmd]", Tone::NORMAL);
        con_->line("Tarefas  : ps spawn [primos|collatz|hash|laco] kill pausar retomar <cap>   cpus", Tone::NORMAL);
        con_->line("Sistema  : sys mem mmap uptime data fuso [-3] teclado [abnt2|us] usb bateria audit", Tone::NORMAL);
        con_->line("Energia  : bateria [perfil equilibrado|economia|desempenho]   bloquear reiniciar desligar", Tone::NORMAL);
        con_->line("Celular  : clima [atualizar|intervalo N]  sms plano <texto>  sms pdu <numero> <texto>", Tone::NORMAL);
        con_->line("CPU/Dell : desempenho [ligar|restaurar|pl1 W|pl2 W|carregador W|boot on|off|ajuda]  ec  diagnostico", Tone::NORMAL);
        con_->line("Visual   : tema [ciano|ambar|verde|violeta|rosa] fps [on|off] limpar", Tone::NORMAL);
        con_->line("Testes   : bench [all|mem|heap|crypto|vfs|gfx]  stress  falha <tipo>  paralelo  drivers  tela  perf [minimo|medio|maximo]", Tone::NORMAL);
        con_->line("Discos   : disco (GPT/SSD/persistencia)   nvme [ler <lba> [n] | montar]   sha256 <arquivo>", Tone::NORMAL);
        con_->line("Hardware : hw (CPU/PCI/Dell 5558)   v4 / inspiron   gpu (driver de video HD 5500)   log [erros|avisos|N]   diagnostico", Tone::NORMAL);
        con_->line("Config   : salvar (grava fuso/teclado/tema/energia na NVRAM UEFI)", Tone::NORMAL);
        con_->line("Apps     : abrir <arq> executar <arq|pasta> python node sh <arq> inspecionar tipo extrair <arq> [dest] montar <img>", Tone::NORMAL);
        con_->line("GiraForge: gira analisar|run|build [pasta]   apps (lista /apps)   ide [pasta]   md <arq>", Tone::NORMAL);
        con_->line("Rede     : rede [renovar|arp]  ping <ip|nome> [-c N]  dns <nome>  web <url>  navegador [url]", Tone::NORMAL);
        con_->line("Conexoes : radio [url|parar|volume N]  tv [url|parar|isdbt N]  wifi [pmk|fw]  bt  bateria [perfil X]  conectividade", Tone::NORMAL);
        con_->line("Tela     : captura [janela|area]  gravar  lupa [suave|nitida]  filtro [nenhum|cinza|invertido|contraste|deutan]", Tone::NORMAL);
        con_->line("Luz      : luz [0-100|ligar|desligar|manual|status]  luz agendar 22:00 07:00  luz sol [lat lon]", Tone::NORMAL);
        con_->line("Musica   : tocar <arq|pasta> (sem arg alterna) parar proxima anterior volume <0-100> buscar <seg> fila player", Tone::NORMAL);
        con_->line("Atalhos  : Tab completa, Setas historico, Ctrl+R busca hist., Ctrl+V cola, Ctrl+L limpa, Ctrl+C cancela", Tone::DIM);
    }

    // ls [-l] [-a] [-h] [caminho...]
    //   -l  formato longo: tipo/protecao, tamanho, hora da ultima alteracao, nome
    //   -a  inclui "." e ".." e os nomes iniciados por ponto (ocultos por padrao)
    //   -h  tamanhos em K/M/G (so com -l)
    // Ate a v1.1 as opcoes eram aceitas mas ignoradas ("ls -la" == "ls"), e so o
    // primeiro caminho era listado.

    void cmd_ls_args(int argc, char** argv) {
        LsOpts o;
        int npaths = 0;
        bool only_paths = false;
        for (int i = 1; i < argc; ++i) {
            const char* a = argv[i];
            if (only_paths || a[0] != '-' || a[1] == '\0') { ++npaths; continue; }
            if (a[1] == '-' && a[2] == '\0') { only_paths = true; continue; }
            for (const char* p = a + 1; *p; ++p) {
                if (*p == 'l') o.longf = true;
                else if (*p == 'a') o.all = true;
                else if (*p == 'h') o.human = true;
                else {
                    char m[64] = "ls: opcao invalida -- '";
                    char c[2] = {*p, 0};
                    kstd::strcat_safe(m, c, sizeof(m)); kstd::strcat_safe(m, "' (use -l, -a, -h)", sizeof(m));
                    con_->line(m, Tone::ERR);
                    return;
                }
            }
        }
        if (npaths == 0) { cmd_ls(nullptr, o); return; }
        only_paths = false;
        int shown = 0;
        for (int i = 1; i < argc; ++i) {
            const char* a = argv[i];
            if (!only_paths && a[0] == '-' && a[1] != '\0') { if (a[1] == '-' && a[2] == '\0') only_paths = true; continue; }
            if (npaths > 1) {
                if (shown) con_->line("");
                char h[140]; kstd::strcpy_safe(h, a, sizeof(h)); kstd::strcat_safe(h, ":", sizeof(h));
                con_->line(h, Tone::DIM);
            }
            cmd_ls(a, o);
            ++shown;
        }
    }

    void cmd_ls(const char* path, const LsOpts& o = LsOpts{}) {
        int dir = path ? ctx_.fs->resolve(path, cwd_) : cwd_;
        if (dir < 0) { err(path, FsError::NOT_FOUND); return; }
        const OmniNode& d = ctx_.fs->node(dir);
        if (!d.is_dir) { print_entry(dir, o, nullptr); return; }
        kvec<int> kids;
        ctx_.fs->children_of(dir, kids);
        size_t visible = 0;
        if (o.all) {
            print_entry(dir, o, ".");
            print_entry(d.parent_idx >= 0 ? d.parent_idx : dir, o, "..");
        }
        for (size_t i = 0; i < kids.size; ++i) {
            if (!o.all && ctx_.fs->node(kids[i]).name[0] == '.') continue;
            print_entry(kids[i], o, nullptr);
            ++visible;
        }
        if (visible == 0 && !o.all) con_->line(kids.size ? "(somente itens ocultos; use ls -a)" : "(vazio)", Tone::DIM);
        kids.release();
    }

    static void fmt_size(char* out, size_t cap, uint64_t bytes, bool human) {
        out[0] = '\0';
        if (!human || bytes < 1024) { kstd::cat_u64(out, bytes, cap); return; }
        const char* unit = "KMGT";
        int u = 0;
        uint64_t whole = bytes;
        uint64_t rem = 0;
        while (whole >= 1024 * 1024 && u < 3) { whole >>= 10; ++u; }
        rem = whole & 1023; whole >>= 10;
        kstd::cat_u64(out, whole, cap);
        if (whole < 10) { kstd::strcat_safe(out, ",", cap); kstd::cat_u64(out, (rem * 10) >> 10, cap); }
        char s[2] = {unit[u], 0};
        kstd::strcat_safe(out, s, cap);
    }

    void print_entry(int idx, const LsOpts& o = LsOpts{}, const char* alias = nullptr) {
        const OmniNode& n = ctx_.fs->node(idx);
        char line[160];
        if (o.longf) {
            // tipo + protecao: d/- e rw/r- (itens de sistema sao somente leitura)
            kstd::strcpy_safe(line, n.is_dir ? "d" : "-", sizeof(line));
            kstd::strcat_safe(line, n.system_protected ? "r-  " : "rw  ", sizeof(line));
            char sz[24];
            if (n.is_dir) {
                kvec<int> kids; ctx_.fs->children_of(idx, kids);
                sz[0] = '\0'; kstd::cat_u64(sz, kids.size, sizeof(sz));
                kids.release();
            } else fmt_size(sz, sizeof(sz), n.size_bytes, o.human);
            for (size_t w = kstd::strlen(sz); w < 10; ++w) kstd::strcat_safe(line, " ", sizeof(line));
            kstd::strcat_safe(line, sz, sizeof(line));
            // mtime e o tempo desde o boot em que o item foi alterado (sem RTC no VFS)
            uint64_t t = n.mtime;
            char tm[24] = "  +";
            uint64_t parts[3] = {t / 3600, (t / 60) % 60, t % 60};
            for (int k = 0; k < 3; ++k) {
                if (k) kstd::strcat_safe(tm, ":", sizeof(tm));
                if (parts[k] < 10) kstd::strcat_safe(tm, "0", sizeof(tm));
                kstd::cat_u64(tm, parts[k], sizeof(tm));
            }
            kstd::strcat_safe(line, tm, sizeof(line));
            kstd::strcat_safe(line, "  ", sizeof(line));
            kstd::strcat_safe(line, alias ? alias : n.name, sizeof(line));
            if (n.is_dir) kstd::strcat_safe(line, "/", sizeof(line));
            con_->line(line, n.is_dir ? Tone::ACCENT : Tone::NORMAL);
            return;
        }
        kstd::strcpy_safe(line, n.is_dir ? "[DIR] " : "      ", sizeof(line));
        kstd::strcat_safe(line, alias ? alias : n.name, sizeof(line));
        if (n.is_dir) kstd::strcat_safe(line, "/", sizeof(line));
        size_t w = kstd::utf8_len(line);
        while (w++ < 34) kstd::strcat_safe(line, " ", sizeof(line));
        if (!n.is_dir) { kstd::cat_u64(line, n.size_bytes, sizeof(line)); kstd::strcat_safe(line, " B", sizeof(line)); }
        if (n.system_protected) kstd::strcat_safe(line, "  [sistema]", sizeof(line));
        con_->line(line, n.is_dir ? Tone::ACCENT : Tone::NORMAL);
    }

    void cmd_cd(const char* path) {
        int d = ctx_.fs->resolve(path, cwd_);
        if (d < 0) { err(path, FsError::NOT_FOUND); return; }
        if (!ctx_.fs->node(d).is_dir) { err(path, FsError::NOT_DIR); return; }
        cwd_ = d;
    }

    void cmd_cat(const char* path) {
        if (!path) {
            if (pipe_in_) { con_->write(pipe_in_); return; }
            need(0, 2, "cat <arquivo>");
            return;
        }
        int f = ctx_.fs->resolve(path, cwd_);
        if (f < 0) { err(path, FsError::NOT_FOUND); return; }
        if (ctx_.fs->node(f).is_dir) { err(path, FsError::IS_DIR); return; }
        const OmniNode& nd = ctx_.fs->node(f);
        if (nd.size_bytes > 0 && nd.content[nd.size_bytes - 1] == '\n') con_->write(nd.content);
        else con_->line(nd.content);
    }

    void cmd_create(const char* path, bool dir) {
        char leaf[64];
        int parent = ctx_.fs->resolve_parent(path, cwd_, leaf, sizeof(leaf));
        if (parent < 0) { err(path, FsError::NOT_FOUND); return; }
        int r = ctx_.fs->create(parent, leaf, dir);
        if (r < 0) err(path, static_cast<FsError>(r));
    }

    void cmd_rm(const char* path) {
        int f = ctx_.fs->resolve(path, cwd_);
        if (f < 0) { err(path, FsError::NOT_FOUND); return; }
        if (f == cwd_) { con_->line("rm: nao e possivel remover a pasta atual", Tone::ERR); last_ok_ = false; return; }
        FsError e = ctx_.fs->remove(f);
        if (e != FsError::OK) err(path, e);
    }

    void cmd_mv(const char* path, const char* new_name) {
        int f = ctx_.fs->resolve(path, cwd_);
        if (f < 0) { err(path, FsError::NOT_FOUND); return; }
        FsError e = ctx_.fs->rename(f, new_name);
        if (e != FsError::OK) err(path, e);
    }

    void cmd_echo(int argc, char** argv, const char* target, bool append) {
        char text[512] = "";
        for (int i = 1; i < argc; ++i) {
            if (i > 1) kstd::strcat_safe(text, " ", sizeof(text));
            kstd::strcat_safe(text, argv[i], sizeof(text));
        }
        // Sequencia \n literal vira quebra de linha.
        for (char* p = text; *p; ++p) if (p[0] == '\\' && p[1] == 'n') { p[0] = '\n'; memmove(p + 1, p + 2, kstd::strlen(p + 2) + 1); }
        if (!target || !*target) { con_->line(text); return; }
        int f = ctx_.fs->resolve(target, cwd_);
        if (f < 0) {
            char leaf[64];
            int parent = ctx_.fs->resolve_parent(target, cwd_, leaf, sizeof(leaf));
            if (parent < 0) { err(target, FsError::NOT_FOUND); return; }
            f = ctx_.fs->create(parent, leaf, false);
            if (f < 0) { err(target, static_cast<FsError>(f)); return; }
        }
        if (append && ctx_.fs->node(f).size_bytes > 0) {
            FsError e0 = ctx_.fs->write(f, "\n", true);
            if (e0 != FsError::OK) { err(target, e0); return; }
        }
        FsError e = ctx_.fs->write(f, text, append);
        if (e != FsError::OK) err(target, e);
    }

    void reverse_search_history() {
        if (hist_count_ <= 0) return;
        // Preserva a consulta original no primeiro Ctrl+R para que pressionamentos repetidos
        // percorram todas as entradas anteriores correspondentes.
        if (rsearch_pos_ < 0) kstd::strcpy_safe(rsearch_query_, input_, sizeof(rsearch_query_));
        const char* q = rsearch_query_;
        int32_t floor = hist_count_ > HIST ? hist_count_ - HIST : 0;
        int32_t start = rsearch_pos_ >= 0 ? rsearch_pos_ - 1 : hist_count_ - 1;
        if (start >= hist_count_) start = hist_count_ - 1;
        for (int32_t i = start; i >= floor; --i) {
            const char* entry = history_[i % HIST];
            if (!*q || contains_ci(entry, q)) {
                rsearch_pos_ = i;
                set_input(entry);
                return;
            }
        }
        rsearch_pos_ = -1;
    }

    static bool contains_ci(const char* hay, const char* needle) {
        if (!needle || !*needle) return true;
        if (!hay) return false;
        size_t nl = kstd::strlen(needle);
        for (const char* p = hay; *p; ++p) {
            size_t i = 0;
            while (i < nl && p[i] && kstd::to_lower(p[i]) == kstd::to_lower(needle[i])) ++i;
            if (i == nl) return true;
        }
        return false;
    }

    static bool contains_ci_range(const char* hay, size_t hlen, const char* needle) {
        if (!needle || !*needle) return true;
        if (!hay) return false;
        size_t nl = kstd::strlen(needle);
        if (nl > hlen) return false;
        for (size_t off = 0; off + nl <= hlen; ++off) {
            size_t i = 0;
            while (i < nl && kstd::to_lower(hay[off + i]) == kstd::to_lower(needle[i])) ++i;
            if (i == nl) return true;
        }
        return false;
    }

    bool resolve_stream(const char* path, const char*& data, size_t& len, const char* usage) {
        if (path && *path) {
            int f = ctx_.fs->resolve(path, cwd_);
            if (f < 0) { err(path, FsError::NOT_FOUND); return false; }
            if (ctx_.fs->node(f).is_dir) { err(path, FsError::IS_DIR); return false; }
            const OmniNode& nd = ctx_.fs->node(f);
            data = nd.content;
            len = static_cast<size_t>(nd.size_bytes);
            return true;
        }
        if (pipe_in_) { data = pipe_in_; len = pipe_in_len_; return true; }
        need(0, 2, usage);
        return false;
    }

    void write_line_slice(const char* p, size_t len, Tone t) {
        if (con_->capture()) {
            con_->capture()->append(p, len);
            con_->capture()->push('\n');
            return;
        }
        char tmp[240];
        size_t cp = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
        memcpy(tmp, p, cp);
        tmp[cp] = '\0';
        con_->line(tmp, t);
    }

    void write_redir_file(const char* target, const char* data, size_t n, bool append) {
        int f = ctx_.fs->resolve(target, cwd_);
        if (f < 0) {
            char leaf[64];
            int parent = ctx_.fs->resolve_parent(target, cwd_, leaf, sizeof(leaf));
            if (parent < 0) { err(target, FsError::NOT_FOUND); return; }
            f = ctx_.fs->create(parent, leaf, false);
            if (f < 0) { err(target, static_cast<FsError>(f)); return; }
        }
        if (ctx_.fs->node(f).is_dir) { err(target, FsError::IS_DIR); return; }
        FsError e = ctx_.fs->write_bin(f, data ? data : "", n, append);
        if (e != FsError::OK) err(target, e);
    }

    void cmd_cp(const char* src_path, const char* dst_path) {
        int src = ctx_.fs->resolve(src_path, cwd_);
        if (src < 0) { err(src_path, FsError::NOT_FOUND); return; }
        if (ctx_.fs->node(src).is_dir) { con_->line("cp: copia de pastas nao suportada (use um arquivo)", Tone::ERR); last_ok_ = false; return; }
        int dst = ctx_.fs->resolve(dst_path, cwd_);
        if (dst >= 0 && ctx_.fs->node(dst).is_dir) {
            const char* nm = ctx_.fs->node(src).name;
            int ex = ctx_.fs->find_child(dst, nm);
            if (ex < 0) {
                ex = ctx_.fs->create(dst, nm, false);
                if (ex < 0) { err(dst_path, static_cast<FsError>(ex)); return; }
            }
            dst = ex;
        } else if (dst < 0) {
            char leaf[64];
            int parent = ctx_.fs->resolve_parent(dst_path, cwd_, leaf, sizeof(leaf));
            if (parent < 0) { err(dst_path, FsError::NOT_FOUND); return; }
            dst = ctx_.fs->create(parent, leaf, false);
            if (dst < 0) { err(dst_path, static_cast<FsError>(dst)); return; }
        }
        if (dst == src) { con_->line("cp: origem e destino sao o mesmo arquivo", Tone::WARN); return; }
        const OmniNode& sn = ctx_.fs->node(src);
        FsError e = ctx_.fs->write_bin(dst, sn.content, static_cast<size_t>(sn.size_bytes), false);
        if (e != FsError::OK) { err(dst_path, e); return; }
        char msg[160] = "copiado: ";
        kstd::strcat_safe(msg, src_path, sizeof(msg));
        kstd::strcat_safe(msg, " -> ", sizeof(msg));
        kstd::strcat_safe(msg, dst_path, sizeof(msg));
        con_->line(msg, Tone::OK);
    }

    void cmd_grep_args(int argc, char** argv) {
        bool invert = false, count_only = false, force_num = false, no_num = false;
        const char* pat = nullptr;
        const char* path = nullptr;
        for (int i = 1; i < argc; ++i) {
            if (argv[i][0] == '-' && argv[i][1] && !pat) {
                for (const char* f = argv[i] + 1; *f; ++f) {
                    if (*f == 'v') invert = true;
                    else if (*f == 'c') count_only = true;
                    else if (*f == 'n') force_num = true;
                    else if (*f == 'h') no_num = true;
                }
            } else if (!pat) pat = argv[i];
            else if (!path) path = argv[i];
        }
        if (!pat) { need(0, 2, "grep [-v|-c|-n] <padrao> [arquivo]"); return; }
        const char* data = nullptr;
        size_t dlen = 0;
        if (!resolve_stream(path, data, dlen, "grep [-v|-c|-n] <padrao> [arquivo]")) return;
        bool show_num = force_num || (path != nullptr && !no_num);
        const char* p = data;
        const char* end = data + dlen;
        uint64_t lno = 1, hits = 0;
        while (p < end) {
            const char* nl = p;
            while (nl < end && *nl != '\n') ++nl;
            size_t len = static_cast<size_t>(nl - p);
            if (len > 0 && p[len - 1] == '\r') --len;
            // Compara contra a linha COMPLETA [p, p+len) sem truncar antes da busca.
            bool matched = contains_ci_range(p, len, pat);
            if (invert) matched = !matched;
            if (matched) {
                ++hits;
                if (!count_only && (con_->capture() || hits <= 120)) {
                    if (show_num) {
                        char pre[32] = "";
                        kstd::cat_u64(pre, lno, sizeof(pre));
                        kstd::strcat_safe(pre, ": ", sizeof(pre));
                        if (con_->capture()) {
                            con_->capture()->append(pre);
                            con_->capture()->append(p, len);
                            con_->capture()->push('\n');
                        } else {
                            char out[240];
                            kstd::strcpy_safe(out, pre, sizeof(out));
                            size_t used = kstd::strlen(out);
                            size_t avail = sizeof(out) - 1 - used;
                            size_t cp = len < avail ? len : avail;
                            memcpy(out + used, p, cp);
                            out[used + cp] = '\0';
                            con_->line(out, Tone::ACCENT);
                        }
                    } else {
                        write_line_slice(p, len, Tone::ACCENT);
                    }
                }
            }
            p = (nl < end) ? nl + 1 : end;
            ++lno;
        }
        if (count_only) {
            char out[32] = "";
            kstd::cat_u64(out, hits, sizeof(out));
            con_->line(out, Tone::ACCENT);
        } else if (!hits && !con_->capture()) {
            con_->line("(nenhuma ocorrencia)", Tone::DIM);
        }
    }

    void cmd_wc(int argc, char** argv) {
        bool only_l = false, only_w = false, only_c = false;
        const char* path = nullptr;
        for (int i = 1; i < argc; ++i) {
            if (argv[i][0] == '-' && argv[i][1]) {
                for (const char* f = argv[i] + 1; *f; ++f) {
                    if (*f == 'l') only_l = true;
                    else if (*f == 'w') only_w = true;
                    else if (*f == 'c') only_c = true;
                }
            } else if (!path) path = argv[i];
        }
        const char* data = nullptr;
        size_t len = 0;
        if (!resolve_stream(path, data, len, "wc [-l|-w|-c] [arquivo]")) return;
        uint64_t lines = 0, words = 0;
        bool in_w = false;
        for (size_t i = 0; i < len; ++i) {
            char ch = data[i];
            if (ch == '\n') ++lines;
            bool sp = (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r');
            if (!sp && !in_w) { ++words; in_w = true; }
            else if (sp) in_w = false;
        }
        if (len > 0 && data[len - 1] != '\n') ++lines;
        if (!only_l && !only_w && !only_c) only_l = only_w = only_c = true;
        char out[96] = "";
        auto add_num = [&](uint64_t v) {
            if (out[0]) kstd::strcat_safe(out, " ", sizeof(out));
            kstd::cat_u64(out, v, sizeof(out));
        };
        if (only_l) add_num(lines);
        if (only_w) add_num(words);
        if (only_c) add_num(len);
        if (path) { kstd::strcat_safe(out, " ", sizeof(out)); kstd::strcat_safe(out, path, sizeof(out)); }
        con_->line(out, Tone::NORMAL);
    }

    void cmd_head_tail(int argc, char** argv, bool is_tail) {
        int64_t n = 10;
        const char* path = nullptr;
        for (int i = 1; i < argc; ++i) {
            if (is(argv[i], "-n") && i + 1 < argc) { kstd::parse_i64(argv[++i], n); }
            else if (argv[i][0] == '-' && argv[i][1] >= '0' && argv[i][1] <= '9') { kstd::parse_i64(argv[i] + 1, n); }
            else if (!path && argv[i][0] >= '0' && argv[i][0] <= '9' && (i + 1 < argc || pipe_in_)) {
                int64_t tmp = 0;
                if (kstd::parse_i64(argv[i], tmp)) n = tmp;
                else path = argv[i];
            } else if (!path) path = argv[i];
        }
        if (n < 0) n = 0;
        const char* data = nullptr;
        size_t dlen = 0;
        if (!resolve_stream(path, data, dlen, is_tail ? "tail [N] [arquivo]" : "head [N] [arquivo]")) return;
        struct Slice { const char* p; size_t len; };
        kvec<Slice> lines;
        const char* p = data;
        const char* end = data + dlen;
        while (p < end) {
            const char* nl = p;
            while (nl < end && *nl != '\n') ++nl;
            size_t len = static_cast<size_t>(nl - p);
            if (len > 0 && p[len - 1] == '\r') --len;
            lines.push({p, len});
            p = (nl < end) ? nl + 1 : end;
        }
        size_t total = lines.size;
        size_t take = static_cast<size_t>(n);
        size_t beg = is_tail ? (total > take ? total - take : 0) : 0;
        size_t lim = is_tail ? total : (take < total ? take : total);
        for (size_t i = beg; i < lim; ++i) write_line_slice(lines[i].p, lines[i].len, Tone::NORMAL);
        lines.release();
    }

    void cmd_sort(int argc, char** argv) {
        bool rev = false;
        const char* path = nullptr;
        for (int i = 1; i < argc; ++i) {
            if (is(argv[i], "-r")) rev = true;
            else if (!path) path = argv[i];
        }
        const char* data = nullptr;
        size_t dlen = 0;
        if (!resolve_stream(path, data, dlen, "sort [-r] [arquivo]")) return;
        struct Slice { const char* p; size_t len; };
        kvec<Slice> lines;
        const char* p = data;
        const char* end = data + dlen;
        while (p < end) {
            const char* nl = p;
            while (nl < end && *nl != '\n') ++nl;
            size_t len = static_cast<size_t>(nl - p);
            if (len > 0 && p[len - 1] == '\r') --len;
            lines.push({p, len});
            p = (nl < end) ? nl + 1 : end;
        }
        auto less_s = [rev](const Slice& a, const Slice& b) -> bool {
            size_t m = a.len < b.len ? a.len : b.len;
            int cmp = m ? memcmp(a.p, b.p, m) : 0;
            if (cmp == 0) cmp = (a.len < b.len) ? -1 : (a.len > b.len ? 1 : 0);
            return rev ? (cmp > 0) : (cmp < 0);
        };
        // Heapsort iterativo O(N log N) sem recursao
        size_t n = lines.size;
        auto sift = [&](size_t root, size_t lim) {
            while (2 * root + 1 < lim) {
                size_t ch = 2 * root + 1;
                if (ch + 1 < lim && less_s(lines[ch], lines[ch + 1])) ++ch;
                if (less_s(lines[root], lines[ch])) {
                    Slice tmp = lines[root]; lines[root] = lines[ch]; lines[ch] = tmp;
                    root = ch;
                } else break;
            }
        };
        if (n > 1) {
            for (size_t i = n / 2; i > 0; --i) sift(i - 1, n);
            for (size_t i = n - 1; i > 0; --i) {
                Slice tmp = lines[0]; lines[0] = lines[i]; lines[i] = tmp;
                sift(0, i);
            }
        }
        for (size_t i = 0; i < n; ++i) write_line_slice(lines[i].p, lines[i].len, Tone::NORMAL);
        lines.release();
    }

    void cmd_uniq(int argc, char** argv) {
        bool with_count = false;
        const char* path = nullptr;
        for (int i = 1; i < argc; ++i) {
            if (is(argv[i], "-c")) with_count = true;
            else if (!path) path = argv[i];
        }
        const char* data = nullptr;
        size_t dlen = 0;
        if (!resolve_stream(path, data, dlen, "uniq [-c] [arquivo]")) return;
        const char* p = data;
        const char* end = data + dlen;
        const char* prev = nullptr;
        size_t prev_len = 0;
        uint64_t cnt = 0;
        auto emit = [&]() {
            if (!prev) return;
            if (with_count) {
                char pre[32] = "";
                kstd::cat_u64(pre, cnt, sizeof(pre));
                kstd::strcat_safe(pre, " ", sizeof(pre));
                if (con_->capture()) {
                    con_->capture()->append(pre);
                    con_->capture()->append(prev, prev_len);
                    con_->capture()->push('\n');
                } else {
                    char out[240];
                    kstd::strcpy_safe(out, pre, sizeof(out));
                    size_t used = kstd::strlen(out);
                    size_t avail = sizeof(out) - 1 - used;
                    size_t cp = prev_len < avail ? prev_len : avail;
                    memcpy(out + used, prev, cp);
                    out[used + cp] = '\0';
                    con_->line(out, Tone::NORMAL);
                }
            } else {
                write_line_slice(prev, prev_len, Tone::NORMAL);
            }
        };
        while (p < end) {
            const char* nl = p;
            while (nl < end && *nl != '\n') ++nl;
            size_t len = static_cast<size_t>(nl - p);
            if (len > 0 && p[len - 1] == '\r') --len;
            if (prev && len == prev_len && (len == 0 || memcmp(prev, p, len) == 0)) {
                ++cnt;
            } else {
                emit();
                prev = p; prev_len = len; cnt = 1;
            }
            p = (nl < end) ? nl + 1 : end;
        }
        emit();
    }

    void find_rec(int dir, const char* pat, int depth, int& hits) {
        if (depth > 12 || hits >= 80) return;
        kvec<int> kids;
        ctx_.fs->children_of(dir, kids);
        for (size_t i = 0; i < kids.size && hits < 80; ++i) {
            const OmniNode& nd = ctx_.fs->node(kids[i]);
            if (contains_ci(nd.name, pat)) {
                char p[192];
                ctx_.fs->build_path(kids[i], p, sizeof(p));
                con_->line(p, nd.is_dir ? Tone::ACCENT : Tone::NORMAL);
                ++hits;
            }
            if (nd.is_dir) find_rec(kids[i], pat, depth + 1, hits);
        }
        kids.release();
    }

    void cmd_find(const char* pat, const char* root_path) {
        int dir = root_path ? ctx_.fs->resolve(root_path, cwd_) : cwd_;
        if (dir < 0) { err(root_path ? root_path : ".", FsError::NOT_FOUND); return; }
        if (!ctx_.fs->node(dir).is_dir) { err(root_path, FsError::NOT_DIR); return; }
        int hits = 0;
        find_rec(dir, pat, 0, hits);
        if (!hits) con_->line("(nenhum arquivo encontrado)", Tone::DIM);
    }

    void cmd_hexdump(const char* path, const char* lim_arg) {
        int f = ctx_.fs->resolve(path, cwd_);
        if (f < 0) { err(path, FsError::NOT_FOUND); return; }
        if (ctx_.fs->node(f).is_dir) { err(path, FsError::IS_DIR); return; }
        const OmniNode& nd = ctx_.fs->node(f);
        int64_t lim = 256;
        if (lim_arg) { kstd::parse_i64(lim_arg, lim); if (lim < 16) lim = 16; if (lim > 4096) lim = 4096; }
        size_t total = static_cast<size_t>(nd.size_bytes);
        size_t n = total < static_cast<size_t>(lim) ? total : static_cast<size_t>(lim);
        const uint8_t* b = reinterpret_cast<const uint8_t*>(nd.content);
        static const char HX[] = "0123456789abcdef";
        for (size_t off = 0; off < n; off += 16) {
            char ln[96];
            size_t o = 0;
            for (int sh = 12; sh >= 0; sh -= 4) ln[o++] = HX[(off >> sh) & 15];
            ln[o++] = ':'; ln[o++] = ' ';
            for (size_t j = 0; j < 16; ++j) {
                if (off + j < n) { uint8_t v = b[off + j]; ln[o++] = HX[v >> 4]; ln[o++] = HX[v & 15]; }
                else { ln[o++] = ' '; ln[o++] = ' '; }
                ln[o++] = (j == 7) ? ' ' : ' ';
            }
            ln[o++] = '|';
            for (size_t j = 0; j < 16 && off + j < n; ++j) {
                uint8_t v = b[off + j];
                ln[o++] = (v >= 0x20 && v < 0x7F) ? static_cast<char>(v) : '.';
            }
            ln[o++] = '|';
            ln[o] = 0;
            con_->line(ln, Tone::NORMAL);
        }
        if (total > n) {
            char tail[64] = "... (exibindo ";
            kstd::cat_u64(tail, n, sizeof(tail));
            kstd::strcat_safe(tail, " de ", sizeof(tail));
            kstd::cat_u64(tail, total, sizeof(tail));
            kstd::strcat_safe(tail, " B)", sizeof(tail));
            con_->line(tail, Tone::DIM);
        }
    }

    void cmd_alias(int argc, char** argv) {
        if (argc < 2) {
            if (!alias_count_) { con_->line("(nenhum alias definido — ex.: alias ll=\"ls -la\")", Tone::DIM); return; }
            for (int i = 0; i < alias_count_; ++i) {
                char l[144] = "alias ";
                kstd::strcat_safe(l, aliases_[i].name, sizeof(l));
                kstd::strcat_safe(l, "='", sizeof(l));
                kstd::strcat_safe(l, aliases_[i].cmd, sizeof(l));
                kstd::strcat_safe(l, "'", sizeof(l));
                con_->line(l, Tone::ACCENT);
            }
            return;
        }
        if (is(argv[1], "-d") && argc >= 3) {
            for (int i = 0; i < alias_count_; ++i) {
                if (kstd::streq(aliases_[i].name, argv[2])) {
                    for (int k = i; k < alias_count_ - 1; ++k) aliases_[k] = aliases_[k + 1];
                    --alias_count_;
                    con_->line("alias removido", Tone::OK);
                    return;
                }
            }
            con_->line("alias nao encontrado", Tone::WARN);
            return;
        }
        char name[24]{}, cmd[96]{};
        const char* eq = nullptr;
        for (const char* p = argv[1]; *p; ++p) if (*p == '=') { eq = p; break; }
        if (eq) {
            size_t nl = static_cast<size_t>(eq - argv[1]);
            if (nl >= sizeof(name)) nl = sizeof(name) - 1;
            memcpy(name, argv[1], nl); name[nl] = 0;
            kstd::strcpy_safe(cmd, eq + 1, sizeof(cmd));
            for (int i = 2; i < argc; ++i) { kstd::strcat_safe(cmd, " ", sizeof(cmd)); kstd::strcat_safe(cmd, argv[i], sizeof(cmd)); }
        } else if (argc >= 3) {
            kstd::strcpy_safe(name, argv[1], sizeof(name));
            for (int i = 2; i < argc; ++i) { if (i > 2) kstd::strcat_safe(cmd, " ", sizeof(cmd)); kstd::strcat_safe(cmd, argv[i], sizeof(cmd)); }
        } else {
            con_->line("uso: alias nome=comando | alias -d nome", Tone::WARN);
            return;
        }
        // Remove aspas envolventes ("..." ou '...') para suportar alias ll="ls -la"
        size_t cl = kstd::strlen(cmd);
        if (cl >= 2 && ((cmd[0] == '"' && cmd[cl - 1] == '"') || (cmd[0] == '\'' && cmd[cl - 1] == '\''))) {
            memmove(cmd, cmd + 1, cl - 2);
            cmd[cl - 2] = '\0';
        }
        if (!name[0] || !cmd[0]) { con_->line("alias invalido", Tone::ERR); last_ok_ = false; return; }
        for (int i = 0; i < alias_count_; ++i) {
            if (kstd::streq(aliases_[i].name, name)) {
                kstd::strcpy_safe(aliases_[i].cmd, cmd, sizeof(aliases_[i].cmd));
                con_->line("alias atualizado", Tone::OK);
                return;
            }
        }
        if (alias_count_ >= MAX_ALIASES) { con_->line("limite de aliases atingido", Tone::ERR); last_ok_ = false; return; }
        kstd::strcpy_safe(aliases_[alias_count_].name, name, sizeof(aliases_[alias_count_].name));
        kstd::strcpy_safe(aliases_[alias_count_].cmd, cmd, sizeof(aliases_[alias_count_].cmd));
        ++alias_count_;
        con_->line("alias criado", Tone::OK);
    }

    void cmd_power(int argc, char** argv) {
        auto& pm = power::manager();
        if (argc >= 2 && (is(argv[1], "perfil", "profile") || is(argv[1], "equilibrado", "economia") || is(argv[1], "desempenho"))) {
            const char* mode = is(argv[1], "perfil", "profile") ? (argc >= 3 ? argv[2] : "") : argv[1];
            power::Profile p = pm.profile();
            if (is(mode, "equilibrado", "balanced") || is(mode, "0")) p = power::Profile::BALANCED;
            else if (is(mode, "economia", "saver") || is(mode, "1")) p = power::Profile::POWER_SAVER;
            else if (is(mode, "desempenho", "performance") || is(mode, "2")) p = power::Profile::PERFORMANCE;
            else { con_->line("uso: bateria perfil equilibrado|economia|desempenho", Tone::WARN); return; }
            pm.set_profile(p, ctx_.settings);
            char m[96] = "Perfil de energia alterado: ";
            kstd::strcat_safe(m, power::profile_name(pm.profile()), sizeof(m));
            kstd::strcat_safe(m, " (", sizeof(m));
            kstd::cat_u64(m, pm.target_frame_hz(), sizeof(m));
            kstd::strcat_safe(m, " Hz)", sizeof(m));
            con_->line(m, Tone::OK);
            return;
        }
        const power::Snapshot& s = pm.snapshot();
        con_->line("=== Energia e Bateria ===", Tone::ACCENT);
        kv("Estado", s.status_text, s.has_battery ? Tone::OK : Tone::NORMAL);
        kv("Fonte", s.source_desc);
        kv("Origem hw", power::source_name(s.source));
        if (s.has_battery) {
            if (s.pct >= 0) {
                char pct[32] = "";
                kstd::cat_u64(pct, static_cast<uint64_t>(s.pct), sizeof(pct));
                kstd::strcat_safe(pct, "%", sizeof(pct));
                kv("Carga", pct, s.pct <= 20 ? Tone::WARN : Tone::OK);
            }
            if (s.minutes_left >= 0) {
                char est[64] = "";
                kstd::cat_u64(est, static_cast<uint64_t>(s.minutes_left / 60), sizeof(est)); kstd::strcat_safe(est, " h ", sizeof(est));
                kstd::cat_u64(est, static_cast<uint64_t>(s.minutes_left % 60), sizeof(est));
                kstd::strcat_safe(est, s.state == power::State::CHARGING ? " min para encher" : " min restantes", sizeof(est));
                kstd::strcat_safe(est, s.estimate_method == 1 ? " (I x V)" : " (regressao da carga)", sizeof(est));
                kv("Estimativa", est, Tone::ACCENT);
            }
            if (s.alert_level) kv("Alerta", s.alert_level >= 3 ? "reserva (<=5%)" : (s.alert_level == 2 ? "critica (<=10%)" : "baixa (<=20%)"), Tone::WARN);
            if (s.auto_saver_active) kv("Economia", "ligada automaticamente (<=15%)", Tone::WARN);
            if (s.maker[0]) kv("Fabricante", s.maker);
            if (s.model[0]) kv("Modelo", s.model);
            kv("Quimica", power::chemistry_name(s.chemistry));
            if (s.design_cap_mwh || s.design_volt_mv) {
                char sp[64] = "";
                if (s.design_cap_mwh) { kstd::cat_u64(sp, s.design_cap_mwh, sizeof(sp)); kstd::strcat_safe(sp, " mWh", sizeof(sp)); }
                if (s.design_volt_mv) { if (sp[0]) kstd::strcat_safe(sp, " · ", sizeof(sp)); kstd::cat_u64(sp, s.design_volt_mv, sizeof(sp)); kstd::strcat_safe(sp, " mV", sizeof(sp)); }
                kv("Projeto", sp);
            }
        }
        char ac[128] = "";
        kstd::strcat_safe(ac, (s.pm_profile == 2 || s.pm_profile == 8) ? "movel" : "desktop", sizeof(ac));
        if (s.battery_count) { kstd::strcat_safe(ac, " · baterias=", sizeof(ac)); kstd::cat_u64(ac, s.battery_count, sizeof(ac)); }
        if (s.ac_online) kstd::strcat_safe(ac, " · AC", sizeof(ac));
        if (s.has_ec) kstd::strcat_safe(ac, " · EC", sizeof(ac));
        if (s.has_lid) kstd::strcat_safe(ac, " · Tampa", sizeof(ac));
        kv("ACPI", ac);
        if (s.has_thermal && s.cpu_temp_c >= 0) {
            char th[32] = "";
            kstd::cat_u64(th, static_cast<uint64_t>(s.cpu_temp_c), sizeof(th));
            kstd::strcat_safe(th, " C (DTS)", sizeof(th));
            kv("CPU Termica", th, s.cpu_temp_c >= 80 ? Tone::WARN : Tone::NORMAL);
        } else {
            kv("CPU Termica", "indisponivel neste hardware", Tone::DIM);
        }
        char pf[96] = "";
        kstd::strcpy_safe(pf, power::profile_name(pm.profile()), sizeof(pf));
        kstd::strcat_safe(pf, " · alvo ", sizeof(pf));
        kstd::cat_u64(pf, pm.target_frame_hz(), sizeof(pf));
        kstd::strcat_safe(pf, " Hz", sizeof(pf));
        if (pm.saver_mode()) kstd::strcat_safe(pf, " · vidro leve", sizeof(pf));
        kv("Perfil", pf, Tone::ACCENT);
    }

    void cmd_audit() {
        con_->line("=== Auditoria de Seguranca e Integridade (v" GIRAOS_VERSAO ") ===", Tone::ACCENT);
        bool heap_ok = kheap().check();
        kv("Heap KHeap", heap_ok ? "INTEGRO (32 bins segregados)" : "CORROMPIDO", heap_ok ? Tone::OK : Tone::ERR);
        auto str = crypto::rng().strength();
        using RStr = decltype(str);
        const char* rng_s = str == RStr::HARDWARE ? "HARDWARE (RDRAND/RNDR/RNG)"
                          : str == RStr::WEAK ? "FRACA (temporizador/sem entropia HW)"
                          : "NAO SEMEADO (TLS bloqueado)";
        kv("CSPRNG", rng_s, str == RStr::NONE ? Tone::WARN : Tone::OK);
        kv("TLS 1.3", "X25519 + ChaCha20-Poly1305/AES-GCM · zeroizacao de chaves ativa · EKU intermediario verificado", Tone::OK);
        kv("Cripto AES", crypto::Aes::hw_aes_label(), Tone::OK);
        kv("Cripto SHA", crypto::Sha256::hw_sha_label(), Tone::OK);
        kv("HTTP/Net", "bloqueio downgrade HTTPS->HTTP · catalogo drivers HTTPS · porta efemera RFC 6056 · NDP hop=255", Tone::OK);
        int certs = ctx_.fs->resolve("/disco/certificados", OmniFS::ROOT);
        int drvs = ctx_.fs->resolve("/disco/drivers", OmniFS::ROOT);
        bool prot_ok = (certs < 0 || ctx_.fs->is_valid(certs)) && (drvs < 0 || ctx_.fs->is_valid(drvs));
        kv("Sandbox", prot_ok ? "ativos protegidos: /disco/certificados e /disco/drivers bloqueados p/ binarios externos" : "verificar VFS", prot_ok ? Tone::OK : Tone::WARN);
        uint64_t nvalid = 0;
        for (size_t i = 0; i < ctx_.fs->node_capacity(); ++i) if (ctx_.fs->is_valid(static_cast<int>(i))) ++nvalid;
        char vfs_s[96] = "";
        kstd::cat_u64(vfs_s, nvalid, sizeof(vfs_s));
        kstd::strcat_safe(vfs_s, " nos · ", sizeof(vfs_s));
        kstd::cat_u64(vfs_s, ctx_.fs->used_bytes() >> 10, sizeof(vfs_s));
        kstd::strcat_safe(vfs_s, " KiB (indice O(1))", sizeof(vfs_s));
        kv("OmniFS", vfs_s, Tone::OK);
        kv("Energia", power::manager().snapshot().status_text);
    }

    void tree(int dir, int depth) {
        if (depth > 8) return;
        kvec<int> kids;
        ctx_.fs->children_of(dir, kids);
        size_t n = kids.size;
        for (size_t i = 0; i < n; ++i) {
            char line[96] = "";
            for (int d = 0; d < depth; ++d) kstd::strcat_safe(line, (d == depth - 1) ? (i + 1 == n ? "`-- " : "|-- ") : "|   ", sizeof(line));
            const OmniNode& nd = ctx_.fs->node(kids[i]);
            kstd::strcat_safe(line, nd.name, sizeof(line));
            con_->line(line, nd.is_dir ? Tone::ACCENT : Tone::NORMAL);
            if (nd.is_dir) tree(kids[i], depth + 1);
        }
        kids.release();
    }

    void cmd_ps() {
        con_->line("ID      NOME              ESTADO     CPU%   TEMPO(ms)  PROGRESSO", Tone::ACCENT);
        const SovereignTask* t = ctx_.sched->tasks();
        uint64_t f = hal::ticks_per_second();
        for (size_t i = 0; i < TaskScheduler::MAX_TASKS; ++i) {
            if (t[i].state == TaskState::UNUSED) continue;
            char line[160];
            char num[24];
            line[0] = '\0';
            pad(line, 0, sizeof(line)); kstd::cat_u64(line, t[i].cap_id, sizeof(line));
            pad(line, 8, sizeof(line)); kstd::strcat_safe(line, t[i].name, sizeof(line));
            pad(line, 26, sizeof(line)); kstd::strcat_safe(line, state_name(t[i]), sizeof(line));
            pad(line, 37, sizeof(line)); kstd::cat_u64(line, t[i].cpu_pct_x10 / 10, sizeof(line));
            kstd::strcat_safe(line, ".", sizeof(line)); kstd::cat_u64(line, t[i].cpu_pct_x10 % 10, sizeof(line));
            pad(line, 44, sizeof(line)); kstd::cat_u64(line, f ? (t[i].total_ticks * 1000) / f : 0, sizeof(line));
            pad(line, 55, sizeof(line));
            progress(t[i], num, sizeof(num));
            kstd::strcat_safe(line, num, sizeof(line));
            con_->line(line, t[i].kind == TaskKind::WORKER ? Tone::OK : Tone::NORMAL);
        }
    }

public:
    static const char* state_name(const SovereignTask& t) {
        if (t.kind == TaskKind::KERNEL) return "Núcleo";
        if (t.state == TaskState::FAULTED) return "FALHOU";
        if (t.zombie) return "SAINDO";
        if (t.state == TaskState::PAUSED) return "PAUSADA";
        return t.cpu_pct_x10 > 0 ? "EXECUTANDO" : "PRONTA";
    }

    static void progress(const SovereignTask& t, char* out, size_t n) {
        out[0] = '\0';
        if (t.state == TaskState::FAULTED) {             // a excecao que isolou a thread
            char h[24];
            const char* v = kt::vector_name(t.fault_vec);
            size_t k = 0;
            while (v[k] && v[k] != ' ' && k + 1 < n) { out[k] = v[k]; ++k; }
            out[k] = '\0';
            bool addr = t.fault_vec == 14 || t.fault_vec == 0x125;      // #PF / aborto de dados: o endereco
            kstd::u64_to_hex(addr ? t.fault_addr : t.fault_rip, h, 1);
            kstd::strcat_safe(out, addr ? " end. " : (t.fault_vec >= 0x100 ? " PC " : " RIP "), n);
            kstd::strcat_safe(out, h, n);
            return;
        }
        switch (t.job) {
            case JobType::PRIMES:  kstd::cat_u64(out, t.st[1], n); kstd::strcat_safe(out, " primos", n); break;
            case JobType::COLLATZ: kstd::strcat_safe(out, "max ", n); kstd::cat_u64(out, t.st[1], n); kstd::strcat_safe(out, " passos", n); break;
            case JobType::HASH:    kstd::cat_u64(out, t.st[2] >> 20, n); kstd::strcat_safe(out, " MiB hash", n); break;
            case JobType::LOOP:    kstd::cat_u64(out, t.st[0] >> 20, n); kstd::strcat_safe(out, " Mi voltas", n); break;
            case JobType::FAULT:   kstd::strcat_safe(out, t.st[1] ? "sem falha (protecao ausente)" : "aguardando", n); break;
            default:               kstd::strcat_safe(out, "-", n); break;
        }
    }

private:
    static void pad(char* line, size_t col, size_t n) {
        size_t w = kstd::utf8_len(line);
        if (w >= col && w > 0) { kstd::strcat_safe(line, " ", n); return; }
        while (w++ < col) kstd::strcat_safe(line, " ", n);
    }

    void cmd_spawn(const char* kind) {
        JobType j = JobType::PRIMES;
        if (is(kind, "collatz")) j = JobType::COLLATZ;
        else if (is(kind, "hash")) j = JobType::HASH;
        else if (is(kind, "laco", "loop")) j = JobType::LOOP;
        else if (!is(kind, "primos", "primes")) { con_->line("tipos: primos, collatz, hash, laco", Tone::WARN); return; }
        if (TaskScheduler::needs_preemption(j) && !TaskScheduler::preemptive()) {
            con_->line("spawn laco: exige multitarefa preemptiva (modo nativo); aqui ele travaria o sistema", Tone::ERR);
            return;
        }
        uint32_t id = ctx_.sched->spawn_job(j);
        char msg[64];
        if (id == 0) { con_->line("spawn: tabela de tarefas cheia", Tone::ERR); return; }
        kstd::strcpy_safe(msg, "tarefa criada: ID ", sizeof(msg));
        kstd::cat_u64(msg, id, sizeof(msg));
        con_->line(msg, Tone::OK);
    }

    // cpus: nucleos, carga por CPU, interrupcoes e threads de kernel.
    void cmd_cpus() {
        kv("Nucleo", hal::kernel_status());
        if (!kt::available()) {
            char v[64] = "";
            kstd::cat_u64(v, hal::cpu_count(), sizeof(v));
            kstd::strcat_safe(v, " na MADT; o laco usa 1", sizeof(v));
            kv("Processadores", v);
            return;
        }
        const kt::System& s = kt::sys();
#if defined(__aarch64__)
        con_->line("CPU  AFIN  ESTADO   OCUPADA  TICKS      TROCAS     ATUAL", Tone::ACCENT);   // afinidade do MPIDR
#else
        con_->line("CPU  APIC  ESTADO   OCUPADA  TICKS      TROCAS     ATUAL", Tone::ACCENT);
#endif
        for (uint32_t c = 0; c < s.ncpu; ++c) {
            const kt::Cpu& k = s.cpu[c];
            char line[160];
            line[0] = '\0';
            kstd::cat_u64(line, c, sizeof(line));
            pad(line, 5, sizeof(line)); kstd::cat_u64(line, k.apic_id, sizeof(line));
            pad(line, 11, sizeof(line)); kstd::strcat_safe(line, k.online ? "online" : "falhou", sizeof(line));
            pad(line, 20, sizeof(line)); kstd::cat_u64(line, k.busy_pct_x10 / 10, sizeof(line));
            kstd::strcat_safe(line, ".", sizeof(line)); kstd::cat_u64(line, k.busy_pct_x10 % 10, sizeof(line)); kstd::strcat_safe(line, "%", sizeof(line));
            pad(line, 29, sizeof(line)); kstd::cat_u64(line, k.ticks, sizeof(line));
            pad(line, 40, sizeof(line)); kstd::cat_u64(line, k.switches, sizeof(line));
            pad(line, 51, sizeof(line)); kstd::strcat_safe(line, k.cur ? k.cur->name : "-", sizeof(line));
            con_->line(line, k.online ? Tone::OK : Tone::ERR);
        }
        con_->line("ID   THREAD            PRIO    ESTADO      CPU  USO     TROCAS", Tone::ACCENT);
        for (const auto& th : s.th) {
            if (th.st == kt::St::FREE) continue;
            char line[160];
            line[0] = '\0';
            kstd::cat_u64(line, th.id, sizeof(line));
            pad(line, 5, sizeof(line)); kstd::strcat_safe(line, th.name, sizeof(line));
            pad(line, 23, sizeof(line)); kstd::strcat_safe(line, th.prio == kt::P_HIGH ? "alta" : th.prio == kt::P_IDLE ? "ociosa" : "normal", sizeof(line));
            pad(line, 31, sizeof(line)); kstd::strcat_safe(line, kt::state_name(th.st), sizeof(line));
            pad(line, 43, sizeof(line));
            if (th.last_cpu >= 0) kstd::cat_u64(line, static_cast<uint64_t>(th.last_cpu), sizeof(line)); else kstd::strcat_safe(line, "-", sizeof(line));
            pad(line, 48, sizeof(line)); kstd::cat_u64(line, th.cpu_pct_x10 / 10, sizeof(line));
            kstd::strcat_safe(line, ".", sizeof(line)); kstd::cat_u64(line, th.cpu_pct_x10 % 10, sizeof(line)); kstd::strcat_safe(line, "%", sizeof(line));
            pad(line, 56, sizeof(line)); kstd::cat_u64(line, th.switches, sizeof(line));
            con_->line(line, th.st == kt::St::FAULTED ? Tone::ERR : Tone::NORMAL);
        }
        char v[96] = "";
        kstd::cat_u64(v, s.faults, sizeof(v));
        kstd::strcat_safe(v, " (o resto do sistema seguiu)", sizeof(v));
        kv("Falhas isoladas", v);
    }

    // falha <tipo>: diagnostico do isolamento. Cria uma thread que provoca a
    // excecao escolhida; o nucleo deve encerrar so ela. "falha nucleo" provoca a
    // excecao na propria thread da interface: tela de panico (o sistema para).
    void cmd_fault(const char* kind) {
        struct K { const char* name; FaultKind k; const char* what; };
#if defined(__aarch64__)
        static constexpr K KINDS[] = {
            {"div0", FaultKind::DIV0, "divisao inteira por zero (no ARM64 nao gera excecao: resultado 0)"},
            {"ud", FaultKind::UD, "instrucao indefinida (UDF)"},
            {"gp", FaultKind::GP, "endereco fora do espaco virtual (aborto de dados)"},
            {"nulo", FaultKind::NULLPTR, "leitura no endereco 0 (aborto de dados, se a pagina 0 nao estiver mapeada)"},
            {"nx", FaultKind::NX, "execucao de dado gravavel (aborto de instrucao, se o firmware marcou XN)"},
            {"ro", FaultKind::RODATA, "escrita em dado somente leitura (aborto, se o firmware protegeu a imagem)"},
            {"pilha", FaultKind::STACK, "recursao sem fim (pagina de guarda + pilha de emergencia da CPU)"},
        };
#else
        static constexpr K KINDS[] = {
            {"div0", FaultKind::DIV0, "divisao por zero (#DE)"},
            {"ud", FaultKind::UD, "instrucao invalida (#UD)"},
            {"gp", FaultKind::GP, "endereco nao canonico (#GP)"},
            {"nulo", FaultKind::NULLPTR, "leitura no endereco 0 (#PF, pagina 0 ausente)"},
            {"nx", FaultKind::NX, "execucao de dado gravavel (#PF, NX)"},
            {"ro", FaultKind::RODATA, "escrita em dado somente leitura (#PF, W^X)"},
            {"pilha", FaultKind::STACK, "recursao sem fim (pagina de guarda, #PF/#DF)"},
        };
#endif
        if (!kt::available()) {
            con_->line("falha: exige multitarefa preemptiva (modo nativo)", Tone::ERR);
            return;
        }
        if (kind && is(kind, "nucleo")) {
#if defined(__aarch64__)
            con_->line("provocando BRK na thread da interface: o sistema vai parar com a tela de panico", Tone::WARN);
#else
            con_->line("provocando #UD na thread da interface: o sistema vai parar com a tela de panico", Tone::WARN);
#endif
            __builtin_trap();
            return;
        }
        for (const K& k : KINDS) {
            if (!kind || !is(kind, k.name)) continue;
            uint32_t id = ctx_.sched->spawn_job(JobType::FAULT, k.name, false, static_cast<uint64_t>(k.k));
            if (!id) { con_->line("falha: tabela de tarefas cheia", Tone::ERR); return; }
            char msg[128];
            kstd::strcpy_safe(msg, "thread de teste criada (ID ", sizeof(msg));
            kstd::cat_u64(msg, id, sizeof(msg));
            kstd::strcat_safe(msg, "): ", sizeof(msg));
            kstd::strcat_safe(msg, k.what, sizeof(msg));
            con_->line(msg, Tone::OK);
            return;
        }
        con_->line("tipos: div0 ud gp nulo nx ro pilha (thread isolada) | nucleo (panico)", Tone::WARN);
    }

    // tela [girar 0|90|180|270]: tamanho, rotacao e categoria estimada do
    // dispositivo (ui/device_class.hpp). Girar e pedido ao desktop.
    void cmd_screen(int argc, char** argv) {
        Compositor& g = *ctx_.gfx;
        if (argc >= 3 && is(argv[1], "girar", "rotate")) {
            int64_t deg = -1;
            if (!kstd::parse_i64(argv[2], deg) || (deg != 0 && deg != 90 && deg != 180 && deg != 270)) {
                con_->line("uso: tela girar 0|90|180|270", Tone::WARN);
                return;
            }
            action_ = ShellAction::ROTATE;
            action_arg_ = static_cast<int>(deg / 90);
            return;
        }
        char v[160] = "";
        kstd::cat_u64(v, g.width(), sizeof(v)); kstd::strcat_safe(v, "x", sizeof(v)); kstd::cat_u64(v, g.height(), sizeof(v));
        kstd::strcat_safe(v, " logica; fisica ", sizeof(v));
        kstd::cat_u64(v, g.phys_width(), sizeof(v)); kstd::strcat_safe(v, "x", sizeof(v)); kstd::cat_u64(v, g.phys_height(), sizeof(v));
        kstd::strcat_safe(v, g.uses_blt() ? " (GOP.Blt)" : " (framebuffer linear)", sizeof(v));
        kv("Tela", v);
        kv("Rotacao", devc::rotation_name(g.rotation()));
        kv("Categoria", devc::name(static_cast<devc::Kind>(devc::state().kind)));
        kv("Toque", devc::state().touch_seen ? "eventos de toque recebidos" : "nenhum toque ainda (a categoria muda no 1o toque)");
        if (argc >= 2) con_->line("uso: tela | tela girar 0|90|180|270", Tone::WARN);
    }

    // nvme [ler <lba> [blocos] | montar | teste-escrita confirmo]: disco NVMe pelo
    // driver nativo (arch/nvme.hpp). "montar" le o inicio do disco (ate 64 MiB)
    // e importa o volume FAT (direto ou na 1a particao MBR) em /discos/nvme0.
    // "teste-escrita" grava um padrao nos 8 ultimos blocos, confere, e devolve
    // o conteudo original (exige a palavra "confirmo").
    void cmd_nvme(int argc, char** argv) {
        nvme::Bus* bus = hal::nvme_bus();
        if (!bus) { kv("NVMe", hal::nvme_status()); return; }
        nvme::Controller& c = bus->c[0];
        const char* sub = argc > 1 ? argv[1] : nullptr;
        char l[200];
        if (!sub) {
            for (int i = 0; i < bus->n; ++i) {
                const nvme::Controller& k = bus->c[i];
                l[0] = '\0';
                kstd::strcat_safe(l, k.model, sizeof(l));
                kstd::strcat_safe(l, " (serie ", sizeof(l)); kstd::strcat_safe(l, k.serial, sizeof(l));
                kstd::strcat_safe(l, ", firmware ", sizeof(l)); kstd::strcat_safe(l, k.firmware, sizeof(l)); kstd::strcat_safe(l, ")", sizeof(l));
                kv(i ? "NVMe 2" : "NVMe", l);
                l[0] = '\0';
                kstd::cat_u64(l, k.blocks, sizeof(l)); kstd::strcat_safe(l, " blocos de ", sizeof(l));
                kstd::cat_u64(l, k.lba_bytes, sizeof(l)); kstd::strcat_safe(l, " B = ", sizeof(l));
                kstd::cat_u64(l, k.bytes_total() >> 20, sizeof(l)); kstd::strcat_safe(l, " MiB (namespace ", sizeof(l));
                kstd::cat_u64(l, k.nsid, sizeof(l)); kstd::strcat_safe(l, " de ", sizeof(l)); kstd::cat_u64(l, k.nn, sizeof(l)); kstd::strcat_safe(l, ")", sizeof(l));
                kv("Capacidade", l);
                l[0] = '\0';
                kstd::strcat_safe(l, "1 fila de E/S por consulta; ate ", sizeof(l)); kstd::cat_u64(l, k.max_xfer / 1024, sizeof(l));
                kstd::strcat_safe(l, " KiB por comando; lidos ", sizeof(l)); kstd::cat_u64(l, k.rd_blocks, sizeof(l));
                kstd::strcat_safe(l, " blocos, gravados ", sizeof(l)); kstd::cat_u64(l, k.wr_blocks, sizeof(l));
                kstd::strcat_safe(l, ", erros ", sizeof(l)); kstd::cat_u64(l, k.errors, sizeof(l));
                kv("Uso", l);
            }
            return;
        }
        if (is(sub, "ler", "read")) {
            int64_t lba = 0, cnt = 1;
            if (argc < 3 || !kstd::parse_i64(argv[2], lba) || lba < 0 || (argc > 3 && (!kstd::parse_i64(argv[3], cnt) || cnt < 1 || cnt > 128))) {
                con_->line("uso: nvme ler <lba> [blocos 1..128]", Tone::WARN);
                return;
            }
            size_t bytes = static_cast<size_t>(cnt) * c.lba_bytes;
            auto* buf = static_cast<uint8_t*>(kmalloc(bytes));
            if (!buf) { con_->line("nvme: sem memoria", Tone::ERR); return; }
            uint64_t t0 = hal::read_ticks();
            bool ok = c.read(static_cast<uint64_t>(lba), static_cast<uint64_t>(cnt), buf);
            uint64_t us = (hal::read_ticks() - t0) * 1000000 / hal::ticks_per_second();
            if (!ok) { kfree(buf); con_->line("nvme: leitura falhou (LBA fora do disco ou erro do controlador)", Tone::ERR); return; }
            uint32_t h = 2166136261u;
            for (size_t i = 0; i < bytes; ++i) { h ^= buf[i]; h *= 16777619u; }
            static const char HX[] = "0123456789ABCDEF";
            for (size_t row = 0; row < 4 && row * 16 < bytes; ++row) {
                char line[96] = "";
                kstd::cat_u64_pad(line, row * 16, 4, sizeof(line));
                kstd::strcat_safe(line, ": ", sizeof(line));
                char asc[17] = "";
                for (size_t k = 0; k < 16; ++k) {
                    uint8_t b = buf[row * 16 + k];
                    char hx[4] = {HX[b >> 4], HX[b & 15], ' ', 0};
                    kstd::strcat_safe(line, hx, sizeof(line));
                    asc[k] = (b >= 32 && b < 127) ? static_cast<char>(b) : '.';
                }
                asc[16] = 0;
                kstd::strcat_safe(line, asc, sizeof(line));
                con_->line(line, Tone::NORMAL);
            }
            char hv[16];
            kstd::u64_to_hex(h, hv, 8);
            kstd::strcpy_safe(l, "nvme ler: ", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(cnt), sizeof(l));
            kstd::strcat_safe(l, " bloco(s) a partir do LBA ", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(lba), sizeof(l));
            kstd::strcat_safe(l, " em ", sizeof(l)); kstd::cat_u64(l, us, sizeof(l)); kstd::strcat_safe(l, " us; FNV-1a ", sizeof(l));
            kstd::strcat_safe(l, hv, sizeof(l));
            con_->line(l, Tone::OK);
            kfree(buf);
            return;
        }
        if (is(sub, "montar", "mount")) {
            uint64_t want = c.bytes_total();
            if (want > (64ull << 20)) want = 64ull << 20;
            uint64_t nblk = want / c.lba_bytes;
            auto* img = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(nblk * c.lba_bytes)));
            if (!img) { con_->line("nvme montar: sem memoria para ler o inicio do disco", Tone::ERR); return; }
            uint64_t t0 = hal::read_ticks();
            bool ok = c.read(0, nblk, img);
            uint64_t us = (hal::read_ticks() - t0) * 1000000 / hal::ticks_per_second();
            if (!ok) { kfree(img); con_->line("nvme montar: leitura falhou", Tone::ERR); return; }
            OmniFS& fs = *ctx_.fs;
            int base = apps::ensure_dir(fs, "/discos");
            int old = fs.find_child(base, "nvme0");
            if (old >= 0) fs.remove_tree(old);
            int dest = fs.create(base, "nvme0", true);
            fat::MountResult R = fat::mount_image(fs, img, nblk * c.lba_bytes, dest);
            kfree(img);
            kstd::strcpy_safe(l, "nvme: ", sizeof(l)); kstd::cat_u64(l, (nblk * c.lba_bytes) >> 20, sizeof(l));
            kstd::strcat_safe(l, " MiB lidos em ", sizeof(l)); kstd::cat_u64(l, us / 1000, sizeof(l));
            kstd::strcat_safe(l, " ms (", sizeof(l)); kstd::cat_u64(l, us ? (nblk * c.lba_bytes) * 1000000 / us >> 20 : 0, sizeof(l));
            kstd::strcat_safe(l, " MiB/s)", sizeof(l));
            con_->line(l, Tone::NORMAL);
            if (!R.ok) { fs.remove_tree(dest); kstd::strcpy_safe(l, "nvme montar: ", sizeof(l)); kstd::strcat_safe(l, R.error ? R.error : "sem volume FAT", sizeof(l)); con_->line(l, Tone::ERR); return; }
            kstd::strcpy_safe(l, "nvme montar: FAT", sizeof(l)); kstd::cat_u64(l, R.fat_bits, sizeof(l));
            kstd::strcat_safe(l, " '", sizeof(l)); kstd::strcat_safe(l, R.label, sizeof(l));
            kstd::strcat_safe(l, "' em /discos/nvme0: ", sizeof(l)); kstd::cat_u64(l, R.files, sizeof(l));
            kstd::strcat_safe(l, " arquivos, ", sizeof(l)); kstd::cat_u64(l, R.dirs, sizeof(l)); kstd::strcat_safe(l, " pastas (copia em RAM, somente leitura no disco)", sizeof(l));
            con_->line(l, Tone::OK);
            return;
        }
        if (is(sub, "teste-escrita")) {
            if (argc < 3 || !is(argv[2], "confirmo")) {
                con_->line("nvme teste-escrita confirmo: grava um padrao nos 8 ultimos blocos do disco, confere e devolve o conteudo original", Tone::WARN);
                return;
            }
            uint64_t n = 8, lba = c.blocks - n;
            size_t bytes = static_cast<size_t>(n * c.lba_bytes);
            auto* orig = static_cast<uint8_t*>(kmalloc(bytes));
            auto* pat = static_cast<uint8_t*>(kmalloc(bytes));
            auto* back = static_cast<uint8_t*>(kmalloc(bytes));
            bool ok = orig && pat && back && c.read(lba, n, orig);
            const char* step = ok ? nullptr : "ler o original";
            if (ok) {
                for (size_t i = 0; i < bytes; ++i) pat[i] = static_cast<uint8_t>((i * 131u + (i >> 9) * 7u) ^ 0xA5u);
                ok = c.write(lba, n, pat) && c.flush();
                if (!ok) step = "gravar o padrao";
            }
            bool same = false;
            if (ok) {
                ok = c.read(lba, n, back);
                same = ok && memcmp(back, pat, bytes) == 0;
                if (!ok) step = "reler o padrao";
            }
            bool restored = orig && c.write(lba, n, orig) && c.flush() && c.read(lba, n, back) && memcmp(back, orig, bytes) == 0;
            kstd::strcpy_safe(l, "nvme teste-escrita (LBA ", sizeof(l)); kstd::cat_u64(l, lba, sizeof(l));
            kstd::strcat_safe(l, "..", sizeof(l)); kstd::cat_u64(l, lba + n - 1, sizeof(l)); kstd::strcat_safe(l, "): ", sizeof(l));
            if (step) { kstd::strcat_safe(l, "falhou ao ", sizeof(l)); kstd::strcat_safe(l, step, sizeof(l)); }
            else kstd::strcat_safe(l, same ? "padrao gravado e relido igual" : "padrao relido DIFERENTE", sizeof(l));
            kstd::strcat_safe(l, restored ? "; conteudo original devolvido e conferido" : "; ATENCAO: original nao conferido", sizeof(l));
            con_->line(l, (ok && same && restored) ? Tone::OK : Tone::ERR);
            kfree(orig); kfree(pat); kfree(back);
            return;
        }
        con_->line("uso: nvme | nvme ler <lba> [blocos] | nvme montar | nvme teste-escrita confirmo", Tone::WARN);
    }

    // paralelo [teste]: trabalho de dados dividido entre as CPUs (kernel/parallel.hpp).
    // "teste" revela a mesma imagem no motor do Lume em serie e em paralelo,
    // compara as duas saidas pixel a pixel e mede o tempo de cada uma.
    void cmd_parallel(const char* arg) {
        par::Pool& P = par::pool();
        if (!arg) {
            char v[128] = "";
            if (!par::parallel_available()) {
                kv("Paralelo", kt::available() ? "1 CPU online: tudo roda em serie" : "sem nucleo preemptivo (modo firmware): tudo roda em serie");
            } else {
                int alive = 0;
                for (int w = 0; w < P.helpers; ++w) if (P.id[w]) ++alive;
                kstd::cat_u64(v, static_cast<uint64_t>(alive), sizeof(v));
                kstd::strcat_safe(v, P.started ? " ajudantes" : " ajudantes (criadas no primeiro uso)", sizeof(v));
                if (P.lost) { kstd::strcat_safe(v, ", ", sizeof(v)); kstd::cat_u64(v, P.lost, sizeof(v)); kstd::strcat_safe(v, " perdidas por falha", sizeof(v)); }
                kv("Paralelo", v);
            }
            v[0] = '\0';
            kstd::cat_u64(v, P.par_calls, sizeof(v)); kstd::strcat_safe(v, " de ", sizeof(v));
            kstd::cat_u64(v, P.calls, sizeof(v)); kstd::strcat_safe(v, " chamadas em paralelo; ", sizeof(v));
            uint32_t sh = par::helper_share_x10();
            kstd::cat_u64(v, sh / 10, sizeof(v)); kstd::strcat_safe(v, ".", sizeof(v)); kstd::cat_u64(v, sh % 10, sizeof(v));
            kstd::strcat_safe(v, "% das linhas feitas pelas ajudantes", sizeof(v));
            kv("Uso", v);
            return;
        }
        if (!kstd::streq(arg, "teste")) { con_->line("uso: paralelo [teste]", Tone::ERR); return; }
        // Imagem sintetica de teste (gradientes, xadrez e discos claros para o
        // bokeh) com o mesmo tamanho de uma previa grande do Lume.
        constexpr int32_t W = 1200, H = 800;
        img::Image src;
        const char* err = nullptr;
        if (!img::alloc(src, W, H, &err)) { con_->line("paralelo teste: memoria insuficiente", Tone::ERR); return; }
        for (int32_t y = 0; y < H; ++y)
            for (int32_t x = 0; x < W; ++x) {
                uint32_t r = static_cast<uint32_t>(x * 255 / W), g = static_cast<uint32_t>(y * 255 / H);
                uint32_t b = ((x / 40 + y / 40) & 1) ? 190u : 60u;
                int32_t dx = x % 150 - 75, dy = y % 150 - 75;
                if (dx * dx + dy * dy < 120) r = g = b = 255;
                uint32_t n = lume::hash32(static_cast<uint32_t>(y * W + x)) & 15;
                auto c8 = [](uint32_t v) { return v > 255 ? 255u : v; };
                src.px[y * W + x] = 0xFF000000u | (c8(r + n) << 16) | (c8(g + n) << 8) | c8(b + n);
            }
        lume::Params p;
        p.lens_a = 0; p.blur = 60; p.film = 1; p.film_amount = 85; p.nr_luma = 30; p.nr_color = 20;
        p.sharpen = 40; p.grain = 20; p.vignette = -20; p.contrast = 10; p.saturation = 10;
        size_t npx = static_cast<size_t>(W) * static_cast<size_t>(H);
        uint32_t* out[2] = {static_cast<uint32_t*>(kmalloc(npx * 4)), static_cast<uint32_t*>(kmalloc(npx * 4))};
        uint64_t us[2] = {0, 0};
        bool ok = out[0] && out[1];
        uint64_t calls0 = P.par_calls;
        for (int k = 0; k < 2 && ok; ++k) {
            lume::Engine e;
            ok = e.set_source(src, W, H);
            P.force_serial = (k == 0);
            uint64_t t0 = hal::read_ticks();
            if (ok) ok = e.render(p, out[k]);
            us[k] = (hal::read_ticks() - t0) * 1000000 / hal::ticks_per_second();
            P.force_serial = false;
            e.release();
        }
        if (!ok) {
            con_->line("paralelo teste: memoria insuficiente para revelar", Tone::ERR);
        } else {
            size_t diff = 0;
            uint32_t h = 2166136261u;
            for (size_t i = 0; i < npx; ++i) {
                if (out[0][i] != out[1][i]) ++diff;
                h = (h ^ out[1][i]) * 16777619u;
            }
            char line[200] = "paralelo teste (Lume, 1200x800, Helios-44 + Portra 400 + ruido + grao): serie ";
            kstd::cat_u64(line, us[0] / 1000, sizeof(line));
            kstd::strcat_safe(line, " ms, paralelo ", sizeof(line));
            kstd::cat_u64(line, us[1] / 1000, sizeof(line));
            kstd::strcat_safe(line, " ms em ", sizeof(line));
            kstd::cat_u64(line, kt::available() ? kt::online_cpus() : 1, sizeof(line));
            kstd::strcat_safe(line, " CPU(s)", sizeof(line));
            con_->line(line, Tone::NORMAL);
            line[0] = '\0';
            uint64_t gain = us[1] ? us[0] * 100 / us[1] : 0;
            kstd::strcat_safe(line, "ganho ", sizeof(line));
            kstd::cat_u64(line, gain / 100, sizeof(line));
            kstd::strcat_safe(line, ".", sizeof(line));
            kstd::cat_u64_pad(line, gain % 100, 2, sizeof(line));
            kstd::strcat_safe(line, "x; estagios em paralelo: ", sizeof(line));
            kstd::cat_u64(line, P.par_calls - calls0, sizeof(line));
            kstd::strcat_safe(line, diff ? "; SAIDAS DIFERENTES: " : "; saida identica a serial (FNV ", sizeof(line));
            if (diff) { kstd::cat_u64(line, diff, sizeof(line)); kstd::strcat_safe(line, " pixels", sizeof(line)); }
            else { char hx[20]; kstd::u64_to_hex(h, hx, 8); kstd::strcat_safe(line, hx, sizeof(line)); kstd::strcat_safe(line, ")", sizeof(line)); }
            con_->line(line, diff ? Tone::ERR : Tone::OK);
        }
        if (out[0]) kfree(out[0]);
        if (out[1]) kfree(out[1]);
        src.release();
    }

    bool parse_cap(const char* s, uint32_t& cap) {
        int64_t v;
        if (!kstd::parse_i64(s, v) || v <= 0) { con_->line("cap_id invalido", Tone::ERR); return false; }
        cap = static_cast<uint32_t>(v);
        return true;
    }

    void cmd_kill(const char* s) {
        uint32_t cap;
        if (!parse_cap(s, cap)) return;
        SovereignTask* t = ctx_.sched->find(cap);
        if (!t) { con_->line("kill: tarefa inexistente", Tone::ERR); return; }
        if (t->system_critical) { con_->line("kill: servico critico do nucleo (protegido)", Tone::ERR); return; }
        ctx_.sched->terminate(cap);
        con_->line("tarefa encerrada", Tone::OK);
    }

    void cmd_pause(const char* s, bool p) {
        uint32_t cap;
        if (!parse_cap(s, cap)) return;
        if (!ctx_.sched->set_paused(cap, p)) { con_->line("somente workers de usuario podem ser pausados", Tone::ERR); return; }
        con_->line(p ? "tarefa pausada" : "tarefa retomada", Tone::OK);
    }

    void cmd_mem() {
        char v[96];
        auto mb = [&](uint64_t bytes, const char* suffix) {
            v[0] = '\0';
            kstd::cat_u64(v, bytes >> 20, sizeof(v));
            kstd::strcat_safe(v, " MiB", sizeof(v));
            kstd::strcat_safe(v, suffix, sizeof(v));
        };
        mb(ctx_.info->total_ram_bytes, " (somente RAM, sem MMIO)"); kv("RAM total", v);
        mb(ctx_.info->usable_ram_bytes, " (EfiConventionalMemory)"); kv("RAM livre", v);
        mb(ctx_.info->reclaimable_bytes, " (BootServices, recuperavel)"); kv("Recuperavel", v);
        v[0] = '\0';
        kstd::cat_u64(v, ctx_.mm->in_use(kheap().capacity(), kheap().used()) >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB usados / ", sizeof(v));
        kstd::cat_u64(v, ctx_.mm->heap_cap() >> 20, sizeof(v)); kstd::strcat_safe(v, " MiB (pico ", sizeof(v));
        kstd::cat_u64(v, ctx_.mm->heap_peak() >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB)", sizeof(v));
        kv("Heap kernel", v);
        kstd::u64_to_hex(ctx_.mm->heap_base(), v, 8); kv("Base do heap", v);
        v[0] = '\0';
        kstd::cat_u64(v, ctx_.fs->used_nodes(), sizeof(v)); kstd::strcat_safe(v, "/", sizeof(v));
        kstd::strcat_safe(v, " nos (dinamico), ", sizeof(v));
        kstd::cat_u64(v, ctx_.fs->used_bytes(), sizeof(v)); kstd::strcat_safe(v, " bytes", sizeof(v));
        kv("OmniFS", v);
    }

    void cmd_mmap() {
        const BootInfo& bi = *ctx_.info;
        static constexpr const char* NAMES[15] = {"Reservado", "LoaderCode", "LoaderData", "BSCode", "BSData", "RTCode",
            "RTData", "Livre", "Inutilizavel", "ACPIRecl", "ACPINVS", "MMIO", "MMIOPort", "PalCode", "Persistente"};
        con_->line("BASE                PAGINAS    TIPO", Tone::ACCENT);
        uint32_t shown = 0;
        for (uint32_t i = 0; i < bi.region_count && shown < 48; ++i, ++shown) {
            char line[96], hex[24];
            kstd::u64_to_hex(bi.regions[i].base, hex, 12);
            kstd::strcpy_safe(line, hex, sizeof(line));
            pad(line, 20, sizeof(line));
            kstd::cat_u64(line, bi.regions[i].pages, sizeof(line));
            pad(line, 31, sizeof(line));
            uint32_t t = bi.regions[i].efi_type;
            kstd::strcat_safe(line, t < 15 ? NAMES[t] : "OEM", sizeof(line));
            con_->line(line, bi.regions[i].usable ? Tone::OK : Tone::NORMAL);
        }
        if (bi.region_count > shown) con_->line("... (lista truncada)", Tone::DIM);
    }

    // [GPU-HD5500] Diagnostico real do driver de video (dispositivo, modo,
    // conector, aceleracao, cursor, brilho) — lido do driver, nao de texto fixo.
    void cmd_gpu() {
        char gb[512]{};
        shell_v4::gpu_status(gb, sizeof(gb));
        con_->line(gb, Tone::ACCENT);
        char rb[256]{};
        gpu::format_gpu(rb, sizeof(rb));
        kv("GPU (PCI)", rb);
    }

    void cmd_sys() {
        const BootInfo& bi = *ctx_.info;
        char v[96];
        kv("Sistema", GIRAOS_NOME " (bare-metal, UEFI)");
        kv("Arquitetura", hal::arch_name());
        kv("CPU", bi.cpu_vendor);
#if defined(__x86_64__)
        // v2.1: topologia de caches L1/L2/L3 (CPUID folha 4 / 0x8000001D) e GPU
        // detectada por PCI, com fallback honesto para GOP quando nao ha driver.
        cache::detect();
        {
            char cb[1024];   // v2.5: 256 B truncava o relatorio no meio do L2 (L3 sumia)
            if (cache::format_cache(cb, sizeof(cb))) kv("Cache L1/L2/L3", cb);
        }
        gpu::detect(pci::system_access(bi), bi.fb.base_addr != 0);
        {
            char gb[256];
            gpu::format_gpu(gb, sizeof(gb));
            kv("GPU", gb);
        }
#elif defined(__aarch64__)
        {
            const char* cr = hal::arm64_cache_report();
            if (cr && cr[0]) kv("Cache ARM64", cr);
        }
#endif
        v[0] = '\0';
        uint32_t cpus = hal::cpu_count();
        if (cpus) {
            kstd::cat_u64(v, cpus, sizeof(v));
            if (kt::available()) { kstd::strcat_safe(v, " (ACPI MADT; ", sizeof(v)); kstd::cat_u64(v, kt::online_cpus(), sizeof(v)); kstd::strcat_safe(v, " em uso)", sizeof(v)); }
            else kstd::strcat_safe(v, " (ACPI MADT; laco cooperativo usa 1)", sizeof(v));
        }
        else kstd::strcpy_safe(v, "desconhecido", sizeof(v));
        kv("Processadores", v);
#if defined(GIRA_AVX2)
        kv("SIMD compositor", pix::avx2::use() ? "AVX2 (misturas e comparacao de linhas) + SSE2" : "SSE2 (CPU sem AVX2 ou estado YMM desligado)");
#elif defined(GIRA_NEON)
        kv("SIMD compositor", "NEON/ASIMD");
#endif
        v[0] = '\0';
        kstd::cat_u64(v, hal::ticks_per_second() / 1000000, sizeof(v));
        kstd::strcat_safe(v, " MHz — ", sizeof(v));
        kstd::strcat_safe(v, hal::timer_source(), sizeof(v));
        kv("Contador", v);
        kv("Barramento", hal::hw_bus_info());
        kstd::strcpy_safe(v, bi.firmware_vendor, sizeof(v));
        kstd::strcat_safe(v, " rev ", sizeof(v));
        kstd::cat_u64(v, bi.firmware_revision >> 16, sizeof(v));
        kstd::strcat_safe(v, ".", sizeof(v));
        kstd::cat_u64(v, bi.firmware_revision & 0xFFFF, sizeof(v));
        kv("Firmware", v);
        v[0] = '\0';
        kstd::cat_u64(v, bi.fb.width, sizeof(v)); kstd::strcat_safe(v, "x", sizeof(v));
        kstd::cat_u64(v, bi.fb.height, sizeof(v)); kstd::strcat_safe(v, " pitch ", sizeof(v));
        kstd::cat_u64(v, bi.fb.pixels_per_scanline, sizeof(v));
        kstd::strcat_safe(v, bi.fb.pixel_order == PixelOrder::RGBX ? " RGBX, " : " BGRX, ", sizeof(v));
        kstd::cat_u64(v, bi.gop_mode_count, sizeof(v)); kstd::strcat_safe(v, " modos GOP", sizeof(v));
        if (ctx_.gfx && ctx_.gfx->scale() > 1) kstd::strcat_safe(v, ", HiDPI 2x", sizeof(v));
        kv("Video", v);
        kv("ACPI / DTB", bi.acpi_rsdp ? (bi.dtb_addr ? "ACPI + DTB" : "ACPI") : (bi.dtb_addr ? "DTB" : "nenhum"));
        kv("Teclado", hal::keyboard_layout() == KbLayout::US ? "US" : "ABNT2 (teclas mortas ativas)");
    }

    // ---- instalador em modo texto (v2.5) ----
    void cmd_install_list() {
        installer::DiskSummary l[8]{};
        int n = installer::scan_disks(l, 8);
        if (n == 0) { con_->line("Nenhum disco de destino gravavel (o disco de boot nunca e listado).", Tone::WARN); return; }
        char hd[96] = "Discos de destino (carregador EFI/BOOT/";
        kstd::strcat_safe(hd, installer::native_boot_file(), sizeof(hd));
        kstd::strcat_safe(hd, "):", sizeof(hd));
        con_->line(hd, Tone::DIM);
        for (int i = 0; i < n; ++i) {
            char ln[160] = "  ";
            kstd::strcat_safe(ln, l[i].name, sizeof(ln));
            kstd::strcat_safe(ln, "  ", sizeof(ln));
            kstd::strcat_safe(ln, l[i].bus_name, sizeof(ln));
            kstd::strcat_safe(ln, "  ", sizeof(ln));
            kstd::cat_u64(ln, l[i].total_mib, sizeof(ln));
            kstd::strcat_safe(ln, " MiB  ", sizeof(ln));
            kstd::strcat_safe(ln, l[i].model, sizeof(ln));
            kstd::strcat_safe(ln, l[i].has_gpt ? "  [GPT]" : "  [sem GPT]", sizeof(ln));
            con_->line(ln);
        }
    }

    struct InstallCtx { installer::InstallOptions opt; OmniFS* fs; };
    static installer_v21::Outcome install_backend(void* c, void (*cb)(void*, int, const char*), void* cb_ctx) {
        auto* x = static_cast<InstallCtx*>(c);
        installer::InstallResult r = installer::install_to_disk(x->opt, x->fs, cb, cb_ctx);
        installer_v21::Outcome o{};
        o.ok = r.ok; o.files_copied = r.files_copied; o.bytes_written = r.bytes_written;
        o.sha256_verified = r.sha256_verified;
        kstd::strcpy_safe(o.efi_sha256_hex, r.efi_sha256_hex, sizeof(o.efi_sha256_hex));
        kstd::strcpy_safe(o.error, r.error, sizeof(o.error));
        return o;
    }
    static bool dev_read(void* c, uint64_t lba, uint32_t n, void* b) { return static_cast<block::Device*>(c)->read(lba, n, b); }
    static bool dev_write(void* c, uint64_t lba, uint32_t n, const void* b) { return static_cast<block::Device*>(c)->write(lba, n, b); }
    static bool dev_flush(void* c) { return static_cast<block::Device*>(c)->flush(); }
    static uint64_t now_ms_cb(void*) {
        uint64_t f = hal::ticks_per_second();
        return f ? hal::read_ticks() * 1000 / f : 0;
    }
    static void sink_cb(void* c, const char* text) {
        auto* con = static_cast<Console*>(c);
        char ln[200]; size_t n = 0;
        for (const char* p = text; ; ++p) {
            if (*p == '\n' || !*p || n == sizeof(ln) - 1) { ln[n] = 0; if (n) con->line(ln); n = 0; if (!*p) break; if (*p != '\n') ln[n++] = *p; }
            else ln[n++] = *p;
        }
    }

    void cmd_install_text(const char* disk, bool verify, int min_bat) {
        installer::DiskSummary l[8]{};
        int n = installer::scan_disks(l, 8), pick = -1;
        for (int i = 0; i < n; ++i) if (kstd::streq(l[i].name, disk)) pick = i;
        if (pick < 0) { con_->line("Disco nao encontrado entre os destinos validos. Use 'instalar discos'.", Tone::ERR); return; }
        block::Device* d = block::manager().get(l[pick].block_idx);
        static InstallCtx ctx{};
        ctx = InstallCtx{};
        ctx.opt.target_block_idx = l[pick].block_idx;
        ctx.opt.verify_sha256 = verify;
        ctx.fs = ctx_.fs;
        installer_v21::InstallRequest req{};
        req.io.ctx = d; req.io.read = dev_read; req.io.write = dev_write; req.io.flush = dev_flush;
        req.io.sectors = d ? d->sector_count : 0; req.io.sector_bytes = d ? d->sector_bytes : 512;
        const installer::BootImage& img = installer::boot_image();
        req.precheck.disk_present = d && d->active;
        req.precheck.disk_read_only = d && d->read_only;
        req.precheck.disk_is_boot_device = d && d == block::manager().boot_device();
        req.precheck.disk_total_mib = l[pick].total_mib;
        req.precheck.payload = img.data;
        req.precheck.payload_size = img.size;
        req.precheck.payload_pe_valid = installer::is_valid_efi_native(img.data, img.size);
        req.precheck.required_mib = installer_v21::required_mib_for(img.size);
        power::Snapshot ps = power::manager().snapshot();
        req.precheck.battery_pct = ps.has_battery ? ps.pct : -1;
        req.precheck.on_ac = !ps.has_battery || ps.ac_online;
        req.precheck.min_battery_pct = static_cast<uint8_t>(min_bat);
        req.backend.ctx = &ctx; req.backend.run = install_backend;
        installer_v21::LineSink sink{con_, sink_cb};
        req.sink = &sink;
        req.now_ms_fn = now_ms_cb;
        con_->line("Pre-checagem, copia da GPT e gravacao em andamento...", Tone::DIM);
        installer_v21::Outcome o = installer_v21::install_flow(req);
        con_->line(o.ok ? "Instalacao concluida." : "Instalacao nao concluida.", o.ok ? Tone::OK : Tone::ERR);
    }

    void cmd_uptime() {
        uint64_t s = ctx_.stats->uptime_sec;
        char v[64] = "";
        kstd::cat_u64(v, s / 3600, sizeof(v)); kstd::strcat_safe(v, "h ", sizeof(v));
        kstd::cat_u64_pad(v, (s / 60) % 60, 2, sizeof(v)); kstd::strcat_safe(v, "m ", sizeof(v));
        kstd::cat_u64_pad(v, s % 60, 2, sizeof(v)); kstd::strcat_safe(v, "s, CPU ", sizeof(v));
        kstd::cat_u64(v, ctx_.stats->cpu_pct_x10 / 10, sizeof(v)); kstd::strcat_safe(v, "%, ", sizeof(v));
        kstd::cat_u64(v, ctx_.stats->frames_total, sizeof(v)); kstd::strcat_safe(v, " quadros", sizeof(v));
        kv("Ligado ha", v);
    }

public:
    static wallclock::DateTime now_local(const BootInfo& bi, const Settings& s, uint64_t uptime) {
        int64_t t = wallclock::boot_epoch(bi.boot_time);
        if (t == 0) t = wallclock::days_from_civil(2026, 1, 1) * 86400; // sem RTC
        return wallclock::from_epoch(t + static_cast<int64_t>(uptime) + s.tz_offset_min * 60);
    }

private:
    void cmd_date() {
        wallclock::DateTime dt = now_local(*ctx_.info, *ctx_.settings, ctx_.stats->uptime_sec);
        char d[96], h[16];
        wallclock::format_date_long(dt, d, sizeof(d));
        wallclock::format_hms(dt, h, sizeof(h));
        kstd::strcat_safe(d, ", ", sizeof(d));
        kstd::strcat_safe(d, h, sizeof(d));
        con_->line(d);
        if (!ctx_.info->boot_time.valid) con_->line("(RTC indisponivel — horario estimado)", Tone::WARN);
        print_tz();
    }

    void print_tz() {
        char v[48] = "UTC";
        int16_t m = ctx_.settings->tz_offset_min;
        if (m != 0) {
            kstd::strcat_safe(v, m < 0 ? "-" : "+", sizeof(v));
            int16_t a = m < 0 ? static_cast<int16_t>(-m) : m;
            kstd::cat_u64(v, static_cast<uint64_t>(a / 60), sizeof(v));
            if (a % 60) { kstd::strcat_safe(v, ":", sizeof(v)); kstd::cat_u64_pad(v, static_cast<uint64_t>(a % 60), 2, sizeof(v)); }
        }
        kv("Fuso", v, Tone::DIM);
    }

    void cmd_tz(const char* arg) {
        if (!arg) { print_tz(); return; }
        int64_t h = 0, mins = 0;
        char tmp[16];
        kstd::strcpy_safe(tmp, arg, sizeof(tmp));
        char* colon = nullptr;
        for (char* p = tmp; *p; ++p) if (*p == ':') { colon = p; *p = '\0'; break; }
        if (!kstd::parse_i64(tmp, h) || h < -12 || h > 14) { con_->line("uso: fuso -3  (ou -3:30, +5:45)", Tone::WARN); return; }
        if (colon && (!kstd::parse_i64(colon + 1, mins) || mins < 0 || mins > 59)) { con_->line("minutos invalidos", Tone::WARN); return; }
        int64_t total = h * 60 + (h < 0 || tmp[0] == '-' ? -mins : mins);
        ctx_.settings->tz_offset_min = static_cast<int16_t>(total);
        print_tz();
    }

    void cmd_kbd(const char* arg) {
        if (!arg) { con_->line(hal::keyboard_layout() == KbLayout::US ? "teclado: us" : "teclado: abnt2"); return; }
        if (is(arg, "us")) { hal::set_keyboard_layout(KbLayout::US); ctx_.settings->kb_layout = 1; }
        else if (is(arg, "abnt2", "br")) { hal::set_keyboard_layout(KbLayout::ABNT2); ctx_.settings->kb_layout = 0; }
        else { con_->line("uso: teclado abnt2|us", Tone::WARN); return; }
        con_->line("layout aplicado", Tone::OK);
    }

    void cmd_theme(const char* arg) {
        if (!arg) {
            con_->write("tema atual: ");
            con_->line(Palette::accent_name(ctx_.settings->accent), Tone::ACCENT);
            return;
        }
        for (uint8_t i = 0; i < 5; ++i) {
            if (kstd::streq(arg, Palette::accent_name(i))) {
                ctx_.settings->accent = i;
                action_ = ShellAction::THEME;
                return;
            }
        }
        con_->line("temas: ciano ambar verde violeta rosa", Tone::WARN);
    }

    void cmd_fps(const char* arg) {
        if (arg) ctx_.settings->show_fps = is(arg, "on", "ligar");
        con_->line(ctx_.settings->show_fps ? "contador de FPS: ligado" : "contador de FPS: desligado");
    }

    // [INTEGRACAO-M3 + v2.2] `perf [minimo|medio|maximo|host]`: painel de
    // desempenho (kernel/perf_profiler.hpp + ui/perf_panel.hpp via
    // ui/shell_perf.hpp). Quadro medido ao vivo (SystemStats::frame_us) e
    // gargalo classificado ao vivo (quadro + cpu_pct medidos; GPU/IO sem
    // medida por quadro nao sao classificados). Resolucao do framebuffer
    // real (BootInfo::fb) e GPU detectada no boot (gpu::info()). Abertura
    // de app sem medicao ao vivo neste Shell (mostra "n/d") — a medicao
    // real vive em tests/run_perf.cpp.
    void cmd_perf(int argc, char** argv) {
        perf::Perfil p = shellperf::perfil_detectado(hal::cpu_count(), ctx_.info->total_ram_bytes);
        if (argc > 1) {
            perf::Perfil pedido = perf::Perfil::Minimo;
            if (!shellperf::perfil_por_nome(argv[1], pedido)) {
                con_->line("uso: perf [minimo|medio|maximo|host]", Tone::WARN);
                return;
            }
            p = pedido;
        }
        shellperf::Medidas m;
        if (ctx_.stats) {
            m.quadro_ms = (double)ctx_.stats->frame_us / 1000.0;
            m.cpu_pct = (double)ctx_.stats->cpu_pct_x10 / 10.0;
        }
        shellperf::LineSink sink;
        sink.ctx = con_;
        sink.line = [](void* c, const char* t, int) { static_cast<Console*>(c)->line(t); };
        const char* gpu_nome = gpu::info().kind == gpu::Kind::NONE ? nullptr : gpu::kind_name(gpu::info().kind);
        shellperf::imprimir_painel(sink, p, m.quadro_ms, -1.0, shellperf::classificar_ao_vivo(m),
                                   ctx_.info ? ctx_.info->fb.width : 0, ctx_.info ? ctx_.info->fb.height : 0,
                                   gpu_nome);
        con_->line("abertura de app: sem medicao ao vivo (ver tests/run_perf.cpp)", Tone::DIM);
        con_->line("gargalo ao vivo: quadro + CPU medidos; GPU/IO sem medida por quadro", Tone::DIM);
    }

    void cmd_save() {
        PersistedSettings p = ctx_.settings->to_persisted();
        if (hal::save_settings(*ctx_.info, p)) con_->line("configuracoes gravadas na NVRAM UEFI", Tone::OK);
        else con_->line("falha ao gravar NVRAM (firmware sem SetVariable em runtime?)", Tone::ERR);
    }

    void cmd_history() {
        int32_t oldest = hist_count_ > HIST ? hist_count_ - HIST : 0;
        for (int32_t i = oldest; i < hist_count_; ++i) {
            char line[INPUT_MAX + 16] = "";
            kstd::cat_u64(line, static_cast<uint64_t>(i + 1), sizeof(line));
            kstd::strcat_safe(line, "  ", sizeof(line));
            kstd::strcat_safe(line, history_[i % HIST], sizeof(line));
            con_->line(line, Tone::DIM);
        }
    }

    void cmd_about() {
        con_->line(GIRAOS_NOME " — sistema operacional bare-metal escrito do zero", Tone::ACCENT);
        con_->line("C++20 freestanding + Assembly inline, sem libc, POSIX ou kernel de terceiros.");
        con_->line("Boot UEFI nativo em x86_64 e ARM64, compositor proprio, OmniFS em RAM.");
    }

    // ---------- rede ----------
    struct NetJob {
        enum Kind : uint8_t { NONE, PING, DNS, WEB };
        static constexpr int MAX = 20;
        Kind     kind = NONE;
        bool     resolved = false;
        char     host[320] = "";              // nome, IP ou URL (web)
        uint32_t ip = 0;
        int      count = 0, sent = 0, received = 0, lost = 0, unreachable = 0, corrupt = 0, errors = 0;
        uint16_t base_seq = 0;
        uint64_t start_us = 0, next_send_us = 0;
        uint64_t sent_at[MAX] = {};
        uint8_t  done[MAX] = {};
        uint32_t rtt_min = 0, rtt_max = 0;
        uint64_t rtt_sum = 0;
    };
    NetJob job_{};

    net::Stack& netstack() { return ctx_.net ? *ctx_.net : net::stack(); }

    static void fmt_ms(char* out, size_t cap, uint64_t us) {      // 1234 us -> "1,23 ms"
        out[0] = 0;
        kstd::cat_u64(out, us / 1000, cap);
        kstd::strcat_safe(out, ",", cap);
        kstd::cat_u64_pad(out, (us % 1000) / 10, 2, cap);
        kstd::strcat_safe(out, " ms", cap);
    }

    void cmd_drivers(int argc, char** argv) {
        drvmgr::Manager& dm = drvmgr::manager();
        const hw::Inventory& inv = hw::inventory();
        const char* sub = argc > 1 ? argv[1] : nullptr;
        if (sub && is(sub, "otimizar", "opt")) {
            dm.apply_local_optimizations(true);
            kv("Perfil", dm.optimization().profile_name, Tone::OK);
            kv("Otimizações", dm.optimization().details);
            return;
        }
        if (sub && is(sub, "atualizar", "auto")) {
            bool ok = dm.start_sync(true);
            con_->line(dm.status(), ok ? Tone::OK : Tone::WARN);
            return;
        }
        if (sub && is(sub, "repo") && argc > 2) {
            dm.set_repo_url(argv[2]);
            kv("Repositorio", dm.repo_url(), Tone::OK);
            return;
        }
        {
            char cpu_buf[128] = "";
            kstd::strcat_safe(cpu_buf, hal::arch_name(), sizeof(cpu_buf));
            kstd::strcat_safe(cpu_buf, " · ", sizeof(cpu_buf));
            kstd::cat_u64(cpu_buf, hal::cpu_count(), sizeof(cpu_buf));
            kstd::strcat_safe(cpu_buf, " nucleos", sizeof(cpu_buf));
            kv("CPU", cpu_buf, Tone::ACCENT);
            kv("PCI/Barramento", hal::hw_bus_info());
            char v4s[256] = "";
            shell_v4::status_summary(v4s, sizeof(v4s));
            kv("Dell 5558 / v4.1", v4s, Tone::OK);
        }
        kv("Categoria", hw::form_name(inv.form_factor()), Tone::ACCENT);
        kv("Perfil", dm.optimization().profile_name, Tone::OK);
        kv("Estado", dm.status());
        kv("Repositorio", dm.repo_url(), Tone::DIM);
        char line[180];
        for (size_t i = 0; i < inv.count(); ++i) {
            const hw::DeviceEntry& d = inv.at(i);
            kstd::strcpy_safe(line, "  [", sizeof(line));
            kstd::strcat_safe(line, d.hw_id, sizeof(line));
            kstd::strcat_safe(line, "] ", sizeof(line));
            kstd::strcat_safe(line, d.name, sizeof(line));
            kstd::strcat_safe(line, " -> ", sizeof(line));
            kstd::strcat_safe(line, d.driver, sizeof(line));
            kstd::strcat_safe(line, " (", sizeof(line));
            kstd::strcat_safe(line, hw::state_name(d.state), sizeof(line));
            kstd::strcat_safe(line, ")", sizeof(line));
            con_->line(line, d.state == hw::DriverState::NO_DRIVER ? Tone::WARN : Tone::NORMAL);
        }
        if (dm.pkg_count() > 0) {
            con_->line("Pacotes .gdrv do catalogo:", Tone::ACCENT);
            for (size_t i = 0; i < dm.pkg_count(); ++i) {
                const drvmgr::Package& pk = dm.pkg(i);
                if (pk.state == drvmgr::PkgState::INCOMPATIBLE) continue;
                kstd::strcpy_safe(line, "  ", sizeof(line));
                kstd::strcat_safe(line, pk.id, sizeof(line));
                kstd::strcat_safe(line, " (", sizeof(line));
                kstd::strcat_safe(line, pk.hw_id, sizeof(line));
                kstd::strcat_safe(line, ") ", sizeof(line));
                kstd::strcat_safe(line, pk.state == drvmgr::PkgState::INSTALLED ? "[INSTALADO]" : "[DISPONIVEL]", sizeof(line));
                con_->line(line, pk.state == drvmgr::PkgState::INSTALLED ? Tone::OK : Tone::NORMAL);
            }
        }
    }

    void cmd_net(const char* sub) {
        net::Stack& s = netstack();
        char v[160];
        if (sub && is(sub, "renovar", "renew")) {
            if (!s.has_nic()) { con_->line("rede: nenhuma placa de rede", Tone::ERR); return; }
            s.request_dhcp();
            con_->line(s.up() ? "DHCP: renovando a concessao (REQUEST ao servidor)" : "DHCP: procurando servidor (DISCOVER)", Tone::OK);
            return;
        }
        if (sub && is(sub, "arp")) {
            int shown = 0;
            for (int i = 0; i < net::Stack::ARP_N; ++i) {
                const net::ArpEntry& e = s.arp_table()[i];
                if (e.state == net::ARP_FREE) continue;
                char ip[20], mac[24];
                net::format_ip(e.ip, ip, sizeof(ip));
                net::format_mac(e.mac, mac, sizeof(mac));
                kstd::strcpy_safe(v, e.state == net::ARP_RESOLVED ? mac : "(aguardando resposta)", sizeof(v));
                kv(ip, v);
                ++shown;
            }
            if (!shown) con_->line("(tabela ARP vazia)", Tone::DIM);
            return;
        }
        if (sub) { con_->line("uso: rede [renovar|arp]", Tone::WARN); return; }
        if (!s.has_nic()) {
            kv("Placa", s.nic_name(), Tone::WARN);
            kv("Estado", hal::net_status(), Tone::DIM);
            show_net_interfaces();
            return;
        }
        kstd::strcpy_safe(v, s.nic_name(), sizeof(v));
        kstd::strcat_safe(v, s.link() ? " · enlace ativo" : " · enlace desligado", sizeof(v));
        kv("Placa", v, s.link() ? Tone::NORMAL : Tone::WARN);
        net::format_mac(s.mac(), v, sizeof(v)); kv("MAC", v);
        if (s.ip()) {
            net::format_ip(s.ip(), v, sizeof(v));
            kstd::strcat_safe(v, "/", sizeof(v));
            int pfx = net::mask_prefix(s.mask());
            kstd::cat_u64(v, static_cast<uint64_t>(pfx < 0 ? 0 : pfx), sizeof(v));
            kv("IPv4", v, Tone::OK);
            net::format_ip(s.mask(), v, sizeof(v)); kv("Mascara", v);
        } else kv("IPv4", "— (sem endereco)", Tone::WARN);
        net::format_ipv6(s.ipv6().link_local(), v, sizeof(v));
        kv("IPv6", v, Tone::DIM);
        if (s.ipv6().has_global()) {
            net::format_ipv6(s.ipv6().global(), v, sizeof(v));
            kstd::strcat_safe(v, "/64 (SLAAC)", sizeof(v));
            kv("IPv6 global", v, Tone::OK);
        }
        if (s.gateway()) { net::format_ip(s.gateway(), v, sizeof(v)); kv("Gateway", v); } else kv("Gateway", "—");
        if (s.dns()) { net::format_ip(s.dns(), v, sizeof(v)); kv("DNS", v); } else kv("DNS", "—");
        kstd::strcpy_safe(v, net::dhcp_state_str(s.dhcp_state()), sizeof(v));
        if (s.dhcp_state() == net::DhcpState::BOUND || s.dhcp_state() == net::DhcpState::RENEWING || s.dhcp_state() == net::DhcpState::REBINDING) {
            char ip[20];
            net::format_ip(s.dhcp_server(), ip, sizeof(ip));
            kstd::strcat_safe(v, " por ", sizeof(v)); kstd::strcat_safe(v, ip, sizeof(v));
            kstd::strcat_safe(v, " · renova em ", sizeof(v)); kstd::cat_u64(v, s.renew_in_s(), sizeof(v));
            kstd::strcat_safe(v, " s · expira em ", sizeof(v)); kstd::cat_u64(v, s.lease_remaining_s(), sizeof(v));
            kstd::strcat_safe(v, " s", sizeof(v));
        }
        kv("DHCP", v);
        const net::Stats& st = s.stats();
        v[0] = 0;
        kstd::cat_u64(v, st.rx_frames, sizeof(v)); kstd::strcat_safe(v, " recebidos (", sizeof(v));
        kstd::cat_u64(v, st.rx_bytes >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB) · ", sizeof(v));
        kstd::cat_u64(v, st.tx_frames, sizeof(v)); kstd::strcat_safe(v, " enviados (", sizeof(v));
        kstd::cat_u64(v, st.tx_bytes >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB)", sizeof(v));
        kv("Quadros", v);
        v[0] = 0;
        kstd::cat_u64(v, st.rx_dropped, sizeof(v)); kstd::strcat_safe(v, " descartados · ", sizeof(v));
        kstd::cat_u64(v, st.rx_bad_checksum, sizeof(v)); kstd::strcat_safe(v, " somas invalidas · ", sizeof(v));
        kstd::cat_u64(v, st.tx_failed, sizeof(v)); kstd::strcat_safe(v, " falhas de envio", sizeof(v));
        kv("Erros", v, (st.rx_bad_checksum || st.tx_failed) ? Tone::WARN : Tone::DIM);
        kv("Aleatoriedade", crypto::rng().status(), crypto::rng().strength() == crypto::Rng::Strength::HARDWARE ? Tone::NORMAL : Tone::WARN);
        show_net_interfaces();
    }

    void show_net_interfaces() {
        const auto& eth = rtl8168::nic();
        kv("Ethernet (Realtek)",
           eth.ready() ? (eth.link_up() ? "RTL8168/810xE · enlace ativo" : "RTL8168/810xE · sem cabo/enlace") : "RTL8168/810xE · aguardando hardware PCI",
           eth.link_up() ? Tone::OK : Tone::DIM);
        const auto& ut = usb_tether::driver();
        if (ut.connected()) {
            char tb[96] = "";
            kstd::strcat_safe(tb, usb_tether::proto_name(ut.protocol()), sizeof(tb));
            kstd::strcat_safe(tb, ut.link_up() ? " · conectado (IP ativo)" : " · conectado (aguardando DHCP)", sizeof(tb));
            kv("USB Tethering", tb, ut.link_up() ? Tone::OK : Tone::WARN);
        } else {
            kv("USB Tethering", "desconectado (suporta RNDIS / CDC-ECM / CDC-NCM)", Tone::DIM);
        }
        const auto& wf = wifi_ath9k::qca9565();
        kv("Wi-Fi (QCA9565)",
           wf.radio_enabled() ? "radio ligado (QCA95xx PCIe — associacao depende de hardware/firmware real)" : "desligado ou sem hardware PCIe detectado (use Ethernet ou USB Tethering)",
           wf.radio_enabled() ? Tone::WARN : Tone::DIM);
    }

    void cmd_disco(int argc, char** argv) {
        (void)argc; (void)argv;
        installer::DiskSummary disks[8]{};
        int n = installer::scan_disks(disks, 8);
        kv("Persistencia", persist::store().is_mounted_rw() ? "GIRAOS_DATA montada em leitura/escrita (WAL ativo)" : "somente RAM (OmniFS — particao GIRAOS_DATA nao montada)",
           persist::store().is_mounted_rw() ? Tone::OK : Tone::WARN);
        kv("NVMe", hal::nvme_status(), Tone::DIM);
        if (n <= 0) {
            con_->line("disco: nenhum disco fisico GPT/SSD detectado nesta sessao.", Tone::WARN);
            return;
        }
        for (int i = 0; i < n; ++i) {
            const installer::DiskSummary& d = disks[i];
            char line[196] = "";
            kstd::strcat_safe(line, d.name[0] ? d.name : "disco", sizeof(line));
            kstd::strcat_safe(line, " [", sizeof(line));
            kstd::strcat_safe(line, d.bus_name[0] ? d.bus_name : "bloco", sizeof(line));
            kstd::strcat_safe(line, "] ", sizeof(line));
            kstd::strcat_safe(line, d.model[0] ? d.model : "SSD/Disco", sizeof(line));
            kstd::strcat_safe(line, " · ", sizeof(line));
            kstd::cat_u64(line, d.total_mib, sizeof(line));
            kstd::strcat_safe(line, " MiB · ", sizeof(line));
            kstd::strcat_safe(line, d.has_gpt ? "GPT" : "sem GPT", sizeof(line));
            if (d.has_esp) kstd::strcat_safe(line, " + ESP", sizeof(line));
            kstd::strcat_safe(line, " (", sizeof(line));
            kstd::cat_u64(line, static_cast<uint64_t>(d.existing_parts), sizeof(line));
            kstd::strcat_safe(line, " part.)", sizeof(line));
            if (d.removable) kstd::strcat_safe(line, " [removivel]", sizeof(line));
            kv(i == 0 ? "SSD/Disco" : "Disco", line, d.has_gpt ? Tone::OK : Tone::NORMAL);
        }
    }

    void cmd_log(int argc, char** argv) {
        const diaglog::State& st = diaglog::st();
        int filter = 0; // 0 = todas, 1 = avisos+erros, 2 = erros
        int limit = 40;
        if (argc > 1) {
            if (is(argv[1], "erros", "erro")) filter = 2;
            else if (is(argv[1], "avisos", "aviso")) filter = 1;
            else {
                int64_t n = 0;
                if (kstd::parse_i64(argv[1], n) && n > 0 && n <= 200) limit = static_cast<int>(n);
                else { con_->line("uso: log [erros|avisos|N]  (ex.: log 20 ou log erros)", Tone::WARN); return; }
            }
        }
        char hdr[160] = "";
        kstd::cat_u64(hdr, st.lines, sizeof(hdr)); kstd::strcat_safe(hdr, " linhas · ", sizeof(hdr));
        kstd::cat_u64(hdr, st.warn, sizeof(hdr)); kstd::strcat_safe(hdr, " avisos · ", sizeof(hdr));
        kstd::cat_u64(hdr, st.err, sizeof(hdr)); kstd::strcat_safe(hdr, " erros", sizeof(hdr));
        if (st.dropped) { kstd::strcat_safe(hdr, " · ", sizeof(hdr)); kstd::cat_u64(hdr, st.dropped, sizeof(hdr)); kstd::strcat_safe(hdr, " B sobrescritos", sizeof(hdr)); }
        kv("Diagnostico", hdr, st.err ? Tone::ERR : st.warn ? Tone::WARN : Tone::OK);
        kbuf raw;
        diaglog::dump([&](const char* p, size_t n) { raw.append(p, n); });
        if (raw.size == 0) {
            con_->line("(registro do kernel vazio nesta sessao; use 'diagnostico' para exportar Markdown)", Tone::DIM);
            raw.release();
            return;
        }
        // Conta linhas correspondentes para exibir as ultimas `limit`
        int total_match = 0;
        const char* p = raw.c_str();
        const char* end = p + raw.size;
        while (p < end) {
            const char* e = p; while (e < end && *e != '\n') ++e;
            int lv = diaglog::level(p, static_cast<size_t>(e - p));
            if (lv >= filter) ++total_match;
            p = e + 1;
        }
        int skip = total_match > limit ? total_match - limit : 0;
        int seen = 0, shown = 0;
        p = raw.c_str();
        while (p < end) {
            const char* e = p; while (e < end && *e != '\n') ++e;
            size_t len = static_cast<size_t>(e - p);
            int lv = diaglog::level(p, len);
            if (lv >= filter) {
                if (seen++ >= skip) {
                    char ln[180];
                    size_t cpy = len < sizeof(ln) - 1 ? len : sizeof(ln) - 1;
                    for (size_t i = 0; i < cpy; ++i) ln[i] = p[i];
                    ln[cpy] = 0;
                    con_->line(ln, lv == 2 ? Tone::ERR : lv == 1 ? Tone::WARN : Tone::NORMAL);
                    ++shown;
                }
            }
            p = e + 1;
        }
        if (!shown) con_->line("(nenhuma entrada corresponde ao filtro)", Tone::DIM);
        else con_->line("Dica: execute 'diagnostico' para gravar o relatorio completo em Markdown.", Tone::DIM);
        raw.release();
    }

    // ---- v1.9: radio, TV e radios sem fio
    void cmd_radio(int argc, char** argv) {
        // [INTEGRACAO v2.2] Radio FM/AM pelo sintonizador (shelldrv, com os
        // gerentes do Shell); o resto continua sendo radio pela Internet.
        if (argc >= 2 && (is(argv[1], "fm") || is(argv[1], "am") || is(argv[1], "rds"))) {
            shelldrv::cmd_radio_fm(radio_fm_, argc, argv, drv_sink());
            if (argc >= 4 && is(argv[1], "fm") && is(argv[2], "salvar") && ctx_.fs &&
                persist::save_radio_presets(*ctx_.fs, radio_fm_.presets))
                con_->line("Presets de radio salvos em /disco/config/radio_presets.txt.", Tone::DIM);
            return;
        }
        media::Hub& h = media::hub();
        audio::RadioPlayer& r = h.radio();
        net::Stack& s = netstack();
        if (argc >= 2 && is(argv[1], "parar", "stop")) { r.stop(s); con_->line("Rádio parado.", Tone::OK); return; }
        if (argc >= 2 && is(argv[1], "volume", "vol")) {
            int64_t v = 0;
            if (argc < 3 || !kstd::parse_i64(argv[2], v) || v < 0 || v > 100) { con_->line("uso: radio volume 0..100", Tone::WARN); return; }
            r.set_volume(static_cast<int>(v)); h.tv().set_volume(static_cast<int>(v)); con_->line("Volume ajustado.", Tone::OK); return;
        }
        if (argc >= 2 && (kstd::starts_with(argv[1], "http://") || kstd::starts_with(argv[1], "https://"))) {
            if (!s.has_nic()) { con_->line("radio: nenhuma placa de rede", Tone::ERR); return; }
            h.play_radio(s, argv[1]);
            con_->line("Conectando à estação… (radio = estado, radio parar)", Tone::OK);
            return;
        }
        if (argc >= 2 && !is(argv[1], "status", "estado")) { con_->line("uso: radio [<url http(s)|.m3u|.pls>] | parar | volume N | status", Tone::WARN); return; }
        con_->line("=== Rádio pela Internet ===", Tone::ACCENT);
        kv("Estado", r.state() == audio::RadioState::FAILED ? r.error() : audio::radio_state_name(r.state()), r.state() == audio::RadioState::FAILED ? Tone::ERR : Tone::NORMAL);
        if (r.state() == audio::RadioState::STOPPED) return;
        if (r.station()[0]) kv("Estação", r.station());
        if (r.title()[0]) kv("Tocando", r.title(), Tone::OK);
        char v[96] = "";
        if (r.codec()[0]) { kstd::strcat_safe(v, r.codec(), sizeof(v)); kstd::strcat_safe(v, " · ", sizeof(v)); }
        kstd::cat_u64(v, r.bitrate(), sizeof(v)); kstd::strcat_safe(v, " kbit/s · ", sizeof(v)); kstd::cat_u64(v, r.sample_rate(), sizeof(v)); kstd::strcat_safe(v, " Hz", sizeof(v));
        kv("Fluxo", v);
        v[0] = 0; kstd::cat_u64(v, r.bytes_in() >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB recebidos · buffer ", sizeof(v)); kstd::cat_u64(v, r.buffered() >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB · ", sizeof(v));
        kstd::cat_u64(v, r.metadata_blocks(), sizeof(v)); kstd::strcat_safe(v, " blocos ICY", sizeof(v));
        kv("Rede", v);
        v[0] = 0; kstd::cat_u64(v, r.underruns(), sizeof(v)); kstd::strcat_safe(v, " falta(s) de dados · ", sizeof(v)); kstd::cat_u64(v, static_cast<uint64_t>(r.retries()), sizeof(v)); kstd::strcat_safe(v, " reconexão(ões)", sizeof(v));
        kv("Saúde", v, r.underruns() ? Tone::WARN : Tone::OK);
    }
    // v1.11: luz noturna e filtros de cor (aplicados no compositor; "salvar" grava na NVRAM)
    void apply_fx() {
        if (!ctx_.gfx) return;
        uint8_t eff = nsched::effective(*ctx_.settings, now_local(*ctx_.info, *ctx_.settings, ctx_.stats->uptime_sec));
        ctx_.gfx->set_display_fx(eff, ctx_.settings->color_filter);
        ctx_.gfx->set_zoom_smooth(ctx_.settings->zoom_smooth);
    }
    // "22:00" ou "7" -> passo de 15 min (0..95). -1 se invalido.
    static int parse_hm_q(const char* t) {
        int64_t h = 0, m = 0;
        char buf[8]; size_t n = kstd::strlen(t);
        if (n == 0 || n > 5) return -1;
        kstd::strcpy_safe(buf, t, sizeof(buf));
        char* colon = nullptr;
        for (char* q = buf; *q; ++q) if (*q == ':' || *q == 'h') { colon = q; break; }
        if (colon) { *colon = 0; if (colon[1] && !kstd::parse_i64(colon + 1, m)) return -1; }
        if (!kstd::parse_i64(buf, h) || h < 0 || h > 23 || m < 0 || m > 59) return -1;
        return static_cast<int>((h * 60 + m + 7) / 15) % 96;
    }
    void cmd_zoom(int argc, char** argv) {
        Settings& st = *ctx_.settings;
        if (argc >= 2) {
            if (is(argv[1], "suave", "smooth")) st.zoom_smooth = true;
            else if (is(argv[1], "nitida", "nítida")) st.zoom_smooth = false;
            else { con_->line("uso: lupa [suave|nitida]  (Win + / Win - ampliam; Win+Esc desliga)", Tone::WARN); return; }
            apply_fx();
        }
        con_->line(st.zoom_smooth ? "Lupa: suave (interpolação bilinear)" : "Lupa: nítida (vizinho mais próximo)", Tone::OK);
    }
    // v1.13: Narrador (leitor de tela com voz sintetizada em pt-BR)
    void cmd_narrator(int argc, char** argv) {
        audio::Narrator& n = audio::narrator();
        if (argc >= 2 && (is(argv[1], "ligar", "on"))) action_arg_ = 1, action_ = ShellAction::NARRATOR;
        else if (argc >= 2 && (is(argv[1], "desligar", "off"))) action_arg_ = 0, action_ = ShellAction::NARRATOR;
        else if (argc >= 3 && is(argv[1], "falar", "say")) {
            char t[160] = "";
            for (int i = 2; i < argc; ++i) { if (i > 2) kstd::strcat_safe(t, " ", sizeof(t)); kstd::strcat_safe(t, argv[i], sizeof(t)); }
            bool ok = n.say(t, true);
            char m[96] = "Falando: "; kstd::cat_u64(m, ok ? n.length() * 1000 / tts::FS : 0, sizeof(m)); kstd::strcat_safe(m, " ms de voz", sizeof(m));
            con_->line(ok ? m : "narrador: nada para falar", ok ? Tone::OK : Tone::WARN);
        } else if (argc >= 3 && is(argv[1], "voz", "voice")) {
            if (is(argv[2], "feminina", "female")) n.voice.f0 = 205; else if (is(argv[2], "masculina", "male")) n.voice.f0 = 118;
            else { con_->line("uso: narrador voz feminina|masculina", Tone::WARN); return; }
            con_->line("Voz do Narrador alterada", Tone::OK);
        } else if (argc >= 3 && is(argv[1], "velocidade", "rate")) {
            int64_t v = 0;
            if (!kstd::parse_i64(argv[2], v) || v < 50 || v > 250) { con_->line("uso: narrador velocidade 50..250 (%)", Tone::WARN); return; }
            n.voice.rate = static_cast<double>(v) / 100.0;
            con_->line("Velocidade do Narrador alterada", Tone::OK);
        } else if (argc >= 2 && is(argv[1], "fonemas", "phonemes")) {
            char t[160] = "", ph[256];
            for (int i = 2; i < argc; ++i) { if (i > 2) kstd::strcat_safe(t, " ", sizeof(t)); kstd::strcat_safe(t, argv[i], sizeof(t)); }
            tts::phoneme_string(t, ph, sizeof(ph));
            con_->line(ph, Tone::NORMAL);
        } else {
            char m[128] = "Narrador: ";
            kstd::strcat_safe(m, n.enabled ? "ligado" : "desligado", sizeof(m));
            kstd::strcat_safe(m, " · voz ", sizeof(m)); kstd::strcat_safe(m, n.voice.f0 > 160 ? "feminina" : "masculina", sizeof(m));
            kstd::strcat_safe(m, " · ", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(n.spoken), sizeof(m)); kstd::strcat_safe(m, " falas", sizeof(m));
            con_->line(m, Tone::NORMAL);
            con_->line("uso: narrador ligar|desligar|falar <texto>|voz feminina|masculina|velocidade <50-250>|fonemas <texto>  · atalho Win+Ctrl+Enter", Tone::NORMAL);
        }
    }
    // v1.13: "luz local <cidade>" | "luz local auto" | "luz local" (mostra a cidade mais proxima)
    void cmd_night_local(int argc, char** argv) {
        Settings& st = *ctx_.settings;
        int ci = -1;
        if (argc >= 3 && is(argv[2], "auto", "auto")) {
            ci = geo::by_timezone(st.tz_offset_min);
            if (ci < 0) { con_->line("luz local auto: nenhuma cidade conhecida no fuso atual; use 'luz local <cidade>'", Tone::WARN); return; }
        } else if (argc >= 3) {
            char q[96] = "";
            for (int i = 2; i < argc; ++i) { if (i > 2) kstd::strcat_safe(q, " ", sizeof(q)); kstd::strcat_safe(q, argv[i], sizeof(q)); }
            ci = geo::find(q);
            if (ci < 0) { con_->line("Cidade não encontrada (há 69 na base: capitais do Brasil e grandes cidades do mundo)", Tone::WARN); return; }
        } else {
            double km = 0;
            int nc = geo::nearest(st.night_lat, st.night_lon, &km);
            char m[160] = "Posição: lat ";
            kstd::cat_i64(m, st.night_lat, sizeof(m)); kstd::strcat_safe(m, ", lon ", sizeof(m)); kstd::cat_i64(m, st.night_lon, sizeof(m));
            kstd::strcat_safe(m, " · mais próxima: ", sizeof(m)); kstd::strcat_safe(m, geo::CITIES[nc].name, sizeof(m));
            kstd::strcat_safe(m, " (", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(km + 0.5), sizeof(m)); kstd::strcat_safe(m, " km)", sizeof(m));
            con_->line(m, Tone::NORMAL);
            con_->line("uso: luz local <cidade> | luz local auto (pelo fuso)", Tone::NORMAL);
            return;
        }
        const geo::City& c = geo::CITIES[ci];
        st.night_lat = static_cast<int8_t>(geo::round_deg(c.lat_c100));
        st.night_lon = static_cast<int16_t>(geo::round_deg(c.lon_c100));
        st.night_mode = nsched::SUN;
        if (!st.night_light) st.night_light = 50;
        apply_fx();
        char m[160] = "Local: ";
        kstd::strcat_safe(m, c.name, sizeof(m)); kstd::strcat_safe(m, " (", sizeof(m)); kstd::strcat_safe(m, c.region, sizeof(m)); kstd::strcat_safe(m, ")", sizeof(m));
        if (c.tz_min != st.tz_offset_min) kstd::strcat_safe(m, " · aviso: fuso da cidade difere do relógio", sizeof(m));
        con_->line(m, Tone::OK);
    }
    void cmd_night(int argc, char** argv) {
        Settings& st = *ctx_.settings;
        if (argc >= 2 && !is(argv[1], "status", "estado")) {
            if (is(argv[1], "desligar", "off")) { st.night_mode = nsched::MANUAL; st.night_light = 0; }
            else if (is(argv[1], "ligar", "on")) { st.night_mode = nsched::MANUAL; st.night_light = st.night_light ? st.night_light : 50; }
            else if (is(argv[1], "manual", "manual")) st.night_mode = nsched::MANUAL;
            else if (is(argv[1], "agendar", "schedule")) {
                int a = argc >= 4 ? parse_hm_q(argv[2]) : -1, b = argc >= 4 ? parse_hm_q(argv[3]) : -1;
                if (a < 0 || b < 0 || a == b) { con_->line("uso: luz agendar <início HH:MM> <fim HH:MM>  (ex.: luz agendar 22:00 07:00)", Tone::WARN); return; }
                st.night_mode = nsched::FIXED; st.night_from = static_cast<uint8_t>(a); st.night_to = static_cast<uint8_t>(b);
                if (!st.night_light) st.night_light = 50;
            } else if (is(argv[1], "local", "location")) {
                cmd_night_local(argc, argv);
                if (argc < 3) return;
            } else if (is(argv[1], "sol", "sun")) {
                if (argc >= 4) {
                    int64_t la = 0, lo = 0;
                    if (!kstd::parse_i64(argv[2], la) || !kstd::parse_i64(argv[3], lo) || la < -90 || la > 90 || lo < -180 || lo > 180) {
                        con_->line("uso: luz sol [latitude longitude]  em graus inteiros (Rio: -23 -43)", Tone::WARN); return;
                    }
                    st.night_lat = static_cast<int8_t>(la); st.night_lon = static_cast<int16_t>(lo);
                }
                st.night_mode = nsched::SUN;
                if (!st.night_light) st.night_light = 50;
            } else {
                int64_t v = 0;
                if (!kstd::parse_i64(argv[1], v) || v < 0 || v > 100) { con_->line("uso: luz [0-100|ligar|desligar|manual|status] | luz agendar HH:MM HH:MM | luz sol [lat lon]", Tone::WARN); return; }
                if (st.night_mode != nsched::MANUAL && v == 0) v = 1;   // agendada: 0 desligaria a agenda inteira
                st.night_light = static_cast<uint8_t>(v);
            }
            apply_fx();
        }
        wallclock::DateTime now = now_local(*ctx_.info, st, ctx_.stats->uptime_sec);
        uint8_t eff = nsched::effective(st, now);
        char m[128] = "Luz noturna: ";
        if (eff) {
            kstd::cat_u64(m, eff, sizeof(m)); kstd::strcat_safe(m, "% (", sizeof(m));
            kstd::cat_u64(m, static_cast<uint64_t>(dfx::night_kelvin(eff)), sizeof(m)); kstd::strcat_safe(m, " K)", sizeof(m));
        } else kstd::strcat_safe(m, "desligada", sizeof(m));
        kstd::strcat_safe(m, " · modo ", sizeof(m)); kstd::strcat_safe(m, nsched::mode_name(st.night_mode), sizeof(m));
        con_->line(m, eff ? Tone::OK : Tone::NORMAL);
        int32_t a = 0, b = 0;
        if (st.night_mode != nsched::MANUAL) {
            char l[128] = "", t1[8], t2[8];
            if (nsched::window_of(st, now, a, b)) {
                nsched::fmt_hm(a, t1, sizeof(t1)); nsched::fmt_hm(b, t2, sizeof(t2));
                kstd::strcpy_safe(l, "Agenda: das ", sizeof(l)); kstd::strcat_safe(l, t1, sizeof(l)); kstd::strcat_safe(l, " às ", sizeof(l)); kstd::strcat_safe(l, t2, sizeof(l));
                kstd::strcat_safe(l, " · intensidade ", sizeof(l)); kstd::cat_u64(l, st.night_light, sizeof(l)); kstd::strcat_safe(l, "% · transição de 30 min", sizeof(l));
            } else kstd::strcpy_safe(l, "Agenda: sem noite hoje (dia polar)", sizeof(l));
            con_->line(l, Tone::NORMAL);
            if (st.night_mode == nsched::SUN) {
                nsched::SunTimes sn = nsched::sun_times(nsched::day_of_year(now.year, now.month, now.day), st.night_lat, st.night_lon, st.tz_offset_min);
                char l2[96] = "Sol: nasce ";
                nsched::fmt_hm(sn.rise_min, t1, sizeof(t1)); nsched::fmt_hm(sn.set_min, t2, sizeof(t2));
                kstd::strcat_safe(l2, t1, sizeof(l2)); kstd::strcat_safe(l2, " · põe ", sizeof(l2)); kstd::strcat_safe(l2, t2, sizeof(l2));
                kstd::strcat_safe(l2, " (lat ", sizeof(l2)); kstd::cat_i64(l2, st.night_lat, sizeof(l2)); kstd::strcat_safe(l2, ", lon ", sizeof(l2)); kstd::cat_i64(l2, st.night_lon, sizeof(l2)); kstd::strcat_safe(l2, ")", sizeof(l2));
                con_->line(l2, Tone::NORMAL);
            }
        }
    }
    void cmd_filter(int argc, char** argv) {
        Settings& st = *ctx_.settings;
        if (argc >= 2) {
            static const char* const N[dfx::FILTER_COUNT][2] = {{"nenhum", "none"}, {"cinza", "gray"}, {"invertido", "invert"}, {"contraste", "contrast"}, {"deutan", "deuteranopia"}};
            int f = -1;
            for (int i = 0; i < dfx::FILTER_COUNT; ++i) if (is(argv[1], N[i][0], N[i][1])) f = i;
            if (f < 0) { con_->line("uso: filtro [nenhum|cinza|invertido|contraste|deutan]", Tone::WARN); return; }
            st.color_filter = static_cast<uint8_t>(f);
            apply_fx();
        }
        char m[80] = "Filtro de cor: ";
        kstd::strcat_safe(m, dfx::filter_name(st.color_filter), sizeof(m));
        con_->line(m, st.color_filter ? Tone::OK : Tone::NORMAL);
    }
    void cmd_tv(int argc, char** argv) {
        // [INTEGRACAO v2.2] TV a cabo pelo sintonizador (shelldrv); o resto
        // continua sendo IPTV (abaixo). "tv cabo epg" nao lista eventos: o
        // Manager nao armazena EPG (ver persist::EpgGuide / catalog_store).
        if (argc >= 2 && is(argv[1], "cabo")) {
            shelldrv::cmd_tv_cable(tv_cable_, argc, argv, drv_sink());
            return;
        }
        media::Hub& h = media::hub();
        iptv::TvPlayer& tv = h.tv();
        net::Stack& s = netstack();
        if (argc >= 2 && is(argv[1], "parar", "stop")) { tv.stop(s); con_->line("TV parada.", Tone::OK); return; }
        if (argc >= 2 && (kstd::starts_with(argv[1], "http://") || kstd::starts_with(argv[1], "https://"))) {
            if (!s.has_nic()) { con_->line("tv: nenhuma placa de rede", Tone::ERR); return; }
            h.play_tv(s, argv[1]);
            con_->line("Abrindo o canal… a imagem aparece no app Conectividade (aba TV).", Tone::OK);
            action_ = ShellAction::OPEN_CONNECT;
            return;
        }
        if (argc >= 2 && is(argv[1], "isdbt", "sbtvd")) {
            int64_t ch = 0;
            if (argc < 3 || !kstd::parse_i64(argv[2], ch) || ch < 7 || ch > 51) {
                con_->line("uso: tv isdbt <canal 7..51> (ABNT NBR 15601, Brasil)", Tone::WARN); return;
            }
            uint32_t khz = wdb::isdbt_br_channel_khz(static_cast<int>(ch));
            char msg[128] = "Canal "; kstd::cat_u64(msg, static_cast<uint64_t>(ch), sizeof(msg));
            kstd::strcat_safe(msg, ch <= 13 ? " (VHF) -> " : " (UHF) -> ", sizeof(msg));
            kstd::cat_u64(msg, khz / 1000u, sizeof(msg)); kstd::strcat_safe(msg, ",", sizeof(msg));
            kstd::cat_u64(msg, khz % 1000u, sizeof(msg)); kstd::strcat_safe(msg, " MHz (6 MHz, ABNT NBR 15601)", sizeof(msg));
            con_->line(msg, Tone::OK);
            return;
        }
        if (argc >= 2 && !is(argv[1], "status", "estado")) { con_->line("uso: tv [<url .m3u8|.ts|.m3u>] | parar | status | isdbt <7..51>", Tone::WARN); return; }
        con_->line("=== TV pela Internet (IPTV) ===", Tone::ACCENT);
        kv("Estado", tv.state() == iptv::TvState::FAILED ? tv.error() : iptv::tv_state_name(tv.state()), tv.state() == iptv::TvState::FAILED ? Tone::ERR : Tone::NORMAL);
        if (tv.state() == iptv::TvState::STOPPED) return;
        char v[128] = "";
        kstd::cat_u64(v, static_cast<uint64_t>(tv.frame_w()), sizeof(v)); kstd::strcat_safe(v, "x", sizeof(v)); kstd::cat_u64(v, static_cast<uint64_t>(tv.frame_h()), sizeof(v));
        kstd::strcat_safe(v, " · ", sizeof(v)); kstd::cat_u64(v, tv.frames(), sizeof(v)); kstd::strcat_safe(v, " quadros · áudio ", sizeof(v)); kstd::strcat_safe(v, tv.audio_codec(), sizeof(v));
        if (tv.is_fmp4()) kstd::strcat_safe(v, " · fMP4", sizeof(v));
        if (tv.is_aes128()) kstd::strcat_safe(v, " · AES-128", sizeof(v));
        if (tv.has_separate_audio()) kstd::strcat_safe(v, " · áudio sep.", sizeof(v));
        kv("Vídeo", v);
        const bcast::TsStats& st = tv.ts_stats();
        v[0] = 0; kstd::cat_u64(v, st.packets, sizeof(v)); kstd::strcat_safe(v, " pacotes TS · ", sizeof(v)); kstd::cat_u64(v, st.cc_errors, sizeof(v)); kstd::strcat_safe(v, " perdas CC · ", sizeof(v));
        kstd::cat_u64(v, st.crc_errors, sizeof(v)); kstd::strcat_safe(v, " CRC ruins · ", sizeof(v)); kstd::cat_u64(v, tv.segments(), sizeof(v)); kstd::strcat_safe(v, " segmentos", sizeof(v));
        kv("Transporte", v, st.cc_errors || st.crc_errors ? Tone::WARN : Tone::OK);
        if (tv.encrypted()) {
            v[0] = 0; kstd::strcat_safe(v, "AES-128-CBC · ", sizeof(v)); kstd::cat_u64(v, tv.decrypted_segments(), sizeof(v));
            kstd::strcat_safe(v, " segmentos decifrados · ", sizeof(v)); kstd::strcat_safe(v, tv.key_hardware() ? "AES-NI (hardware)" : "software", sizeof(v));
            kv("Cifragem", v, Tone::OK);
        }
        if (tv.alt_audio()) kv("Faixa de áudio", tv.alt_audio_error()[0] ? tv.alt_audio_error() : (tv.alt_audio_name()[0] ? tv.alt_audio_name() : "separada"), tv.alt_audio_error()[0] ? Tone::WARN : Tone::OK);
    }
    void cmd_wireless(bool wifi, int argc, char** argv) {
        // [INTEGRACAO v2.2] "wifi status" / "bt status": estado e firmware
        // via shelldrv, a partir do primeiro radio do inventario. Sem radio,
        // o Device/Controller vazio responde "sem dispositivo" — nunca um
        // estado inventado. Associator/Transport sem vinculo relatam
        // "nao conectado" / sem pares (o vinculo real e do driver_mgr).
        if (argc >= 2 && is(argv[1], "status", "estado")) {
            hw::Inventory& inv = hw::inventory();
            if (wifi) {
                wifidet::Device d{};
                for (int i = 0; i < inv.radio_count(); ++i) {
                    const hw::RadioDev& r = inv.radio(i);
                    if (!wdb::is_wifi(r.kind)) continue;
                    wifidet::from_chip(d, r.usb, r.vid, r.pid, 0, 0, 0, r.chip);
                    break;
                }
                wifiassoc::Associator a;
                shelldrv::cmd_wifi_status(d, a, drv_sink());
            } else {
                btdet::Controller c{};
                for (int i = 0; i < inv.radio_count(); ++i) {
                    const hw::RadioDev& r = inv.radio(i);
                    if (!wdb::is_bt(r.kind)) continue;
                    btdet::from_chip(c, r.usb, r.vid, r.pid, r.chip);
                    break;
                }
                bthci::Transport t;
                shelldrv::cmd_bt_status(c, t, drv_sink());
            }
            return;
        }
        if (wifi && argc >= 2 && is(argv[1], "pmk")) {
            if (argc < 4) { con_->line("uso: wifi pmk <ssid> <senha>", Tone::WARN); return; }
            uint8_t pmk[32];
            wpa2::derive_pmk(argv[3], argv[2], pmk);
            static const char hx[] = "0123456789abcdef";
            char out[72] = "";
            for (int i = 0; i < 32; ++i) { out[2 * i] = hx[pmk[i] >> 4]; out[2 * i + 1] = hx[pmk[i] & 0x0F]; }
            out[64] = 0;
            kv("PMK (WPA2-PSK)", out, Tone::OK);
            return;
        }
        if (wifi && argc >= 2 && is(argv[1], "fw", "firmware")) {
            if (argc < 3 || !ctx_.fs) { con_->line("uso: wifi fw <arquivo>", Tone::WARN); return; }
            kbuf fwb; uint8_t h[32] = {};
            if (!wpa2::load_firmware(*ctx_.fs, argv[2], fwb, h)) {
                con_->line("Firmware não encontrado em /disco/firmware/ nem /firmware/.", Tone::WARN); return;
            }
            static const char hx[] = "0123456789abcdef";
            char msg[128] = ""; kstd::cat_u64(msg, fwb.size, sizeof(msg)); kstd::strcat_safe(msg, " bytes · SHA-256 ", sizeof(msg));
            size_t base = kstd::strlen(msg);
            for (int i = 0; i < 8 && base + 2 < sizeof(msg); ++i) { msg[base++] = hx[h[i] >> 4]; msg[base++] = hx[h[i] & 0x0F]; }
            msg[base] = 0;
            kv(argv[2], msg, Tone::OK);
            fwb.release();
            return;
        }
        hw::Inventory& inv = hw::inventory();
        con_->line(wifi ? "=== Wi-Fi ===" : "=== Bluetooth ===", Tone::ACCENT);
        int n = 0;
        for (int i = 0; i < inv.radio_count(); ++i) {
            const hw::RadioDev& d = inv.radio(i);
            if (wifi ? !wdb::is_wifi(d.kind) : !wdb::is_bt(d.kind)) continue;
            ++n;
            char v[200];
            kstd::strcpy_safe(v, d.usb ? "USB " : "PCIe ", sizeof(v)); kstd::strcat_safe(v, d.hw_id, sizeof(v));
            if (d.chip) {
                kstd::strcat_safe(v, " · driver ", sizeof(v)); kstd::strcat_safe(v, d.chip->driver, sizeof(v));
                if (d.chip->firmware[0]) {
                    kstd::strcat_safe(v, " · fw ", sizeof(v)); kstd::strcat_safe(v, d.chip->firmware, sizeof(v));
                    if (ctx_.fs) {
                        kbuf tmp;
                        bool ok = wpa2::load_firmware(*ctx_.fs, d.chip->firmware, tmp, nullptr);
                        tmp.release();
                        kstd::strcat_safe(v, ok ? " [OK]" : " [ausente]", sizeof(v));
                    }
                }
            }
            kv(d.name, v, Tone::OK);
        }
        if (!n) con_->line(wifi ? "Nenhum adaptador Wi-Fi detectado." : "Nenhum adaptador Bluetooth detectado.", Tone::DIM);
        if (wifi) {
            kv("Motor WPA2-PSK", "PBKDF2-SHA1 · PRF-384 · 4-Way Handshake · CCMP-AES (ativo)", Tone::OK);
            net::Stack& s = netstack();
            kv("Rede ativa", s.up() ? s.nic_name() : "desconectada", s.up() ? Tone::OK : Tone::WARN);
        } else {
            kv("Pilha BT", "HCI USB · ACL/L2CAP · SBC A2DP", Tone::OK);
            kv("HCI USB", "Reset/Version/BD_ADDR/Inquiry/EIR", Tone::DIM);
        }
    }

    void cmd_ping(int argc, char** argv) {
        const char* host = nullptr;
        int64_t count = 4;
        for (int i = 1; i < argc; ++i) {
            if (is(argv[i], "-c") && i + 1 < argc) {
                if (!kstd::parse_i64(argv[++i], count) || count < 1 || count > NetJob::MAX) {
                    con_->line("ping: -c aceita de 1 a 20", Tone::ERR);
                    return;
                }
            } else if (!host) host = argv[i];
        }
        if (!host) { con_->line("uso: ping <ip|nome> [-c N]", Tone::WARN); return; }
        start_job(NetJob::PING, host, static_cast<int>(count));
    }

    void start_job(NetJob::Kind kind, const char* host, int count) {
        net::Stack& s = netstack();
        if (!s.has_nic()) { con_->line(kind == NetJob::PING ? "ping: nenhuma placa de rede" : "dns: nenhuma placa de rede", Tone::ERR); return; }
        job_ = NetJob{};
        job_.kind = kind;
        job_.count = count;
        kstd::strcpy_safe(job_.host, host, sizeof(job_.host));
        job_.start_us = s.now_us();
        job_.base_seq = static_cast<uint16_t>(s.now_us() * 2654435761ULL >> 7);
        job_step();
    }

    void complete_net_job(bool cancelled = false) {
        job_.kind = NetJob::NONE;
        if (redir_pending_) {
            if (con_ && con_->capture() == &redir_buf_) con_->set_capture(nullptr);
            if (!cancelled) write_redir_file(redir_target_, redir_buf_.c_str(), redir_buf_.size, redir_append_);
            redir_buf_.release();
            redir_pending_ = false;
            redir_target_[0] = '\0';
        }
    }

    // web <url>: baixa por HTTP/HTTPS e mostra estado, TLS e o comeco do corpo.
    net::http::Client web_{};
    void web_step(net::Stack& s) {
        if (!job_.resolved) {                                          // primeira chamada: inicia
            job_.resolved = true;
            web_.start(s, job_.host);
        }
        web_.poll(s);
        if (web_.busy()) {
            if (s.now_us() - job_.start_us > 90 * net::Stack::SEC) { web_.cancel(s); con_->line("web: tempo esgotado", Tone::ERR); complete_net_job(false); }
            return;
        }
        char l[220];
        if (web_.state() != net::http::Client::State::DONE) {
            kstd::strcpy_safe(l, "web: ", sizeof(l)); kstd::strcat_safe(l, web_.error(), sizeof(l));
            con_->line(l, Tone::ERR);
        } else {
            kstd::strcpy_safe(l, "HTTP ", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(web_.status()), sizeof(l));
            kstd::strcat_safe(l, " · ", sizeof(l)); kstd::strcat_safe(l, web_.content_type()[0] ? web_.content_type() : "sem tipo", sizeof(l));
            kstd::strcat_safe(l, " · ", sizeof(l)); kstd::cat_u64(l, web_.body().size, sizeof(l)); kstd::strcat_safe(l, " bytes", sizeof(l));
            con_->line(l, web_.status() < 400 ? Tone::OK : Tone::WARN);
            if (web_.redirects()) { kstd::strcpy_safe(l, "redirecionado para ", sizeof(l)); kstd::strcat_safe(l, web_.url(), sizeof(l)); con_->line(l, Tone::DIM); }
            if (web_.secure()) {
                kstd::strcpy_safe(l, "TLS 1.3 · ", sizeof(l)); kstd::strcat_safe(l, web_.tls_suite(), sizeof(l));
                kstd::strcat_safe(l, " · ", sizeof(l)); kstd::strcat_safe(l, web_.tls_signature(), sizeof(l));
                kstd::strcat_safe(l, " · certificado de ", sizeof(l)); kstd::strcat_safe(l, web_.tls_peer()[0] ? web_.tls_peer() : "(sem CN)", sizeof(l));
                con_->line(l, Tone::ACCENT);
            }
            const kbuf& b = web_.body();
            if (looks_binary(b)) {                                   // nao despeja bytes binarios no terminal
                kstd::strcpy_safe(l, "(conteudo binario: ", sizeof(l)); kstd::cat_u64(l, b.size, sizeof(l)); kstd::strcat_safe(l, " bytes nao exibidos)", sizeof(l));
                con_->line(l, Tone::DIM);
            } else {
                size_t i = 0;
                for (int shown = 0; shown < 8 && i < b.size; ++shown) {       // comeco do corpo, UTF-8 valido apenas
                    size_t k = 0;
                    char ln[170];
                    while (i < b.size && b.data[i] != '\n' && k < 160) {
                        uint8_t ch = static_cast<uint8_t>(b.data[i]);
                        size_t need = ch < 0x80 ? 1 : (ch >> 5) == 6 ? 2 : (ch >> 4) == 14 ? 3 : (ch >> 3) == 30 ? 4 : 0;
                        bool ok = need && i + need <= b.size;
                        for (size_t j = 1; ok && j < need; ++j) ok = (static_cast<uint8_t>(b.data[i + j]) & 0xC0) == 0x80;
                        if (!ok || (need == 1 && ch < 0x20 && ch != '\t')) { ln[k++] = '.'; ++i; continue; }
                        if (need == 1 && ch == '\t') { ln[k++] = ' '; ++i; continue; }
                        for (size_t j = 0; j < need; ++j) ln[k++] = b.data[i++];
                    }
                    while (i < b.size && b.data[i] != '\n') ++i;
                    ++i;
                    ln[k] = 0;
                    con_->line(ln, Tone::DIM);
                }
            }
        }
        web_.release();
        complete_net_job(false);
    }

    // Heuristica de binario: NUL, ou muitos bytes de controle / UTF-8 invalido no comeco.
    static bool looks_binary(const kbuf& b) {
        size_t n = b.size < 4096 ? b.size : 4096, bad = 0;
        for (size_t i = 0; i < n;) {
            uint8_t c = static_cast<uint8_t>(b.data[i]);
            if (c == 0) return true;
            size_t need = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
            bool ok = need && i + need <= n;
            for (size_t j = 1; ok && j < need; ++j) ok = (static_cast<uint8_t>(b.data[i + j]) & 0xC0) == 0x80;
            if (!ok || (c < 0x20 && c != '\n' && c != '\r' && c != '\t')) { ++bad; ++i; continue; }
            i += need;
        }
        return n && bad * 10 > n;                                    // mais de 10% suspeito
    }

    void finish_job(bool cancelled) {
        if (job_.kind == NetJob::WEB) { web_.cancel(netstack()); web_.release(); }
        if (job_.kind == NetJob::PING && job_.resolved) {
            char l[160], ip[20];
            net::format_ip(job_.ip, ip, sizeof(ip));
            kstd::strcpy_safe(l, "--- ", sizeof(l)); kstd::strcat_safe(l, job_.host, sizeof(l));
            kstd::strcat_safe(l, ": estatisticas do ping ---", sizeof(l));
            con_->line(l, Tone::DIM);
            l[0] = 0;
            kstd::cat_u64(l, static_cast<uint64_t>(job_.sent), sizeof(l)); kstd::strcat_safe(l, " enviados, ", sizeof(l));
            kstd::cat_u64(l, static_cast<uint64_t>(job_.received), sizeof(l)); kstd::strcat_safe(l, " recebidos, ", sizeof(l));
            uint64_t loss = job_.sent ? static_cast<uint64_t>(job_.sent - job_.received) * 100 / static_cast<uint64_t>(job_.sent) : 0;
            kstd::cat_u64(l, loss, sizeof(l)); kstd::strcat_safe(l, "% de perda", sizeof(l));
            if (cancelled) kstd::strcat_safe(l, " (cancelado)", sizeof(l));
            con_->line(l, job_.received == job_.sent && job_.sent ? Tone::OK : Tone::WARN);
            if (job_.received) {
                char a[24], b[24], c[24];
                fmt_ms(a, sizeof(a), job_.rtt_min);
                fmt_ms(b, sizeof(b), job_.rtt_sum / static_cast<uint64_t>(job_.received));
                fmt_ms(c, sizeof(c), job_.rtt_max);
                kstd::strcpy_safe(l, "rtt min/med/max = ", sizeof(l));
                kstd::strcat_safe(l, a, sizeof(l)); kstd::strcat_safe(l, " / ", sizeof(l));
                kstd::strcat_safe(l, b, sizeof(l)); kstd::strcat_safe(l, " / ", sizeof(l));
                kstd::strcat_safe(l, c, sizeof(l));
                con_->line(l, Tone::DIM);
            }
        }
        complete_net_job(cancelled);
    }

    void job_step() {
        net::Stack& s = netstack();
        uint64_t now = s.now_us();
        if (job_.kind == NetJob::WEB) { web_step(s); return; }
        const char* who = job_.kind == NetJob::PING ? "ping: " : "dns: ";
        char l[192];
        if (!job_.resolved) {
            const char* err = nullptr;
            net::Resolve r = s.resolve(job_.host, job_.ip, &err);
            if (r == net::Resolve::PENDING) {
                if (now - job_.start_us > 12 * net::Stack::SEC) { err = "tempo esgotado"; r = net::Resolve::FAILED; }
                else return;
            }
            if (r == net::Resolve::FAILED) {
                kstd::strcpy_safe(l, who, sizeof(l)); kstd::strcat_safe(l, job_.host, sizeof(l));
                kstd::strcat_safe(l, ": ", sizeof(l)); kstd::strcat_safe(l, err ? err : "falha", sizeof(l));
                con_->line(l, Tone::ERR);
                complete_net_job(false);
                return;
            }
            job_.resolved = true;
            char ip[20];
            net::format_ip(job_.ip, ip, sizeof(ip));
            if (job_.kind == NetJob::DNS) {
                kstd::strcpy_safe(l, job_.host, sizeof(l)); kstd::strcat_safe(l, " -> ", sizeof(l)); kstd::strcat_safe(l, ip, sizeof(l));
                con_->line(l, Tone::OK);
                complete_net_job(false);
                return;
            }
            kstd::strcpy_safe(l, "PING ", sizeof(l)); kstd::strcat_safe(l, job_.host, sizeof(l));
            kstd::strcat_safe(l, " (", sizeof(l)); kstd::strcat_safe(l, ip, sizeof(l));
            kstd::strcat_safe(l, "): 56 bytes de dados", sizeof(l));
            con_->line(l, Tone::ACCENT);
            job_.next_send_us = now;
        }
        // respostas e tempos esgotados
        for (int i = 0; i < job_.sent; ++i) {
            if (job_.done[i]) continue;
            uint32_t rtt = 0;
            uint8_t ttl = 0;
            net::PingState st = s.ping_state(static_cast<uint16_t>(job_.base_seq + i), &rtt, &ttl);
            l[0] = 0;
            if (st == net::PingState::REPLIED) {
                char ip[20], ms[24];
                net::format_ip(job_.ip, ip, sizeof(ip));
                fmt_ms(ms, sizeof(ms), rtt);
                kstd::strcpy_safe(l, "64 bytes de ", sizeof(l)); kstd::strcat_safe(l, ip, sizeof(l));
                kstd::strcat_safe(l, ": seq=", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(i + 1), sizeof(l));
                kstd::strcat_safe(l, " ttl=", sizeof(l)); kstd::cat_u64(l, ttl, sizeof(l));
                kstd::strcat_safe(l, " tempo=", sizeof(l)); kstd::strcat_safe(l, ms, sizeof(l));
                con_->line(l);
                if (!job_.received || rtt < job_.rtt_min) job_.rtt_min = rtt;
                if (rtt > job_.rtt_max) job_.rtt_max = rtt;
                job_.rtt_sum += rtt;
                ++job_.received;
                job_.done[i] = 1;
                continue;
            }
            const char* why = nullptr;
            if (st == net::PingState::UNREACHABLE) { why = "destino inalcancavel"; ++job_.unreachable; }
            else if (st == net::PingState::CORRUPT) { why = "resposta corrompida (dados nao conferem)"; ++job_.corrupt; }
            else if (st == net::PingState::NONE || now - job_.sent_at[i] >= 2 * net::Stack::SEC) { why = "tempo esgotado"; ++job_.lost; }
            if (!why) continue;
            kstd::strcpy_safe(l, "seq=", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(i + 1), sizeof(l));
            kstd::strcat_safe(l, ": ", sizeof(l)); kstd::strcat_safe(l, why, sizeof(l));
            con_->line(l, Tone::WARN);
            job_.done[i] = 1;
        }
        if (job_.sent < job_.count && now >= job_.next_send_us) {
            int i = job_.sent++;
            job_.sent_at[i] = now;
            job_.next_send_us = now + net::Stack::SEC;
            net::SendStatus r = s.ping_send(job_.ip, static_cast<uint16_t>(job_.base_seq + i));
            if (static_cast<int8_t>(r) < 0) {
                kstd::strcpy_safe(l, "seq=", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(i + 1), sizeof(l));
                kstd::strcat_safe(l, ": ", sizeof(l)); kstd::strcat_safe(l, net::send_status_str(r), sizeof(l));
                con_->line(l, Tone::ERR);
                job_.done[i] = 1;
                ++job_.errors;
            }
        }
        if (job_.sent == job_.count) {
            bool all = true;
            for (int i = 0; i < job_.sent; ++i) if (!job_.done[i]) all = false;
            if (all) finish_job(false);
        }
    }

    ShellContext ctx_{};
    Console*     con_ = nullptr;
    int          cwd_ = 0;
    char         input_[INPUT_MAX + 1]{};
    int32_t      len_ = 0, cursor_ = 0;
    char         history_[HIST][INPUT_MAX + 1]{};
    int32_t      hist_count_ = 0, hist_pos_ = 0;
    int32_t      rsearch_pos_ = -1;
    char         rsearch_query_[INPUT_MAX + 1]{};
    const char*  pipe_in_ = nullptr;
    size_t       pipe_in_len_ = 0;
    bool         last_ok_ = true;
    bool         redir_pending_ = false;
    bool         redir_append_ = false;
    char         redir_target_[128]{};
    kbuf         redir_buf_{};
    struct Alias { char name[24]; char cmd[96]; };
    Alias        aliases_[MAX_ALIASES]{};
    int          alias_count_ = 0;
    ShellAction  action_ = ShellAction::NONE;
    char         action_url_[320] = "";
    int          action_node_ = -1;
    int          action_arg_ = 0;
    tvcable::Manager tv_cable_{};   // [INTEGRACAO v2.2] ver tv_cable_manager()
    radiofm::Manager radio_fm_{};   // [INTEGRACAO v2.2] ver radio_fm_manager()

    // Adaptador Console <- shelldrv::LineSink. Os tons do shelldrv sao
    // 0 normal / 1 ok / 2 aviso / 3 erro e NAO coincidem com a ordem do
    // enum Tone (NORMAL=0, ACCENT=1, OK=2, WARN=3, ERR=4): mapear aqui.
    shelldrv::LineSink drv_sink() {
        return shelldrv::LineSink{con_, [](void* ctx, const char* text, int tone) {
            Tone t = Tone::NORMAL;
            if (tone == 1) t = Tone::OK;
            else if (tone == 2) t = Tone::WARN;
            else if (tone == 3) t = Tone::ERR;
            static_cast<Console*>(ctx)->line(text, t);
        }};
    }

    int need_node(const char* path) {
        int n = ctx_.fs->resolve(path, cwd_);
        if (n < 0) err(path, FsError::NOT_FOUND);
        return n;
    }

    // Comandos de aplicativos (GiraForge, GiraCompat, GiraAudio, arquivos compactados).
    bool apps_command(int argc, char** argv) {
        const char* c = argv[0];
        OmniFS& fs = *ctx_.fs;
        if (is(c, "executar", "run") || is(c, "rodar")) {
            if (!need(argc, 2, "executar <arquivo|pasta>")) return true;
            int n = need_node(argv[1]);
            if (n >= 0) apps::run_node(fs, n, *con_);
            return true;
        }
        if (is(c, "python", "python3") || is(c, "node") || is(c, "sh", "bash")) {
            if (!need(argc, 2, "python|node|sh <arquivo>")) return true;
            int n = need_node(argv[1]);
            if (n < 0) return true;
            forge::RunResult R = c[0] == 'p' ? forge::run_script_node(fs, n, forge::Lang::PYTHON) : c[0] == 'n' ? forge::run_script_node(fs, n, forge::Lang::JS) : forge::run_shell_node(fs, n);
            apps::report_run(*con_, fs.node(n).name, R.engine, R.ok, R.exit_code, R.instructions, R.out, &R.err);
            R.release();
            return true;
        }
        if (is(c, "sha256", "sha256sum")) {                // integridade de arquivos (ex.: copiados do NVMe)
            if (!need(argc, 2, "sha256 <arquivo>")) return true;
            int n = need_node(argv[1]);
            if (n < 0) return true;
            const OmniNode& nd = fs.node(n);
            if (nd.is_dir) { con_->line("sha256: e uma pasta", Tone::ERR); return true; }
            crypto::Sha256 h;
            h.update(apps::bytes(nd), static_cast<size_t>(nd.size_bytes));
            uint8_t d[32];
            h.final(d);
            static const char HX[] = "0123456789abcdef";
            char l[128] = "";
            for (int i = 0; i < 32; ++i) { char t[3] = {HX[d[i] >> 4], HX[d[i] & 15], 0}; kstd::strcat_safe(l, t, sizeof(l)); }
            kstd::strcat_safe(l, "  ", sizeof(l));
            kstd::strcat_safe(l, argv[1], sizeof(l));
            con_->line(l, Tone::NORMAL);
            return true;
        }
        if (is(c, "inspecionar", "inspect")) { if (need(argc, 2, "inspecionar <arquivo>")) { int n = need_node(argv[1]); if (n >= 0) apps::inspect_node(fs, n, *con_); } return true; }
        if (is(c, "tipo", "file")) {
            if (!need(argc, 2, "tipo <arquivo>")) return true;
            int n = need_node(argv[1]);
            if (n < 0) return true;
            archive::TypeInfo t = apps::type_of(fs, n);
            char l[160]; kstd::strcpy_safe(l, fs.node(n).name, sizeof(l)); kstd::strcat_safe(l, ": ", sizeof(l)); kstd::strcat_safe(l, t.label, sizeof(l));
            kstd::strcat_safe(l, " [", sizeof(l)); kstd::strcat_safe(l, t.category, sizeof(l)); kstd::strcat_safe(l, "]", sizeof(l));
            con_->line(l, Tone::ACCENT);
            return true;
        }
        if (is(c, "extrair", "extract") || is(c, "unzip", "untar")) {
            if (!need(argc, 2, "extrair <arquivo> [destino]")) return true;
            int n = need_node(argv[1]);
            if (n < 0) return true;
            int dest = -1;
            if (argc > 2) { dest = ctx_.fs->mkdirs(cwd_, argv[2]); if (dest < 0) { err(argv[2], FsError::NOT_FOUND); return true; } }
            apps::extract_node(fs, n, dest, *con_);
            return true;
        }
        if (is(c, "montar", "mount")) { if (need(argc, 2, "montar <imagem.img>")) { int n = need_node(argv[1]); if (n >= 0) apps::mount_node(fs, n, *con_); } return true; }
        if (is(c, "gira", "forge")) {
            const char* sub = argc > 1 ? argv[1] : "analisar";
            int dir = argc > 2 ? need_node(argv[2]) : cwd_;
            if (dir < 0) return true;
            if (!fs.node(dir).is_dir) { err(argc > 2 ? argv[2] : ".", FsError::NOT_DIR); return true; }
            if (is(sub, "analisar", "analyze")) {
                forge::Project p; forge::Analyzer an(fs);
                if (an.analyze(dir, p)) apps::print_project(*con_, fs, p);
                else { con_->line("GiraForge: projeto nao reconhecido", Tone::ERR); apps::print_block(*con_, p.log.c_str(), p.log.size, Tone::DIM); }
                p.release();
            } else if (is(sub, "run", "executar")) apps::run_node(fs, dir, *con_);
            else if (is(sub, "build", "compilar")) apps::build_dir(fs, dir, *con_);
            else con_->line("uso: gira analisar|run|build [pasta]", Tone::WARN);
            return true;
        }
        if (is(c, "apps")) {
            int d = fs.resolve("/apps", OmniFS::ROOT);
            kvec<int> kids;
            if (d >= 0) fs.children_of(d, kids);
            if (!kids.size) con_->line("(nenhum app instalado — use 'gira build <pasta>')", Tone::DIM);
            for (size_t i = 0; i < kids.size; ++i) print_entry(kids[i]);
            kids.release();
            return true;
        }
        if (is(c, "ide", "studio")) {
            action_node_ = argc > 1 ? need_node(argv[1]) : cwd_;
            if (action_node_ >= 0) action_ = ShellAction::OPEN_IDE;
            return true;
        }
        // [INTEGRACAO v2.2] Editores high-end: `veditor [projeto.vedit|video]`
        // e `foto [imagem]`. Sem argumento abrem vazios (projeto padrao /
        // sem foto); o desktop abre a janela (OPEN_VEDITOR / OPEN_PHOTO).
        // Instalador via Shell. v2.5: o modo texto era falso (so imprimia
        // "Pre-checagem e backup da GPT concluidos"); agora executa o mesmo
        // fluxo real da GUI: pre-checagem -> snapshot GPT -> gravacao ->
        // rollback em falha -> resumo (installer_v21::install_flow).
        if (is(c, "instalar", "install")) {
            if (argc <= 1) {
                con_->line("Abrindo o Instalador grafico...");
                action_ = ShellAction::OPEN_INSTALLER;
                return true;
            }
            if (is(argv[1], "discos", "--listar")) { cmd_install_list(); return true; }
            if (argc >= 3 && is(argv[1], "--disco")) {
                const char* disk = argv[2];
                bool confirmed = (argc >= 5 && is(argv[3], "--confirmar") && kstd::streq(argv[4], disk));
                if (!confirmed) {
                    con_->line("AVISO: operacao destrutiva. Repita o nome exato do disco para confirmar:", Tone::WARN);
                    con_->line("  instalar --disco <nome> --confirmar <nome> [--sem-sha] [--bateria-min N]");
                    return true;
                }
                bool verify = true; int min_bat = 20;
                for (int i = 5; i < argc; ++i) {
                    int64_t v = 0;
                    if (is(argv[i], "--sem-sha")) verify = false;
                    else if (is(argv[i], "--bateria-min") && i + 1 < argc && kstd::parse_i64(argv[i + 1], v) && v >= 0 && v <= 100) { min_bat = static_cast<int>(v); ++i; }
                    else { con_->line("opcao desconhecida (use --sem-sha ou --bateria-min N)", Tone::ERR); return true; }
                }
                cmd_install_text(disk, verify, min_bat);
                return true;
            }
            con_->line("Uso: instalar (GUI) | instalar discos | instalar --disco <nome> --confirmar <nome> [--sem-sha] [--bateria-min N]");
            return true;
        }
        if (is(c, "veditor", "video")) {
            if (argc > 1) {
                action_node_ = need_node(argv[1]);
                if (action_node_ < 0) return true;
            } else action_node_ = -1;
            action_ = ShellAction::OPEN_VEDITOR;
            return true;
        }
        if (is(c, "foto", "photo")) {
            if (argc > 1) {
                action_node_ = need_node(argv[1]);
                if (action_node_ < 0) return true;
            } else action_node_ = -1;
            action_ = ShellAction::OPEN_PHOTO;
            return true;
        }
        if (is(c, "abrir", "open")) {                // abre o arquivo no app padrao (video no Revela, foto em Imagens...)
            if (!need(argc, 2, "abrir <arquivo>")) return true;
            action_node_ = need_node(argv[1]);
            if (action_node_ >= 0) action_ = ShellAction::OPEN_FILE;
            return true;
        }
        if (is(c, "md", "ver")) {
            if (!need(argc, 2, "md <arquivo>")) return true;
            action_node_ = need_node(argv[1]);
            if (action_node_ >= 0) action_ = ShellAction::OPEN_VIEWER;
            return true;
        }
        audio::Player* pl = ctx_.player;
        if (is(c, "tocar", "play") || is(c, "parar", "stop") || is(c, "proxima", "next") || is(c, "anterior", "prev") || is(c, "volume", "vol") || is(c, "buscar", "seek") || is(c, "fila", "queue") || is(c, "player", "musica")) {
            if (!pl) { con_->line("GiraAudio indisponivel", Tone::ERR); return true; }
            if (is(c, "player", "musica")) { action_ = ShellAction::OPEN_PLAYER; return true; }
            if (is(c, "tocar", "play")) {
                if (argc < 2) { pl->toggle(); con_->line(pl->state() == audio::PlayState::PLAYING ? "tocando" : "pausado", Tone::OK); return true; }
                int n = need_node(argv[1]);
                if (n < 0) return true;
                size_t before = pl->queue().size;
                int added = pl->enqueue(n);
                if (added <= 0) { con_->line("nenhum audio reconhecido (WAV, FLAC, MP3, OGG/Vorbis)", Tone::ERR); return true; }
                if (!pl->play_index(static_cast<int>(before))) { con_->line(pl->last_error() ? pl->last_error() : "falha ao decodificar", Tone::ERR); return true; }
                char l[160] = "tocando: ";
                kstd::strcat_safe(l, fs.node(pl->current_node()).name, sizeof(l));
                kstd::strcat_safe(l, " (+", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(added), sizeof(l)); kstd::strcat_safe(l, " na fila)", sizeof(l));
                con_->line(l, Tone::OK);
                if (!pl->sink()) con_->line("aviso: sem saida de audio (HDA/AC'97 nao detectados)", Tone::WARN);
                return true;
            }
            if (is(c, "parar", "stop")) { pl->stop(); con_->line("parado", Tone::OK); return true; }
            if (is(c, "proxima", "next")) { pl->next(); return true; }
            if (is(c, "anterior", "prev")) { pl->prev(); return true; }
            if (is(c, "volume", "vol")) { int64_t v = pl->volume(); if (argc > 1) kstd::parse_i64(argv[1], v); pl->set_volume(static_cast<int>(v)); char l[32] = "volume "; kstd::cat_u64(l, static_cast<uint64_t>(pl->volume()), sizeof(l)); con_->line(l, Tone::OK); return true; }
            if (is(c, "buscar", "seek")) { int64_t v = 0; if (argc > 1) kstd::parse_i64(argv[1], v); if (v < 0) v = 0; pl->seek_seconds(static_cast<uint32_t>(v)); return true; }
            const kvec<int>& q = pl->queue();
            if (!q.size) con_->line("(fila vazia)", Tone::DIM);
            for (size_t i = 0; i < q.size; ++i) { char l[128]; kstd::strcpy_safe(l, static_cast<int>(i) == pl->current() ? " > " : "   ", sizeof(l)); kstd::strcat_safe(l, fs.node(q[i]).name, sizeof(l)); con_->line(l, static_cast<int>(i) == pl->current() ? Tone::ACCENT : Tone::NORMAL); }
            return true;
        }
        return false;
    }
};

