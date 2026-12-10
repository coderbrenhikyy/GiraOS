#pragma once
#include "line_edit.hpp"
#include "../kernel/crypto/pbkdf2.hpp"
#include "../kernel/crypto/random.hpp"
#include "app_base.hpp"
#include "shell.hpp"
#include "ide.hpp"
#include "markdown.hpp"
#include "net_pages.hpp"                 // v4.6: telas de Wi-Fi/Bluetooth em tela cheia
#include "../arch/hal.hpp"
#include "../arch/bt_native.hpp"   // v4.7: Bluetooth nativo do AR3012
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
#include "apps/app_clima.hpp"            // v2.6: WIN_CLIMA..WIN_ANCORAGEM = 25..30
#include "apps/app_contatos.hpp"
#include "apps/app_telefone.hpp"
#include "apps/app_mensagens.hpp"
#include "apps/app_claude.hpp"   // v4.8 Assistente (IA)
#include "apps/app_lanterna.hpp"
#include "apps/app_ancoragem.hpp"

// Ambiente de desktop do GiraOS Elite v4.1 (identidade visual autoral).
// Barra superior limpa (status, relogio, Central de Controle, notificacoes),
// dock flutuante com botao Iniciar e pesquisa, Central de Controle de notebook,
// Snap Layouts, areas de trabalho virtuais, Visao de Tarefas e transparencia.
// UI em modo imediato: cada controle desenhado registra seu retangulo
// "quente"; o mesmo registro serve para hover e clique.

#include "screenshot.hpp"
#include "clip_history.hpp"
#include "night_schedule.hpp"
#include "screen_rec.hpp"
#include "geo.hpp"
#include "diag_report.hpp"
#include "../net/giralink/ui_bridge.hpp"  // v4.5 L1: pilula do GiraLink no Goose
#include "design_tokens_v24.hpp"
#include "oobe_v41.hpp"
#include "boot_splash_v41.hpp"
#include "system_sounds_v41.hpp"
#include "notifications_v41.hpp"
#include "../net/wifi_qca95xx_pcie.hpp"
#include "../net/wifi_saved.hpp"  // cofre de redes salvas (membro wifi_vault_)
#include "app_wifi.hpp"  // appwifi::signal_bars (limiares do icone = da lista)
#include "a11y.hpp"     // v4.5: arvore de acessibilidade (Narrador)

// [WIFI-BT 2026-12-08] Estado do icone de Wi-Fi da barra de menus,
// calculado do estado REAL do driver QCA9565 (nunca inventado):
//   - sem adaptador / radio desligado: icone apagado (alpha 115), sem barras;
//   - radio ligado, sem conexao: alpha 180, sem barras (o sinal so existe
//     para a rede conectada — mostrar barras de outra rede seria falso);
//   - conectado: alpha 235 e barras 0..4 do RSSI da rede ativa.
// As barras usam os mesmos limiares da lista de redes (ver
// appwifi::signal_bars). O desenho esta em desktop_render.hpp: o
// call site e `status_icon(gfont::ICON_WIFI, Hit::STATUS_NET, ...)` em
// render_menubar() (terceiro argumento =
// `wifi_menu_icon::compute_from_driver(wifi_qca95xx::qca9565()).connected`)
// e a opacidade da tela de bloqueio e `.alpha`; o texto de ajuda vem
// de `.hint`.
namespace wifi_menu_icon {
struct State {
    uint8_t alpha = 115;  // opacidade do icone (115 apagado, 180 radio on, 235 conectado)
    uint8_t bars = 0;     // 0..4, so faz sentido conectado
    bool connected = false;
    bool radio_on = false;
    bool present = false;
    char hint[48]{};      // texto de ajuda ("Wi-Fi: <ssid>", "Wi-Fi desligado", ...)
};

// Sobrecarga de valores puros (testavel no host sem o driver).
inline State compute(bool present, bool radio_on, bool connected, int8_t rssi_dbm, const char* ssid) {
    State s{};
    s.present = present;
    s.radio_on = radio_on;
    s.connected = connected;
    if (!present) {
        kstd::strcpy_safe(s.hint, "Sem Wi-Fi", sizeof(s.hint));
        return s;
    }
    if (!radio_on) {
        kstd::strcpy_safe(s.hint, "Wi-Fi desligado", sizeof(s.hint));
        return s;
    }
    if (!connected) {
        s.alpha = 180;
        kstd::strcpy_safe(s.hint, "Wi-Fi ligado — sem conexão", sizeof(s.hint));
        return s;
    }
    s.alpha = 235;
    s.bars = appwifi::signal_bars(rssi_dbm);
    kstd::strcpy_safe(s.hint, "Wi-Fi: ", sizeof(s.hint));
    if (ssid && ssid[0]) kstd::strcat_safe(s.hint, ssid, sizeof(s.hint));
    else kstd::strcat_safe(s.hint, "conectado", sizeof(s.hint));
    return s;
}

// Le o estado real do driver QCA9565 (singleton). O RSSI e o da rede
// ativa na varredura; sem ela, -90 (0 barras) — nunca inventado.
inline State compute_from_driver(const wifi_qca95xx::Qca95xxPcieDriver& d) {
    const bool present = d.initialized() && d.hardware_detected();
    const bool radio_on = present && d.radio_enabled();
    const bool connected = radio_on && d.connected();
    int8_t rssi = -90;
    if (connected) {
        for (size_t i = 0; i < d.scan_count(); ++i) {
            if (kstd::streq(d.scan_list()[i].ssid, d.active_ssid())) {
                rssi = d.scan_list()[i].rssi_dbm;
                break;
            }
        }
    }
    return compute(present, radio_on, connected, rssi, d.active_ssid());
}
} // namespace wifi_menu_icon

enum class SystemScreen : uint8_t { BOOT_SPLASH = 0, LOCK_SCREEN = 1, DESKTOP = 2 };
// v4.6: WIFI_PAGE / BT_PAGE = telas dedicadas em tela cheia (ui/net_pages.hpp)
enum class Overlay : uint8_t { NONE, HELP, STRESS, VIEWER, ARCHIVE, WIFI_PAGE, BT_PAGE };
enum class Popup : uint8_t { NONE, START, SPOTLIGHT, DOCK_SEARCH, CONTROL, CALENDAR, LOGO_MENU, APP_MENU, CONTEXT, POWER, SNAP, ALTTAB, TASKVIEW, CLIPBOARD, WIFI_FLYOUT, BT_FLYOUT };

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
inline constexpr uint8_t WIN_ORDER[WIN_COUNT] = {WIN_CLAUDE, WIN_ANCORAGEM, WIN_LANTERNA, WIN_MENSAGENS, WIN_TELEFONE, WIN_CONTATOS, WIN_CLIMA, WIN_CONNECT, WIN_INSTALLER, WIN_USAGE, WIN_PLATFORM, WIN_STUDIO, WIN_CAMERA, WIN_LUME, WIN_PHOTO_EDITOR, WIN_VEDITOR, WIN_REVELA, WIN_FORMA, WIN_ABOUT, WIN_GAME, WIN_BROWSER, WIN_IMAGES, WIN_PAINT, WIN_CALENDAR,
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
              Settings& settings, SystemStats& stats, Console& con, Compositor& gfx, audio::Player* player = nullptr);

    // ---------------------------------------------------------------- entrada
    void handle_input(const InputEvent& ev);

    // ------------------------------------------------------------ temporizacao
    void tick(uint64_t now_ms);
    void on_second();
    bool wants_frame() const { return scene_dirty_ || cursor_moved_; }
    void frame(Compositor& gfx);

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
    VideoEditorApp& veditor() { return veditor_app_; }
    double last_app_open_ms() const { return last_app_open_ms_; }
    uint32_t ram_wipes_on_lock() const { return ram_wipes_on_lock_; }        // [INTEGRACAO v2.2]
    PhotoEditorApp& photo_editor() { return photo_editor_app_; }  // [INTEGRACAO v2.2]
    ClimaApp& clima() { return clima_app_; }
    ContatosApp& contatos() { return contatos_app_; }
    TelefoneApp& telefone() { return telefone_app_; }
    MensagensApp& mensagens() { return mensagens_app_; }
    LanternaApp& lanterna() { return lanterna_app_; }
    AncoragemApp& ancoragem() { return ancoragem_app_; }
    CameraApp& camera() { return camera_app_; }
    StudioApp& music_studio() { return studio_app_; }
    PlatformApp& platform() { return platform_app_; }
    UsageApp& usage_app() { return usage_app_; }
    InstallerAppV21& installer_app() { return installer_app_; }
    ConnectApp& connect_app() { return connect_app_; }
    UsageTracker& usage() { return usage_; }
    Companion& pet() { return pet_; }
    void toggle_pet();
    bool pm_boot_done_ = false;
    bool chg_boot_done_ = false;
    uint64_t chg_tick_ms_ = 0;
    bool installer_auto_done_ = false;
    uint64_t pm_guard_ms_ = 0;
    uint64_t pm_auto_retry_ms_ = 0;      // P2-10: reavaliacao periodica do auto-BD-PROCHOT
    uint64_t pm_restore_watch_ms_ = 0;   // P1-4: instante da ultima restauracao (vigia confirmacao por nucleo)
    diag::WriteResult write_diag(const char* reason);
    int32_t usage_today() const;
    void save_usage();
    void save_clips() { kbuf b; clips_.serialize(b); write_disk_file("/disco/uso", "area_transferencia.dat", b); b.release(); clips_.dirty = false; }
    void save_pet() { kbuf b; pet_.serialize(b); write_disk_file("/disco/uso", "companheiro.txt", b); b.release(); }
    bool write_disk_file(const char* dir, const char* name, const kbuf& b);
    void load_wellbeing();
    void focus_for_test(int id) { focus_window(id); }
    void clear_toasts() { for (int i = 0; i < MAX_NOTES; ++i) notes_[i].until = 0; scene_dirty_ = true; }
    void open_node(int node) { exp_sel_ = node; exp_dir_ = fs_->is_valid(node) ? fs_->node(node).parent_idx : exp_dir_; open_selected(); }
    int viewer_node() const { return viewer_node_; }
    bool viewer_markdown() const { return viewer_md_; }
    void click_at(int32_t x, int32_t y) { click(hit_test(x, y)); }
    void render_for_test() { render_scene(*gfx_); }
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
    void run_stress_suite();
    void render_scene(Compositor& gfx);

    // ---------------------------------------------------------------- DeskServices
    void notify(const char* title, const char* msg, Tone tone = Tone::NORMAL) override { push_note(title, msg, tone, -1); }
    void open_app(int id) override { if (id >= 0 && id < WIN_COUNT) focus_window(id); }
    void open_file(int node) override { open_node(node); }
    void request_redraw() override { scene_dirty_ = true; }
    int  screen_rotation() const override { return gfx_->rotation(); }
    bool rotate_screen(int q) override;
    // v4.6: abre a tela dedicada de Wi-Fi (0) ou Bluetooth (1) em tela cheia
    void open_net_page(int which) override;
    void open_url(const char* url) override;                 // v4.8
    bool run_shell(const char* line, kbuf& out) override;    // v4.8
    bool shell_is_alias(const char* name) override { return shell_.is_alias(name); }
    devc::Kind device_kind() const;
    void apply_appearance() override;

    // ---------------------------------------------------------- v1.11: tela e acessibilidade
    void toggle_night_light();
    void set_night_strength(uint8_t v);
    void set_color_filter(uint8_t f);
    void toggle_color_filter();
    void cycle_color_filter() { set_color_filter(static_cast<uint8_t>((settings_->color_filter + 1) % dfx::FILTER_COUNT)); }
    // Lupa: 1x -> 1,5x -> 2x -> 3x -> 4x (Win + / Win -; Win+Esc desliga).
    static constexpr int32_t ZOOM_STEPS[5] = {256, 384, 512, 768, 1024};
    void set_zoom_level(int32_t q8);
    void zoom_step(int dir);
    int32_t zoom_level() const { return zoom_q8_; }
    // ------------------------------------------------------------ v1.12: luz noturna agendada
    wallclock::DateTime local_now() const { return Shell::now_local(*info_, *settings_, stats_->uptime_sec); }
    uint8_t night_effective() const { return nsched::effective(*settings_, local_now(), night_override_); }
    void apply_display_fx();
    void night_schedule_tick();
    void set_night_mode(uint8_t m);
    uint8_t night_now() const { return night_eff_; }
    int8_t night_override() const { return night_override_; }

    // ------------------------------------------------------------ v1.12: captura por selecao de area
    void begin_area_select(bool for_recording = false);
    bool area_selecting() const { return sel_.on; }
    Rect area_rect() const;
    int window_at(int32_t x, int32_t y) const;
    void area_key(const InputEvent& ev);
    void area_mouse(bool left, bool pressed, bool released);
    void finish_area();

    // ------------------------------------------------------------ v1.13: Narrador (leitor de tela com voz)
    bool narrator_on() const { return audio::narrator().enabled; }
    void toggle_narrator() { set_narrator(!audio::narrator().enabled); }
    void set_narrator(bool on);
    // v4.5 a11y: cada fala tambem sai na serial ("[narrador] ...") — prova o leitor de tela no QEMU
    void narrate(const char* text) {
        if (!audio::narrator().enabled || !text) return;
        audio::narrator().say(text);
        hal::serial_write("[narrador] "); hal::serial_write(text); hal::serial_write("\n");
    }
    void describe_hot(const HotRect& h, char* out, size_t n) const;
    // ------------------------------------------------------------ v1.13: foco por teclado em todos os apps
    // v4.5 a11y: escopo de foco = janela em foco, ou KF_POPUP quando o painel Wi-Fi/Bluetooth esta aberto
    static constexpr int KF_POPUP = WIN_COUNT;
    // v4.6: escopo de foco das telas de Wi-Fi/Bluetooth em tela cheia (uma por vez)
    static constexpr int KF_PAGE = WIN_COUNT + 1;
    int kf_scope() const;
    bool kf_member(int scope, const HotRect& h) const;
    int kf_collect(int win, int32_t* idx, int max) const;
    bool kf_move(int dir);
    bool kf_activate();
    Rect kf_rect() const;
    bool kf_active() const { return kf_on_ && kf_win_ == kf_scope(); }
    HitId kf_target() const { return kf_; }
    int kf_count() const { return kf_count_; }
    int kf_target_win() const { return kf_win_; }
    int kf_index() const { return kf_index_; }
    int kf_activations() const { return kf_activations_; }
    const char* kf_description() const { return kf_desc_; }
    int32_t hot_used() const { return hot_count_; }
    static constexpr int32_t hot_capacity() { return MAX_HOT; }
    int focusable_count(int win) const { static int32_t idx[MAX_HOT]; return kf_collect(win, idx, MAX_HOT); }
    const HotRect* hot_list() const { return hot_; }
    // v4.5 a11y: arvore de acessibilidade (ui/a11y.hpp), refeita a partir do ultimo quadro
    const a11y::Tree& a11y_tree() const;
    int a11y_focus_node() const;          // no da arvore com o foco do teclado (-1 = nenhum)
    const char* last_spoken() const { return audio::narrator().last; }
    int32_t clipped_labels() const { return ui_.clipped_labels; }
    const char* last_clipped_label() const { return ui_.last_clipped; }
    int32_t ui_pct() const { return ui_.pct; }
    // v4.5: layout medido do ultimo aviso (toast) desenhado: o texto inteiro cabe no retangulo?
    struct ToastFit { bool valid = false; bool fits = false; Rect r{0, 0, 0, 0}; int32_t lines = 0, need_h = 0, title_w = 0, title_avail = 0; };
    const ToastFit& toast_fit() const { return toast_fit_; }
    // v4.5: movimento reduzido — progresso de animacao e 1 quando "Animacoes" esta desligado
    float motion_t(uint64_t t0, uint32_t ms) const;
    void narrator_tick();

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
    bool record_window(int id);
    int recording_follows() const { return rec_.active() ? rec_follow_ : -1; }
    bool start_recording(Rect area);
    bool stop_recording(bool auto_stop);
    static int count_gif_frames(const kbuf& b);
    bool take_screenshot(bool window_only);
    bool take_screenshot_rect(Rect r, const char* title);
    const scap::Result& last_screenshot() const { return last_shot_; }
    ClipHistory& clip_history() { return clips_; }
    void clip_activate(int i);

    // Toast legado (mensagem curta).
    void toast(const char* msg, Tone tone = Tone::NORMAL) { push_note(nullptr, msg, tone, focused()); }
    HitId hit_at(int32_t x, int32_t y) const { return hit_test(x, y); }   // v4.5 a11y: auditoria (testes)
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
    void update_scale();
public:
    int max_ui_scale() const override;   // v4.5 a11y
private:
    Rect work_area() const;

    // ================================================================ hit test
    HitId hit_test(int32_t x, int32_t y) const;
    bool hovered(Hit k, int32_t arg = 0) const { return hover_.kind == k && hover_.arg == arg; }

    // ================================================================ janelas
    static const char* display_app_name(int id) { return id == WIN_SETTINGS ? "Configurações" : app_info(id).name; }
    static const char* window_title(int id) { return app_info(id).title; }
    void layout_windows();
    bool visible(int id) const;
    int focused() const;
    void raise(int id);
    void focus_window(int id);
    void close_window(int id);
    void minimize_window(int id);
    void cycle_focus();
    void toggle_maximize(int id);
    Rect snap_rect(int zone) const;
    void snap_window(int id, int zone);
    void snap_focused(int zone);
    void switch_desktop(int d);
    void add_desktop();
    void show_desktop();

    // ================================================================ popups
    void open_popup(Popup p);
    void toggle_popup(Popup p) { if (popup_ == p) close_popups(); else open_popup(p); }
    void close_popups();
    void alttab_step();
    void commit_alttab();
    bool popup_key(const InputEvent& ev);
    static void utf8_pop(char* s);

    // ================================================================ busca universal
    struct SearchHit { uint8_t kind; int32_t id; char label[72]; char detail[72]; };  // kind: 0 app, 1 arquivo, 2 calculo, 3 acao, 4 web
    static uint8_t fold(uint8_t c) { return (c >= 'A' && c <= 'Z') ? static_cast<uint8_t>(c + 32) : c; }
    static bool ci_starts(const char* hay, const char* needle);
    static bool ci_contains(const char* hay, const char* needle);
    static bool ci_fuzzy(const char* hay, const char* needle);
    int32_t search(const char* q, SearchHit* out, int32_t cap);
    int32_t search_filtered(const char* q, int32_t tab, SearchHit* out, int32_t cap);
    void activate_hit(const SearchHit& h, const char* qq);
    void activate_search(const char* q, int32_t sel);
    void activate_dock_search(const char* q, int32_t tab, int32_t sel);

    // ================================================================ menus
    void add_menu(const char* l, uint16_t ic, int32_t a, const char* hint = nullptr, bool sep = false);
    void build_app_menu(int which);
    void build_logo_menu();
    void build_power_menu();
    void open_context_menu(bool on_file);
    void do_action(int32_t a);

    // ================================================================ mouse
    void handle_mouse(const InputEvent& ev);
    void wheel(int32_t d);
    void right_click(HitId h);
    void slider_drag(HitId h);
    void click(HitId h);
    void control_tile(int32_t i);
    void dock_action(int32_t id);

    // ================================================================ estados
    void finish_boot();
    void unlock();
    // ---- v2.6: senha da conta criada pelo instalador (PBKDF2-HMAC-SHA256 no giraos.cfg).
    // Sem senha gravada (live/pendrive) a tela de bloqueio continua abrindo com Enter.
    LineEdit<64> lock_pw_{};
    uint32_t     lock_fails_ = 0;
    uint64_t     lock_block_until_ = 0, lock_shake_t0_ = 0;
    char         lock_msg_[64] = "";
    bool lock_needs_password() const { return info_ && info_->cfg_pw[0]; }
    static void make_initials(const char* name, char out[4]);
    void apply_installed_account(const BootInfo& info);
    void try_password();
    void lock_key(const InputEvent& ev);
    void lock();
    struct Note { char title[48]; char msg[112]; Tone tone; uint64_t until; uint64_t t0; int16_t app; };
    void push_note(const char* title, const char* msg, Tone tone, int app);
    void overlay_key(const InputEvent& ev);
    void handle_shell_action();
    void log_stress_to_console();

    // ================================================================ explorador
    int32_t exp_list(kvec<int>& out) const;
    int32_t exp_sel_pos(const int* list, int32_t n) const;
    void explorer_paste();
    void explorer_key(const InputEvent& ev);
    static constexpr int NLOC = 9;
    static const char* loc_path(int i);
    static const char* loc_name(int i);
    static uint16_t loc_icon(int i);
    void exp_navigate(int dir, bool push = true);
    void explorer_back();
    void explorer_forward();
    void go_location(int32_t i);
    void explorer_up();
    void open_selected();
    void remember_recent(int node);
    void extract_selected();
    void run_and_show(int node);
    void explorer_create(bool dir);
    void explorer_delete(bool from_click);
    void rename_selected();
    void ensure_sel_visible();

    // ================================================================ tarefas
    void tasks_key(const InputEvent& ev);
    void spawn_job(JobType j);
    void spawn_next();
    void kill_selected();
    void pause_selected();

    // ================================================================ terminal
    void terminal_key(const InputEvent& ev);

    // ================================================================ desenho (desktop_render.hpp)
    void render_boot(Compositor& g);
    void render_lock(Compositor& g);
    void render_desktop(Compositor& g);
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
    void render_wifi_flyout(Compositor& g);
    void render_bt_flyout(Compositor& g);
    // v4.6 telas em tela cheia: desenho, teclado (Tab/setas/Enter/Esc) e rolagem
    void render_net_page(Compositor& g);
    void page_key(const InputEvent& ev);
    bool page_move(int dir);
    void close_net_page();
    void page_scroll_by(int32_t dy);
    netpg::PageLayout net_layout_{};   // layout da ultima pintura (alvos de foco, area rolavel)
    int32_t net_scroll_ = 0;           // rolagem da pagina atual
    bool wifi_pass_auto_ = true;       // "Conectar automaticamente" do dialogo de senha
    bool wifi_keep_auto_off_ = false;  // a conexao em curso foi pedida com auto-conectar desligado
    bool wifi_pass_open_ = false;
    char wifi_pass_ssid_[33]{};
    char wifi_pass_buf_[65]{};
    char wifi_flyout_msg_[80]{};
    // v4.5 Wi-Fi como no Windows/macOS: conexao NAO bloqueante (connect_start + poll no tick),
    // varredura periodica, reconexao automatica a redes conhecidas visiveis, "Desconectar"
    // (que suspende a reconexao automatica daquela rede ate o usuario conectar de novo).
    bool wifi_pending_ = false;            // conexao em andamento (iniciada pela UI ou automatica)
    bool wifi_pending_auto_ = false;
    bool wifi_pass_show_ = false;          // "mostrar senha" no dialogo
    bool wifi_hidden_mode_ = false;        // dialogo "Outra rede (oculta)": wifi_pass_ssid_ e digitado pelo usuario
    bool wifi_hidden_pass_focus_ = false;  // no modo oculto: false = digitando o nome, true = digitando a senha
    char wifi_pending_ssid_[33]{};
    bool wifi_pending_hidden_ = false;     // a conexao em andamento veio de "Outra rede (oculta)"
    void wipe_wifi_pass() { volatile char* p = wifi_pass_buf_; for (size_t i = 0; i < sizeof(wifi_pass_buf_); ++i) p[i] = 0; wifi_hidden_mode_ = false; }
    char wifi_user_disc_[33]{};            // rede que o usuario desconectou (nao reconectar sozinho)
    uint64_t wifi_last_scan_ms_ = 0, wifi_last_auto_ms_ = 0;
    void wifi_tick();
    void wifi_begin_connect(const char* ssid, const char* pass, bool save, bool hidden);
    // v4.5 Bluetooth: mensagem do painel (pareamento SSP, remocao)
    char bt_flyout_msg_[80]{};
public:
    // estado para testes / Narrador
    bool wifi_connecting() const { return wifi_pending_; }
    const char* wifi_message() const { return wifi_flyout_msg_; }
    const char* bt_message() const { return bt_flyout_msg_; }
    const wifi_saved::WifiSavedStore& wifi_vault() const { return wifi_vault_; }
private:
    bool v4_wireless_bootstrapped_ = false;
    // [WIFI-BT 2026-12-08] Cofre de redes salvas + app Wi-Fi (integracao):
    // o cofre e destravado no login com a senha da conta (try_password)
    // e ligado ao driver por bind_wifi_vault(); sem senha, fica
    // bloqueado e o driver so guarda em RAM (fail-closed).
    wifi_saved::WifiSavedStore wifi_vault_;
    appwifi::WifiApp wifi_app_;
    bool wifi_vault_bound_ = false;
    void bind_wifi_vault();
    void ensure_v4_wireless_ready();
    void refresh_wifi_scan();
    void refresh_bt_scan();
    void submit_wifi_pass();
    void submit_wifi_wps(bool pbc, bool gen_pin = false);   // v4.6: WPS (botao, PIN do campo ou PIN gerado aqui) via connect_wps
    void render_snap_flyout(Compositor& g);
    void render_alttab(Compositor& g);
    void render_taskview(Compositor& g);
    void render_overlay(Compositor& g);
    Rect overlay_panel(Compositor& g, int32_t w, int32_t h, const char* title, uint16_t icon);
    void render_search_results(Compositor& g, Rect area, const char* q, int32_t sel, int32_t tab = -1);
    void pinwheel(Compositor& g, float cx, float cy, float size, float angle_deg, uint8_t alpha = 255);
    void sunflower(Compositor& g, float cx, float cy, float radius, float p, float spin_deg);
    float anim_t(const Window& w) const;
    static const char* skip_cps(const char* s, int32_t n);
    Color tone_color(Tone t) const;
    static Color category_color(const char* cat);
    static uint16_t category_icon(const char* cat, bool dir);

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
    InstallerAppV21 installer_app_{};      // [FASE 1.2 v2.3] Instalador v2.1 cooperativo
    ConnectApp      connect_app_{};
    VideoEditorApp  veditor_app_{};
    double          last_app_open_ms_ = 0.0; // [FASE 1.3 v2.3] app_ms real
    uint32_t        ram_wipes_on_lock_ = 0;  // [FASE 2 v2.3] limpeza RAM em Win+L        // [INTEGRACAO v2.2] WIN_VEDITOR = 23
    PhotoEditorApp  photo_editor_app_{};   // [INTEGRACAO v2.2] WIN_PHOTO_EDITOR = 24
    ClimaApp        clima_app_{};          // v2.6
    ContatosApp     contatos_app_{};
    TelefoneApp     telefone_app_{};
    MensagensApp    mensagens_app_{};
    ClaudeApp       claude_app_{};
    LanternaApp     lanterna_app_{};
    AncoragemApp    ancoragem_app_{};
    bool            clima_ativo_ = false;
    bool            diag_auto_done_ = false;
    static void abrir_com_numero(void* ctx, int app, const char* num);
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
    static constexpr int32_t CC_TILES = 12;   // v4.1: 12 mosaicos de notebook (sem opcoes de dev)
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
    mutable a11y::Tree a11y_{};
    ToastFit toast_fit_{};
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
#include "desktop_impl.hpp"

