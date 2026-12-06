#pragma once
#include "app_base.hpp"
#include "shell.hpp"
#include "ide.hpp"
#include "markdown.hpp"
#include "../arch/hal.hpp"
#include "../kernel/console.hpp"
#include "../kernel/mm.hpp"
#include "../kernel/sched.hpp"
#include "../kernel/system.hpp"
#include "../kernel/vfs.hpp"
#include "apps/app_calc.hpp"
#include "apps/app_notes.hpp"
#include "apps/app_settings.hpp"
#include "apps/app_calendar.hpp"
#include "apps/app_paint.hpp"
#include "apps/app_images.hpp"
#include "apps/app_browser.hpp"
#include "apps/app_game.hpp"
#include "apps/app_about.hpp"
#include "apps/app_music.hpp"
#include "apps/app_forma.hpp"
#include "apps/app_revela.hpp"
#include "apps/app_lume.hpp"
#include "apps/app_camera.hpp"
#include "apps/app_studio.hpp"
#include "apps/app_platform.hpp"
#include "apps/app_usage.hpp"
#include "apps/app_installer.hpp"
#include "apps/app_connect.hpp"
#include "apps/app_video_editor_ui.hpp"  // [INTEGRACAO v2.2] WIN_VEDITOR = 23
#include "apps/app_photo_editor.hpp"     // [INTEGRACAO v2.2] WIN_PHOTO_EDITOR = 24
#include "vkeyboard.hpp"                 // [v2.2 fix] teclado virtual ABNT2 (antes sem uso em producao)

// Ambiente de desktop do GiraOS Elite 1.0 ("GiraGlass").
// Hibrido macOS + Windows 11: barra de menus global no topo, dock flutuante
// com ampliacao e botao Iniciar, menu Iniciar centralizado, Spotlight,
// Central de Controle, Snap Layouts, areas de trabalho virtuais, Visao de
// Tarefas, Alt+Tab, notificacoes e materiais Mica/Acrylic.
// UI em modo imediato: cada controle desenhado registra seu retangulo
// "quente"; o mesmo registro serve para hover e clique.

#include "screenshot.hpp"
#include "clip_history.hpp"
#include "night_schedule.hpp"
#include "screen_rec.hpp"
#include "geo.hpp"

enum class SystemScreen : uint8_t { BOOT_SPLASH = 0, LOCK_SCREEN = 1, DESKTOP = 2 };
enum class Overlay : uint8_t { NONE, HELP, STRESS, VIEWER, ARCHIVE };
enum class Popup : uint8_t { NONE, START, SPOTLIGHT, DOCK_SEARCH, CONTROL, CALENDAR, LOGO_MENU, APP_MENU, CONTEXT, POWER, SNAP, ALTTAB, TASKVIEW, CLIPBOARD };

struct StressReport {
    bool executed = false;
    MemoryManager::StressResult mm;
    TaskScheduler::StressResult sched;
    OmniFS::StressResult fs;
    uint64_t render_us = 0;        // custo medio de um quadro completo
    uint64_t fill_mpix = 0;        // megapixels/s da composicao
    uint64_t present_mbps = 0;     // vazao de copia para a VRAM
    uint64_t elapsed_us = 0;
};

struct Window {
    Rect     r{0, 0, 0, 0};
    Rect     restore{0, 0, 0, 0};
    bool     open = false;
    bool     minimized = false;
    bool     maximized = false;
    uint8_t  desktop = 0;
    uint8_t  anim = 0;          // 1 abrindo, 2 fechando, 3 minimizando, 4 restaurando
    uint64_t anim_t0 = 0;
};

// Acoes dos menus (barra de menus, contexto, Iniciar).
enum Act : int32_t {
    ACT_NONE = 0, ACT_NEW_FILE, ACT_NEW_FOLDER, ACT_OPEN_TERMINAL, ACT_NEXT_WALLPAPER, ACT_SETTINGS, ACT_REFRESH,
    ACT_OPEN, ACT_OPEN_IDE, ACT_RENAME, ACT_DELETE, ACT_PROPS, ACT_ABOUT, ACT_LOCK, ACT_REBOOT, ACT_SHUTDOWN,
    ACT_CLOSE_WIN, ACT_MINIMIZE, ACT_ZOOM, ACT_SNAP_LEFT, ACT_SNAP_RIGHT, ACT_HELP, ACT_STRESS, ACT_FORCE_QUIT,
    ACT_SHOW_DESKTOP, ACT_TASKVIEW, ACT_NEW_DESKTOP, ACT_NEXT_WINDOW,
    ACT_AUDIT, ACT_BENCH, ACT_THEME_TOGGLE, ACT_POWER_SAVER, ACT_POWER_PERF, ACT_ROTATE_90,
    ACT_KEY_BASE = 1000 // + caractere com Ctrl
};

struct MenuItem { const char* label; uint16_t icon; int32_t action; const char* hint; bool sep_after; };

// Ordem inicial de empilhamento das janelas: precisa conter cada janela uma vez.
// Antes faltavam Forma 3D e Revela (sobravam dois zeros = Arquivos repetido), e
// trazer uma delas para frente tirava outra janela da pilha (ela sumia da tela).
inline constexpr uint8_t WIN_ORDER[WIN_COUNT] = {WIN_CONNECT, WIN_INSTALLER, WIN_USAGE, WIN_PLATFORM, WIN_STUDIO, WIN_CAMERA, WIN_LUME, WIN_PHOTO_EDITOR, WIN_VEDITOR, WIN_REVELA, WIN_FORMA, WIN_ABOUT, WIN_GAME, WIN_BROWSER, WIN_IMAGES, WIN_PAINT, WIN_CALENDAR,
                                                 WIN_NOTES, WIN_CALC, WIN_SETTINGS, WIN_IDE, WIN_PLAYER, WIN_TASKS, WIN_TERMINAL, WIN_EXPLORER};
constexpr bool win_order_ok() {
    for (int id = 0; id < WIN_COUNT; ++id) {
        int n = 0;
        for (int i = 0; i < WIN_COUNT; ++i) if (WIN_ORDER[i] == id) ++n;
        if (n != 1) return false;
    }
    return true;
}
static_assert(win_order_ok(), "WIN_ORDER precisa listar cada janela exatamente uma vez");

class DesktopEnvironment final : public DeskServices {
public:
    static constexpr int32_t MAX_DESKTOPS = 4;

    void init(const BootInfo& info, MemoryManager& mm, TaskScheduler& sched, OmniFS& fs,
              Settings& settings, SystemStats& stats, Console& con, Compositor& gfx, audio::Player* player = nullptr) {
        info_ = &info; mm_ = &mm; sched_ = &sched; fs_ = &fs; player_ = player;
        settings_ = &settings; stats_ = &stats; con_ = &con; gfx_ = &gfx;
        screen_ = SystemScreen::BOOT_SPLASH;
        if (uint32_t q = (info.cfg_flags & CFG_ROT_MASK) >> CFG_ROT_SHIFT) gfx.set_rotation(static_cast<int>(q));   // giraos.cfg: rotacao=
        cursor_x_ = static_cast<int32_t>(gfx.width() / 2);
        cursor_y_ = static_cast<int32_t>(gfx.height() / 2);
        exp_dir_ = fs.resolve("/usuarios/admin", OmniFS::ROOT);
        if (exp_dir_ < 0) exp_dir_ = OmniFS::ROOT;
        exp_sel_ = -1;
        ShellContext sc;
        sc.info = &info; sc.fs = &fs; sc.sched = &sched; sc.mm = &mm;
        sc.settings = &settings; sc.stats = &stats; sc.gfx = &gfx; sc.player = player;
        shell_.init(sc, &con);
        ide_.init(sc);
        music_app_.set_player(player);
        AppEnv env;
        env.fs = &fs; env.settings = &settings; env.stats = &stats; env.info = &info; env.desk = this;
        apps_[WIN_SETTINGS] = &settings_app_; apps_[WIN_CALC] = &calc_app_; apps_[WIN_NOTES] = &notes_app_;
        apps_[WIN_CALENDAR] = &calendar_app_; apps_[WIN_PAINT] = &paint_app_; apps_[WIN_IMAGES] = &images_app_;
        apps_[WIN_BROWSER] = &browser_app_; apps_[WIN_GAME] = &game_app_; apps_[WIN_ABOUT] = &about_app_;
        apps_[WIN_PLAYER] = &music_app_; apps_[WIN_FORMA] = &forma_app_; apps_[WIN_REVELA] = &revela_app_;
        apps_[WIN_LUME] = &lume_app_;
        apps_[WIN_CAMERA] = &camera_app_; apps_[WIN_STUDIO] = &studio_app_; apps_[WIN_PLATFORM] = &platform_app_; apps_[WIN_USAGE] = &usage_app_; apps_[WIN_INSTALLER] = &installer_app_; apps_[WIN_CONNECT] = &connect_app_;
        // [INTEGRACAO v2.2] A Central de Conectividade mostra os cartoes
        // connectui (radio FM/AM e TV a cabo) a partir dos gerentes do
        // Shell — o Shell continua sendo o dono deles.
        connect_app_.bind_drivers(&shell_.tv_cable_manager(), &shell_.radio_fm_manager());
        // [INTEGRACAO v2.2] Editores de video e foto: antes os WinIds 23/24
        // existiam em app_base.hpp mas nenhum App estava registrado — o dock
        // e o Iniciar listavam janelas sem conteudo.
        apps_[WIN_VEDITOR] = &veditor_app_; apps_[WIN_PHOTO_EDITOR] = &photo_editor_app_;
        studio_app_.set_player(player);
        revela_app_.set_player(player);
        usage_app_.bind(&usage_, &pet_, nullptr);
        for (App* a : apps_) if (a) a->attach(env);
        user_profile().load(fs);                 // foto ou GIF animado de perfil salvo
        drvmgr::manager().init(info, fs, settings);
        {
            uint8_t h = 0;
            switch (hw::inventory().form_factor()) {
                case hw::FormFactor::NOTEBOOK: h = 2; break;
                case hw::FormFactor::TABLET:   h = 3; break;
                case hw::FormFactor::PHONE:    h = 4; break;
                case hw::FormFactor::TV:       h = 5; break;
                case hw::FormFactor::HYBRID:   h = 6; break;
                default: h = 0; break;
            }
            devc::state().hw_hint = h;
        }
        if (player_) player_->set_volume(settings.volume);
        update_scale();
        layout_windows();
        apply_appearance();
        load_wellbeing();
        scene_dirty_ = true;
    }

    // ---------------------------------------------------------------- entrada
    void handle_input(const InputEvent& ev) {
        ++stats_->events_total;
        last_input_ms_ = now_ms_;
        if (ev.type == InputEvent::Type::MOUSE) { handle_mouse(ev); return; }
        if (ev.type != InputEvent::Type::KEY) return;
        if (ev.released) {   // tecla solta: so para o app em foco que pede (jogos); nunca dispara atalhos
            int fr = screen_ == SystemScreen::DESKTOP && overlay_ == Overlay::NONE ? focused() : -1;
            if (fr >= 0 && apps_[fr] && apps_[fr]->wants_key_up()) apps_[fr]->key(ev);
            return;
        }
        scene_dirty_ = true;

        if (screen_ == SystemScreen::BOOT_SPLASH) { finish_boot(); return; }
        if (screen_ == SystemScreen::LOCK_SCREEN) {
            if (ev.key == Key::ENTER || ev.key == Key::CHAR || ev.key == Key::TAB || ev.key == Key::SUPER) unlock();
            return;
        }
        if (overlay_ != Overlay::NONE) { overlay_key(ev); return; }
        if (sel_.on) { area_key(ev); return; }

        bool ctrl = (ev.mods & Mod::CTRL) != 0, alt = (ev.mods & Mod::ALT) != 0, sup = (ev.mods & Mod::SUPER) != 0;
        uint32_t lc = ev.key == Key::CHAR ? (ev.cp | 0x20) : 0;

        // Atalhos globais do sistema (antes dos apps)
        // Iniciar: tecla Windows/Command sozinha ou Ctrl+Esc (o firmware UEFI nao entrega a tecla Windows isolada)
        if (ev.key == Key::SUPER || (ev.key == Key::ESC && (ev.mods & Mod::CTRL))) { toggle_popup(Popup::START); return; }
        if (pet_.matches_hotkey(ev)) { toggle_pet(); return; }   // companheiro: Shift + tecla configuravel (padrao F11)
        if (ev.key == Key::CHAR && ev.cp == ' ' && (ctrl || alt || sup) && !(ctrl && alt)) { toggle_popup(Popup::SPOTLIGHT); return; }
        if (ctrl && !alt && !sup && lc == 'k' && focused() != WIN_IDE) { toggle_popup(Popup::SPOTLIGHT); return; }
        if (ev.key == Key::TAB && alt) { alttab_step(); return; }
        // v1.11: captura de tela (macOS Cmd+Shift+3/4, Windows Win+Shift+S), lupa, filtros e area de transferencia
        bool shf = (ev.mods & Mod::SHIFT) != 0;
        if (ev.key == Key::CHAR && ctrl && shf && !alt && (ev.cp == '3' || ev.cp == '#')) { take_screenshot(false); return; }
        // v1.12: Ctrl+Shift+4 (macOS) e Win+Shift+S (Windows) abrem a selecao de area; Espaco nela = janela
        if (ev.key == Key::CHAR && ctrl && shf && !alt && (ev.cp == '4' || ev.cp == '$')) { begin_area_select(); return; }
        if (ev.key == Key::CHAR && ctrl && shf && !alt && (ev.cp == '5' || ev.cp == '%')) { take_screenshot(true); return; }
        if (ev.key == Key::CHAR && sup && shf && lc == 's') { begin_area_select(); return; }
        if (ev.key == Key::CHAR && sup && alt && lc == 'r') { toggle_recording(); return; }
        // v1.13: Win+Shift+R grava uma area (seleciona e grava); Win+Ctrl+Enter / Win+F5 liga o Narrador
        if (ev.key == Key::CHAR && sup && shf && !alt && lc == 'r') { if (recording()) stop_recording(false); else begin_area_select(true); return; }
        if ((sup && ctrl && ev.key == Key::ENTER) || (sup && ev.key == Key::F5)) { toggle_narrator(); return; }
        if (sup && ev.key == Key::CHAR && (ev.cp == '+' || ev.cp == '=')) { zoom_step(+1); return; }
        if (sup && ev.key == Key::CHAR && (ev.cp == '-' || ev.cp == '_')) { zoom_step(-1); return; }
        if (sup && ev.key == Key::ESC && zoom_q8_ > 256) { set_zoom_level(256); return; }
        if (sup && !ctrl && lc == 'v') { toggle_popup(Popup::CLIPBOARD); return; }
        if (ctrl && sup && lc == 'c') { toggle_color_filter(); return; }
        if (ctrl && alt && lc == 'n') { toggle_night_light(); return; }
        if (sup && ev.key == Key::TAB) { toggle_popup(Popup::TASKVIEW); return; }
        if ((ctrl && alt) || (ctrl && sup)) {
            if (ev.key == Key::LEFT) { switch_desktop(desk_ - 1); return; }
            if (ev.key == Key::RIGHT) { switch_desktop(desk_ + 1); return; }
            if (lc == 'l') { lock(); return; }
            if (lc == 'd') { add_desktop(); return; }
        }
        if (sup) {
            if (ev.key == Key::LEFT) { snap_focused(1); return; }
            if (ev.key == Key::RIGHT) { snap_focused(2); return; }
            if (ev.key == Key::UP) { snap_focused(0); return; }
            if (ev.key == Key::DOWN) { int f = focused(); if (f >= 0) minimize_window(f); return; }
            if (lc == 'e') { focus_window(WIN_EXPLORER); return; }
            if (lc == 'l') { lock(); return; }
            if (lc == 'd') { show_desktop(); return; }
            if (lc == 'a') { toggle_popup(Popup::CONTROL); return; }
            if (lc == 'i') { focus_window(WIN_SETTINGS); return; }
        }

        if (popup_ != Popup::NONE) { if (popup_key(ev)) return; }

        // A IDE recebe F2 (renomear), F5 (executar), F12 (definicao), Ctrl+F7 e Ctrl+W (fecha aba)
        int f = focused();
        if (f == WIN_IDE && (ev.key == Key::F2 || ev.key == Key::F5 || ev.key == Key::F12 || (ev.key == Key::F7 && ctrl) ||
                             (ev.key == Key::CHAR && ctrl && ev.cp == 'w'))) {
            if (!ide_.handle_key(ev) && ev.key == Key::CHAR) close_window(f);
            return;
        }
        switch (ev.key) {
            case Key::F1: overlay_ = Overlay::HELP; return;
            case Key::F2: focus_window(WIN_EXPLORER); return;
            case Key::F3: focus_window(WIN_TASKS); return;
            case Key::F4: if (alt) { if (f >= 0) close_window(f); return; } focus_window(WIN_TERMINAL); return;
            case Key::F5: if (f < 0 || !apps_[f]) { cycle_focus(); return; } break;
            case Key::F6: focus_window(WIN_IDE); return;
            case Key::F7: focus_window(WIN_PLAYER); return;
            case Key::F8: toggle_popup(Popup::TASKVIEW); return;
            case Key::F9: toggle_popup(Popup::CONTROL); return;
            case Key::F10: toggle_popup(Popup::START); return;
            default: break;
        }
        if (ev.key == Key::CHAR && ctrl && ev.cp == 'w' && f == WIN_BROWSER && browser_app_.tab_count() > 1) {   // fecha a aba, nao a janela
            browser_app_.close_tab(browser_app_.active_tab());
            return;
        }
        if (ev.key == Key::CHAR && ctrl && ev.cp == 'w') { if (f >= 0) close_window(f); return; }
        if (ev.key == Key::CHAR && ctrl && ev.cp == 'q' && f >= 0) { close_window(f); return; }
        // v1.13: foco por teclado nos controles do app (Tab / Shift+Tab / Enter / Espaco / Esc)
        if (kf_on_ && kf_win_ == f && f >= 0) {
            if (ev.key == Key::TAB && !ctrl) { kf_move(shf ? -1 : 1); return; }
            if (ev.key == Key::ENTER || (ev.key == Key::CHAR && ev.cp == ' ' && !ctrl)) { kf_activate(); return; }
            if (ev.key == Key::ESC) { kf_on_ = false; scene_dirty_ = true; return; }
            kf_on_ = false;                                   // outra tecla devolve o teclado ao app
        }
        if (f >= 0 && apps_[f]) { if (apps_[f]->key(ev)) return; }
        if (f == WIN_IDE) { ide_.handle_key(ev); return; }
        if (f == WIN_TERMINAL) { terminal_key(ev); return; }
        if (ev.key == Key::ESC) { close_popups(); return; }
        if (ev.key == Key::TAB && f != WIN_EXPLORER) { if (f >= 0 && kf_move(shf ? -1 : 1)) return; cycle_focus(); return; }
        if (ev.key == Key::CHAR && !ctrl && f != WIN_EXPLORER && f != WIN_TASKS) {
            if (ev.cp == '?') { overlay_ = Overlay::HELP; return; }
        }
        if (f == WIN_EXPLORER) explorer_key(ev);
        else if (f == WIN_TASKS) tasks_key(ev);
        else if (ev.key == Key::ENTER && f < 0) focus_window(WIN_EXPLORER);
    }

    // ------------------------------------------------------------ temporizacao
    // Chamado ~60x/s pelo laco principal.
    void tick(uint64_t now_ms) {
        now_ms_ = now_ms;
        ui_.now_ms = now_ms;
        if (screen_ == SystemScreen::BOOT_SPLASH) {
            // abertura por tempo (~2,2 s), independente da taxa de quadros
            if (!boot_start_ms_) boot_start_ms_ = now_ms ? now_ms : 1;
            boot_progress_ = static_cast<int32_t>((now_ms - boot_start_ms_) * 100 / BOOT_SPLASH_MS);
            scene_dirty_ = true;
            if (boot_progress_ >= 100) { boot_progress_ = 100; finish_boot(); }
        }
        for (int i = 0; i < MAX_NOTES; ++i)
            if (notes_[i].until && now_ms >= notes_[i].until) { notes_[i].until = 0; scene_dirty_ = true; }
        if (clips_.observe(clipboard()) && popup_ == Popup::CLIPBOARD) scene_dirty_ = true;
        if (flash_until_) { if (now_ms >= flash_until_) flash_until_ = 0; scene_dirty_ = true; }
        if (gfx_ && gfx_->fx_pending()) scene_dirty_ = true;   // ex.: 'luz'/'filtro' pelo terminal
        // v1.12: agendamento da luz noturna (1 vez por segundo de relogio)
        if (now_ms / 1000 != night_tick_s_) { night_tick_s_ = now_ms / 1000; night_schedule_tick(); }
        narrator_tick();   // v1.13: voz do Narrador e anuncios
        // v1.12: gravacao de tela
        if (rec_.active()) {
            if (rec_follow_ >= 0 && visible(rec_follow_)) rec_.move_source(*gfx_, windows_[rec_follow_].r.x, windows_[rec_follow_].r.y);
            if (rec_.tick(*gfx_, now_ms)) { stop_recording(true); }
            else if (now_ms / 1000 != rec_sec_) { rec_sec_ = now_ms / 1000; scene_dirty_ = true; }   // cronometro da barra
        }
        if (clips_.dirty) save_clips();
        if (del_confirm_until_ && now_ms >= del_confirm_until_) del_confirm_until_ = 0;
        // GIF animado do perfil: avanca quadro na tela de bloqueio, menu Iniciar e Ajustes
        if (user_profile().tick(now_ms)) {
            if (screen_ == SystemScreen::LOCK_SCREEN || popup_ == Popup::START || visible(WIN_SETTINGS))
                scene_dirty_ = true;
        }
        if (drvmgr::manager().poll()) scene_dirty_ = true;
        bool phase = ((now_ms / 530) & 1) != 0;
        if (phase != caret_phase_) {
            caret_phase_ = phase;
            int f = focused();
            if (screen_ == SystemScreen::DESKTOP && overlay_ == Overlay::NONE &&
                (f == WIN_TERMINAL || (f >= 0 && apps_[f]) || popup_ == Popup::SPOTLIGHT || popup_ == Popup::START || popup_ == Popup::DOCK_SEARCH || exp_search_focus_))
                scene_dirty_ = true;
        }
        shell_.tick();                     // ping/dns do terminal progridem sem bloquear
        // tempo de uso (1 vez por segundo de relogio) e companheiro
        if (screen_ == SystemScreen::DESKTOP) {
            uint64_t sec = now_ms / 1000;
            if (last_usage_s_ && sec > last_usage_s_) {
                uint64_t n = sec - last_usage_s_;
                if (n > 5) n = 5;
                for (uint64_t k = 0; k < n; ++k)
                    if (usage_.tick(usage_today(), focused(), now_ms - last_input_ms_)) {
                        char m[96] = "Você passou do limite de ";
                        kstd::cat_u64(m, usage_.limit_min, sizeof(m));
                        kstd::strcat_safe(m, " min de uso hoje.", sizeof(m));
                        push_note("Tempo de uso", m, Tone::WARN, -1);
                    }
            }
            last_usage_s_ = sec;
            if (usage_.dirty && now_ms - last_usage_save_ > 60000) save_usage();
        }
        if (usage_app_.take_pet_toggle()) toggle_pet();
        if (usage_app_.take_settings_changed()) save_pet();
        if (pet_.cfg.enabled && screen_ == SystemScreen::DESKTOP) {
            pet_.update(now_ms, work_area(), cursor_x_, cursor_y_, now_ms - last_input_ms_, usage_.session_secs / 60, ui_pct_);
            scene_dirty_ = true;
        }
        if (con_->version() != con_version_) { con_version_ = con_->version(); if (windows_[WIN_TERMINAL].open) scene_dirty_ = true; }
        // espectro/progresso do player animam a ~30 Hz enquanto toca
        if (focused() == WIN_IDE && phase != ide_caret_) { ide_caret_ = phase; scene_dirty_ = true; }
        for (int i = 0; i < WIN_COUNT; ++i) {
            if (!apps_[i] || !windows_[i].open) continue;
            apps_[i]->tick(now_ms);
            if (apps_[i]->animating() && visible(i)) scene_dirty_ = true;
        }
        // animacoes de janela e de popups
        bool anim = false;
        for (int i = 0; i < WIN_COUNT; ++i) {
            Window& w = windows_[i];
            if (!w.anim) continue;
            if (now_ms - w.anim_t0 >= ANIM_MS || !settings_->animations) {
                if (w.anim == 2) w.open = false;
                if (w.anim == 3) w.minimized = true;
                w.anim = 0;
            }
            anim = true;
        }
        if (popup_ != Popup::NONE && now_ms - popup_t0_ < ANIM_MS) anim = true;
        if (anim) scene_dirty_ = true;
        // flyout do Snap: aparece apos manter o mouse sobre o botao verde
        if (popup_ == Popup::NONE && snap_hover_win_ >= 0 && now_ms - snap_hover_t0_ > 650 && hover_.kind == Hit::WIN_MAX) {
            snap_win_ = snap_hover_win_;
            open_popup(Popup::SNAP);
        }
        if (popup_ == Popup::ALTTAB && now_ms - alttab_t0_ > 1100) commit_alttab();
        handle_shell_action();
    }

    // Uma vez por segundo: atualiza historicos e redesenha apenas quando algo visivel mudou.
    void on_second() {
        for (int i = 0; i < 59; ++i) stats_->cpu_history[i] = stats_->cpu_history[i + 1];
        stats_->cpu_history[59] = static_cast<uint8_t>(kstd::min_i32(100, static_cast<int32_t>(stats_->cpu_pct_x10 / 10)));
        for (int i = 0; i < 59; ++i) mem_history_[i] = mem_history_[i + 1];
        uint64_t cap = kheap().capacity();
        mem_history_[59] = static_cast<uint8_t>(cap ? (kheap().used() * 100 / cap) : 0);

        wallclock::DateTime dt = Shell::now_local(*info_, *settings_, stats_->uptime_sec);
        int32_t cur_min = static_cast<int32_t>(dt.hour * 60 + dt.minute);
        const auto& ps = power::manager().snapshot();
        int32_t cur_pwr = (static_cast<int32_t>(ps.pct) & 0xFF) | (static_cast<int32_t>(ps.state) << 8) | (static_cast<int32_t>(ps.profile) << 12);
        bool clock_changed = (cur_min != last_clock_min_);
        bool power_changed = (cur_pwr != last_power_sig_);
        last_clock_min_ = cur_min;
        last_power_sig_ = cur_pwr;

        if (clock_changed || power_changed || settings_->show_fps ||
            visible(WIN_TASKS) ||
            (visible(WIN_SETTINGS) && (settings_app_.page() == 5 || settings_app_.page() == SettingsApp::PAGE_POWER)) ||
            visible(WIN_USAGE)) {
            scene_dirty_ = true;
        }
    }

    bool wants_frame() const { return scene_dirty_ || cursor_moved_; }

    // Renderiza (se preciso) e apresenta. Cursor via save-under: mover o mouse
    // sem mudar o hover nao re-renderiza a cena, so as linhas do cursor.
    void frame(Compositor& gfx) {
        bool full = scene_dirty_;
        if (full) render_scene(gfx);
        // tela de toque: sem cursor (como em tablets e celulares)
        bool show_cursor = mouse_seen_ && screen_ != SystemScreen::BOOT_SPLASH && !last_touch_ && settings_->touch_mode != 1;
        gfx.set_cursor_kind(cursor_kind_);
        if (show_cursor) gfx.draw_cursor(cursor_x_, cursor_y_);
        if (zoom_q8_ > 256 || gfx.zoom_q8() > 256) gfx.set_zoom(zoom_q8_, cursor_x_, cursor_y_);
        if (full) {
            gfx.present();
        } else {
            int32_t e = gfx.cursor_extent();
            int32_t y0 = kstd::min_i32(last_cursor_y_, cursor_y_) - e;
            int32_t y1 = kstd::max_i32(last_cursor_y_, cursor_y_) + e;
            gfx.present(y0, y1);
        }
        if (show_cursor) gfx.restore_under_cursor();
        last_cursor_y_ = cursor_y_;
        stats_->present_rows = gfx.last_present_rows();
        scene_dirty_ = false;
        cursor_moved_ = false;
    }

    // ---------------------------------------------------------------- testes
    SystemScreen screen() const { return screen_; }
    const StressReport& stress_report() const { return stress_; }
    void force_redraw() { scene_dirty_ = true; }
    Shell& shell() { return shell_; }
    // v1.11 (testes)
    int32_t history_count() const { return hist_n_; }
    const char* history_msg(int i) const { return (i >= 0 && i < hist_n_) ? hist_[i].msg : ""; }
    int32_t active_toasts() const { int n = 0; for (int i = 0; i < MAX_NOTES; ++i) if (notes_[i].until) ++n; return n; }
    bool dnd() const { return dnd_; }
    void set_dnd(bool on) { dnd_ = on; scene_dirty_ = true; }
    void run_command(const char* line) { shell_.execute(line); handle_shell_action(); }
    int32_t clip_selected() const { return clip_sel_; }
    int focused_window() const { return focused(); }
    Rect window_rect(int id) const { return windows_[id].r; }
    bool window_open(int id) const { return windows_[id].open && !windows_[id].minimized; }
    Overlay overlay() const { return overlay_; }
    Popup popup() const { return popup_; }
    int current_desktop() const { return desk_; }
    void set_screen_for_test(SystemScreen s) { screen_ = s; scene_dirty_ = true; }
    void open_overlay_for_test(Overlay o) { overlay_ = o; scene_dirty_ = true; }
    void open_popup_for_test(Popup p) { open_popup(p); }
    ide::Studio& studio() { return ide_; }
    MusicApp& music() { return music_app_; }
    FormaApp& forma() { return forma_app_; }
    RevelaApp& revela() { return revela_app_; }
    LumeApp& lume() { return lume_app_; }
    VideoEditorApp& veditor() { return veditor_app_; }        // [INTEGRACAO v2.2]
    PhotoEditorApp& photo_editor() { return photo_editor_app_; }  // [INTEGRACAO v2.2]
    CameraApp& camera() { return camera_app_; }
    StudioApp& music_studio() { return studio_app_; }
    PlatformApp& platform() { return platform_app_; }
    UsageApp& usage_app() { return usage_app_; }
    InstallerApp& installer_app() { return installer_app_; }
    ConnectApp& connect_app() { return connect_app_; }
    UsageTracker& usage() { return usage_; }
    Companion& pet() { return pet_; }
    void toggle_pet() {
        pet_.set_enabled(!pet_.cfg.enabled, work_area());
        save_pet();
        push_note("Companheiro", pet_.cfg.enabled ? "Gaspar chegou. Shift+F11 o dispensa." : "Gaspar foi embora.", Tone::NORMAL, -1);
        scene_dirty_ = true;
    }
    int32_t usage_today() const {
        int64_t e = wallclock::boot_epoch(info_->boot_time) + static_cast<int64_t>(stats_->uptime_sec) + settings_->tz_offset_min * 60;
        return static_cast<int32_t>(e / 86400);
    }
    void save_usage() {
        kbuf b;
        usage_.serialize(b);
        if (write_disk_file("/disco/uso", "tempo.txt", b)) usage_.dirty = false;
        b.release();
        last_usage_save_ = now_ms_;
    }
    void save_clips() { kbuf b; clips_.serialize(b); write_disk_file("/disco/uso", "area_transferencia.dat", b); b.release(); clips_.dirty = false; }
    void save_pet() { kbuf b; pet_.serialize(b); write_disk_file("/disco/uso", "companheiro.txt", b); b.release(); }
    bool write_disk_file(const char* dir, const char* name, const kbuf& b) {
        int d = fs_->mkdirs(OmniFS::ROOT, dir);
        if (d < 0) return false;
        int f = fs_->find_child(d, name);
        if (f < 0) f = fs_->create(d, name, false, "");
        if (f < 0 || fs_->write_bin(f, b.data, b.size, false) != FsError::OK) return false;
        persist_to_boot_volume(*fs_, info_, f);
        return true;
    }
    void load_wellbeing() {
        int f = fs_->resolve("/disco/uso/tempo.txt", OmniFS::ROOT);
        if (f >= 0) usage_.parse(fs_->node(f).content, static_cast<size_t>(fs_->node(f).size_bytes));
        f = fs_->resolve("/disco/uso/area_transferencia.dat", OmniFS::ROOT);
        if (f >= 0) clips_.parse(fs_->node(f).content, static_cast<size_t>(fs_->node(f).size_bytes));
        f = fs_->resolve("/disco/uso/companheiro.txt", OmniFS::ROOT);
        if (f >= 0 && pet_.parse(fs_->node(f).content, static_cast<size_t>(fs_->node(f).size_bytes)) && pet_.cfg.enabled) { pet_.cfg.enabled = false; pet_.set_enabled(true, work_area()); }
    }
    void focus_for_test(int id) { focus_window(id); }
    void clear_toasts() { for (int i = 0; i < MAX_NOTES; ++i) notes_[i].until = 0; scene_dirty_ = true; }
    void open_node(int node) { exp_sel_ = node; exp_dir_ = fs_->is_valid(node) ? fs_->node(node).parent_idx : exp_dir_; open_selected(); }
    int viewer_node() const { return viewer_node_; }
    bool viewer_markdown() const { return viewer_md_; }
    void click_at(int32_t x, int32_t y) { click(hit_test(x, y)); }
    void render_for_test() { render_scene(*gfx_); }
    // [v2.2 fix] Teclado virtual (testes de integracao).
    bool vkeyboard_visible_for_test() { return vkeyboard_visible(); }
    Rect vkeyboard_rect_for_test() const { return vkeyboard_rect(); }
    bool vkeyboard_drawn() const { return vkbd_drawn_; }
    bool vkeyboard_key_at_for_test(int32_t x, int32_t y, vkeyboard::KeyDef& k) const { return vkeyboard_key_at(x, y, k); }
    Rect vkeyboard_key_rect_for_test(int r, int c) const { Rect kr{}; return vkeyboard_key_rect(vkeyboard_rect(), r, c, kr) ? kr : Rect{0, 0, 0, 0}; }
    bool vkeyboard_press_at_for_test(int32_t x, int32_t y) { return vk_press_at(x, y); }
    vkeyboard::Keyboard& vkeyboard_for_test() { return vkbd_; }
    const char* explorer_filter_for_test() const { return exp_filter_; }
    bool hit_exists(Hit k, int32_t arg) const { for (int32_t i = 0; i < hot_count_; ++i) if (hot_[i].kind == k && hot_[i].arg == arg) return true; return false; }
    // Onde o avatar foi desenhado no ultimo quadro (testes de regressao).
    Rect lock_avatar_rect() const { return lock_avatar_; }
    int hit_count(Hit k, int32_t arg) const { int n = 0; for (int32_t i = 0; i < hot_count_; ++i) if (hot_[i].kind == k && hot_[i].arg == arg) ++n; return n; }
    Rect start_avatar_rect() const { return start_avatar_; }
    Rect hit_rect(Hit k, int32_t arg) const { for (int32_t i = hot_count_ - 1; i >= 0; --i) if (hot_[i].kind == k && hot_[i].arg == arg) return hot_[i].r; return {0, 0, 0, 0}; }
    App* app(int id) { return (id >= 0 && id < WIN_COUNT) ? apps_[id] : nullptr; }
    CalcApp& calc() { return calc_app_; }
    NotesApp& notes() { return notes_app_; }
    SettingsApp& settings_app() { return settings_app_; }
    PaintApp& paint() { return paint_app_; }
    ImagesApp& images() { return images_app_; }
    BrowserApp& browser() { return browser_app_; }
    GameApp& game() { return game_app_; }
    const Theme& theme() const { return theme_; }
    const char* spotlight_query() const { return spot_q_; }
    int32_t ui_percent() const { return ui_pct_; }

    // Executa a suite completa (tambem acionada por 'S' e pelo comando stress).
    void run_stress_suite() {
        uint64_t f = hal::ticks_per_second();
        uint64_t t0 = hal::read_ticks();
        stress_.mm = mm_->run_stress_test();
        stress_.sched = sched_->run_stress_test();
        stress_.fs = fs_->run_stress_test();

        // Composicao: 8 quadros completos fora da tela.
        constexpr int FRAMES = 8;
        uint64_t r0 = hal::read_ticks();
        for (int i = 0; i < FRAMES; ++i) render_scene(*gfx_);
        uint64_t r1 = hal::read_ticks();
        uint64_t per = (r1 - r0) / FRAMES;
        stress_.render_us = f ? (per * 1000000ULL) / f : 0;
        uint64_t px = static_cast<uint64_t>(gfx_->width()) * gfx_->height();
        stress_.fill_mpix = per ? (px * f / per) / 1000000ULL : 0;

        // Present completo (shadow invalidado = copia todas as linhas).
        gfx_->invalidate_shadow();
        uint64_t p0 = hal::read_ticks();
        gfx_->present();
        uint64_t p1 = hal::read_ticks();
        stress_.present_mbps = (p1 > p0) ? ((px * 4 * f) / (p1 - p0)) >> 20 : 0;

        uint64_t t1 = hal::read_ticks();
        stress_.elapsed_us = f ? ((t1 - t0) * 1000000ULL) / f : 0;
        stress_.executed = true;
        overlay_ = Overlay::STRESS;
        scene_dirty_ = true;
        log_stress_to_console();
    }

    void render_scene(Compositor& gfx) {
        hot_count_ = 0;
        ui_.g = &gfx;
        ui_.t = &theme_;
        ui_.hot_list = hot_;
        ui_.hot_count = &hot_count_;
        ui_.hot_max = MAX_HOT;
        ui_.hover = hover_;
        ui_.pressed = (mouse_buttons_ & 1) ? press_hit_ : HitId{};
        ui_.animations = settings_->animations;
        ui_.now_ms = now_ms_;
        gfx.reset_clip();
        gfx.blit_wallpaper();
        if (screen_ == SystemScreen::BOOT_SPLASH) render_boot(gfx);
        else if (screen_ == SystemScreen::LOCK_SCREEN) render_lock(gfx);
        else render_desktop(gfx);
        gfx.reset_clip();
        if (screen_ == SystemScreen::DESKTOP && kf_active()) {   // v1.13: anel de foco do teclado (2 px, cor de destaque)
            Rect fr = kf_rect();
            if (!fr.empty()) gfx.stroke_round({fr.x - px(2), fr.y - px(2), fr.w + px(4), fr.h + px(4)}, px(6), theme_.accent, 2.0f);
        }
        // [v2.2 fix] Teclado virtual: overlay na parte inferior, por cima do
        // desktop (janelas, dock, popups) e abaixo do flash de captura.
        vkbd_drawn_ = false;
        vkbd_rect_ = {0, 0, 0, 0};
        if (screen_ == SystemScreen::DESKTOP && vkeyboard_visible()) {
            render_vkeyboard(gfx);
            vkbd_drawn_ = true;
        }
        if (sel_.on && screen_ == SystemScreen::DESKTOP) render_area_select(gfx);
        if (flash_until_ > now_ms_) {   // flash da captura de tela (como no macOS)
            uint64_t left = flash_until_ - now_ms_;
            gfx.fill_rect(gfx.screen(), rgba(255, 255, 255, static_cast<uint8_t>(left * 160 / 180)));
            scene_dirty_ = true;
        }
    }

    // ---------------------------------------------------------------- DeskServices
    void notify(const char* title, const char* msg, Tone tone = Tone::NORMAL) override { push_note(title, msg, tone, -1); }
    void open_app(int id) override { if (id >= 0 && id < WIN_COUNT) focus_window(id); }
    void open_file(int node) override { open_node(node); }
    void request_redraw() override { scene_dirty_ = true; }
    int  screen_rotation() const override { return gfx_->rotation(); }
    // Gira a tela: o compositor passa a desenhar no tamanho girado, a escala,
    // as janelas e o papel de parede sao refeitos e o cursor fica dentro.
    bool rotate_screen(int q) override {
        if (!gfx_->set_rotation(q)) return false;
        update_scale();
        layout_windows();
        apply_appearance();
        cursor_x_ = kstd::clamp_i32(cursor_x_, 0, sw() - 1);
        cursor_y_ = kstd::clamp_i32(cursor_y_, 0, sh() - 1);
        scene_dirty_ = true;
        return true;
    }
    devc::Kind device_kind() const {
        return devc::classify(sw() * 100 / ui_pct_, sh() * 100 / ui_pct_, devc::state().touch_seen, devc::state().hw_hint);
    }
    void apply_appearance() override {
        gfont::engine().set_outline(settings_->ui_font == 0, settings_->ui_font == 0);
        theme_ = make_theme(settings_->theme != 1, settings_->accent);
        update_scale();
        gfx_->build_wallpaper(settings_->wallpaper, theme_.accent, settings_->theme != 1);
        apply_display_fx();
        if (player_) player_->set_volume(settings_->volume);
        scene_dirty_ = true;
    }

    // ---------------------------------------------------------- v1.11: tela e acessibilidade
    void toggle_night_light() {
        if (settings_->night_mode != nsched::MANUAL) {   // agendada: liga/desliga ate a proxima borda (macOS "ate amanha")
            night_override_ = night_eff_ > 0 ? 0 : 1;
            apply_display_fx();
            toast(night_eff_ ? "Luz noturna ligada até o próximo horário agendado" : "Luz noturna desligada até o próximo horário agendado", Tone::OK);
            scene_dirty_ = true;
            return;
        }
        if (settings_->night_light) { night_last_ = settings_->night_light; settings_->night_light = 0; }
        else settings_->night_light = night_last_ ? night_last_ : 50;
        apply_display_fx();
        char m[64] = "Luz noturna: ";
        if (settings_->night_light) { kstd::cat_u64(m, static_cast<uint64_t>(dfx::night_kelvin(settings_->night_light)), sizeof(m)); kstd::strcat_safe(m, " K", sizeof(m)); }
        else kstd::strcat_safe(m, "desligada", sizeof(m));
        toast(m, Tone::OK);
        scene_dirty_ = true;
    }
    void set_night_strength(uint8_t v) {
        if (settings_->night_mode != nsched::MANUAL && v == 0) v = 1;
        settings_->night_light = v > 100 ? 100 : v;
        if (v) night_last_ = settings_->night_light;
        apply_display_fx();
        scene_dirty_ = true;
    }
    void set_color_filter(uint8_t f) {
        settings_->color_filter = f < dfx::FILTER_COUNT ? f : 0;
        if (settings_->color_filter) filter_last_ = settings_->color_filter;
        apply_display_fx();
        scene_dirty_ = true;
    }
    // Win+Ctrl+C (como no Windows): liga/desliga o ultimo filtro usado (padrao: tons de cinza).
    void toggle_color_filter() {
        set_color_filter(settings_->color_filter ? 0 : (filter_last_ ? filter_last_ : 1));
        char m[64] = "Filtro de cor: ";
        kstd::strcat_safe(m, dfx::filter_name(settings_->color_filter), sizeof(m));
        toast(m, Tone::OK);
    }
    void cycle_color_filter() { set_color_filter(static_cast<uint8_t>((settings_->color_filter + 1) % dfx::FILTER_COUNT)); }
    // Lupa: 1x -> 1,5x -> 2x -> 3x -> 4x (Win + / Win -; Win+Esc desliga).
    static constexpr int32_t ZOOM_STEPS[5] = {256, 384, 512, 768, 1024};
    void set_zoom_level(int32_t q8) {
        zoom_q8_ = kstd::clamp_i32(q8, 256, 1024);
        gfx_->set_zoom(zoom_q8_, cursor_x_, cursor_y_);
        scene_dirty_ = true;
    }
    void zoom_step(int dir) {
        int i = 0;
        while (i < 4 && ZOOM_STEPS[i] < zoom_q8_) ++i;
        if (ZOOM_STEPS[i] != zoom_q8_ && dir < 0) { set_zoom_level(ZOOM_STEPS[i > 0 ? i - 1 : 0]); return; }
        i = kstd::clamp_i32(i + dir, 0, 4);
        set_zoom_level(ZOOM_STEPS[i]);
    }
    int32_t zoom_level() const { return zoom_q8_; }
    // ------------------------------------------------------------ v1.12: luz noturna agendada
    wallclock::DateTime local_now() const { return Shell::now_local(*info_, *settings_, stats_->uptime_sec); }
    uint8_t night_effective() const { return nsched::effective(*settings_, local_now(), night_override_); }
    void apply_display_fx() {
        night_eff_ = night_effective();
        gfx_->set_display_fx(night_eff_, settings_->color_filter);
        gfx_->set_zoom_smooth(settings_->zoom_smooth);
    }
    void night_schedule_tick() {
        if (!gfx_) return;
        if (settings_->night_mode != night_mode_seen_) {   // mudou pelo terminal ou Ajustes
            night_mode_seen_ = settings_->night_mode;
            night_override_ = -1;
            night_in_ = nsched::in_window(*settings_, local_now());
        }
        if (settings_->night_mode != nsched::MANUAL) {
            bool in = nsched::in_window(*settings_, local_now());
            if (in != night_in_) { night_in_ = in; night_override_ = -1; }   // passou a borda: volta a seguir a agenda
        } else night_override_ = -1;
        if (night_effective() != night_eff_ || settings_->zoom_smooth != gfx_->zoom_smooth()) { apply_display_fx(); scene_dirty_ = true; }
    }
    void set_night_mode(uint8_t m) {
        settings_->night_mode = m < nsched::MODE_COUNT ? m : 0;
        if (settings_->night_mode != nsched::MANUAL && !settings_->night_light) settings_->night_light = night_last_ ? night_last_ : 50;
        night_override_ = -1;
        night_in_ = nsched::in_window(*settings_, local_now());
        night_mode_seen_ = settings_->night_mode;
        apply_display_fx();
        scene_dirty_ = true;
    }
    uint8_t night_now() const { return night_eff_; }
    int8_t night_override() const { return night_override_; }

    // ------------------------------------------------------------ v1.12: captura por selecao de area
    void begin_area_select(bool for_recording = false) {
        close_popups();
        sel_ = AreaSel{};
        sel_.on = true;
        sel_rec_ = for_recording;
        scene_dirty_ = true;
    }
    bool area_selecting() const { return sel_.on; }
    Rect area_rect() const {
        int32_t x0 = kstd::min_i32(sel_.ax, sel_.bx), y0 = kstd::min_i32(sel_.ay, sel_.by);
        return {x0, y0, kstd::max_i32(sel_.ax, sel_.bx) - x0 + 1, kstd::max_i32(sel_.ay, sel_.by) - y0 + 1};
    }
    int window_at(int32_t x, int32_t y) const {
        for (int i = WIN_COUNT - 1; i >= 0; --i) { int id = order_[i]; if (visible(id) && windows_[id].r.contains(x, y)) return id; }
        return -1;
    }
    void area_key(const InputEvent& ev) {
        scene_dirty_ = true;
        if (ev.key == Key::ESC) { sel_.on = false; return; }
        if (ev.key == Key::ENTER) { sel_.on = false; if (sel_rec_) start_recording(gfx_->screen()); else take_screenshot(false); return; }
        if (ev.key == Key::CHAR && ev.cp == ' ') {
            sel_.on = false;
            if (sel_rec_) { int fw = focused(); if (fw >= 0) record_window(fw); else start_recording(gfx_->screen()); }
            else take_screenshot(true);
            return;
        }
        // setas ajustam a selecao pelo teclado (acessivel sem mouse): Shift move o canto final
        if (ev.key == Key::LEFT || ev.key == Key::RIGHT || ev.key == Key::UP || ev.key == Key::DOWN) {
            int32_t d = (ev.mods & Mod::CTRL) ? 1 : 10;
            int32_t dx = ev.key == Key::LEFT ? -d : (ev.key == Key::RIGHT ? d : 0), dy = ev.key == Key::UP ? -d : (ev.key == Key::DOWN ? d : 0);
            if (!sel_.drag) { sel_.drag = true; sel_.ax = sel_.bx = cursor_x_; sel_.ay = sel_.by = cursor_y_; }
            if (ev.mods & Mod::SHIFT) { sel_.bx = kstd::clamp_i32(sel_.bx + dx, 0, sw() - 1); sel_.by = kstd::clamp_i32(sel_.by + dy, 0, sh() - 1); }
            else { sel_.ax = kstd::clamp_i32(sel_.ax + dx, 0, sw() - 1); sel_.ay = kstd::clamp_i32(sel_.ay + dy, 0, sh() - 1);
                   sel_.bx = kstd::clamp_i32(sel_.bx + dx, 0, sw() - 1); sel_.by = kstd::clamp_i32(sel_.by + dy, 0, sh() - 1); }
            return;
        }
        if (ev.key == Key::TAB && sel_.drag) { finish_area(); return; }
    }
    void area_mouse(bool left, bool pressed, bool released) {
        scene_dirty_ = true;
        if (pressed) { sel_.drag = true; sel_.ax = sel_.bx = cursor_x_; sel_.ay = sel_.by = cursor_y_; return; }
        if (left && sel_.drag) { sel_.bx = cursor_x_; sel_.by = cursor_y_; return; }
        if (released && sel_.drag) {
            sel_.bx = cursor_x_; sel_.by = cursor_y_;
            Rect r = area_rect();
            if (r.w < 4 || r.h < 4) {   // clique sem arrastar: captura a janela sob o ponteiro (macOS: Espaco + clique)
                int id = window_at(cursor_x_, cursor_y_);
                sel_.on = false;
                if (id >= 0) { if (sel_rec_) record_window(id); else take_screenshot_rect(windows_[id].r, "Captura da janela"); }
                return;
            }
            finish_area();
        }
    }
    void finish_area() {
        Rect r = area_rect();
        sel_.on = false;
        if (r.w < 4 || r.h < 4) return;
        if (sel_rec_) { start_recording(r); return; }
        take_screenshot_rect(r, "Captura de área");
    }

    // ------------------------------------------------------------ v1.13: Narrador (leitor de tela com voz)
    bool narrator_on() const { return audio::narrator().enabled; }
    void toggle_narrator() { set_narrator(!audio::narrator().enabled); }
    void set_narrator(bool on) {
        audio::Narrator& n = audio::narrator();
        if (on == n.enabled) return;
        n.enabled = false;                                        // o aviso visual nao e lido (a fala abaixo ja informa)
        toast(on ? "Narrador ligado (Win+Ctrl+Enter desliga)" : "Narrador desligado");
        if (on) { n.enabled = true; nar_win_ = focused(); n.say("Narrador ligado. Tab percorre os controles, Enter ativa."); }
        else n.say("Narrador desligado", true);
    }
    void narrate(const char* text) { if (audio::narrator().enabled) audio::narrator().say(text); }
    // Descreve um alvo clicavel: rotulo + papel ("Salvar, botão")
    void describe_hot(const HotRect& h, char* out, size_t n) const {
        out[0] = 0;
        if (h.label[0]) kstd::strcpy_safe(out, h.label, n);
        else if (h.kind == Hit::CC_TILE) kstd::strcpy_safe(out, "Mosaico", n);
        else kstd::strcpy_safe(out, "Controle", n);
        const char* role = h.role == ROLE_BUTTON ? ", botão" : h.role == ROLE_TOGGLE_ON ? ", interruptor, ligado" : h.role == ROLE_TOGGLE_OFF ? ", interruptor, desligado"
                         : h.role == ROLE_SLIDER ? ", controle deslizante" : h.role == ROLE_TAB ? ", guia" : ", botão";
        kstd::strcat_safe(out, role, n);
    }
    // ------------------------------------------------------------ v1.13: foco por teclado em todos os apps
    // Os alvos focaveis sao os HotRects que o proprio app desenhou no ultimo quadro: Hit::APP do
    // app em foco (e EXP_*/TM_* do Arquivos/Monitor), dentro da janela, sem repetidos, em ordem
    // de leitura (linhas de 8 px, depois x).
    int kf_collect(int win, int32_t* idx, int max) const {
        if (win < 0 || win >= WIN_COUNT || !visible(win)) return 0;
        Rect wr = windows_[win].r;
        int n = 0;
        for (int32_t i = 0; i < hot_count_ && n < max; ++i) {
            const HotRect& h = hot_[i];
            bool mine = (h.kind == Hit::APP && (h.arg >> 16) == win) ||
                        (win == WIN_TASKS && (h.kind == Hit::TM_NEW || h.kind == Hit::TM_KILL || h.kind == Hit::TM_PAUSE || h.kind == Hit::TM_TAB || h.kind == Hit::TM_SORT));
            if (!mine || h.r.w < 4 || h.r.h < 4 || !wr.contains(h.r.x + h.r.w / 2, h.r.y + h.r.h / 2)) continue;
            bool dup = false;
            for (int k = 0; k < n && !dup; ++k) if (hot_[idx[k]].kind == h.kind && hot_[idx[k]].arg == h.arg) dup = true;
            if (!dup) idx[n++] = i;
        }
        for (int a = 1; a < n; ++a) {   // insercao estavel por (linha, x)
            int32_t v = idx[a]; int b = a - 1;
            auto key = [&](int32_t j) { return static_cast<int64_t>(hot_[j].r.y / 8) * 100000 + hot_[j].r.x; };
            while (b >= 0 && key(idx[b]) > key(v)) { idx[b + 1] = idx[b]; --b; }
            idx[b + 1] = v;
        }
        return n;
    }
    bool kf_move(int dir) {
        int f = focused();
        if (scene_dirty_ && gfx_) render_scene(*gfx_);
        static int32_t idx[MAX_HOT];
        int n = kf_collect(f, idx, MAX_HOT);
        if (n == 0) return false;
        int cur = -1;
        if (kf_on_ && kf_win_ == f) for (int i = 0; i < n; ++i) if (hot_[idx[i]].kind == kf_.kind && hot_[idx[i]].arg == kf_.arg) cur = i;
        int nx = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + (dir > 0 ? 1 : n - 1)) % n;
        kf_ = {hot_[idx[nx]].kind, hot_[idx[nx]].arg};
        kf_win_ = f; kf_on_ = true; kf_count_ = n; kf_index_ = nx;
        char d[96]; describe_hot(hot_[idx[nx]], d, sizeof(d));
        kstd::strcpy_safe(kf_desc_, d, sizeof(kf_desc_));
        narrate(d);
        scene_dirty_ = true;
        return true;
    }
    // Enter/Espaco: clique sintetico no centro do controle focado (o app nao sabe a diferenca)
    bool kf_activate() {
        Rect r = kf_rect();
        if (r.empty()) { kf_on_ = false; return false; }
        int32_t ox = cursor_x_, oy = cursor_y_;
        HitId keep = kf_; int win = kf_win_;
        cursor_x_ = r.x + r.w / 2; cursor_y_ = r.y + r.h / 2;
        mouse_buttons_ |= 1;
        click(kf_);
        if (capture_app_ >= 0 && apps_[capture_app_]) apps_[capture_app_]->pointer(cursor_x_, cursor_y_, 0, false, true);
        mouse_buttons_ &= ~1u;
        capture_app_ = -1; slider_active_ = {}; press_hit_ = {};
        cursor_x_ = ox; cursor_y_ = oy;
        ++kf_activations_;
        kf_ = keep; kf_win_ = win; kf_on_ = focused() == win;
        render_scene(*gfx_);                                   // estado novo (ex.: interruptor) para o anuncio
        for (int32_t i = 0; i < hot_count_; ++i) if (hot_[i].kind == kf_.kind && hot_[i].arg == kf_.arg) {
            char d[96]; describe_hot(hot_[i], d, sizeof(d)); kstd::strcpy_safe(kf_desc_, d, sizeof(kf_desc_));
            if (hot_[i].role == ROLE_TOGGLE_ON || hot_[i].role == ROLE_TOGGLE_OFF) narrate(hot_[i].role == ROLE_TOGGLE_ON ? "ligado" : "desligado");
            break;
        }
        scene_dirty_ = true;
        return true;
    }
    Rect kf_rect() const {
        if (!kf_on_ || kf_win_ != focused()) return {0, 0, 0, 0};
        for (int32_t i = hot_count_ - 1; i >= 0; --i) if (hot_[i].kind == kf_.kind && hot_[i].arg == kf_.arg) return hot_[i].r;
        return {0, 0, 0, 0};
    }
    bool kf_active() const { return kf_on_ && kf_win_ == focused(); }
    HitId kf_target() const { return kf_; }
    int kf_count() const { return kf_count_; }
    int kf_index() const { return kf_index_; }
    int kf_activations() const { return kf_activations_; }
    const char* kf_description() const { return kf_desc_; }
    int32_t hot_used() const { return hot_count_; }
    static constexpr int32_t hot_capacity() { return MAX_HOT; }
    int focusable_count(int win) const { static int32_t idx[MAX_HOT]; return kf_collect(win, idx, MAX_HOT); }
    // anuncios por tick: janela focada, Alt+Tab, mosaico da central
    void narrator_tick() {
        audio::tap().pump();
        if (!audio::narrator().enabled) return;
        int f = focused();
        if (f != nar_win_) {
            nar_win_ = f;
            if (f >= 0) { char m[96]; kstd::strcpy_safe(m, app_info(f).name, sizeof(m)); kstd::strcat_safe(m, ", janela", sizeof(m)); narrate(m); }
        }
        if (popup_ == Popup::ALTTAB && alttab_sel_ != nar_alttab_ && alttab_sel_ < alttab_n_) {
            nar_alttab_ = alttab_sel_;
            narrate(app_info(alttab_ids_[alttab_sel_]).name);
        } else if (popup_ != Popup::ALTTAB) nar_alttab_ = -1;
        if (popup_ == Popup::CONTROL && cc_focus_ != nar_cc_ && cc_focus_ >= 0) {
            nar_cc_ = cc_focus_;
            for (int32_t i = 0; i < hot_count_; ++i) if (hot_[i].kind == Hit::CC_TILE && hot_[i].arg == cc_focus_) { if (hot_[i].label[0]) narrate(hot_[i].label); break; }
        } else if (popup_ != Popup::CONTROL) nar_cc_ = -1;
        if (popup_ != nar_popup_) {
            nar_popup_ = popup_;
            if (popup_ == Popup::START) narrate("Menu Iniciar");
            else if (popup_ == Popup::CONTROL) narrate("Central de controle");
            else if (popup_ == Popup::SPOTLIGHT) narrate("Pesquisa");
            else if (popup_ == Popup::CLIPBOARD) narrate("Área de transferência");
        }
    }

    // ------------------------------------------------------------ v1.12: gravacao de tela (GIF)
    bool recording() const { return rec_.active(); }
    const srec::Recorder& recorder() const { return rec_; }
    const scap::Result& last_recording() const { return last_rec_; }
    size_t last_recording_bytes() const { return last_rec_bytes_; }
    void toggle_recording() { if (rec_.active()) stop_recording(false); else start_recording(); }
    // v1.13: formato padrao MP4 (H.264 + som FLAC); "gravar gif" mantem o GIF da v1.12
    void set_record_format(srec::Format f) { rec_fmt_ = f; }
    srec::Format record_format() const { return rec_fmt_; }
    bool area_for_recording() const { return sel_rec_; }
    bool start_recording() { return start_recording(gfx_->screen()); }
    // v1.13: grava uma janela e acompanha quando ela e arrastada
    bool record_window(int id) {
        if (id < 0 || id >= WIN_COUNT || !visible(id)) return false;
        if (!start_recording(windows_[id].r)) return false;
        rec_follow_ = id;
        return true;
    }
    int recording_follows() const { return rec_.active() ? rec_follow_ : -1; }
    bool start_recording(Rect area) {
        if (rec_.active()) return true;
        rec_follow_ = -1;
        if (scene_dirty_) render_scene(*gfx_);
        if (!rec_.start(*gfx_, area, now_ms_, rec_fmt_, &audio::tap())) { toast("Não foi possível iniciar a gravação (memória)", Tone::ERR); return false; }
        narrate(rec_fmt_ == srec::MP4 ? "Gravando a tela com som" : "Gravando a tela em GIF");
        rec_sec_ = now_ms_ / 1000;
        scene_dirty_ = true;
        return true;
    }
    bool stop_recording(bool auto_stop) {
        if (!rec_.active()) return false;
        if (scene_dirty_) render_scene(*gfx_);
        int32_t w = rec_.out_w(), h = rec_.out_h();
        bool mp4 = rec_.format() == srec::MP4;
        kbuf out;
        int frames_v = rec_.frames();
        bool audio = rec_.has_audio();
        uint64_t vms = rec_.video_ms();
        bool ok = rec_.finish(*gfx_, now_ms_, out);
        int frames = ok ? (mp4 ? frames_v + 1 : count_gif_frames(out)) : 0;
        last_rec_ = scap::Result{};
        if (ok) ok = scap::save_named(*fs_, info_, "/usuarios/admin/Vídeos/Gravações", "/disco/videos/gravacoes", "Gravação ", mp4 ? ".mp4" : ".gif", local_now(),
                                     reinterpret_cast<const uint8_t*>(out.data), out.size, last_rec_);
        last_rec_bytes_ = ok ? out.size : 0;
        out.release();
        scene_dirty_ = true;
        if (!ok) { toast("Falha ao salvar a gravação de tela", Tone::ERR); return false; }
        last_rec_.w = w; last_rec_.h = h;
        char m[112] = "";
        kstd::cat_u64(m, static_cast<uint64_t>(frames), sizeof(m)); kstd::strcat_safe(m, " quadros · ", sizeof(m));
        kstd::cat_u64(m, static_cast<uint64_t>(w), sizeof(m)); kstd::strcat_safe(m, "×", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(h), sizeof(m));
        if (mp4) {
            kstd::strcat_safe(m, " · ", sizeof(m)); kstd::cat_u64(m, vms / 1000, sizeof(m)); kstd::strcat_safe(m, ",", sizeof(m)); kstd::cat_u64(m, vms / 100 % 10, sizeof(m));
            kstd::strcat_safe(m, audio ? " s · H.264 + som" : " s · H.264 (sem saída de áudio)", sizeof(m));
        }
        kstd::strcat_safe(m, auto_stop ? (mp4 ? " · limite de 5 min" : " · limite de 12 s") : " · Vídeos/Gravações", sizeof(m));
        notify("Gravação de tela", m, Tone::OK);
        return true;
    }
    // Conta os Graphic Control Extensions (21 F9 04) de um GIF: um por quadro do codificador nativo.
    static int count_gif_frames(const kbuf& b) {
        int n = 0;
        for (size_t i = 0; i + 2 < b.size; ++i) if (static_cast<uint8_t>(b.data[i]) == 0x21 && static_cast<uint8_t>(b.data[i + 1]) == 0xF9 && b.data[i + 2] == 4) ++n;
        return n;
    }

    // Captura: tela inteira ou janela em foco (com a sombra de fora). Sem ponteiro e sem filtros.
    bool take_screenshot(bool window_only) {
        Rect r = gfx_->screen();
        int f = focused();
        if (window_only) {
            if (f < 0 || !windows_[f].open || windows_[f].minimized) { toast("Nenhuma janela em foco para capturar", Tone::WARN); return false; }
            r = windows_[f].r;
        }
        return take_screenshot_rect(r, window_only ? "Captura da janela" : "Captura de tela");
    }
    bool take_screenshot_rect(Rect r, const char* title) {
        scene_dirty_ = true;
        render_scene(*gfx_);   // a captura reflete o estado atual (e nunca a moldura da selecao)   // a captura reflete o estado atual, nao o quadro anterior
        wallclock::DateTime dt = Shell::now_local(*info_, *settings_, stats_->uptime_sec);
        scap::Result res = scap::capture(*fs_, info_, *gfx_, r, dt);
        last_shot_ = res;
        if (!res.ok) { toast("Falha ao salvar a captura de tela", Tone::ERR); return false; }
        flash_until_ = now_ms_ + 180;
        char m[112] = "";
        kstd::cat_u64(m, static_cast<uint64_t>(res.w), sizeof(m)); kstd::strcat_safe(m, "×", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(res.h), sizeof(m));
        kstd::strcat_safe(m, res.persisted ? " · Imagens/Capturas e /disco/imagens" : " · Imagens/Capturas", sizeof(m));
        notify(title, m, Tone::OK);
        scene_dirty_ = true;
        return true;
    }
    const scap::Result& last_screenshot() const { return last_shot_; }
    ClipHistory& clip_history() { return clips_; }
    void clip_activate(int i) {
        if (i < 0 || i >= clips_.count()) return;
        clips_.paste_to(i, clipboard());
        close_popups();
        toast("Copiado do histórico", Tone::OK);
    }

    // Toast legado (mensagem curta).
    void toast(const char* msg, Tone tone = Tone::NORMAL) { push_note(nullptr, msg, tone, focused()); }

private:
    // ================================================================ metricas
    static constexpr uint64_t ANIM_MS = 160;
    static constexpr int32_t MAX_HOT = 2048;   // v1.13: 512 enchia com ~19 janelas e os ultimos apps perdiam cliques/foco
    static constexpr int MAX_NOTES = 4;

    int32_t px(int32_t v) const { return (v * ui_pct_ + 50) / 100; }
    Rect lock_avatar_{0, 0, 0, 0}, start_avatar_{0, 0, 0, 0};
    Font F(const Font& f) const { return ui_.font(f); }
    int32_t sw() const { return static_cast<int32_t>(gfx_->width()); }
    int32_t sh() const { return static_cast<int32_t>(gfx_->height()); }
    int32_t MB() const { return px(30); }                 // barra de menus
    int32_t TB() const { return px(40); }                 // barra de titulo
    int32_t DOCK_ICON() const { return devc::touch_targets(device_kind()) ? px(56) : (compact() ? px(40) : px(50)); }
    int32_t DOCK_H() const { return DOCK_ICON() + px(16); }
    bool compact() const { return sw() * 100 / ui_pct_ < 900 || sh() * 100 / ui_pct_ < 600 || devc::force_compact(device_kind()); }
    int32_t S() const { return gfx_->scale(); }

    void update_scale() {
        int32_t pct;
        switch (settings_->ui_scale) {
            case 1: pct = 100; break;
            case 2: pct = 125; break;
            case 3: pct = 150; break;
            case 4: pct = 200; break;
            default:
                if (info_ && info_->cfg_ui_scale >= 100 && info_->cfg_ui_scale <= 300) pct = static_cast<int32_t>(info_->cfg_ui_scale);
                else pct = sw() >= 3200 ? 200 : (sw() >= 2400 ? 150 : 100);
        }
        ui_pct_ = pct;
        ui_.pct = pct;
        devc::state().kind = static_cast<uint8_t>(device_kind());
    }

    Rect work_area() const {
        int32_t top = MB() + px(6);
        int32_t bottom = sh() - DOCK_H() - px(14);
        int32_t m = px(6);
        return {m, top, sw() - 2 * m, bottom - top};
    }

    // ================================================================ hit test
    HitId hit_test(int32_t x, int32_t y) const {
        for (int32_t i = hot_count_ - 1; i >= 0; --i) {
            if (hot_[i].r.contains(x, y)) return {hot_[i].kind, hot_[i].arg};
        }
        return {};
    }
    bool hovered(Hit k, int32_t arg = 0) const { return hover_.kind == k && hover_.arg == arg; }

    // ================================================================ janelas
    static const char* window_title(int id) { return app_info(id).title; }

    void layout_windows() {
        Rect w = work_area();
        for (int id = 0; id < WIN_COUNT; ++id) {
            Window& win = windows_[id];
            if (compact()) { win.r = w; win.restore = w; win.maximized = true; continue; }
            const AppInfo& ai = app_info(id);
            int32_t ww = kstd::min_i32(px(ai.w), w.w - px(20)), hh = kstd::min_i32(px(ai.h), w.h - px(10));
            int32_t ox = (id % 5) * px(28) - px(56), oy = (id % 5) * px(24) - px(40);
            win.r = {w.x + (w.w - ww) / 2 + ox, w.y + (w.h - hh) / 2 + oy, ww, hh};
            win.r.x = kstd::clamp_i32(win.r.x, w.x, w.right() - ww);
            win.r.y = kstd::clamp_i32(win.r.y, w.y, w.bottom() - hh);
            win.restore = win.r;
            win.maximized = false;
        }
        if (!compact()) {
            // explorador a esquerda, monitor a direita, terminal embaixo (como na v0.4)
            Rect& e = windows_[WIN_EXPLORER].r;
            e = {w.x + px(24), w.y + px(16), kstd::min_i32(e.w, w.w * 56 / 100), kstd::min_i32(e.h, w.h * 70 / 100)};
            Rect& t = windows_[WIN_TASKS].r;
            t = {0, w.y + px(40), kstd::min_i32(t.w, w.w * 50 / 100), kstd::min_i32(t.h, w.h * 66 / 100)};
            t.x = w.right() - t.w - px(24);
            Rect& r = windows_[WIN_TERMINAL].r;
            int32_t rw = kstd::min_i32(r.w, w.w * 60 / 100), rh = kstd::min_i32(r.h, w.h * 55 / 100);
            r = {w.x + (w.w - rw) / 2 + px(60), w.bottom() - rh - px(10), rw, rh};
            for (auto& win : windows_) win.restore = win.r;
        }
        int n = 0;
        for (uint8_t id : WIN_ORDER) order_[n++] = id;
    }

    bool visible(int id) const {
        const Window& w = windows_[id];
        return w.open && !w.minimized && w.desktop == desk_;
    }

    int focused() const {
        for (int i = WIN_COUNT - 1; i >= 0; --i) {
            int id = order_[i];
            if (visible(id) && windows_[id].anim != 2 && windows_[id].anim != 3) return id;
        }
        return -1;
    }

    void raise(int id) {
        int pos = 0;
        for (int i = 0; i < WIN_COUNT; ++i) if (order_[i] == id) pos = i;
        for (int i = pos; i < WIN_COUNT - 1; ++i) order_[i] = order_[i + 1];
        order_[WIN_COUNT - 1] = static_cast<uint8_t>(id);
    }

    void focus_window(int id) {
        if (id < 0 || id >= WIN_COUNT) return;
        Window& w = windows_[id];
        bool was_open = w.open && w.anim != 2;
        if (!was_open) {
            w.open = true;
            w.minimized = false;
            w.desktop = static_cast<uint8_t>(desk_);
            w.anim = settings_->animations ? 1 : 0; w.anim_t0 = now_ms_;
            if (apps_[id]) apps_[id]->on_open();
        } else if (w.minimized || w.anim == 3) {
            w.minimized = false; w.anim = settings_->animations ? 4 : 0; w.anim_t0 = now_ms_;
        } else if (w.anim == 2) {
            w.anim = 1; w.anim_t0 = now_ms_;
        }
        if (w.desktop != desk_) desk_ = w.desktop;
        raise(id);
        if (popup_ != Popup::NONE && popup_ != Popup::ALTTAB) close_popups();
        scene_dirty_ = true;
    }

    void close_window(int id) {
        Window& w = windows_[id];
        if (!w.open) return;
        if (settings_->animations && visible(id)) { w.anim = 2; w.anim_t0 = now_ms_; }
        else { w.open = false; w.anim = 0; }
        w.minimized = false;
        if (capture_app_ == id) capture_app_ = -1;
        if (drag_win_ == id) drag_win_ = -1;
        scene_dirty_ = true;
    }

    void minimize_window(int id) {
        Window& w = windows_[id];
        if (!w.open || w.minimized) return;
        if (settings_->animations) { w.anim = 3; w.anim_t0 = now_ms_; }
        else w.minimized = true;
        scene_dirty_ = true;
    }

    void cycle_focus() {
        for (int i = 0; i < WIN_COUNT; ++i) {
            int id = order_[i];
            if (visible(id) && id != focused()) { focus_window(id); return; }
        }
        if (focused() < 0) focus_window(WIN_EXPLORER);
    }

    void toggle_maximize(int id) {
        Window& w = windows_[id];
        if (compact()) return;
        if (w.maximized) { w.r = w.restore; w.maximized = false; }
        else { w.restore = w.r; w.r = work_area(); w.maximized = true; }
        scene_dirty_ = true;
    }

    // Snap Layouts: 0 maximizar, 1 esquerda, 2 direita, 3..6 quartos, 7..9 tercos, 10/11 2/3 + 1/3.
    Rect snap_rect(int zone) const {
        Rect a = work_area();
        int32_t g = px(6);
        int32_t hw = (a.w - g) / 2, hh = (a.h - g) / 2, tw = (a.w - 2 * g) / 3;
        switch (zone) {
            case 1: return {a.x, a.y, hw, a.h};
            case 2: return {a.x + hw + g, a.y, a.w - hw - g, a.h};
            case 3: return {a.x, a.y, hw, hh};
            case 4: return {a.x + hw + g, a.y, a.w - hw - g, hh};
            case 5: return {a.x, a.y + hh + g, hw, a.h - hh - g};
            case 6: return {a.x + hw + g, a.y + hh + g, a.w - hw - g, a.h - hh - g};
            case 7: return {a.x, a.y, tw, a.h};
            case 8: return {a.x + tw + g, a.y, tw, a.h};
            case 9: return {a.x + 2 * (tw + g), a.y, a.w - 2 * (tw + g), a.h};
            case 10: return {a.x, a.y, a.w * 2 / 3 - g / 2, a.h};
            case 11: return {a.x + a.w * 2 / 3 + g / 2, a.y, a.w - a.w * 2 / 3 - g / 2, a.h};
            default: return a;
        }
    }
    void snap_window(int id, int zone) {
        if (id < 0 || compact()) return;
        Window& w = windows_[id];
        if (!w.maximized) w.restore = w.r;
        w.r = snap_rect(zone);
        w.maximized = zone == 0;
        focus_window(id);
    }
    void snap_focused(int zone) {
        int f = focused();
        if (f < 0) return;
        if (zone == 0 && windows_[f].maximized) { toggle_maximize(f); return; }
        snap_window(f, zone);
    }

    // Areas de trabalho virtuais
    void switch_desktop(int d) {
        if (d < 0 || d >= desk_count_ || d == desk_) return;
        desk_ = d;
        if (popup_ != Popup::TASKVIEW) close_popups();
        char m[48] = "Área de trabalho ";
        kstd::cat_u64(m, static_cast<uint64_t>(d + 1), sizeof(m));
        toast(m);
        scene_dirty_ = true;
    }
    void add_desktop() {
        if (desk_count_ >= MAX_DESKTOPS) { toast("Limite de 4 áreas de trabalho", Tone::WARN); return; }
        ++desk_count_;
        switch_desktop(desk_count_ - 1);
    }
    void show_desktop() {
        bool any = false;
        for (int i = 0; i < WIN_COUNT; ++i) if (visible(i)) { minimize_window(i); any = true; }
        if (!any) for (int i = 0; i < WIN_COUNT; ++i) if (windows_[i].open && windows_[i].minimized && windows_[i].desktop == desk_) focus_window(i);
    }

    // ================================================================ popups
    void open_popup(Popup p) {
        popup_ = p;
        popup_t0_ = now_ms_;
        if (p == Popup::SPOTLIGHT) { spot_q_[0] = 0; spot_sel_ = 0; }
        if (p == Popup::START) { start_q_[0] = 0; start_sel_ = 0; start_all_ = false; }
        if (p == Popup::DOCK_SEARCH) { dock_q_[0] = 0; dock_sel_ = 0; dock_tab_ = 0; }
        if (p == Popup::CLIPBOARD) clip_sel_ = 0;
        if (p == Popup::CONTROL) cc_focus_ = -1;
        scene_dirty_ = true;
    }
    void toggle_popup(Popup p) { if (popup_ == p) close_popups(); else open_popup(p); }
    void close_popups() {
        if (popup_ == Popup::ALTTAB) { commit_alttab(); return; }
        popup_ = Popup::NONE;
        menu_open_ = -1;
        snap_hover_win_ = -1;
        scene_dirty_ = true;
    }

    void alttab_step() {
        if (popup_ != Popup::ALTTAB) {
            alttab_n_ = 0;
            for (int i = WIN_COUNT - 1; i >= 0; --i) {
                int id = order_[i];
                if (windows_[id].open && windows_[id].anim != 2) alttab_ids_[alttab_n_++] = static_cast<uint8_t>(id);
            }
            if (alttab_n_ == 0) return;
            alttab_sel_ = alttab_n_ > 1 ? 1 : 0;
            popup_ = Popup::ALTTAB;
            popup_t0_ = now_ms_;
        } else {
            alttab_sel_ = (alttab_sel_ + 1) % kstd::max_i32(1, alttab_n_);
        }
        alttab_t0_ = now_ms_;
        scene_dirty_ = true;
    }
    void commit_alttab() {
        popup_ = Popup::NONE;
        if (alttab_sel_ >= 0 && alttab_sel_ < alttab_n_) focus_window(alttab_ids_[alttab_sel_]);
        scene_dirty_ = true;
    }

    // Teclas com popup aberto. true = consumida.
    bool popup_key(const InputEvent& ev) {
        if (ev.key == Key::ESC) { close_popups(); return true; }
        if (popup_ == Popup::ALTTAB) {
            if (ev.key == Key::ENTER) { commit_alttab(); return true; }
            if (ev.key == Key::RIGHT || ev.key == Key::TAB) { alttab_step(); return true; }
            if (ev.key == Key::LEFT) { alttab_sel_ = (alttab_sel_ + alttab_n_ - 1) % kstd::max_i32(1, alttab_n_); alttab_t0_ = now_ms_; return true; }
            return false;
        }
        if (popup_ == Popup::CLIPBOARD) {
            int n = clips_.count();
            if (ev.key == Key::DOWN) { if (clip_sel_ + 1 < n) ++clip_sel_; return true; }
            if (ev.key == Key::UP) { if (clip_sel_ > 0) --clip_sel_; return true; }
            if (ev.key == Key::ENTER) { clip_activate(clip_sel_); return true; }
            if (ev.key == Key::DEL) { clips_.remove(clip_sel_); if (clip_sel_ >= clips_.count()) clip_sel_ = kstd::max_i32(0, clips_.count() - 1); return true; }
            if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'p') { clips_.toggle_pin(clip_sel_); return true; }
            if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'l') { clips_.clear_unpinned(); clip_sel_ = 0; return true; }
            return true;
        }
        if (popup_ == Popup::SPOTLIGHT || popup_ == Popup::START || popup_ == Popup::DOCK_SEARCH) {
            char* q = popup_ == Popup::SPOTLIGHT ? spot_q_ : (popup_ == Popup::START ? start_q_ : dock_q_);
            int32_t& sel = popup_ == Popup::SPOTLIGHT ? spot_sel_ : (popup_ == Popup::START ? start_sel_ : dock_sel_);
            if (popup_ == Popup::DOCK_SEARCH && ev.key == Key::TAB) {
                dock_tab_ = (dock_tab_ + ((ev.mods & Mod::SHIFT) ? 4 : 1)) % 5;
                sel = 0;
                return true;
            }
            if (ev.key == Key::CHAR && !(ev.mods & Mod::CTRL)) {
                char enc[5];
                int n = kstd::utf8_encode(ev.cp, enc);
                enc[n] = 0;
                if (kstd::strlen(q) + static_cast<size_t>(n) < sizeof(spot_q_) - 1) kstd::strcat_safe(q, enc, sizeof(spot_q_));
                sel = 0;
                return true;
            }
            if (ev.key == Key::BACKSPACE) { utf8_pop(q); sel = 0; return true; }
            if (ev.key == Key::DOWN) { ++sel; return true; }
            if (ev.key == Key::UP) { if (sel > 0) --sel; return true; }
            if (ev.key == Key::ENTER) {
                if (popup_ == Popup::DOCK_SEARCH) activate_dock_search(q, dock_tab_, sel);
                else activate_search(q, sel);
                return true;
            }
            return true;
        }
        if (popup_ == Popup::TASKVIEW) {
            if (ev.key == Key::LEFT) { switch_desktop(desk_ - 1); return true; }
            if (ev.key == Key::RIGHT) { switch_desktop(desk_ + 1); return true; }
            if (ev.key == Key::ENTER) { close_popups(); return true; }
            return true;
        }
        if (popup_ == Popup::CONTEXT || popup_ == Popup::APP_MENU || popup_ == Popup::LOGO_MENU || popup_ == Popup::POWER) {
            if (ev.key == Key::DOWN) { menu_sel_ = kstd::min_i32(menu_n_ - 1, menu_sel_ + 1); return true; }
            if (ev.key == Key::UP) { if (menu_sel_ > 0) --menu_sel_; return true; }
            if (ev.key == Key::LEFT && popup_ == Popup::APP_MENU) { menu_open_ = (menu_open_ + 4) % 5; build_app_menu(menu_open_); menu_sel_ = 0; return true; }
            if (ev.key == Key::RIGHT && popup_ == Popup::APP_MENU) { menu_open_ = (menu_open_ + 1) % 5; build_app_menu(menu_open_); menu_sel_ = 0; return true; }
            if (ev.key == Key::ENTER) {
                if (menu_sel_ >= 0 && menu_sel_ < menu_n_) { int32_t a = menu_items_[menu_sel_].action; close_popups(); do_action(a); }
                return true;
            }
            return true;
        }
        if (popup_ == Popup::CONTROL) {   // v1.12: navegacao por teclado com anel de foco (Tab/setas + Enter/Espaco)
            int32_t n = CC_TILES;
            bool shift = (ev.mods & Mod::SHIFT) != 0;
            if (ev.key == Key::TAB) { cc_focus_ = cc_focus_ < 0 ? (shift ? n - 1 : 0) : (cc_focus_ + (shift ? n - 1 : 1)) % n; return true; }
            if (ev.key == Key::RIGHT) { cc_focus_ = cc_focus_ < 0 ? 0 : kstd::min_i32(n - 1, cc_focus_ + 1); return true; }
            if (ev.key == Key::LEFT) { cc_focus_ = cc_focus_ < 0 ? 0 : kstd::max_i32(0, cc_focus_ - 1); return true; }
            if (ev.key == Key::DOWN) { cc_focus_ = cc_focus_ < 0 ? 0 : (cc_focus_ + 2 < n ? cc_focus_ + 2 : cc_focus_); return true; }
            if (ev.key == Key::UP) { cc_focus_ = cc_focus_ < 0 ? 0 : (cc_focus_ >= 2 ? cc_focus_ - 2 : cc_focus_); return true; }
            if (cc_focus_ >= 0 && (ev.key == Key::ENTER || (ev.key == Key::CHAR && ev.cp == ' '))) { control_tile(cc_focus_); return true; }
            close_popups();
            return false;
        }
        if (popup_ == Popup::CALENDAR || popup_ == Popup::SNAP) { close_popups(); return false; }
        return false;
    }

    static void utf8_pop(char* s) {
        size_t n = kstd::strlen(s);
        if (!n) return;
        --n;
        while (n > 0 && (static_cast<uint8_t>(s[n]) & 0xC0) == 0x80) --n;
        s[n] = 0;
    }

    // ================================================================ busca universal
    struct SearchHit { uint8_t kind; int32_t id; char label[72]; char detail[72]; };  // kind: 0 app, 1 arquivo, 2 calculo, 3 acao, 4 web

    static uint8_t fold(uint8_t c) { return (c >= 'A' && c <= 'Z') ? static_cast<uint8_t>(c + 32) : c; }
    static bool ci_starts(const char* hay, const char* needle) {
        size_t i = 0;
        while (needle[i] && hay[i] && fold(static_cast<uint8_t>(hay[i])) == fold(static_cast<uint8_t>(needle[i]))) ++i;
        return needle[i] == 0;
    }
    static bool ci_contains(const char* hay, const char* needle) {
        if (!needle || !*needle) return true;
        size_t n = kstd::strlen(needle);
        for (const char* p = hay; *p; ++p) {
            size_t i = 0;
            while (i < n && p[i] && fold(static_cast<uint8_t>(p[i])) == fold(static_cast<uint8_t>(needle[i]))) ++i;
            if (i == n) return true;
        }
        return false;
    }

    static bool ci_fuzzy(const char* hay, const char* needle) {
        if (!needle || !*needle) return true;
        if (!hay) return false;
        const char* p = needle;
        for (; *hay && *p; ++hay) {
            if (fold(static_cast<uint8_t>(*hay)) == fold(static_cast<uint8_t>(*p))) ++p;
        }
        return *p == '\0';
    }

    int32_t search(const char* q, SearchHit* out, int32_t cap) {
        int32_t n = 0;
        if (!q[0]) return 0;
        // Paleta de comandos: "> <comando>" executa diretamente no Terminal GiraShell
        if (q[0] == '>') {
            const char* cmd = q + 1;
            while (*cmd == ' ') ++cmd;
            if (*cmd && n < cap) {
                SearchHit& h = out[n++];
                h.kind = 5; h.id = WIN_TERMINAL;
                kstd::strcpy_safe(h.label, cmd, sizeof(h.label));
                kstd::strcpy_safe(h.detail, "Executar no Terminal · Enter", sizeof(h.detail));
            }
            static constexpr const char* QUICK[] = {"audit", "bench", "bench crypto", "bateria", "ps", "sys"};
            for (const char* qc : QUICK) {
                if (n >= cap) break;
                if (!*cmd || (ci_contains(qc, cmd) && !kstd::streq(qc, cmd))) {
                    SearchHit& h = out[n++];
                    h.kind = 5; h.id = WIN_TERMINAL;
                    kstd::strcpy_safe(h.label, qc, sizeof(h.label));
                    kstd::strcpy_safe(h.detail, "Comando GiraShell", sizeof(h.detail));
                }
            }
            return n;
        }
        const char* math_q = q;
        if (math_q[0] == '=') { ++math_q; while (*math_q == ' ') ++math_q; }
        double v;
        if (*math_q && CalcApp::eval_expr(math_q, v) && n < cap) {
            SearchHit& h = out[n++];
            h.kind = 2; h.id = WIN_CALC;
            kstd::strcpy_safe(h.label, "= ", sizeof(h.label));
            char num[48];
            CalcApp::format_number(v, num, sizeof(num));
            kstd::strcat_safe(h.label, num, sizeof(h.label));
            kstd::strcpy_safe(h.detail, "Calculadora · Enter abre", sizeof(h.detail));
        }
        // apps em 4 passadas de relevancia: prefixo > nome/titulo > palavra-chave > fuzzy
        for (int pass = 0; pass < 4; ++pass) {
            for (int id = 0; id < WIN_COUNT && n < cap; ++id) {
                const AppInfo& ai = app_info(id);
                bool starts = ci_contains(ai.name, q) && ci_starts(ai.name, q);
                bool named = ci_contains(ai.name, q) || ci_contains(ai.title, q);
                bool kw = ci_contains(ai.keywords, q);
                bool fz = (kstd::strlen(q) >= 2) && ci_fuzzy(ai.name, q);
                bool take = pass == 0 ? starts
                          : pass == 1 ? (named && !starts)
                          : pass == 2 ? (kw && !named)
                          : (fz && !named && !kw);
                if (!take) continue;
                SearchHit& h = out[n++];
                h.kind = 0; h.id = id;
                kstd::strcpy_safe(h.label, ai.name, sizeof(h.label));
                kstd::strcpy_safe(h.detail, "Aplicativo", sizeof(h.detail));
            }
        }
        struct ActDef { const char* label; const char* kw; int32_t act; };
        static constexpr ActDef ACTS[] = {
            {"Auditoria de segurança (audit)", "audit auditoria seguranca cripto sha aes", ACT_AUDIT},
            {"Benchmark de hardware (bench)", "bench benchmark velocidade hardware desempenho", ACT_BENCH},
            {"Alternar tema claro/escuro", "tema escuro claro dark light aparencia", ACT_THEME_TOGGLE},
            {"Energia: modo desempenho", "energia bateria desempenho performance turbo", ACT_POWER_PERF},
            {"Energia: modo economia", "energia bateria economia saver leve", ACT_POWER_SAVER},
            {"Girar tela 90°", "girar rotacao tela orientacao portrait", ACT_ROTATE_90},
            {"Bloquear a tela", "bloquear lock sair", ACT_LOCK}, {"Reiniciar", "reiniciar reboot", ACT_REBOOT},
            {"Desligar", "desligar shutdown", ACT_SHUTDOWN}, {"Próximo papel de parede", "papel parede wallpaper fundo", ACT_NEXT_WALLPAPER},
            {"Visão de tarefas", "tarefas desktops areas visao", ACT_TASKVIEW}, {"Suíte de estresse", "estresse stress teste", ACT_STRESS},
            {"Atalhos do teclado", "ajuda atalhos teclado help", ACT_HELP},
        };
        for (const ActDef& a : ACTS) {
            if (n >= cap) break;
            if (ci_contains(a.label, q) || ci_contains(a.kw, q)) {
                SearchHit& h = out[n++];
                h.kind = 3; h.id = a.act;
                kstd::strcpy_safe(h.label, a.label, sizeof(h.label));
                kstd::strcpy_safe(h.detail, "Ação do sistema", sizeof(h.detail));
            }
        }
        if (kstd::strlen(q) >= 2) {
            size_t cnt = fs_->node_capacity();
            for (size_t i = 0; i < cnt && n < cap; ++i) {
                int idx = static_cast<int>(i);
                if (!fs_->is_valid(idx)) continue;
                const OmniNode& nd = fs_->node(idx);
                if (!ci_contains(nd.name, q)) continue;
                SearchHit& h = out[n++];
                h.kind = 1; h.id = idx;
                kstd::strcpy_safe(h.label, nd.name, sizeof(h.label));
                fs_->build_path(nd.parent_idx, h.detail, sizeof(h.detail));
            }
        }
        return n;
    }

    // Busca filtrada por aba da pilula inferior (0=Tudo, 1=Apps, 2=Arquivos, 3=Acoes, 4=Web).
    int32_t search_filtered(const char* q, int32_t tab, SearchHit* out, int32_t cap) {
        if (!q || !q[0]) return 0;
        SearchHit all[24];
        int32_t an = search(q, all, 24);
        int32_t n = 0;
        for (int32_t i = 0; i < an && n < cap; ++i) {
            bool keep = false;
            if (tab == 0) keep = true;
            else if (tab == 1) keep = (all[i].kind == 0 || all[i].kind == 2);
            else if (tab == 2) keep = (all[i].kind == 1);
            else if (tab == 3) keep = (all[i].kind == 3 || all[i].kind == 5);
            if (keep) out[n++] = all[i];
        }
        // Aba Web (4) ou Tudo (0): oferece busca direta no Navegador (Google por padrao)
        if ((tab == 4 || tab == 0) && q[0] != '>' && n < cap) {
            SearchHit& h = out[n++];
            h.kind = 4; h.id = WIN_BROWSER;
            kstd::strcpy_safe(h.label, "Pesquisar na web: ", sizeof(h.label));
            kstd::strcat_safe(h.label, q, sizeof(h.label));
            kstd::strcpy_safe(h.detail, BrowserApp::ENGINE_NAMES[browser_app_.search_engine()], sizeof(h.detail));
            kstd::strcat_safe(h.detail, " · Navegador", sizeof(h.detail));
        }
        return n;
    }

    void activate_search(const char* q, int32_t sel) {
        char qq[96];
        kstd::strcpy_safe(qq, q, sizeof(qq));
        SearchHit hits[12];
        int32_t n = search(qq, hits, 12);
        if (n == 0) { close_popups(); return; }
        SearchHit h = hits[kstd::clamp_i32(sel, 0, n - 1)];
        close_popups();
        if (h.kind == 0) focus_window(h.id);
        else if (h.kind == 1) open_node(h.id);
        else if (h.kind == 2) {
            const char* mq = qq[0] == '=' ? qq + 1 : qq;
            while (*mq == ' ') ++mq;
            calc_app_.set_expression(mq);
            focus_window(WIN_CALC);
        } else if (h.kind == 5) {
            focus_window(WIN_TERMINAL);
            shell_.execute(h.label);
        } else do_action(h.id);
    }

    void activate_dock_search(const char* q, int32_t tab, int32_t sel) {
        char qq[96];
        kstd::strcpy_safe(qq, q, sizeof(qq));
        SearchHit hits[12];
        int32_t n = search_filtered(qq, tab, hits, 12);
        if (n == 0) { close_popups(); return; }
        SearchHit h = hits[kstd::clamp_i32(sel, 0, n - 1)];
        close_popups();
        if (h.kind == 0) focus_window(h.id);
        else if (h.kind == 1) open_node(h.id);
        else if (h.kind == 2) {
            const char* mq = qq[0] == '=' ? qq + 1 : qq;
            while (*mq == ' ') ++mq;
            calc_app_.set_expression(mq);
            focus_window(WIN_CALC);
        } else if (h.kind == 5) {
            focus_window(WIN_TERMINAL);
            shell_.execute(h.label);
        } else if (h.kind == 4) {
            char url[320];
            browser_app_.search_url(qq, url, sizeof(url));
            focus_window(WIN_BROWSER);
            browser_app_.navigate(url, true);
        } else do_action(h.id);
    }

    // ================================================================ menus
    void add_menu(const char* l, uint16_t ic, int32_t a, const char* hint = nullptr, bool sep = false) {
        if (menu_n_ < MAX_MENU) menu_items_[menu_n_++] = {l, ic, a, hint, sep};
    }
    void build_app_menu(int which) {
        menu_n_ = 0;
        constexpr uint16_t NI = 0xFFFF;
        switch (which) {
            case 0: // Arquivo
                add_menu("Novo", gfont::ICON_PLUS, ACT_KEY_BASE + 'n', "Ctrl+N");
                add_menu("Salvar", gfont::ICON_SAVE, ACT_KEY_BASE + 's', "Ctrl+S");
                add_menu("Nova pasta", gfont::ICON_FOLDER, ACT_NEW_FOLDER, nullptr, true);
                add_menu("Fechar janela", gfont::ICON_CLOSE, ACT_CLOSE_WIN, "Ctrl+W");
                break;
            case 1: // Editar
                add_menu("Desfazer", NI, ACT_KEY_BASE + 'z', "Ctrl+Z", true);
                add_menu("Recortar", NI, ACT_KEY_BASE + 'x', "Ctrl+X");
                add_menu("Copiar", gfont::ICON_COPY, ACT_KEY_BASE + 'c', "Ctrl+C");
                add_menu("Colar", NI, ACT_KEY_BASE + 'v', "Ctrl+V", true);
                add_menu("Selecionar tudo", NI, ACT_KEY_BASE + 'a', "Ctrl+A");
                break;
            case 2: // Exibir
                add_menu("Tela inteira", gfont::ICON_FULLSCREEN, ACT_ZOOM, "Win+↑");
                add_menu("Lado a lado à esquerda", gfont::ICON_SPLIT, ACT_SNAP_LEFT, "Win+←");
                add_menu("Lado a lado à direita", gfont::ICON_SPLIT, ACT_SNAP_RIGHT, "Win+→", true);
                add_menu("Mostrar a área de trabalho", gfont::ICON_MONITOR, ACT_SHOW_DESKTOP, "Win+D");
                break;
            case 3: // Janela
                add_menu("Minimizar", gfont::ICON_MINIMIZE, ACT_MINIMIZE, "Win+↓");
                add_menu("Próxima janela", NI, ACT_NEXT_WINDOW, "Alt+Tab", true);
                add_menu("Visão de tarefas", gfont::ICON_DESKTOPS, ACT_TASKVIEW, "F8");
                add_menu("Nova área de trabalho", gfont::ICON_PLUS, ACT_NEW_DESKTOP, "Ctrl+Alt+D");
                break;
            default: // Ajuda
                add_menu("Atalhos do teclado", gfont::ICON_KEYBOARD, ACT_HELP, "F1");
                add_menu("Suíte de estresse", gfont::ICON_CPU_GRAPH, ACT_STRESS, nullptr, true);
                add_menu("Sobre o GiraOS", gfont::ICON_INFO, ACT_ABOUT);
                break;
        }
    }
    void build_logo_menu() {
        menu_n_ = 0;
        add_menu("Sobre este computador", gfont::ICON_INFO, ACT_ABOUT, nullptr, true);
        add_menu("Configurações…", gfont::ICON_SETTINGS, ACT_SETTINGS, "Win+I");
        add_menu("Monitor do Sistema", gfont::ICON_CPU_GRAPH, ACT_FORCE_QUIT, "F3", true);
        add_menu("Bloquear a tela", gfont::ICON_LOCK, ACT_LOCK, "Win+L");
        add_menu("Reiniciar…", gfont::ICON_REFRESH, ACT_REBOOT);
        add_menu("Desligar…", gfont::ICON_POWER, ACT_SHUTDOWN);
    }
    void build_power_menu() {
        menu_n_ = 0;
        add_menu("Bloquear", gfont::ICON_LOCK, ACT_LOCK);
        add_menu("Reiniciar", gfont::ICON_REFRESH, ACT_REBOOT);
        add_menu("Desligar", gfont::ICON_POWER, ACT_SHUTDOWN);
    }
    void open_context_menu(bool on_file) {
        menu_n_ = 0;
        if (on_file) {
            add_menu("Abrir", gfont::ICON_FILE, ACT_OPEN, "Enter");
            add_menu("Abrir no GiraStudio", gfont::ICON_CODE, ACT_OPEN_IDE, "O", true);
            add_menu("Renomear", gfont::ICON_EDIT, ACT_RENAME, "R");
            add_menu("Excluir", gfont::ICON_TRASH, ACT_DELETE, "Del", true);
            add_menu("Propriedades", gfont::ICON_INFO, ACT_PROPS, "I");
        } else {
            add_menu("Novo arquivo de texto", gfont::ICON_FILE, ACT_NEW_FILE);
            add_menu("Nova pasta", gfont::ICON_FOLDER, ACT_NEW_FOLDER, nullptr, true);
            add_menu("Abrir o Terminal", gfont::ICON_TERMINAL, ACT_OPEN_TERMINAL);
            add_menu("Próximo papel de parede", gfont::ICON_IMAGE, ACT_NEXT_WALLPAPER);
            add_menu("Personalizar…", gfont::ICON_PALETTE, ACT_SETTINGS, nullptr, true);
            add_menu("Visão de tarefas", gfont::ICON_DESKTOPS, ACT_TASKVIEW);
            add_menu("Atualizar", gfont::ICON_REFRESH, ACT_REFRESH);
        }
        ctx_x_ = cursor_x_; ctx_y_ = cursor_y_;
        menu_sel_ = -1;
        open_popup(Popup::CONTEXT);
    }

    void do_action(int32_t a) {
        int f = focused();
        if (a >= ACT_KEY_BASE) {
            InputEvent e = make_key(Key::CHAR, Mod::CTRL, static_cast<uint32_t>(a - ACT_KEY_BASE));
            handle_input(e);
            return;
        }
        switch (a) {
            case ACT_NEW_FILE: case ACT_NEW_FOLDER: {
                if (!windows_[WIN_EXPLORER].open || focused() != WIN_EXPLORER) {
                    int home = fs_->resolve("/usuarios/admin", OmniFS::ROOT);
                    if (home >= 0) exp_dir_ = home;
                }
                explorer_create(a == ACT_NEW_FOLDER);
                break;
            }
            case ACT_OPEN_TERMINAL: focus_window(WIN_TERMINAL); break;
            case ACT_NEXT_WALLPAPER: settings_->wallpaper = static_cast<uint8_t>((settings_->wallpaper + 1) % Settings::WALLPAPERS); apply_appearance(); break;
            case ACT_SETTINGS: focus_window(WIN_SETTINGS); break;
            case ACT_REFRESH: scene_dirty_ = true; break;
            case ACT_OPEN: open_selected(); break;
            case ACT_OPEN_IDE:
                if (fs_->is_valid(exp_sel_)) {
                    int d = fs_->node(exp_sel_).is_dir ? exp_sel_ : fs_->node(exp_sel_).parent_idx;
                    ide_.open_workspace(d);
                    if (!fs_->node(exp_sel_).is_dir) ide_.open_file(exp_sel_);
                    focus_window(WIN_IDE);
                }
                break;
            case ACT_RENAME: rename_selected(); break;
            case ACT_DELETE: explorer_delete(true); break;
            case ACT_PROPS: if (fs_->is_valid(exp_sel_)) { apps::inspect_node(*fs_, exp_sel_, *con_); focus_window(WIN_TERMINAL); } break;
            case ACT_ABOUT: focus_window(WIN_ABOUT); break;
            case ACT_LOCK: lock(); break;
            case ACT_REBOOT: hal::reboot(*info_); toast("Firmware recusou o reinício", Tone::ERR); break;
            case ACT_SHUTDOWN: hal::shutdown(*info_); toast("Firmware recusou o desligamento", Tone::ERR); break;
            case ACT_CLOSE_WIN: if (f >= 0) close_window(f); break;
            case ACT_MINIMIZE: if (f >= 0) minimize_window(f); break;
            case ACT_ZOOM: if (f >= 0) toggle_maximize(f); break;
            case ACT_SNAP_LEFT: snap_focused(1); break;
            case ACT_SNAP_RIGHT: snap_focused(2); break;
            case ACT_HELP: overlay_ = Overlay::HELP; break;
            case ACT_STRESS: run_stress_suite(); break;
            case ACT_FORCE_QUIT: focus_window(WIN_TASKS); break;
            case ACT_SHOW_DESKTOP: show_desktop(); break;
            case ACT_TASKVIEW: open_popup(Popup::TASKVIEW); break;
            case ACT_NEW_DESKTOP: add_desktop(); break;
            case ACT_NEXT_WINDOW: cycle_focus(); break;
            case ACT_AUDIT: focus_window(WIN_TERMINAL); shell_.execute("audit"); break;
            case ACT_BENCH: focus_window(WIN_TERMINAL); shell_.execute("bench"); break;
            case ACT_THEME_TOGGLE: settings_->theme = settings_->theme == 1 ? 0 : 1; apply_appearance(); break;
            case ACT_POWER_PERF: power::manager().set_profile(power::Profile::PERFORMANCE, settings_); toast("Energia: Desempenho", Tone::OK); break;
            case ACT_POWER_SAVER: power::manager().set_profile(power::Profile::POWER_SAVER, settings_); toast("Energia: Economia", Tone::OK); break;
            case ACT_ROTATE_90: rotate_screen((gfx_->rotation() + 1) & 3); break;
            default: break;
        }
        scene_dirty_ = true;
    }

    // ================================================================ mouse
    void handle_mouse(const InputEvent& ev) {
        mouse_seen_ = true;
        bool was_touch = last_touch_;
        last_touch_ = ev.source == 1;
        if (was_touch != last_touch_) scene_dirty_ = true;
        if (last_touch_ && !devc::state().touch_seen) {
            // primeiro toque: a categoria pode mudar (tablet/celular) e com ela o layout
            devc::state().touch_seen = true;
            devc::state().kind = static_cast<uint8_t>(device_kind());
            layout_windows();
        }
        if (last_touch_) vk_focus_.note_touch_event();   // [v2.2 fix] alimenta o gancho do teclado virtual
        // Entrada chega no sistema de coordenadas fisico; com a tela girada,
        // gira junto (mesmo mapeamento do Compositor::to_phys, invertido).
        int32_t ex = ev.dx, ey = ev.dy;
        switch (gfx_->rotation()) {
            case 1: ex = ev.dy;                                ey = ev.absolute ? 65535 - ev.dx : -ev.dx; break;
            case 2: ex = ev.absolute ? 65535 - ev.dx : -ev.dx; ey = ev.absolute ? 65535 - ev.dy : -ev.dy; break;
            case 3: ex = ev.absolute ? 65535 - ev.dy : -ev.dy; ey = ev.dx; break;
            default: break;
        }
        if (ev.absolute) {
            cursor_x_ = static_cast<int32_t>((static_cast<int64_t>(ex) * (sw() - 1)) / 65535);
            cursor_y_ = static_cast<int32_t>((static_cast<int64_t>(ey) * (sh() - 1)) / 65535);
        } else {
            int32_t gain = S();
            int32_t sp = settings_->mouse_speed ? settings_->mouse_speed : 5;
            cursor_x_ = kstd::clamp_i32(cursor_x_ + ex * gain * sp / 5, 0, sw() - 1);
            cursor_y_ = kstd::clamp_i32(cursor_y_ + ey * gain * sp / 5, 0, sh() - 1);
        }
        bool left = (ev.buttons & 1) != 0, right = (ev.buttons & 2) != 0;
        bool pressed = left && !(mouse_buttons_ & 1);
        bool released = !left && (mouse_buttons_ & 1);
        bool rpressed = right && !(mouse_buttons_ & 2);
        bool rreleased = !right && (mouse_buttons_ & 2);
        mouse_buttons_ = ev.buttons;
        if (sel_.on) { (void)rpressed; (void)rreleased; area_mouse(left, pressed, released); return; }
        // [v2.2 fix] Toque sobre o teclado virtual: vira tecla e nunca
        // chega aos apps (nem foca janela, nem arrasta, nem clica).
        if (pressed && vk_press_at(cursor_x_, cursor_y_)) return;

        if (ev.wheel) wheel(ev.wheel);

        if (drag_win_ >= 0 && left) {
            Window& w = windows_[drag_win_];
            Rect wa = work_area();
            if (w.maximized) {
                // arrastar uma janela maximizada a restaura sob o cursor
                int32_t rel = (cursor_x_ - w.r.x) * 1000 / kstd::max_i32(1, w.r.w);
                w.r = w.restore; w.maximized = false;
                drag_dx_ = w.r.w * rel / 1000;
            }
            w.r.x = kstd::clamp_i32(cursor_x_ - drag_dx_, wa.x - w.r.w + px(80), wa.right() - px(80));
            w.r.y = kstd::clamp_i32(cursor_y_ - drag_dy_, MB(), wa.bottom() - TB());
            // pre-visualizacao do snap ao encostar nas bordas
            int z = -1;
            int32_t edge = px(3);
            if (cursor_y_ <= MB() / 2) z = 0;
            if (cursor_x_ <= edge) z = cursor_y_ < sh() / 4 ? 3 : (cursor_y_ > sh() * 3 / 4 ? 5 : 1);
            if (cursor_x_ >= sw() - 1 - edge) z = cursor_y_ < sh() / 4 ? 4 : (cursor_y_ > sh() * 3 / 4 ? 6 : 2);
            snap_preview_ = z;
            scene_dirty_ = true;
        }
        if (resize_win_ >= 0 && left) {
            Window& w = windows_[resize_win_];
            w.r.w = kstd::clamp_i32(cursor_x_ - w.r.x + resize_dx_, px(320), sw() - w.r.x);
            w.r.h = kstd::clamp_i32(cursor_y_ - w.r.y + resize_dy_, px(220), sh() - w.r.y);
            w.maximized = false;
            scene_dirty_ = true;
        }
        if (slider_active_.kind != Hit::NONE && left) slider_drag(slider_active_);
        if (capture_app_ >= 0 && apps_[capture_app_] && (left || released || right || rreleased)) {
            bool up = released || (rreleased && !left);
            apps_[capture_app_]->pointer(cursor_x_, cursor_y_, ev.buttons, false, up);
            if (up && !left) capture_app_ = -1;
            scene_dirty_ = true;
        }
        if (released) {
            if (drag_win_ >= 0 && snap_preview_ >= 0) snap_window(drag_win_, snap_preview_);
            drag_win_ = -1;
            resize_win_ = -1;
            snap_preview_ = -1;
            slider_active_ = {};
            capture_app_ = -1;
            press_hit_ = {};
            scene_dirty_ = true;
        }
        bool pet_click = false;                 // o companheiro so pega cliques em cima dele ou dos bilhetes
        if (pressed && screen_ == SystemScreen::DESKTOP && pet_.cfg.enabled) {
            int ni = pet_.note_hit(cursor_x_, cursor_y_, ui_pct_);
            if (ni >= 0) { if (pet_.note_close(ni, ui_pct_).contains(cursor_x_, cursor_y_)) pet_.close_note(ni); pet_click = true; }
            else if (pet_.hit(cursor_x_, cursor_y_, ui_pct_)) { pet_.poke(); pet_click = true; }
            if (pet_click) scene_dirty_ = true;
        }
        if (pressed && !pet_click) { press_hit_ = hit_test(cursor_x_, cursor_y_); click(press_hit_); }
        if (rpressed) right_click(hit_test(cursor_x_, cursor_y_));

        HitId h = hit_test(cursor_x_, cursor_y_);
        if (h != hover_) {
            hover_ = h;
            scene_dirty_ = true;
            if (h.kind == Hit::WIN_MAX) { snap_hover_win_ = h.arg; snap_hover_t0_ = now_ms_; }
            else if (popup_ != Popup::SNAP) snap_hover_win_ = -1;
        } else cursor_moved_ = true;
        // ampliacao do dock acompanha o cursor
        bool in_dock = settings_->dock_magnify && dock_zone_.contains(cursor_x_, cursor_y_);
        if (in_dock || dock_was_magnified_) scene_dirty_ = true;
        switch (h.kind) {
            case Hit::DOCK: case Hit::DOCK_START: case Hit::START_APP: case Hit::START_FILE: case Hit::SPOT_RESULT: case Hit::MENU_ITEM:
            case Hit::LOCK_BTN: case Hit::CC_TILE: case Hit::CC_ACCENT: case Hit::CC_WALL: case Hit::CC_MEDIA: case Hit::SNAP_ZONE:
            case Hit::TASKVIEW_WIN: case Hit::DESK_SWITCH: case Hit::EXP_SIDE: case Hit::EXP_ROW:
                cursor_kind_ = CursorKind::HAND; break;
            case Hit::WIN_RESIZE: cursor_kind_ = CursorKind::RESIZE; break;
            case Hit::TERM_BODY: case Hit::EXP_SEARCH: case Hit::SPOT_BOX: case Hit::START_SEARCH: cursor_kind_ = CursorKind::IBEAM; break;
            default: cursor_kind_ = drag_win_ >= 0 ? CursorKind::MOVE : CursorKind::ARROW; break;
        }
    }

    void wheel(int32_t d) {
        HitId h = hit_test(cursor_x_, cursor_y_);
        int id = focused();
        if (h.kind == Hit::WIN_BODY || h.kind == Hit::TERM_BODY) id = h.arg;
        else if (h.kind == Hit::APP) id = h.arg >> 16;
        else if (h.kind == Hit::EXP_ROW) id = WIN_EXPLORER;
        else if (h.kind == Hit::TM_ROW) id = WIN_TASKS;
        if (overlay_ == Overlay::VIEWER || overlay_ == Overlay::ARCHIVE) { viewer_scroll_ = kstd::max_i32(0, viewer_scroll_ - d * 3); scene_dirty_ = true; return; }
        if (id == WIN_TERMINAL) term_scroll_ = kstd::max_i32(0, term_scroll_ + d * 3);
        else if (id == WIN_EXPLORER) exp_scroll_ = kstd::max_i32(0, exp_scroll_ - d * 3);
        else if (id == WIN_TASKS) tm_scroll_ = kstd::max_i32(0, tm_scroll_ - d);
        else if (id >= 0 && id < WIN_COUNT && apps_[id]) apps_[id]->wheel_ctrl(d, h.kind == Hit::APP ? static_cast<int32_t>(h.arg & 0xFFFF) : -1);
        scene_dirty_ = true;
    }

    void right_click(HitId h) {
        if (screen_ != SystemScreen::DESKTOP || overlay_ != Overlay::NONE) return;
        // apps que usam o botao direito (ex.: 3D: mover a vista) recebem o arrasto
        if (h.kind == Hit::WIN_BODY && h.arg >= 0 && h.arg < WIN_COUNT && apps_[h.arg] && apps_[h.arg]->wants_right()) {
            focus_window(h.arg);
            capture_app_ = h.arg;
            apps_[h.arg]->pointer(cursor_x_, cursor_y_, mouse_buttons_, true, false);
            return;
        }
        if (h.kind == Hit::DESKTOP_BG || h.kind == Hit::NONE) { open_context_menu(false); return; }
        if (h.kind == Hit::EXP_ROW) { exp_sel_ = h.arg; focus_window(WIN_EXPLORER); open_context_menu(true); return; }
        if (h.kind == Hit::DOCK && h.arg >= 0 && h.arg < WIN_COUNT && windows_[h.arg].open) { close_window(h.arg); return; }
    }

    void slider_drag(HitId h) {
        Rect r = hit_rect(h.kind, h.arg);
        if (r.empty()) return;
        if (h.kind == Hit::CC_SLIDER) {
            int32_t v = Ui::slider_value(r, cursor_x_, true, ui_pct_);
            if (h.arg == 0) { settings_->volume = static_cast<uint8_t>(v / 10); if (player_) player_->set_volume(settings_->volume); }
            else if (h.arg == 1) { settings_->mouse_speed = static_cast<uint8_t>(kstd::clamp_i32(1 + v * 9 / 1000, 1, 10)); }
            else if (h.arg == 2) { set_night_strength(static_cast<uint8_t>(kstd::clamp_i32(v / 10, 1, 100))); }
        } else if (h.kind == Hit::APP) {
            int app = h.arg >> 16;
            if (app >= 0 && app < WIN_COUNT && apps_[app]) apps_[app]->click(h.arg & 0xFFFF, cursor_x_, cursor_y_);
        }
        scene_dirty_ = true;
    }

    void click(HitId h) {
        scene_dirty_ = true;
        if (screen_ == SystemScreen::BOOT_SPLASH) { finish_boot(); return; }
        if (screen_ == SystemScreen::LOCK_SCREEN) { unlock(); return; }
        if (overlay_ != Overlay::NONE) {
            if (h.kind == Hit::OVERLAY_BG || h.kind == Hit::OVERLAY_CLOSE) overlay_ = Overlay::NONE;
            if (h.kind == Hit::ARC_EXTRACT) { overlay_ = Overlay::NONE; extract_selected(); }
            if (h.kind == Hit::ARC_RUN) { overlay_ = Overlay::NONE; run_and_show(viewer_node_); }
            return;
        }
        // cliques em popups
        switch (h.kind) {
            case Hit::MENU_BG: close_popups(); return;
            case Hit::MENU_ITEM: { int32_t a = (h.arg >= 0 && h.arg < menu_n_) ? menu_items_[h.arg].action : ACT_NONE; close_popups(); do_action(a); return; }
            case Hit::MENUBAR_LOGO: if (popup_ == Popup::LOGO_MENU) close_popups(); else { build_logo_menu(); menu_sel_ = -1; open_popup(Popup::LOGO_MENU); } return;
            case Hit::MENUBAR_MENU:
                if (popup_ == Popup::APP_MENU && menu_open_ == h.arg) { close_popups(); return; }
                menu_open_ = h.arg; build_app_menu(h.arg); menu_sel_ = -1; open_popup(Popup::APP_MENU); return;
            case Hit::STATUS_CC: toggle_popup(Popup::CONTROL); return;
            case Hit::STATUS_REC: stop_recording(false); return;
            case Hit::STATUS_CLOCK: toggle_popup(Popup::CALENDAR); return;
            case Hit::STATUS_SEARCH: toggle_popup(Popup::SPOTLIGHT); return;
            case Hit::STATUS_POWER: close_popups(); settings_app_.go_page(SettingsApp::PAGE_POWER); focus_window(WIN_SETTINGS); return;
            case Hit::STATUS_NET: case Hit::STATUS_VOL: toggle_popup(Popup::CONTROL); return;
            case Hit::DOCK_START: toggle_popup(Popup::START); return;
            case Hit::DOCK_SEARCH: toggle_popup(Popup::DOCK_SEARCH); return;
            case Hit::DOCK_SEARCH_TAB: dock_tab_ = kstd::clamp_i32(h.arg, 0, 4); dock_sel_ = 0; return;
            case Hit::DOCK_SEARCH_WEB: {
                char qq[96];
                kstd::strcpy_safe(qq, dock_q_[0] ? dock_q_ : "GiraOS", sizeof(qq));
                char url[320];
                browser_app_.search_url(qq, url, sizeof(url));
                close_popups();
                focus_window(WIN_BROWSER);
                browser_app_.navigate(url, true);
                return;
            }
            case Hit::START_APP: close_popups(); focus_window(h.arg); return;
            case Hit::START_FILE: close_popups(); open_node(h.arg); return;
            case Hit::START_ALL: start_all_ = !start_all_; return;
            case Hit::START_POWER: build_power_menu(); menu_sel_ = -1; ctx_x_ = cursor_x_; ctx_y_ = cursor_y_; open_popup(Popup::POWER); return;
            case Hit::START_USER: close_popups(); settings_app_.go_page(SettingsApp::PAGE_ACCOUNT); focus_window(WIN_SETTINGS); return;
            case Hit::SPOT_RESULT:
                if (popup_ == Popup::DOCK_SEARCH) activate_dock_search(dock_q_, dock_tab_, h.arg);
                else activate_search(popup_ == Popup::START ? start_q_ : spot_q_, h.arg);
                return;
            case Hit::SPOT_BOX: case Hit::START_SEARCH: vkbd_dismissed_ = false; return;   // [v2.2 fix] tocar no campo reexibe o teclado
            case Hit::CC_TILE: control_tile(h.arg); return;
            case Hit::CC_SLIDER: slider_active_ = h; slider_drag(h); return;
            case Hit::CC_ACCENT: settings_->accent = static_cast<uint8_t>(h.arg); apply_appearance(); return;
            case Hit::CC_WALL: settings_->wallpaper = static_cast<uint8_t>(h.arg); apply_appearance(); return;
            case Hit::CC_POWER: {
                power::Profile p = static_cast<power::Profile>(kstd::clamp_i32(h.arg, 0, 2));
                power::manager().set_profile(p, settings_);
                notify("Energia", power::profile_name(p), Tone::OK);
                return;
            }
            case Hit::CC_MEDIA: if (player_) { if (h.arg == 0) player_->prev(); else if (h.arg == 1) player_->toggle(); else player_->next(); } return;
            case Hit::SNAP_ZONE: { int w = snap_win_; close_popups(); snap_window(w, h.arg); return; }
            case Hit::DESK_SWITCH: switch_desktop(h.arg); return;
            case Hit::DESK_ADD: add_desktop(); if (popup_ != Popup::TASKVIEW) open_popup(Popup::TASKVIEW); return;
            case Hit::TASKVIEW_WIN: close_popups(); focus_window(h.arg); return;
            case Hit::ALTTAB_ITEM: alttab_sel_ = h.arg; commit_alttab(); return;
            case Hit::CLIP_ITEM: clip_activate(h.arg); return;
            case Hit::CLIP_PIN: clips_.toggle_pin(h.arg); return;
            case Hit::CLIP_CLEAR: clips_.clear_unpinned(); clip_sel_ = 0; return;
            case Hit::NOTIF: for (auto& n : notes_) n.until = 0; return;
            case Hit::CAL_DAY: return;
            default: break;
        }
        if (popup_ != Popup::NONE) close_popups();
        switch (h.kind) {
            case Hit::DOCK: dock_action(h.arg); break;
            case Hit::WIN_TITLE:
                focus_window(h.arg);
                if (!compact()) {
                    if (now_ms_ - last_title_click_ms_ < 400 && last_title_win_ == h.arg) { toggle_maximize(h.arg); break; }
                    last_title_click_ms_ = now_ms_; last_title_win_ = h.arg;
                    drag_win_ = h.arg;
                    drag_dx_ = cursor_x_ - windows_[h.arg].r.x;
                    drag_dy_ = cursor_y_ - windows_[h.arg].r.y;
                }
                break;
            case Hit::WIN_CLOSE: close_window(h.arg); break;
            case Hit::WIN_MIN: minimize_window(h.arg); break;
            case Hit::WIN_MAX: focus_window(h.arg); toggle_maximize(h.arg); break;
            case Hit::WIN_RESIZE:
                focus_window(h.arg);
                resize_win_ = h.arg;
                resize_dx_ = windows_[h.arg].r.right() - cursor_x_;
                resize_dy_ = windows_[h.arg].r.bottom() - cursor_y_;
                break;
            case Hit::WIN_BODY: case Hit::TERM_BODY:
                focus_window(h.arg);
                if (h.kind == Hit::TERM_BODY) vkbd_dismissed_ = false;   // [v2.2 fix] tocar no terminal reexibe o teclado
                if (h.arg == WIN_IDE) ide_.click(cursor_x_, cursor_y_, now_ms_);
                else if (apps_[h.arg]) { capture_app_ = h.arg; apps_[h.arg]->pointer(cursor_x_, cursor_y_, mouse_buttons_, true, false); }
                if (h.arg == WIN_EXPLORER) exp_search_focus_ = false;
                break;
            case Hit::APP: {
                int app = h.arg >> 16;
                if (app >= 0 && app < WIN_COUNT) {
                    focus_window(app);
                    if (apps_[app]) { apps_[app]->click(h.arg & 0xFFFF, cursor_x_, cursor_y_); slider_active_ = h; capture_app_ = app; }
                }
                break;
            }
            case Hit::APP_ICON: {
                bool dbl = last_icon_ == h.arg && now_ms_ - last_icon_ms_ < 450;
                last_icon_ = h.arg; last_icon_ms_ = now_ms_;
                if (dbl) run_and_show(h.arg);
                break;
            }
            case Hit::DESKTOP_BG: last_icon_ = -1; break;
            case Hit::EXP_SIDE: focus_window(WIN_EXPLORER); go_location(h.arg); break;
            case Hit::EXP_ROW: {
                focus_window(WIN_EXPLORER);
                exp_search_focus_ = false;
                bool dbl = (exp_sel_ == h.arg && now_ms_ - last_row_click_ms_ < 450);
                exp_sel_ = h.arg;
                last_row_click_ms_ = now_ms_;
                if (dbl || (fs_->node(h.arg).is_dir && exp_view_ == 0)) open_selected();
                break;
            }
            case Hit::EXP_UP: focus_window(WIN_EXPLORER); explorer_up(); break;
            case Hit::EXP_BACK: focus_window(WIN_EXPLORER); explorer_back(); break;
            case Hit::EXP_FWD: focus_window(WIN_EXPLORER); explorer_forward(); break;
            case Hit::EXP_VIEW: focus_window(WIN_EXPLORER); exp_view_ = h.arg; break;
            case Hit::EXP_SEARCH: focus_window(WIN_EXPLORER); exp_search_focus_ = true; vkbd_dismissed_ = false; break;   // [v2.2 fix]
            case Hit::EXP_SORT:
                focus_window(WIN_EXPLORER);
                if (exp_sort_col_ == h.arg) exp_sort_desc_ = !exp_sort_desc_;
                else { exp_sort_col_ = h.arg; exp_sort_desc_ = (h.arg == 2); }
                break;
            case Hit::EXP_NEW: focus_window(WIN_EXPLORER); explorer_create(false); break;
            case Hit::EXP_MKDIR: focus_window(WIN_EXPLORER); explorer_create(true); break;
            case Hit::EXP_DEL: focus_window(WIN_EXPLORER); explorer_delete(true); break;
            case Hit::EXP_OPEN: focus_window(WIN_EXPLORER); open_selected(); break;
            case Hit::TM_ROW: focus_window(WIN_TASKS); tm_sel_ = h.arg; break;
            case Hit::TM_TAB: focus_window(WIN_TASKS); tm_tab_ = h.arg; break;
            case Hit::TM_SORT:
                focus_window(WIN_TASKS);
                if (tm_sort_col_ == h.arg) tm_sort_desc_ = !tm_sort_desc_;
                else { tm_sort_col_ = h.arg; tm_sort_desc_ = (h.arg == 2); }
                break;
            case Hit::TM_NEW: focus_window(WIN_TASKS); spawn_next(); break;
            case Hit::TM_KILL: focus_window(WIN_TASKS); kill_selected(); break;
            case Hit::TM_PAUSE: focus_window(WIN_TASKS); pause_selected(); break;
            default: break;
        }
    }

    void control_tile(int32_t i) {
        switch (i) {
            case 0: close_popups(); focus_window(WIN_SETTINGS); settings_app_.go_page(3); return;   // rede
            case 1: settings_->theme = settings_->theme == 1 ? 0 : 1; apply_appearance(); return;
            case 2: settings_->transparency = !settings_->transparency; break;
            case 3: settings_->animations = !settings_->animations; break;
            case 4: dnd_ = !dnd_; break;
            case 5: toggle_night_light(); return;
            case 6: cycle_color_filter(); return;
            case 7: zoom_step(zoom_q8_ >= 1024 ? -4 : +1); return;
            case 8: close_popups(); render_scene(*gfx_); take_screenshot(false); return;
            case 10: close_popups(); toggle_recording(); return;
            case 11: begin_area_select(); return;
            case 9: { bool ok = hal::save_settings(*info_, settings_->to_persisted()); toast(ok ? "Configurações salvas na NVRAM" : "NVRAM indisponível", ok ? Tone::OK : Tone::WARN); break; }
            case 12: settings_->show_fps = !settings_->show_fps; break;   // v2.0
            case 13: settings_->dock_magnify = !settings_->dock_magnify; break;   // v2.0
            default: break;
        }
        scene_dirty_ = true;
    }

    void dock_action(int32_t id) {
        if (id < 0 || id >= WIN_COUNT) return;
        Window& w = windows_[id];
        if (w.open && !w.minimized && focused() == id && w.desktop == desk_) minimize_window(id);
        else focus_window(id);
    }

    // ================================================================ estados
    // As trocas de tela vao para a serial: quem le o registro (ou um roteiro de teste) sabe em
    // que tela as teclas vao cair. Uma tecla na abertura so a pula, e na tela de bloqueio so
    // Enter, letras, Tab e Super desbloqueiam; o resto e ignorado.
    void finish_boot() {
        if (screen_ != SystemScreen::BOOT_SPLASH) return;
        boot_progress_ = 100;
        screen_ = SystemScreen::LOCK_SCREEN;
        scene_dirty_ = true;
        hal::serial_write("[GiraOS Elite] Tela: bloqueio\n");
    }
    void unlock() {
        if (screen_ == SystemScreen::DESKTOP) return;
        screen_ = SystemScreen::DESKTOP;
        scene_dirty_ = true;
        notify("Bem-vindo ao " GIRAOS_NOME, "Win/F10: Iniciar · Ctrl+Espaço: busca · F1: atalhos");
        hal::serial_write("[GiraOS Elite] Tela: sessao iniciada\n");
    }
    void lock() {
        screen_ = SystemScreen::LOCK_SCREEN; overlay_ = Overlay::NONE; popup_ = Popup::NONE; drag_win_ = -1; scene_dirty_ = true;
        hal::serial_write("[GiraOS Elite] Tela: bloqueio\n");
    }

    struct Note { char title[48]; char msg[112]; Tone tone; uint64_t until; uint64_t t0; int16_t app; };
    void push_note(const char* title, const char* msg, Tone tone, int app) {
        // Nao perturbe (como Foco no macOS / One UI): nao mostra o aviso, mas guarda no historico.
        bool quiet = dnd_ && tone != Tone::ERR;
        Note tmp{};
        if (!quiet) for (int i = MAX_NOTES - 1; i > 0; --i) notes_[i] = notes_[i - 1];
        Note& n = quiet ? tmp : notes_[0];
        kstd::strcpy_safe(n.title, title ? title : (app >= 0 ? app_info(app).name : "GiraOS"), sizeof(n.title));
        kstd::strcpy_safe(n.msg, msg ? msg : "", sizeof(n.msg));
        n.tone = tone;
        n.t0 = now_ms_;
        n.until = quiet ? 0 : now_ms_ + 3600;
        n.app = static_cast<int16_t>(app);
        for (int i = MAX_HIST - 1; i > 0; --i) hist_[i] = hist_[i - 1];
        hist_[0] = n;
        if (hist_n_ < MAX_HIST) ++hist_n_;
        if (audio::narrator().enabled && !quiet) {   // v1.13: o Narrador le a notificacao
            char m[160] = "Notificação. "; kstd::strcat_safe(m, n.title, sizeof(m)); kstd::strcat_safe(m, ". ", sizeof(m)); kstd::strcat_safe(m, msg ? msg : "", sizeof(m));
            audio::narrator().say(m);
        }
        scene_dirty_ = true;
    }

    void overlay_key(const InputEvent& ev) {
        if (overlay_ == Overlay::ARCHIVE && ev.key == Key::CHAR) {
            uint32_t c = ev.cp | 0x20;
            if (c == 'x') { overlay_ = Overlay::NONE; extract_selected(); return; }
            if (c == 'e') { overlay_ = Overlay::NONE; run_and_show(viewer_node_); return; }
        }
        if (overlay_ == Overlay::VIEWER || overlay_ == Overlay::ARCHIVE) {
            if (ev.key == Key::UP && viewer_scroll_ > 0) { --viewer_scroll_; return; }
            if (ev.key == Key::DOWN) { ++viewer_scroll_; return; }
            if (ev.key == Key::PGUP) { viewer_scroll_ = kstd::max_i32(0, viewer_scroll_ - 8); return; }
            if (ev.key == Key::PGDN) { viewer_scroll_ += 8; return; }
        }
        if (ev.key == Key::ESC || ev.key == Key::ENTER || ev.key == Key::F1 || ev.key == Key::BACKSPACE ||
            (ev.key == Key::CHAR && (ev.cp == ' ' || (ev.cp | 0x20) == 'q'))) overlay_ = Overlay::NONE;
    }

    void handle_shell_action() {
        ShellAction sa = shell_.take_action();
        switch (sa) {
            case ShellAction::LOCK: lock(); break;
            case ShellAction::ROTATE: {
                int q = shell_.action_arg();
                bool ok = rotate_screen(q);
                char m[160];
                kstd::strcpy_safe(m, ok ? "tela girada para " : "rotacao recusada (sem memoria para o quadro girado): ", sizeof(m));
                kstd::strcat_safe(m, devc::rotation_name(q), sizeof(m));
                if (ok) {
                    kstd::strcat_safe(m, "; ", sizeof(m)); kstd::cat_u64(m, gfx_->width(), sizeof(m));
                    kstd::strcat_safe(m, "x", sizeof(m)); kstd::cat_u64(m, gfx_->height(), sizeof(m));
                    kstd::strcat_safe(m, "; categoria: ", sizeof(m)); kstd::strcat_safe(m, devc::name(device_kind()), sizeof(m));
                }
                con_->line(m, ok ? Tone::OK : Tone::ERR);
                hal::serial_write("[GiraOS] "); hal::serial_write(m); hal::serial_write("\n");
                break;
            }
            case ShellAction::STRESS: run_stress_suite(); break;
            case ShellAction::BENCH: run_stress_suite(); overlay_ = Overlay::NONE; break;
            case ShellAction::REBOOT: hal::reboot(*info_); toast("Firmware recusou o reinício", Tone::ERR); break;
            case ShellAction::SHUTDOWN: hal::shutdown(*info_); toast("Firmware recusou o desligamento", Tone::ERR); break;
            case ShellAction::SCREENSHOT: case ShellAction::SCREENSHOT_WINDOW: {
                bool win = sa == ShellAction::SCREENSHOT_WINDOW;
                if (take_screenshot(win)) { con_->line(last_shot_.path, Tone::OK); }
                else con_->line("captura: falhou", Tone::ERR);
                break;
            }
            case ShellAction::SCREENSHOT_AREA: overlay_ = Overlay::NONE; begin_area_select(); con_->line("Arraste para selecionar · Enter: tela inteira · Espaço: janela · Esc: cancela", Tone::NORMAL); break;
            case ShellAction::NARRATOR: set_narrator(shell_.action_arg() != 0); con_->line(narrator_on() ? "Narrador ligado" : "Narrador desligado", Tone::OK); break;
            case ShellAction::RECORD:
                if (!recording() && shell_.action_arg() != 3) set_record_format(shell_.action_arg() == 1 ? srec::GIF : srec::MP4);
                if (!recording() && shell_.action_arg() == 3) {
                    int fw = focused();
                    if (record_window(fw)) con_->line("Gravando a janela em foco (acompanha quando ela é arrastada). 'gravar' de novo para parar.", Tone::OK);
                    else con_->line("gravar janela: nenhuma janela em foco", Tone::ERR);
                    break;
                }
                if (!recording() && shell_.action_arg() == 2) { overlay_ = Overlay::NONE; begin_area_select(true); con_->line("Selecione a área a gravar (Enter: tela inteira · Esc: cancela)", Tone::NORMAL); break; }
                if (recording()) { if (stop_recording(false)) con_->line(last_rec_.path, Tone::OK); else con_->line("gravar: falhou", Tone::ERR); }
                else if (start_recording()) con_->line(rec_fmt_ == srec::MP4 ? "Gravando a tela em MP4 com som (até 5 min). 'gravar' de novo ou Win+Alt+R para parar." : "Gravando a tela em GIF (até 12 s). 'gravar' de novo ou Win+Alt+R para parar.", Tone::OK);
                break;
            case ShellAction::THEME:
                apply_appearance();
                toast("Tema aplicado (use 'salvar' para manter)");
                break;
            case ShellAction::OPEN_EXPLORER: exp_navigate(shell_.cwd()); focus_window(WIN_EXPLORER); break;
            case ShellAction::OPEN_TASKS: focus_window(WIN_TASKS); break;
            case ShellAction::OPEN_IDE: ide_.open_workspace(shell_.action_node()); focus_window(WIN_IDE); break;
            case ShellAction::OPEN_PLAYER: focus_window(WIN_PLAYER); break;
            case ShellAction::OPEN_VIEWER: viewer_node_ = shell_.action_node(); viewer_scroll_ = 0; viewer_md_ = true; overlay_ = Overlay::VIEWER; break;
            case ShellAction::OPEN_URL: focus_window(WIN_BROWSER); browser_app_.navigate(shell_.action_url(), true); break;
            case ShellAction::OPEN_CONNECT: focus_window(WIN_CONNECT); if (media::hub().tv().state() != iptv::TvState::STOPPED) connect_app_.set_tab(ConnectApp::T_TV); break;
            // [INTEGRACAO v2.2] Comandos `veditor`/`video` e `foto`/`photo`:
            // o Shell so marca a acao; abrir a janela e trabalho do desktop.
            case ShellAction::OPEN_VEDITOR:
                if (shell_.action_node() >= 0) veditor_app_.open_node(shell_.action_node());
                focus_window(WIN_VEDITOR);
                break;
            case ShellAction::OPEN_PHOTO:
                if (shell_.action_node() >= 0) photo_editor_app_.open_node(shell_.action_node());
                focus_window(WIN_PHOTO_EDITOR);
                break;
            case ShellAction::OPEN_FILE: open_node(shell_.action_node()); break;
            default: return;
        }
        scene_dirty_ = true;
    }

    void log_stress_to_console() {
        con_->line("== Suite de estresse ==", Tone::ACCENT);
        char l[128];
        kstd::strcpy_safe(l, stress_.mm.ok ? "[OK] memoria: " : "[FALHA] memoria: ", sizeof(l));
        kstd::cat_u64(l, stress_.mm.bytes_tested >> 10, sizeof(l)); kstd::strcat_safe(l, " KiB, escrita ", sizeof(l));
        kstd::cat_u64(l, stress_.mm.write_mbps, sizeof(l)); kstd::strcat_safe(l, " MiB/s, copia ", sizeof(l));
        kstd::cat_u64(l, stress_.mm.copy_mbps, sizeof(l)); kstd::strcat_safe(l, " MiB/s", sizeof(l));
        con_->line(l, stress_.mm.ok ? Tone::OK : Tone::ERR);
        kstd::strcpy_safe(l, stress_.sched.ok ? "[OK] escalonador: " : (stress_.sched.skipped ? "[--] escalonador (tabela cheia): " : "[FALHA] escalonador: "), sizeof(l));
        kstd::cat_u64(l, stress_.sched.ops, sizeof(l)); kstd::strcat_safe(l, " operacoes", sizeof(l));
        con_->line(l, stress_.sched.ok ? Tone::OK : Tone::ERR);
        kstd::strcpy_safe(l, stress_.fs.ok ? "[OK] OmniFS: " : (stress_.fs.skipped ? "[--] OmniFS (cheio): " : "[FALHA] OmniFS: "), sizeof(l));
        kstd::cat_u64(l, stress_.fs.ops, sizeof(l)); kstd::strcat_safe(l, " operacoes", sizeof(l));
        con_->line(l, stress_.fs.ok ? Tone::OK : Tone::ERR);
        kstd::strcpy_safe(l, "[OK] composicao: ", sizeof(l));
        kstd::cat_u64(l, stress_.render_us, sizeof(l)); kstd::strcat_safe(l, " us/quadro, ", sizeof(l));
        kstd::cat_u64(l, stress_.fill_mpix, sizeof(l)); kstd::strcat_safe(l, " Mpix/s, VRAM ", sizeof(l));
        kstd::cat_u64(l, stress_.present_mbps, sizeof(l)); kstd::strcat_safe(l, " MiB/s", sizeof(l));
        con_->line(l, Tone::OK);
    }

    // ================================================================ explorador
    int32_t exp_list(kvec<int>& out) const {
        fs_->children_of(exp_dir_, out);
        if (exp_filter_[0]) {
            size_t k = 0;
            for (size_t i = 0; i < out.size; ++i) if (ci_contains(fs_->node(out[i]).name, exp_filter_)) out[k++] = out[i];
            out.size = k;
        }
        if (exp_sort_col_ != 0 || exp_sort_desc_) {
            auto cmp = [&](int a, int b) -> bool {
                const OmniNode& na = fs_->node(a);
                const OmniNode& nb = fs_->node(b);
                if (na.is_dir != nb.is_dir) return na.is_dir; // pastas sempre primeiro
                int d = 0;
                if (exp_sort_col_ == 1) {
                    const char* ea = na.name; for (const char* p = na.name; *p; ++p) if (*p == '.') ea = p;
                    const char* eb = nb.name; for (const char* p = nb.name; *p; ++p) if (*p == '.') eb = p;
                    d = kstd::strcasecmp(ea, eb);
                    if (d == 0) d = kstd::strcasecmp(na.name, nb.name);
                } else if (exp_sort_col_ == 2) {
                    d = na.size_bytes < nb.size_bytes ? -1 : (na.size_bytes > nb.size_bytes ? 1 : kstd::strcasecmp(na.name, nb.name));
                } else {
                    d = kstd::strcasecmp(na.name, nb.name);
                }
                return exp_sort_desc_ ? (d > 0) : (d < 0);
            };
            for (size_t i = 1; i < out.size; ++i) {
                int v = out[i];
                size_t j = i;
                while (j > 0 && cmp(v, out[j - 1])) { out[j] = out[j - 1]; --j; }
                out[j] = v;
            }
        }
        return static_cast<int32_t>(out.size);
    }

    int32_t exp_sel_pos(const int* list, int32_t n) const {
        for (int32_t i = 0; i < n; ++i) if (list[i] == exp_sel_) return i;
        return -1;
    }

    void explorer_paste() {
        if (!fs_->is_valid(exp_clip_node_) || fs_->node(exp_clip_node_).is_dir) { toast("Nada copiado", Tone::WARN); return; }
        const OmniNode& src = fs_->node(exp_clip_node_);
        char name[64];
        kstd::strcpy_safe(name, src.name, sizeof(name));
        if (fs_->find_child(exp_dir_, name) >= 0) {
            for (uint32_t i = 1; i < 999; ++i) {
                kstd::strcpy_safe(name, "copia_", sizeof(name));
                kstd::cat_u64(name, i, sizeof(name));
                kstd::strcat_safe(name, "_", sizeof(name));
                kstd::strcat_safe(name, src.name, sizeof(name));
                if (fs_->find_child(exp_dir_, name) < 0) break;
            }
        }
        int id = fs_->create_bin(exp_dir_, name, false, src.content, static_cast<size_t>(src.size_bytes));
        if (id < 0) { toast(fs_error_str(static_cast<FsError>(id)), Tone::ERR); return; }
        exp_sel_ = id;
        toast("Arquivo colado", Tone::OK);
        ensure_sel_visible();
    }

    void explorer_key(const InputEvent& ev) {
        if (exp_search_focus_) {
            if (ev.key == Key::CHAR && !(ev.mods & Mod::CTRL)) {
                char enc[5]; int n = kstd::utf8_encode(ev.cp, enc); enc[n] = 0;
                kstd::strcat_safe(exp_filter_, enc, sizeof(exp_filter_));
                exp_scroll_ = 0;
                return;
            }
            if (ev.key == Key::BACKSPACE) { utf8_pop(exp_filter_); return; }
            if (ev.key == Key::ESC) { exp_filter_[0] = 0; exp_search_focus_ = false; return; }
            if (ev.key == Key::ENTER || ev.key == Key::DOWN || ev.key == Key::TAB) exp_search_focus_ = false;
            else return;
        }
        kvec<int>& list = scratch_;
        int32_t n = exp_list(list);
        int32_t pos = exp_sel_pos(list.data, n);
        int32_t cols = exp_view_ == 1 ? kstd::max_i32(1, exp_grid_cols_) : 1;
        int32_t page = kstd::max_i32(1, exp_visible_rows_ - 1) * cols;
        auto select = [&](int32_t p) {
            if (n == 0) { exp_sel_ = -1; return; }
            p = kstd::clamp_i32(p, 0, n - 1);
            exp_sel_ = list[p];
            int32_t row = p / cols;
            if (row < exp_scroll_) exp_scroll_ = row;
            if (row >= exp_scroll_ + exp_visible_rows_) exp_scroll_ = row - exp_visible_rows_ + 1;
        };
        switch (ev.key) {
            case Key::UP: select(pos < 0 ? 0 : pos - cols); return;
            case Key::DOWN: select(pos < 0 ? 0 : pos + cols); return;
            case Key::PGUP: select(pos - page); return;
            case Key::PGDN: select(pos + page); return;
            case Key::HOME: select(0); return;
            case Key::END: select(n - 1); return;
            case Key::ENTER: open_selected(); return;
            case Key::RIGHT: if (exp_view_ == 1) select(pos + 1); else open_selected(); return;
            case Key::LEFT: if (exp_view_ == 1) select(pos - 1); else explorer_up(); return;
            case Key::BACKSPACE: explorer_up(); return;
            case Key::DEL: explorer_delete(false); return;
            case Key::ESC: close_popups(); return;
            case Key::CHAR: {
                uint32_t c = ev.cp | 0x20;
                if (ev.mods & Mod::CTRL) {
                    if (c == 'f') exp_search_focus_ = true;
                    else if (c == 'n') explorer_create(false);
                    else if (c == 'c' && fs_->is_valid(exp_sel_) && !fs_->node(exp_sel_).is_dir) { exp_clip_node_ = exp_sel_; toast("Copiado para a área de arquivos", Tone::OK); }
                    else if (c == 'v') explorer_paste();
                    return;
                }
                if (c == 'n') explorer_create(false);
                else if (c == 'm') explorer_create(true);
                else if (c == 'd') explorer_delete(false);
                else if (c == 'r') rename_selected();
                else if (c == 's') run_stress_suite();
                else if (c == 'v') exp_view_ = 1 - exp_view_;
                else if (ev.cp == '/') exp_search_focus_ = true;
                else if (ev.cp == '?') overlay_ = Overlay::HELP;
                else if (c == 'x' && fs_->is_valid(exp_sel_)) { viewer_node_ = exp_sel_; extract_selected(); }
                else if (c == 'e' && fs_->is_valid(exp_sel_)) run_and_show(exp_sel_);
                else if (c == 'i' && fs_->is_valid(exp_sel_)) { apps::inspect_node(*fs_, exp_sel_, *con_); focus_window(WIN_TERMINAL); }
                else if (c == 'o' && fs_->is_valid(exp_sel_)) do_action(ACT_OPEN_IDE);
                return;
            }
            default: return;
        }
    }

    static constexpr int NLOC = 9;
    static const char* loc_path(int i) {
        static constexpr const char* P[NLOC] = {"/usuarios/admin", "/disco", "/apps", "/usuarios/admin/Documentos", "/", "/sistema", "/dispositivos", "/montado", "/tmp"};
        return P[i % NLOC];
    }
    static const char* loc_name(int i) {
        static constexpr const char* N[NLOC] = {"Início", "Disco de boot", "Aplicativos", "Documentos", "Raiz", "Sistema", "Dispositivos", "Montado", "Temporário"};
        return N[i % NLOC];
    }
    static uint16_t loc_icon(int i) {
        static constexpr uint16_t I[NLOC] = {gfont::ICON_HOME, gfont::ICON_DISK, gfont::ICON_APPS, gfont::ICON_FILE, gfont::ICON_FOLDER,
                                             gfont::ICON_CHIP, gfont::ICON_KEYBOARD, gfont::ICON_ARCHIVE, gfont::ICON_TRASH};
        return I[i % NLOC];
    }

    void exp_navigate(int dir, bool push = true) {
        if (dir < 0 || !fs_->is_valid(dir)) return;
        if (dir == exp_dir_) { exp_sel_ = -1; exp_scroll_ = 0; return; }
        if (push) {
            if (exp_back_n_ == 16) { for (int i = 0; i < 15; ++i) exp_back_[i] = exp_back_[i + 1]; --exp_back_n_; }
            exp_back_[exp_back_n_++] = exp_dir_;
            exp_fwd_n_ = 0;
        }
        exp_dir_ = dir; exp_sel_ = -1; exp_scroll_ = 0; exp_filter_[0] = 0;
    }
    void explorer_back() {
        if (!exp_back_n_) return;
        if (exp_fwd_n_ < 16) exp_fwd_[exp_fwd_n_++] = exp_dir_;
        int d = exp_back_[--exp_back_n_];
        if (fs_->is_valid(d)) exp_navigate(d, false);
    }
    void explorer_forward() {
        if (!exp_fwd_n_) return;
        int d = exp_fwd_[--exp_fwd_n_];
        if (exp_back_n_ < 16) exp_back_[exp_back_n_++] = exp_dir_;
        if (fs_->is_valid(d)) exp_navigate(d, false);
    }

    void go_location(int32_t i) {
        if (i < 0 || i >= NLOC) return;
        int d = fs_->resolve(loc_path(i), OmniFS::ROOT);
        if (d < 0 && i == 3) d = fs_->mkdirs(OmniFS::ROOT, loc_path(i));
        if (d < 0) { toast("Local indisponível", Tone::WARN); return; }
        exp_navigate(d);
    }

    void explorer_up() {
        if (exp_dir_ == OmniFS::ROOT) return;
        int child = exp_dir_;
        exp_navigate(fs_->parent_of(exp_dir_));
        exp_sel_ = child;
    }

    // Abre conforme o tipo reconhecido (bytes magicos + extensao).
    void open_selected() {
        if (!fs_->is_valid(exp_sel_)) return;
        if (fs_->node(exp_sel_).is_dir) { exp_navigate(exp_sel_); return; }
        remember_recent(exp_sel_);
        using K = archive::Kind;
        archive::TypeInfo t = apps::type_of(*fs_, exp_sel_);
        if (images_app_.can_open(*fs_, exp_sel_)) { images_app_.open_node(exp_sel_); focus_window(WIN_IMAGES); return; }
        if (BrowserApp::is_html(fs_->node(exp_sel_).name)) { browser_app_.open_node(exp_sel_); focus_window(WIN_BROWSER); return; }
        {   // videos (MP4/MOV/M4V/GVQ), projetos Revela/Studio e predefinicoes Lume
            const OmniNode& vn = fs_->node(exp_sel_);
            if (archive::ends_with_ci(vn.name, ".gstudio")) {
                focus_window(WIN_STUDIO);
                if (studio_app_.open_node(exp_sel_)) toast("Projeto aberto no Estúdio", Tone::OK);
                return;
            }
            // [INTEGRACAO v2.2] Projeto do Editor de Video (.vedit, texto).
            if (archive::ends_with_ci(vn.name, ".vedit")) {
                focus_window(WIN_VEDITOR);
                if (veditor_app_.open_node(exp_sel_)) toast("Projeto aberto no Editor de Vídeo", Tone::OK);
                else toast("Projeto .vedit inválido", Tone::ERR);
                return;
            }
            if (archive::ends_with_ci(vn.name, ".lumepreset")) {
                focus_window(WIN_LUME);
                lume_app_.open_node(exp_sel_);
                return;
            }
            if ((t.kind != K::M4A && media::sniff_video(reinterpret_cast<const uint8_t*>(vn.content), static_cast<size_t>(vn.size_bytes))) || archive::ends_with_ci(vn.name, ".revela")) {
                focus_window(WIN_REVELA);
                if (revela_app_.open_node(exp_sel_)) toast("Aberto no Revela", Tone::OK);
                return;
            }
        }
        switch (t.kind) {
            case K::WAV: case K::MP3: case K::FLAC: case K::OGG: case K::AAC: case K::M4A:
                if (player_) {
                    size_t before = player_->queue().size;
                    if (player_->enqueue(exp_sel_) > 0 && player_->play_index(static_cast<int>(before))) { focus_window(WIN_PLAYER); toast("Tocando no GiraAudio", Tone::OK); }
                    else toast(player_->last_error() ? player_->last_error() : "Falha ao decodificar o áudio", Tone::ERR);
                }
                return;
            case K::MARKDOWN:
                viewer_node_ = exp_sel_; viewer_scroll_ = 0; viewer_md_ = true; overlay_ = Overlay::VIEWER; return;
            case K::ZIP: case K::TAR: case K::GZIP: case K::TARGZ: case K::RAR:
                viewer_node_ = exp_sel_; viewer_scroll_ = 0; arc_cached_ = -1; overlay_ = Overlay::ARCHIVE; return;
            case K::GAPP: case K::ELF: case K::PE: case K::MACHO: case K::DEX: case K::APK: case K::SRC_SHELL:
                viewer_node_ = exp_sel_; viewer_scroll_ = 0; arc_cached_ = -1; overlay_ = Overlay::ARCHIVE; return;
            case K::SRC_PY: case K::SRC_JS: case K::SRC_C: case K::SRC_CPP: case K::SRC_H: case K::SRC_JAVA: case K::SRC_KOTLIN: case K::SRC_SWIFT: case K::JSON: case K::MANIFEST:
                if (ide_.workspace() != fs_->node(exp_sel_).parent_idx) ide_.open_workspace(fs_->node(exp_sel_).parent_idx);
                ide_.open_file(exp_sel_);
                focus_window(WIN_IDE);
                return;
            case K::DISK_IMAGE: {
                int dir = -1;
                if (apps::mount_node(*fs_, exp_sel_, *con_, &dir)) { exp_navigate(dir); toast("Imagem FAT montada em /montado", Tone::OK); }
                else toast("Imagem FAT inválida", Tone::ERR);
                return;
            }
            case K::TEXT:
                if (notes_app_.open_node(exp_sel_)) { focus_window(WIN_NOTES); return; }
                [[fallthrough]];
            default:
                viewer_node_ = exp_sel_; viewer_scroll_ = 0; viewer_md_ = false; overlay_ = Overlay::VIEWER; return;
        }
    }

    void remember_recent(int node) {
        for (int i = 0; i < recent_n_; ++i) if (recent_[i] == node) { for (int k = i; k > 0; --k) recent_[k] = recent_[k - 1]; recent_[0] = node; return; }
        for (int k = MAX_RECENT - 1; k > 0; --k) recent_[k] = recent_[k - 1];
        recent_[0] = node;
        if (recent_n_ < MAX_RECENT) ++recent_n_;
    }

    void extract_selected() {
        int n = overlay_ == Overlay::ARCHIVE || viewer_node_ >= 0 ? viewer_node_ : exp_sel_;
        if (!fs_->is_valid(n)) n = exp_sel_;
        if (!fs_->is_valid(n)) return;
        if (apps::extract_node(*fs_, n, -1, *con_)) {
            toast("Extraído (detalhes no terminal)", Tone::OK);
            exp_dir_ = fs_->node(n).parent_idx;
        } else toast("Nada extraído", Tone::ERR);
    }

    void run_and_show(int node) {
        if (!fs_->is_valid(node)) return;
        bool ok = apps::run_node(*fs_, node, *con_);
        focus_window(WIN_TERMINAL);
        term_scroll_ = 0;
        toast(ok ? "Execução concluída (saída no terminal)" : "Execução falhou (veja o terminal)", ok ? Tone::OK : Tone::ERR);
    }

    void explorer_create(bool dir) {
        char name[64];
        for (uint32_t i = 1; i < 1000; ++i) {
            kstd::strcpy_safe(name, dir ? "pasta_" : "nota_", sizeof(name));
            kstd::cat_u64(name, i, sizeof(name));
            if (!dir) kstd::strcat_safe(name, ".txt", sizeof(name));
            if (fs_->find_child(exp_dir_, name) < 0) break;
        }
        int r = fs_->create(exp_dir_, name, dir, dir ? "" : "Arquivo criado no OmniFS (" GIRAOS_NOME "). Abra no app Notas para editar.");
        if (r < 0) { toast(fs_error_str(static_cast<FsError>(r)), Tone::ERR); return; }
        exp_sel_ = r;
        char msg[96];
        kstd::strcpy_safe(msg, dir ? "Pasta criada: " : "Arquivo criado: ", sizeof(msg));
        kstd::strcat_safe(msg, name, sizeof(msg));
        toast(msg, Tone::OK);
        ensure_sel_visible();
    }

    // Exclusao com confirmacao (segunda tecla Del em ate 3 s) — evita perdas acidentais.
    void explorer_delete(bool from_click) {
        if (!fs_->is_valid(exp_sel_)) { toast("Nada selecionado", Tone::WARN); return; }
        const OmniNode& n = fs_->node(exp_sel_);
        if (n.system_protected) { toast("Protegido pelo sistema", Tone::ERR); return; }
        if (del_confirm_until_ == 0 || del_confirm_node_ != exp_sel_) {
            del_confirm_node_ = exp_sel_;
            del_confirm_until_ = now_ms_ + 3000;
            toast(from_click ? "Clique em Excluir de novo para confirmar" : "Pressione Del de novo para confirmar", Tone::WARN);
            return;
        }
        del_confirm_until_ = 0;
        kvec<int>& list = scratch_;
        int32_t cnt = exp_list(list);
        int32_t pos = exp_sel_pos(list.data, cnt);
        FsError e = fs_->remove(exp_sel_);
        if (e != FsError::OK) { toast(fs_error_str(e), Tone::ERR); return; }
        toast("Excluído", Tone::OK);
        cnt = exp_list(list);
        exp_sel_ = cnt > 0 ? list[kstd::clamp_i32(pos, 0, cnt - 1)] : -1;
    }

    void rename_selected() {
        if (!fs_->is_valid(exp_sel_)) return;
        // Renomeacao pelo terminal: comando ja preenchido, usuario digita o nome.
        shell_.set_cwd(exp_dir_);
        focus_window(WIN_TERMINAL);
        InputEvent e = make_key(Key::CHAR);
        const char* pre = "mv ";
        for (const char* p = pre; *p; ++p) { e.cp = static_cast<uint8_t>(*p); shell_.handle_key(e); }
        const char* q = fs_->node(exp_sel_).name;
        while (*q) { e.cp = kstd::utf8_next(q); shell_.handle_key(e); }
        e.cp = ' ';
        shell_.handle_key(e);
    }

    void ensure_sel_visible() {
        kvec<int>& list = scratch_;
        int32_t n = exp_list(list);
        int32_t p = exp_sel_pos(list.data, n);
        if (p < 0) return;
        int32_t cols = exp_view_ == 1 ? kstd::max_i32(1, exp_grid_cols_) : 1;
        int32_t row = p / cols;
        if (row < exp_scroll_) exp_scroll_ = row;
        if (row >= exp_scroll_ + exp_visible_rows_) exp_scroll_ = row - exp_visible_rows_ + 1;
    }

    // ================================================================ tarefas
    void tasks_key(const InputEvent& ev) {
        const SovereignTask* t = sched_->tasks();
        auto step = [&](int dir) {
            int32_t i = tm_sel_;
            for (size_t k = 0; k < TaskScheduler::MAX_TASKS; ++k) {
                i += dir;
                if (i < 0 || i >= static_cast<int32_t>(TaskScheduler::MAX_TASKS)) return;
                if (t[i].state != TaskState::UNUSED) { tm_sel_ = i; return; }
            }
        };
        switch (ev.key) {
            case Key::UP: step(-1); return;
            case Key::DOWN: step(+1); return;
            case Key::HOME: tm_sel_ = -1; step(+1); return;
            case Key::END: tm_sel_ = static_cast<int32_t>(TaskScheduler::MAX_TASKS); step(-1); return;
            case Key::DEL: kill_selected(); return;
            case Key::TAB: tm_tab_ = (tm_tab_ + 1) % 3; return;
            case Key::CHAR: {
                uint32_t c = ev.cp | 0x20;
                if (c == 'n') spawn_job(JobType::PRIMES);
                else if (c == 'c') spawn_job(JobType::COLLATZ);
                else if (c == 'h') spawn_job(JobType::HASH);
                else if (c == 'k') kill_selected();
                else if (c == 'p') pause_selected();
                else if (c == 's') run_stress_suite();
                else if (ev.cp >= '1' && ev.cp <= '3') tm_tab_ = static_cast<int32_t>(ev.cp - '1');
                return;
            }
            default: return;
        }
    }

    void spawn_job(JobType j) {
        uint32_t id = sched_->spawn_job(j);
        if (!id) { toast("Tabela de tarefas cheia", Tone::ERR); return; }
        const SovereignTask* t = sched_->tasks();
        for (size_t i = 0; i < TaskScheduler::MAX_TASKS; ++i) if (t[i].cap_id == id && t[i].state != TaskState::UNUSED) tm_sel_ = static_cast<int32_t>(i);
        char msg[48];
        kstd::strcpy_safe(msg, "Tarefa iniciada: CAP ", sizeof(msg));
        kstd::cat_u64(msg, id, sizeof(msg));
        toast(msg, Tone::OK);
    }

    void spawn_next() {
        static constexpr JobType ORDER[3] = {JobType::PRIMES, JobType::COLLATZ, JobType::HASH};
        spawn_job(ORDER[spawn_rot_++ % 3]);
    }

    void kill_selected() {
        const SovereignTask* t = sched_->tasks();
        if (tm_sel_ < 0 || tm_sel_ >= static_cast<int32_t>(TaskScheduler::MAX_TASKS) || t[tm_sel_].state == TaskState::UNUSED) { toast("Selecione uma tarefa", Tone::WARN); return; }
        if (t[tm_sel_].system_critical) { toast("Serviço crítico do núcleo: protegido", Tone::ERR); return; }
        sched_->terminate(t[tm_sel_].cap_id);
        toast("Tarefa encerrada", Tone::OK);
    }

    void pause_selected() {
        const SovereignTask* t = sched_->tasks();
        if (tm_sel_ < 0 || tm_sel_ >= static_cast<int32_t>(TaskScheduler::MAX_TASKS) || t[tm_sel_].state == TaskState::UNUSED) return;
        bool paused = t[tm_sel_].state == TaskState::PAUSED;
        if (!sched_->set_paused(t[tm_sel_].cap_id, !paused)) { toast("Somente workers podem ser pausados", Tone::WARN); return; }
        toast(paused ? "Tarefa retomada" : "Tarefa pausada", Tone::OK);
    }

    // ================================================================ terminal
    void terminal_key(const InputEvent& ev) {
        if (ev.key == Key::PGUP) { term_scroll_ += kstd::max_i32(1, term_rows_ - 2); return; }
        if (ev.key == Key::PGDN) { term_scroll_ = kstd::max_i32(0, term_scroll_ - kstd::max_i32(1, term_rows_ - 2)); return; }
        if (ev.key == Key::ESC) {
            if (shell_.input()[0]) { InputEvent c = make_key(Key::CHAR, Mod::CTRL, 'u'); shell_.handle_key(c); }
            else cycle_focus();
            return;
        }
        if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL) && ev.cp == 'l') term_scroll_ = 0;
        if (shell_.handle_key(ev)) term_scroll_ = 0;
    }

    // ================================================================ teclado virtual (v2.2 fix)
    // Antes desta correcao, ui/vkeyboard.hpp era logica pura sem nenhum
    // uso em producao: o header citava ganchos (on_text_field_focus /
    // note_touch_event) que nao existiam no codigo. Aqui o caminho e
    // real: toque alimenta o gancho, o foco em campo de texto e
    // mapeado, o overlay e desenhado e os toques sobre ele viram teclas.
    // O teclado fisico nao muda: o virtual e adicional.
    //
    // Campo de texto em foco agora (fonte unica de verdade; o
    // FocusHook e sincronizado a partir daqui em vkeyboard_visible()).
    // Mapeamento completo dos campos editaveis do desktop:
    //   terminal (caso principal, o campo mais usado), busca do
    //   Explorador, Spotlight / Iniciar / busca do dock, Notas, IDE e
    //   navegador (barra de endereco ou Localizar). Campos sem ponto
    //   de foco explicito nao existem alem destes: calculadora e
    //   demais apps nao tem entrada de texto (ver RELATORIO-VKEYBOARD-FIX.md).
    bool vk_text_focused() const {
        if (screen_ != SystemScreen::DESKTOP || overlay_ != Overlay::NONE) return false;
        if (popup_ == Popup::SPOTLIGHT || popup_ == Popup::START || popup_ == Popup::DOCK_SEARCH) return true;
        if (exp_search_focus_) return true;
        int f = focused();
        if (f == WIN_TERMINAL || f == WIN_NOTES || f == WIN_IDE) return true;
        if (f == WIN_BROWSER && (browser_app_.address_focused() || browser_app_.find_open())) return true;
        return false;
    }

    // Assinatura do foco de texto atual: quando muda, a tecla Ocultar
    // deixa de valer (o teclado volta a aparecer no novo campo).
    int vk_focus_signature() const {
        int f = focused();
        int sig = f + 1;   // -1 (nenhuma janela) vira 0
        sig = sig * 16 + static_cast<int>(popup_);
        sig = sig * 2 + (exp_search_focus_ ? 1 : 0);
        if (f == WIN_BROWSER) sig = sig * 2 + ((browser_app_.address_focused() || browser_app_.find_open()) ? 1 : 0);
        return sig;
    }

    // Decisao de exibicao: sincroniza o FocusHook com o estado vivo
    // (toque ja visto em devc::state() + foco atual) e aplica
    // Settings.touch_mode (0 automatico, 1 sempre, 2 nunca).
    bool vkeyboard_visible() {
        if (devc::state().touch_seen) vk_focus_.note_touch_event();
        bool focused_text = vk_text_focused();
        vk_focus_.on_text_field_focus(focused_text);
        int sig = vk_focus_signature();
        if (sig != vkbd_sig_) { vkbd_sig_ = sig; vkbd_dismissed_ = false; }
        if (vkbd_dismissed_ || !focused_text) return false;
        return vk_focus_.visible(settings_->touch_mode);
    }

    // Geometria do overlay: largura total, 6 fileiras na parte inferior.
    Rect vkeyboard_rect() const {
        int32_t rh = px(46);
        int32_t gap = px(4);
        int32_t h = rh * vkeyboard::ROW_COUNT + gap * (vkeyboard::ROW_COUNT - 1) + px(12);
        return {0, sh() - h, sw(), h};
    }

    // Retangulo de uma tecla (fileira r, coluna c) dentro de kb; a mesma
    // matematica do desenho (render_vkeyboard) e do hit-test, para o
    // que se ve ser o que se toca.
    bool vkeyboard_key_rect(const Rect& kb, int r, int c, Rect& out) const {
        int n = 0;
        const vkeyboard::KeyDef* keys = vkeyboard::row(vkbd_.layer(), r, n);
        if (r < 0 || r >= vkeyboard::ROW_COUNT || c < 0 || c >= n) return false;
        int32_t margin = px(8), gap = px(4), rh = px(46);
        int32_t units = 0;
        for (int i = 0; i < n; ++i) units += keys[i].width;
        // Avanco por unidade de largura (inclui o gap): a soma das teclas
        // mais os gaps nunca passa da largura util.
        int32_t step = (kb.w - 2 * margin + gap) / (units > 0 ? units : 1);
        int32_t x = kb.x + margin;
        for (int i = 0; i < c; ++i) x += step * keys[i].width;
        int32_t w = step * keys[c].width - gap;
        out = {x, kb.y + px(6) + r * (rh + gap), w, rh};
        return true;
    }

    // Hit-test por fileira/coluna a partir das coordenadas.
    bool vkeyboard_key_at(int32_t x, int32_t y, vkeyboard::KeyDef& out) const {
        Rect kb = vkeyboard_rect();
        if (!kb.contains(x, y)) return false;
        int32_t gap = px(4), rh = px(46);
        int32_t rel = y - (kb.y + px(6));
        if (rel < 0) return false;
        int r = rel / (rh + gap);
        if (r < 0 || r >= vkeyboard::ROW_COUNT) return false;
        if (rel % (rh + gap) >= rh) return false;   // intervalo entre fileiras
        int n = 0;
        const vkeyboard::KeyDef* keys = vkeyboard::row(vkbd_.layer(), r, n);
        for (int c = 0; c < n; ++c) {
            Rect kr;
            if (!vkeyboard_key_rect(kb, r, c, kr)) continue;
            if (kr.contains(x, y)) { out = keys[c]; return true; }
        }
        return false;
    }

    // Entrega a saida de Keyboard::press() ao campo focado: CHAR vira
    // insercao de caractere (cp e, quando houver, cp2); ACTION vira a
    // tecla correspondente (Backspace/Delete/Enter/Tab/setas/Home/End/
    // PgUp/PgDn/Esc); HIDE esconde o teclado ate o foco mudar.
    void vk_deliver_output(const vkeyboard::Output& o) {
        if (o.type == vkeyboard::Output::Type::NONE) return;
        if (o.type == vkeyboard::Output::Type::ACTION && o.action == vkeyboard::Special::HIDE) {
            vkbd_dismissed_ = true;
            scene_dirty_ = true;
            return;
        }
        auto key_for = [](vkeyboard::Special s) -> Key {
            switch (s) {
                case vkeyboard::Special::BACKSPACE: return Key::BACKSPACE;
                case vkeyboard::Special::DELETE_KEY: return Key::DEL;
                case vkeyboard::Special::ENTER: return Key::ENTER;
                case vkeyboard::Special::TAB: return Key::TAB;
                case vkeyboard::Special::ESC: return Key::ESC;
                case vkeyboard::Special::LEFT: return Key::LEFT;
                case vkeyboard::Special::RIGHT: return Key::RIGHT;
                case vkeyboard::Special::UP: return Key::UP;
                case vkeyboard::Special::DOWN: return Key::DOWN;
                case vkeyboard::Special::HOME: return Key::HOME;
                case vkeyboard::Special::END: return Key::END;
                case vkeyboard::Special::PGUP: return Key::PGUP;
                case vkeyboard::Special::PGDN: return Key::PGDN;
                default: return Key::CHAR;
            }
        };
        auto send_key = [&](const InputEvent& ev) {
            if (popup_ == Popup::SPOTLIGHT || popup_ == Popup::START || popup_ == Popup::DOCK_SEARCH) { popup_key(ev); return; }
            if (exp_search_focus_) { explorer_key(ev); return; }
            int f = focused();
            if (f == WIN_TERMINAL) { terminal_key(ev); return; }
            if (f == WIN_IDE) { ide_.handle_key(ev); return; }
            if (f >= 0 && apps_[f]) apps_[f]->key(ev);
        };
        if (o.type == vkeyboard::Output::Type::CHAR) {
            send_key(make_key(Key::CHAR, 0, o.cp));
            if (o.cp2) send_key(make_key(Key::CHAR, 0, o.cp2));
        } else {
            send_key(make_key(key_for(o.action)));
        }
        scene_dirty_ = true;
    }

    // Toque sobre o teclado virtual: vira press(KeyDef). Devolve true
    // quando consumiu o toque (o evento nao chega aos apps).
    bool vk_press_at(int32_t x, int32_t y) {
        if (!vkeyboard_visible()) return false;
        vkeyboard::KeyDef k;
        if (!vkeyboard_key_at(x, y, k)) return false;
        vk_deliver_output(vkbd_.press(k));
        return true;
    }

    // ================================================================ desenho (desktop_render.hpp)
    void render_boot(Compositor& g);
    void render_lock(Compositor& g);
    void render_desktop(Compositor& g);
    void render_vkeyboard(Compositor& g);   // [v2.2 fix] overlay do teclado virtual ABNT2
    void render_menubar(Compositor& g);
    void render_dock(Compositor& g);
    void render_window(Compositor& g, int id, bool focus);
    void render_desktop_icons(Compositor& g);
    void render_explorer(Compositor& g, Rect b, bool focus);
    void render_tasks(Compositor& g, Rect b, bool focus);
    void render_terminal(Compositor& g, Rect b, bool focus, int id);
    void render_notes_toasts(Compositor& g);
    void render_popup(Compositor& g);
    void render_menu(Compositor& g, int32_t x, int32_t y);
    void render_start(Compositor& g);
    void render_spotlight(Compositor& g);
    void render_dock_search(Compositor& g);
    void render_control(Compositor& g);
    void render_clipboard(Compositor& g);
    void render_area_select(Compositor& g);
    void render_calendar_flyout(Compositor& g);
    void render_snap_flyout(Compositor& g);
    void render_alttab(Compositor& g);
    void render_taskview(Compositor& g);
    void render_overlay(Compositor& g);
    Rect overlay_panel(Compositor& g, int32_t w, int32_t h, const char* title, uint16_t icon);
    void render_search_results(Compositor& g, Rect area, const char* q, int32_t sel, int32_t tab = -1);
    void pinwheel(Compositor& g, float cx, float cy, float size, float angle_deg, uint8_t alpha = 255);
    void sunflower(Compositor& g, float cx, float cy, float radius, float p, float spin_deg);
    float anim_t(const Window& w) const {
        if (!w.anim) return 1.0f;
        float t = static_cast<float>(now_ms_ - w.anim_t0) / static_cast<float>(ANIM_MS);
        return t < 0 ? 0 : (t > 1 ? 1 : t);
    }

    static const char* skip_cps(const char* s, int32_t n) {
        while (n-- > 0 && *s) kstd::utf8_next(s);
        return s;
    }

    Color tone_color(Tone t) const {
        switch (t) {
            case Tone::ACCENT: return theme_.dark ? theme_.accent_text : theme_.accent;
            case Tone::OK:     return theme_.green;
            case Tone::WARN:   return theme_.orange;
            case Tone::ERR:    return theme_.red;
            case Tone::DIM:    return theme_.text3;
            default:           return theme_.term_text;
        }
    }

    static Color category_color(const char* cat) {
        if (kstd::streq(cat, "audio")) return rgba(255, 90, 130);
        if (kstd::streq(cat, "compactado")) return rgba(255, 170, 40);
        if (kstd::streq(cat, "executavel") || kstd::streq(cat, "aplicativo")) return rgba(48, 200, 110);
        if (kstd::streq(cat, "codigo")) return rgba(120, 110, 255);
        if (kstd::streq(cat, "disco")) return rgba(255, 80, 160);
        if (kstd::streq(cat, "imagem")) return rgba(40, 190, 220);
        return rgba(120, 150, 200);
    }
    static uint16_t category_icon(const char* cat, bool dir) {
        if (dir) return gfont::ICON_FOLDER;
        if (kstd::streq(cat, "audio")) return gfont::ICON_MUSIC;
        if (kstd::streq(cat, "compactado")) return gfont::ICON_ARCHIVE;
        if (kstd::streq(cat, "executavel") || kstd::streq(cat, "aplicativo")) return gfont::ICON_PACKAGE;
        if (kstd::streq(cat, "codigo")) return gfont::ICON_CODE;
        if (kstd::streq(cat, "disco")) return gfont::ICON_DISK;
        if (kstd::streq(cat, "imagem")) return gfont::ICON_IMAGE;
        return gfont::ICON_FILE;
    }

    // ================================================================ estado
    static constexpr int MAX_MENU = 12;
    static constexpr int MAX_HIST = 8;
    static constexpr int MAX_RECENT = 8;

    const BootInfo* info_     = nullptr;
    MemoryManager*  mm_       = nullptr;
    TaskScheduler*  sched_    = nullptr;
    OmniFS*         fs_       = nullptr;
    Settings*       settings_ = nullptr;
    SystemStats*    stats_    = nullptr;
    Console*        con_      = nullptr;
    Compositor*     gfx_      = nullptr;
    Shell           shell_{};
    audio::Player*  player_ = nullptr;
    ide::Studio     ide_{};
    MusicApp        music_app_{};
    FormaApp        forma_app_{};
    RevelaApp       revela_app_{};
    LumeApp         lume_app_{};
    CameraApp       camera_app_{};
    StudioApp       studio_app_{};
    PlatformApp     platform_app_{};
    UsageApp        usage_app_{};
    InstallerApp    installer_app_{};
    ConnectApp      connect_app_{};
    VideoEditorApp  veditor_app_{};        // [INTEGRACAO v2.2] WIN_VEDITOR = 23
    PhotoEditorApp  photo_editor_app_{};   // [INTEGRACAO v2.2] WIN_PHOTO_EDITOR = 24
    UsageTracker    usage_{};
    Companion       pet_{};
    uint64_t        last_usage_s_ = 0, last_input_ms_ = 0, last_usage_save_ = 0;
    Console         arc_con_{};
    int32_t         arc_cached_ = -1;
    bool            viewer_md_ = false;
    bool            ide_caret_ = false;
    int32_t         last_icon_ = -1;
    uint64_t        last_icon_ms_ = 0;

    // apps nativos
    SettingsApp settings_app_{};
    CalcApp     calc_app_{};
    NotesApp    notes_app_{};
    CalendarApp calendar_app_{};
    PaintApp    paint_app_{};
    ImagesApp   images_app_{};
    BrowserApp  browser_app_{};
    GameApp     game_app_{};
    AboutApp    about_app_{};
    App*        apps_[WIN_COUNT] = {};

    Theme   theme_{};
    Ui      ui_{};
    int32_t ui_pct_ = 100;

    SystemScreen screen_ = SystemScreen::BOOT_SPLASH;
    Overlay      overlay_ = Overlay::NONE;
    Popup        popup_ = Popup::NONE;
    uint64_t     popup_t0_ = 0;
    Window       windows_[WIN_COUNT]{};
    uint8_t      order_[WIN_COUNT]{};
    int32_t      desk_ = 0, desk_count_ = 2;

    HotRect hot_[MAX_HOT]{};
    int32_t hot_count_ = 0;
    HitId   hover_{};
    HitId   press_hit_{};
    HitId   slider_active_{};

    int32_t cursor_x_ = 0, cursor_y_ = 0, last_cursor_y_ = 0;
    CursorKind cursor_kind_ = CursorKind::ARROW;
    bool    mouse_seen_ = false;
    uint8_t mouse_buttons_ = 0;
    int32_t drag_win_ = -1, drag_dx_ = 0, drag_dy_ = 0;
    int32_t resize_win_ = -1, resize_dx_ = 0, resize_dy_ = 0;
    int32_t snap_preview_ = -1;
    int32_t snap_hover_win_ = -1, snap_win_ = -1;
    uint64_t snap_hover_t0_ = 0;
    int32_t capture_app_ = -1;
    Rect    dock_zone_{0, 0, 0, 0};
    bool    dock_was_magnified_ = false;

    bool     scene_dirty_ = true;
    bool     cursor_moved_ = false;
    bool     caret_phase_ = false;
    uint32_t con_version_ = 0;
    uint64_t now_ms_ = 0;
    int32_t  boot_progress_ = 0;
    uint64_t boot_start_ms_ = 0;
    bool     last_touch_ = false;
    // [v2.2 fix] Teclado virtual ABNT2 (ui/vkeyboard.hpp): antes so
    // existia a logica; nenhum codigo de producao a usava. O desktop
    // mantem o teclado + o gancho de foco e desenha o overlay.
    vkeyboard::Keyboard vkbd_{};
    vkeyboard::FocusHook vk_focus_{};
    Rect vkbd_rect_{0, 0, 0, 0};   // geometria do ultimo overlay desenhado
    bool vkbd_drawn_ = false;      // o ultimo quadro desenhou o teclado
    bool vkbd_dismissed_ = false;  // tecla Ocultar: some ate o foco mudar
    int  vkbd_sig_ = -1;           // assinatura do foco de texto atual
    static constexpr uint64_t BOOT_SPLASH_MS = 2200;
    bool     dnd_ = false;
    // v1.11
    ClipHistory clips_{};
    int32_t  clip_sel_ = 0;
    int32_t  zoom_q8_ = 256;
    uint8_t  night_last_ = 50, filter_last_ = 1;
    uint64_t flash_until_ = 0;
    scap::Result last_shot_{};
    // v1.12
    static constexpr int32_t CC_TILES = 14;   // v2.1: 12 da v1.13 + Mostrar FPS e Ampliar dock (v2.0)
    struct AreaSel { bool on = false, drag = false; int32_t ax = 0, ay = 0, bx = 0, by = 0; };
    AreaSel  sel_{};
    srec::Recorder rec_{};
    scap::Result last_rec_{};
    size_t last_rec_bytes_ = 0;
    srec::Format rec_fmt_ = srec::MP4;
    int rec_follow_ = -1;   // v1.13: janela acompanhada pela gravacao (-1 = area fixa)
    bool sel_rec_ = false;
    // v1.13: foco por teclado e Narrador
    HitId kf_{};
    int kf_win_ = -1, kf_count_ = 0, kf_index_ = -1, kf_activations_ = 0;
    bool kf_on_ = false;
    char kf_desc_[96] = "";
    int nar_win_ = -2, nar_alttab_ = -1, nar_cc_ = -1;
    Popup nar_popup_ = Popup::NONE;
    uint64_t rec_sec_ = 0, night_tick_s_ = 0;
    int8_t   night_override_ = -1;
    bool     night_in_ = false;
    uint8_t  night_eff_ = 0;
    int32_t  cc_focus_ = -1;
    uint8_t  night_mode_seen_ = 0;

    // menus
    MenuItem menu_items_[MAX_MENU]{};
    int32_t  menu_n_ = 0, menu_sel_ = -1, menu_open_ = -1;
    int32_t  ctx_x_ = 0, ctx_y_ = 0;

    // busca
    char    spot_q_[96]{};
    int32_t spot_sel_ = 0;
    char    start_q_[96]{};
    int32_t start_sel_ = 0;
    bool    start_all_ = false;
    char    dock_q_[96]{};
    int32_t dock_sel_ = 0;
    int32_t dock_tab_ = 0;       // 0 Tudo, 1 Apps, 2 Arquivos, 3 Acoes, 4 Web

    // alt+tab
    uint8_t  alttab_ids_[WIN_COUNT]{};
    int32_t  alttab_n_ = 0, alttab_sel_ = 0;
    uint64_t alttab_t0_ = 0;

    // notificacoes
    Note    notes_[MAX_NOTES]{};
    Note    hist_[MAX_HIST]{};
    int32_t hist_n_ = 0;
    int     recent_[MAX_RECENT] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int32_t recent_n_ = 0;

    // explorador
    int32_t exp_dir_ = 0, exp_sel_ = -1, exp_scroll_ = 0, exp_visible_rows_ = 8, exp_view_ = 0, exp_grid_cols_ = 1;
    int32_t exp_sort_col_ = 0;   // 0 Nome, 1 Tipo, 2 Tamanho
    bool    exp_sort_desc_ = false;
    int32_t exp_clip_node_ = -1;
    int     exp_back_[16]{}, exp_fwd_[16]{};
    int32_t exp_back_n_ = 0, exp_fwd_n_ = 0;
    char    exp_filter_[64]{};
    bool    exp_search_focus_ = false;
    uint64_t last_row_click_ms_ = 0, last_title_click_ms_ = 0;
    int32_t  last_title_win_ = -1;
    int32_t  del_confirm_node_ = -1;
    uint64_t del_confirm_until_ = 0;

    // monitor e energia
    int32_t tm_sel_ = -1, tm_scroll_ = 0, tm_tab_ = 0;
    int32_t tm_sort_col_ = 0;    // 0 CAP, 1 Nome, 2 CPU%
    bool    tm_sort_desc_ = false;
    int32_t last_clock_min_ = -1, last_power_sig_ = -1;
    uint32_t spawn_rot_ = 0;
    uint8_t  mem_history_[60]{};
    int32_t term_scroll_ = 0, term_rows_ = 10;

    int32_t viewer_node_ = -1, viewer_scroll_ = 0;

    StressReport stress_{};
    mutable kvec<int> scratch_{};
};

#include "desktop_render.hpp"

