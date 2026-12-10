#pragma once
#include "ui_trace.hpp"
// Definicoes fora-da-classe de `DesktopEnvironment` (ui/desktop.hpp).
//
// [FASE2-R2 dedup Nota 7] Este arquivo existe para `ui/desktop.hpp` ficar
// abaixo de 600 linhas de codigo (gate Nota 7, eixo 10): os corpos dos
// metodos nao-triviais vivem aqui, fora da classe, como `inline` (mesmo
// padrao de `ui/desktop_render.hpp`, que ja definia os `render_*` fora
// da classe). NADA muda de comportamento ou de API: cada definicao abaixo
// e o corpo original, apenas desindentado 4 espacos; a declaracao
// correspondente continua dentro da classe em `desktop.hpp`.
// Comentarios de documentacao viajaram junto com cada funcao; os banners
// de secao ficaram em `desktop.hpp`, acima das declaracoes.
// Edicoes manuais sao bem-vindas, mas mantenha cada funcao com o prefixo
// `inline` (header incluido em varias TUs) e sem repetir `static`,
// `override` ou argumentos-padrao (esses ficam so na declaracao).

inline void DesktopEnvironment::init(const BootInfo& info, MemoryManager& mm, TaskScheduler& sched, OmniFS& fs, Settings& settings, SystemStats& stats, Console& con, Compositor& gfx, audio::Player* player) {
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
    // v2.6: clima, telefonia (Contatos/Telefone/Mensagens), Lanterna e Ancoragem.
    apps_[WIN_CLIMA] = &clima_app_; apps_[WIN_CONTATOS] = &contatos_app_; apps_[WIN_TELEFONE] = &telefone_app_;
    apps_[WIN_MENSAGENS] = &mensagens_app_; apps_[WIN_CLAUDE] = &claude_app_; apps_[WIN_LANTERNA] = &lanterna_app_; apps_[WIN_ANCORAGEM] = &ancoragem_app_;
    contatos_app_.set_abrir(&DesktopEnvironment::abrir_com_numero, this);
    studio_app_.set_player(player);
    revela_app_.set_player(player);
    usage_app_.bind(&usage_, &pet_, nullptr);
    for (App* a : apps_) if (a) a->attach(env);
    telefonia::central().attach(env);        // v2.6: modem/agenda/mensagens (carrega do disco)
    user_profile().load(fs);                 // foto ou GIF animado de perfil salvo
    apply_installed_account(info);           // v2.6: nome da conta criada pelo instalador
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

inline void DesktopEnvironment::handle_input(const InputEvent& ev) {
    ++stats_->events_total;
    last_input_ms_ = now_ms_;
    if (ev.type == InputEvent::Type::MOUSE) { handle_mouse(ev); return; }
    if (ev.type != InputEvent::Type::KEY) return;
    // v4.7.1: rastreamento de teclado na Caixa-Preta com redacao estrita de senhas/PINs
    if (!ev.released) {
        const bool is_secret =
            (screen_ == SystemScreen::LOCK_SCREEN) ||
            (wifi_pass_open_ && (!wifi_hidden_mode_ || wifi_hidden_pass_focus_));
        const int fwin = focused();
        const char* scr_s = (screen_ == SystemScreen::BOOT_SPLASH) ? "BOOT_SPLASH"
                          : (screen_ == SystemScreen::LOCK_SCREEN) ? "LOCK_SCREEN" : "DESKTOP";
        const char* ov_s = (overlay_ == Overlay::NONE) ? "NONE"
                         : (overlay_ == Overlay::HELP) ? "HELP"
                         : (overlay_ == Overlay::STRESS) ? "STRESS"
                         : (overlay_ == Overlay::VIEWER) ? "VIEWER"
                         : (overlay_ == Overlay::ARCHIVE) ? "ARCHIVE"
                         : (overlay_ == Overlay::WIFI_PAGE) ? "WIFI_PAGE" : "BT_PAGE";
        const char* pop_s = (popup_ == Popup::NONE) ? "NONE" : "POPUP_ACTIVE";
        const char* route_s = (screen_ == SystemScreen::BOOT_SPLASH) ? "boot_splash"
                            : (screen_ == SystemScreen::LOCK_SCREEN) ? "lock_screen"
                            : (overlay_ != Overlay::NONE) ? "overlay"
                            : sel_.on ? "area_select"
                            : (popup_ != Popup::NONE) ? "popup"
                            : (fwin >= 0 && fwin < WIN_COUNT) ? window_title(fwin) : "desktop_global";
        flightlog::KeyEventLog kl{};
        kl.key_name = uitrace::key_name(ev.key);
        kl.mods = ev.mods;
        kl.cp = ev.cp;
        kl.released = false;
        kl.is_secret_field = is_secret;
        kl.screen = scr_s;
        kl.overlay = ov_s;
        kl.popup = pop_s;
        kl.focused_win = fwin;
        kl.focused_name = (fwin >= 0 && fwin < WIN_COUNT) ? window_title(fwin) : "none";
        kl.route = route_s;
        kl.handled = true;
        flightlog::log_key(kl);
    }
    if (ev.released) {   // tecla solta: so para o app em foco que pede (jogos); nunca dispara atalhos
        int fr = screen_ == SystemScreen::DESKTOP && overlay_ == Overlay::NONE ? focused() : -1;
        if (fr >= 0 && apps_[fr] && apps_[fr]->wants_key_up()) apps_[fr]->key(ev);
        return;
    }
    scene_dirty_ = true;

    if (screen_ == SystemScreen::BOOT_SPLASH) { finish_boot(); return; }
    if (screen_ == SystemScreen::LOCK_SCREEN) {
        lock_key(ev);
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
    // v4.5 a11y: Ctrl+F6 (Shift volta) entra nos controles de QUALQUER app, inclusive os que usam
    // Tab para si (Notas, Terminal, IDE, Arquivos, jogos): sem armadilha de foco. Esc devolve ao app.
    if (ev.key == Key::F6 && ctrl && !alt && f >= 0) { kf_move(shf ? -1 : 1); return; }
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

// Chamado ~60x/s pelo laco principal.
inline void DesktopEnvironment::tick(uint64_t now_ms) {
    now_ms_ = now_ms;
    ui_.now_ms = now_ms;
    if (screen_ == SystemScreen::BOOT_SPLASH) {
        // abertura por tempo (~2,2 s), independente da taxa de quadros
        if (!boot_start_ms_) boot_start_ms_ = now_ms ? now_ms : 1;
        boot_progress_ = static_cast<int32_t>((now_ms - boot_start_ms_) * 100 / BOOT_SPLASH_MS);
        scene_dirty_ = true;
        if (boot_progress_ >= 100) { boot_progress_ = 100; finish_boot(); }
    }
    for (int i = 0; i < MAX_NOTES; ++i) {
        if (notes_[i].until && now_ms >= notes_[i].until) { notes_[i].until = 0; scene_dirty_ = true; }
        // v4.5: o deslize de entrada do aviso precisa de quadros ate o fim (antes parava no meio e
        // o cartao ficava ~47 px para fora da borda direita ate outro evento redesenhar)
        if (notes_[i].until && now_ms - notes_[i].t0 <= 260) scene_dirty_ = true;
    }
    if (clips_.observe(clipboard()) && popup_ == Popup::CLIPBOARD) scene_dirty_ = true;
    if (flash_until_) { if (now_ms >= flash_until_) flash_until_ = 0; scene_dirty_ = true; }
    if (gfx_ && gfx_->fx_pending()) scene_dirty_ = true;   // ex.: 'luz'/'filtro' pelo terminal
    // v1.12: agendamento da luz noturna (1 vez por segundo de relogio)
    if (now_ms / 1000 != night_tick_s_) { night_tick_s_ = now_ms / 1000; night_schedule_tick(); }
    narrator_tick();   // v1.13: voz do Narrador e anuncios
    wifi_tick();       // v4.5: bombeia o radio, varredura periodica, conexao nao bloqueante
    btnative::native().poll(static_cast<uint32_t>(now_ms));   // v4.7: eventos HCI do AR3012 nativo (sem hardware: nada)
    // v1.12: gravacao de tela
    if (rec_.active()) {
        if (rec_follow_ >= 0 && visible(rec_follow_)) rec_.move_source(*gfx_, windows_[rec_follow_].r.x, windows_[rec_follow_].r.y);
        if (rec_.tick(*gfx_, now_ms)) { stop_recording(true); }
        else if (now_ms / 1000 != rec_sec_) { rec_sec_ = now_ms / 1000; scene_dirty_ = true; }   // cronometro da barra
    }
    if (clips_.dirty) save_clips();
    if (del_confirm_until_ && now_ms >= del_confirm_until_) del_confirm_until_ = 0;
    // GIF animado do perfil: avanca quadro na tela de bloqueio, menu Iniciar e Configuracoes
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
    // v2.6: servicos de fundo — telefonia sempre; Clima continua atualizando
    // (e emitindo avisos INMET) depois de aberto uma vez, mesmo minimizado/fechado.
    {
        int64_t ep = net::stack().epoch_now();
        if (!ep && info_) ep = wallclock::boot_epoch(info_->boot_time) + static_cast<int64_t>(now_ms / 1000);
        telefonia::central().poll(net::stack(), now_ms, ep);
        if (windows_[WIN_CLIMA].open) clima_ativo_ = true;
        else if (clima_ativo_) clima_app_.tick(now_ms);
    }
    // v2.6: "desempenho" — aplica a configuracao salva uma vez e roda o vigia termico 1x/s.
    // P2-10: o auto e reavaliado 1x/min enquanto inativo (carregador plugado apos o boot,
    // EC lento): se as condicoes aparecerem depois, o auto dispara sem reboot.
    if (fs_ && (!pm_boot_done_ || (now_ms >= pm_auto_retry_ms_ + 60000 && !intelpm::manager().active()))) {
        pm_boot_done_ = true;
        pm_auto_retry_ms_ = now_ms;
        shelldrv::LineSink ser{nullptr, [](void*, const char* t, int) { hal::serial_write(t); hal::serial_write("\n"); }};
        perfui::apply_saved(*fs_, ser, info_);
    }
    // v3.0: "carga" — aplica a configuracao salva 15 s apos o boot (bateria/ACPI ja lidos) e vigia 4x/s
    if (!chg_boot_done_ && fs_ && now_ms >= 15000) {
        chg_boot_done_ = true;
        shelldrv::LineSink ser{nullptr, [](void*, const char* t, int) { hal::serial_write(t); hal::serial_write("\n"); }};
        chargeui::apply_saved(*fs_, info_, static_cast<uint32_t>(now_ms), ser);
    }
    if (chg_boot_done_ && now_ms >= chg_tick_ms_ + 250) {
        chg_tick_ms_ = now_ms;
        if (ecchg::manager().tick(static_cast<uint32_t>(now_ms))) {
            hal::serial_write("[carga] "); hal::serial_write(ecchg::manager().last()); hal::serial_write("\n");
            if (ecchg::manager().state() == ecchg::State::HOLD) toast("Carga liberada: a bateria está carregando", Tone::OK);
            else if (ecchg::manager().state() == ecchg::State::FAILED) toast("Carga: valores originais restaurados", Tone::WARN);
        }
    }
    if (now_ms >= pm_guard_ms_ + 1000) {
        pm_guard_ms_ = now_ms;
        if (intelpm::manager().guard_tick()) {
            hal::serial_write("[desempenho] AVISO: vigia termico disparou; valores do firmware restaurados\n");
            toast("Desempenho: temperatura no limite — valores de fábrica restaurados", Tone::WARN);
            pm_restore_watch_ms_ = now_ms;   // P1-4: vigia a confirmacao por nucleo
        }
        // P1-5: cao-de-guarda — se o desktop estiver vivo mas a guarda parou de rodar, o
        // watchdog restaura o firmware (o laco ocioso do kernel tambem o chama). Sem desktop
        // e sem nucleo ocioso nao ha guarda por software garantida (ver intel_pm.hpp).
        if (intelpm::manager().guard_watchdog()) {
            hal::serial_write("[desempenho] AVISO: cao-de-guarda: guarda termica sem rodar ha > 2 s; valores do firmware restaurados\n");
            toast("Desempenho: vigia térmico sem rodar — valores de fábrica restaurados", Tone::WARN);
            pm_restore_watch_ms_ = now_ms;
        }
    }
    // P1-4: 2 s apos uma restauracao, denuncia no serial os nucleos que nao confirmaram.
    if (pm_restore_watch_ms_ && now_ms >= pm_restore_watch_ms_ + 2000) {
        pm_restore_watch_ms_ = 0;
        char rb[200]; intelpm::manager().restore_report(rb, sizeof rb);
        hal::serial_write("[desempenho] restauracao: "); hal::serial_write(rb); hal::serial_write("\n");
    }
    // v2.6: relatorio de diagnostico automatico 60 s apos o boot (adiado com o Instalador aberto)
    if (!diag_auto_done_ && now_ms >= 60000 && !windows_[WIN_INSTALLER].open) {
        diag_auto_done_ = true;
        write_diag("automatico, 60 s apos o boot");
    }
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
inline void DesktopEnvironment::on_second() {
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

// Renderiza (se preciso) e apresenta. Cursor via save-under: mover o mouse
// sem mudar o hover nao re-renderiza a cena, so as linhas do cursor.
inline void DesktopEnvironment::frame(Compositor& gfx) {
    bool full = scene_dirty_;
    if (full) render_scene(gfx);
    // tela de toque: sem cursor (como em tablets e celulares)
    bool show_cursor = mouse_seen_ && screen_ != SystemScreen::BOOT_SPLASH && !last_touch_ && settings_->touch_mode != 1;
    gfx.set_cursor_kind(cursor_kind_);
    if (show_cursor) gfx.draw_cursor(cursor_x_, cursor_y_);
    else gfx.hide_cursor(); // [GPU-HD5500] cursor HW some de verdade; no SW e no-op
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

inline void DesktopEnvironment::toggle_pet() {
    pet_.set_enabled(!pet_.cfg.enabled, work_area());
    save_pet();
    push_note("Companheiro", pet_.cfg.enabled ? "Gaspar chegou. Shift+F11 o dispensa." : "Gaspar foi embora.", Tone::NORMAL, -1);
    scene_dirty_ = true;
}

inline diag::WriteResult DesktopEnvironment::write_diag(const char* reason) {
    diag::Ctx c;
    c.info = info_; c.shell = &shell_; c.con = con_; c.fs = fs_; c.reason = reason;
    c.uptime_ms = now_ms_;
    c.epoch_local = wallclock::boot_epoch(info_->boot_time) + static_cast<int64_t>(stats_->uptime_sec) + settings_->tz_offset_min * 60;
    int64_t ep = net::stack().epoch_now();
    if (ep) c.epoch_local = ep + settings_->tz_offset_min * 60;
    diag::WriteResult r = diag::generate_and_write(c);
    (void)shell_.take_action();     // os comandos do inventario nao disparam acoes
    return r;
}

inline int32_t DesktopEnvironment::usage_today() const {
    int64_t e = wallclock::boot_epoch(info_->boot_time) + static_cast<int64_t>(stats_->uptime_sec) + settings_->tz_offset_min * 60;
    return static_cast<int32_t>(e / 86400);
}

inline void DesktopEnvironment::save_usage() {
    kbuf b;
    usage_.serialize(b);
    if (write_disk_file("/disco/uso", "tempo.txt", b)) usage_.dirty = false;
    b.release();
    last_usage_save_ = now_ms_;
}

inline bool DesktopEnvironment::write_disk_file(const char* dir, const char* name, const kbuf& b) {
    int d = fs_->mkdirs(OmniFS::ROOT, dir);
    if (d < 0) return false;
    int f = fs_->find_child(d, name);
    if (f < 0) f = fs_->create(d, name, false, "");
    if (f < 0 || fs_->write_bin(f, b.data, b.size, false) != FsError::OK) return false;
    persist_to_boot_volume(*fs_, info_, f);
    return true;
}

inline void DesktopEnvironment::load_wellbeing() {
    int f = fs_->resolve("/disco/uso/tempo.txt", OmniFS::ROOT);
    if (f >= 0) usage_.parse(fs_->node(f).content, static_cast<size_t>(fs_->node(f).size_bytes));
    f = fs_->resolve("/disco/uso/area_transferencia.dat", OmniFS::ROOT);
    if (f >= 0) clips_.parse(fs_->node(f).content, static_cast<size_t>(fs_->node(f).size_bytes));
    f = fs_->resolve("/disco/uso/companheiro.txt", OmniFS::ROOT);
    if (f >= 0 && pet_.parse(fs_->node(f).content, static_cast<size_t>(fs_->node(f).size_bytes)) && pet_.cfg.enabled) { pet_.cfg.enabled = false; pet_.set_enabled(true, work_area()); }
}

// Executa a suite completa (tambem acionada por 'S' e pelo comando stress).
inline void DesktopEnvironment::run_stress_suite() {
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

inline void DesktopEnvironment::render_scene(Compositor& gfx) {
    hot_count_ = 0;
    ui_.clipped_labels = 0; ui_.last_clipped[0] = 0;   // v4.5 a11y: auditoria de rotulos cortados por quadro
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
    ui_.attach_text_names();   // v4.5 a11y: controles sem rotulo herdam o texto visivel
    if (screen_ == SystemScreen::BOOT_SPLASH) render_boot(gfx);
    else if (screen_ == SystemScreen::LOCK_SCREEN) render_lock(gfx);
    else render_desktop(gfx);
    ui_.detach_text_names();
    gfx.reset_clip();
    if (screen_ == SystemScreen::DESKTOP && kf_active()) {   // v1.13: anel de foco do teclado (2 px, cor de destaque)
        Rect fr = kf_rect();
        if (!fr.empty()) gfx.stroke_round({fr.x - px(2), fr.y - px(2), fr.w + px(4), fr.h + px(4)}, px(6), theme_.accent, 2.0f);
    }
    if (sel_.on && screen_ == SystemScreen::DESKTOP) render_area_select(gfx);
    if (flash_until_ > now_ms_) {   // flash da captura de tela (como no macOS)
        uint64_t left = flash_until_ - now_ms_;
        gfx.fill_rect(gfx.screen(), rgba(255, 255, 255, static_cast<uint8_t>(left * 160 / 180)));
        scene_dirty_ = true;
    }
}

// Gira a tela: o compositor passa a desenhar no tamanho girado, a escala,
// as janelas e o papel de parede sao refeitos e o cursor fica dentro.
inline bool DesktopEnvironment::rotate_screen(int q)  {
    if (!gfx_->set_rotation(q)) return false;
    update_scale();
    layout_windows();
    apply_appearance();
    cursor_x_ = kstd::clamp_i32(cursor_x_, 0, sw() - 1);
    cursor_y_ = kstd::clamp_i32(cursor_y_, 0, sh() - 1);
    scene_dirty_ = true;
    return true;
}

inline devc::Kind DesktopEnvironment::device_kind() const {
    return devc::classify(sw() * 100 / ui_pct_, sh() * 100 / ui_pct_, devc::state().touch_seen, devc::state().hw_hint);
}

inline void DesktopEnvironment::apply_appearance()  {
    gfont::engine().set_outline(settings_->ui_font == 0, settings_->ui_font == 0);
    theme_ = make_theme(settings_->theme != 1, settings_->accent);
    update_scale();
    gfx_->build_wallpaper(settings_->wallpaper, theme_.accent, settings_->theme != 1);
    apply_display_fx();
    if (player_) player_->set_volume(settings_->volume);
    scene_dirty_ = true;
}

inline void DesktopEnvironment::toggle_night_light() {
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

inline void DesktopEnvironment::set_night_strength(uint8_t v) {
    if (settings_->night_mode != nsched::MANUAL && v == 0) v = 1;
    settings_->night_light = v > 100 ? 100 : v;
    if (v) night_last_ = settings_->night_light;
    apply_display_fx();
    scene_dirty_ = true;
}

inline void DesktopEnvironment::set_color_filter(uint8_t f) {
    settings_->color_filter = f < dfx::FILTER_COUNT ? f : 0;
    if (settings_->color_filter) filter_last_ = settings_->color_filter;
    apply_display_fx();
    scene_dirty_ = true;
}

// Win+Ctrl+C (como no Windows): liga/desliga o ultimo filtro usado (padrao: tons de cinza).
inline void DesktopEnvironment::toggle_color_filter() {
    set_color_filter(settings_->color_filter ? 0 : (filter_last_ ? filter_last_ : 1));
    char m[64] = "Filtro de cor: ";
    kstd::strcat_safe(m, dfx::filter_name(settings_->color_filter), sizeof(m));
    toast(m, Tone::OK);
}

inline void DesktopEnvironment::set_zoom_level(int32_t q8) {
    zoom_q8_ = kstd::clamp_i32(q8, 256, 1024);
    gfx_->set_zoom(zoom_q8_, cursor_x_, cursor_y_);
    scene_dirty_ = true;
}

inline void DesktopEnvironment::zoom_step(int dir) {
    int i = 0;
    while (i < 4 && ZOOM_STEPS[i] < zoom_q8_) ++i;
    if (ZOOM_STEPS[i] != zoom_q8_ && dir < 0) { set_zoom_level(ZOOM_STEPS[i > 0 ? i - 1 : 0]); return; }
    i = kstd::clamp_i32(i + dir, 0, 4);
    set_zoom_level(ZOOM_STEPS[i]);
}

inline void DesktopEnvironment::apply_display_fx() {
    night_eff_ = night_effective();
    gfx_->set_display_fx(night_eff_, settings_->color_filter);
    gfx_->set_zoom_smooth(settings_->zoom_smooth);
}

inline void DesktopEnvironment::night_schedule_tick() {
    if (!gfx_) return;
    if (settings_->night_mode != night_mode_seen_) {   // mudou pelo terminal ou Configuracoes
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

inline void DesktopEnvironment::set_night_mode(uint8_t m) {
    settings_->night_mode = m < nsched::MODE_COUNT ? m : 0;
    if (settings_->night_mode != nsched::MANUAL && !settings_->night_light) settings_->night_light = night_last_ ? night_last_ : 50;
    night_override_ = -1;
    night_in_ = nsched::in_window(*settings_, local_now());
    night_mode_seen_ = settings_->night_mode;
    apply_display_fx();
    scene_dirty_ = true;
}

inline void DesktopEnvironment::begin_area_select(bool for_recording) {
    close_popups();
    sel_ = AreaSel{};
    sel_.on = true;
    sel_rec_ = for_recording;
    scene_dirty_ = true;
}

inline Rect DesktopEnvironment::area_rect() const {
    int32_t x0 = kstd::min_i32(sel_.ax, sel_.bx), y0 = kstd::min_i32(sel_.ay, sel_.by);
    return {x0, y0, kstd::max_i32(sel_.ax, sel_.bx) - x0 + 1, kstd::max_i32(sel_.ay, sel_.by) - y0 + 1};
}

inline int DesktopEnvironment::window_at(int32_t x, int32_t y) const {
    for (int i = WIN_COUNT - 1; i >= 0; --i) { int id = order_[i]; if (visible(id) && windows_[id].r.contains(x, y)) return id; }
    return -1;
}

inline void DesktopEnvironment::area_key(const InputEvent& ev) {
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

inline void DesktopEnvironment::area_mouse(bool left, bool pressed, bool released) {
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

inline void DesktopEnvironment::finish_area() {
    Rect r = area_rect();
    sel_.on = false;
    if (r.w < 4 || r.h < 4) return;
    if (sel_rec_) { start_recording(r); return; }
    take_screenshot_rect(r, "Captura de área");
}

inline void DesktopEnvironment::set_narrator(bool on) {
    audio::Narrator& n = audio::narrator();
    if (on == n.enabled) return;
    n.enabled = false;                                        // o aviso visual nao e lido (a fala abaixo ja informa)
    toast(on ? "Narrador ligado (Win+Ctrl+Enter desliga)" : "Narrador desligado");
    if (on) { n.enabled = true; nar_win_ = focused(); narrate("Narrador ligado. Tab percorre os controles, Enter ativa."); }
    else { n.say("Narrador desligado", true); hal::serial_write("[narrador] Narrador desligado\n"); }
}

// Descreve um alvo clicavel pelo mesmo caminho da arvore de acessibilidade:
// "Nome, papel[, estado][, valor]" (ex.: "Salvar, botão"; "Wi-Fi, interruptor, ligado").
inline void DesktopEnvironment::describe_hot(const HotRect& h, char* out, size_t n) const {
    static a11y::Tree one;          // arvore de 1 no: mesmo nome/papel/estado/valor da arvore cheia
    one.clear();
    one.add(a11y::Role::DESKTOP, "Área de trabalho", -1, HitId{}, Rect{0, 0, 0, 0});
    a11y::describe(one, one.add_control(h, 0), out, n);
}

inline int DesktopEnvironment::kf_scope() const {
    if (screen_ == SystemScreen::DESKTOP && (overlay_ == Overlay::WIFI_PAGE || overlay_ == Overlay::BT_PAGE)) return KF_PAGE;
    if (screen_ == SystemScreen::DESKTOP && (popup_ == Popup::WIFI_FLYOUT || popup_ == Popup::BT_FLYOUT)) return KF_POPUP;
    return focused();
}

// Um HotRect e controle do escopo quando o app/painel o desenhou: Hit::APP da janela, botoes da
// barra de titulo, EXP_* do Arquivos, TM_* do Monitor, WIFI_*/BT_* do painel. WIN_TITLE/WIN_BODY/
// WIN_RESIZE/TERM_BODY sao superficies (arrastar/digitar), nao controles.
inline bool DesktopEnvironment::kf_member(int scope, const HotRect& h) const {
    if (scope == KF_POPUP) {
        switch (h.kind) {
            case Hit::WIFI_TOGGLE: case Hit::WIFI_REFRESH: case Hit::WIFI_NET_CLICK: case Hit::WIFI_SAVED_CONNECT: case Hit::WIFI_SAVED_FORGET:
            case Hit::WIFI_PASS_OK: case Hit::WIFI_PASS_CANCEL: case Hit::WIFI_DISCONNECT: case Hit::WIFI_SAVED_AUTO: case Hit::WIFI_PASS_SHOW:
            case Hit::BT_TOGGLE: case Hit::BT_REFRESH: case Hit::BT_PAIR_CLICK: case Hit::BT_PAN_TOGGLE: case Hit::BT_REMOVE:
            case Hit::BT_SSP_ACCEPT: case Hit::BT_SSP_REJECT: return true;
            default: return false;
        }
    }
    if (scope == KF_PAGE) {
        switch (h.kind) {
            case Hit::PAGE_BACK: case Hit::PAGE_WIFI_DLG_AUTO: case Hit::PAGE_BT_DISCONNECT:
            case Hit::PAGE_WIFI_WPS_PBC: case Hit::PAGE_WIFI_WPS_PIN: case Hit::PAGE_WIFI_WPS_GENPIN:
            case Hit::PAGE_WIFI_HIDDEN: case Hit::PAGE_WIFI_FIELD_SSID: case Hit::PAGE_WIFI_FIELD_PASS:
            case Hit::WIFI_TOGGLE: case Hit::WIFI_REFRESH: case Hit::WIFI_NET_CLICK: case Hit::WIFI_SAVED_CONNECT: case Hit::WIFI_SAVED_FORGET:
            case Hit::WIFI_PASS_OK: case Hit::WIFI_PASS_CANCEL: case Hit::WIFI_DISCONNECT: case Hit::WIFI_SAVED_AUTO: case Hit::WIFI_PASS_SHOW:
            case Hit::BT_TOGGLE: case Hit::BT_REFRESH: case Hit::BT_PAIR_CLICK: case Hit::BT_REMOVE:
            case Hit::BT_SSP_ACCEPT: case Hit::BT_SSP_REJECT: return true;
            default: return false;
        }
    }
    if (scope < 0 || scope >= WIN_COUNT) return false;
    if (h.kind == Hit::APP) return (h.arg >> 16) == scope;
    if (h.kind == Hit::WIN_MIN || h.kind == Hit::WIN_MAX || h.kind == Hit::WIN_CLOSE) return h.arg == scope;
    if (scope == WIN_TASKS) return h.kind == Hit::TM_NEW || h.kind == Hit::TM_KILL || h.kind == Hit::TM_PAUSE || h.kind == Hit::TM_TAB || h.kind == Hit::TM_SORT || h.kind == Hit::TM_ROW;
    if (scope == WIN_EXPLORER) return h.kind >= Hit::EXP_SIDE && h.kind <= Hit::EXP_SORT;
    return false;
}

// Os alvos focaveis sao os HotRects que o proprio app desenhou no ultimo quadro (kf_member),
// sem repetidos, em ordem de leitura (linhas de 8 px, depois x). v4.5: sem o filtro antigo de
// tamanho minimo / centro dentro da janela — todo alvo clicavel visivel entra no Tab.
inline int DesktopEnvironment::kf_collect(int win, int32_t* idx, int max) const {
    if (win != KF_POPUP && win != KF_PAGE && (win < 0 || win >= WIN_COUNT || !visible(win))) return 0;
    int n = 0;
    for (int32_t i = 0; i < hot_count_ && n < max; ++i) {
        const HotRect& h = hot_[i];
        if (h.r.empty() || !kf_member(win, h)) continue;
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

// Arvore: raiz -> janelas visiveis (de tras para a frente) e painel Wi-Fi/Bluetooth -> controles.
inline const a11y::Tree& DesktopEnvironment::a11y_tree() const {
    a11y::Tree& t = a11y_;
    t.clear();
    int root = t.add(a11y::Role::DESKTOP, "Área de trabalho", -1, HitId{}, gfx_ ? gfx_->screen() : Rect{0, 0, 0, 0});
    static int32_t idx[MAX_HOT];
    int f = focused();
    const bool page = overlay_ == Overlay::WIFI_PAGE || overlay_ == Overlay::BT_PAGE;
    for (int i = 0; i < WIN_COUNT && !page; ++i) {
        int id = order_[i];
        if (!visible(id)) continue;
        int wn = t.add(a11y::Role::WINDOW, display_app_name(id), root, HitId{Hit::WIN_BODY, id}, windows_[id].r, id == f ? a11y::ST_ACTIVE : 0);
        if (wn < 0) break;
        int n = kf_collect(id, idx, MAX_HOT);
        for (int k = 0; k < n; ++k) {
            int c = t.add_control(hot_[idx[k]], wn);
            if (c >= 0 && kf_on_ && kf_win_ == id && hot_[idx[k]].kind == kf_.kind && hot_[idx[k]].arg == kf_.arg) t.nodes[c].state |= a11y::ST_FOCUSED;
        }
    }
    if (page) {
        // v4.6: tela dedicada em tela cheia — um no de dialogo com o nome da tela e os controles visiveis
        const char* pname = overlay_ == Overlay::WIFI_PAGE ? "Wi-Fi" : "Bluetooth";
        int pn = t.add(a11y::Role::POPUP, pname, root, HitId{Hit::NONE, KF_PAGE}, gfx_ ? gfx_->screen() : Rect{0, 0, 0, 0}, a11y::ST_ACTIVE);
        int n = pn >= 0 ? kf_collect(KF_PAGE, idx, MAX_HOT) : 0;
        for (int k = 0; k < n; ++k) {
            int c = t.add_control(hot_[idx[k]], pn);
            if (c >= 0 && kf_on_ && kf_win_ == KF_PAGE && hot_[idx[k]].kind == kf_.kind && hot_[idx[k]].arg == kf_.arg) t.nodes[c].state |= a11y::ST_FOCUSED;
        }
    } else if (kf_scope() == KF_POPUP) {
        int pn = t.add(a11y::Role::POPUP, popup_ == Popup::WIFI_FLYOUT ? "Wi-Fi" : "Bluetooth", root, HitId{Hit::SPOT_BOX, KF_POPUP}, Rect{0, 0, 0, 0}, a11y::ST_ACTIVE);
        int n = pn >= 0 ? kf_collect(KF_POPUP, idx, MAX_HOT) : 0;
        for (int k = 0; k < n; ++k) {
            int c = t.add_control(hot_[idx[k]], pn);
            if (c >= 0 && kf_on_ && kf_win_ == KF_POPUP && hot_[idx[k]].kind == kf_.kind && hot_[idx[k]].arg == kf_.arg) t.nodes[c].state |= a11y::ST_FOCUSED;
        }
    }
    return t;
}

inline int DesktopEnvironment::a11y_focus_node() const {
    if (!kf_active()) return -1;
    const a11y::Tree& t = a11y_tree();
    for (int i = 0; i < t.n; ++i) if (t.nodes[i].state & a11y::ST_FOCUSED) return i;
    return -1;
}

inline bool DesktopEnvironment::kf_move(int dir) {
    int f = kf_scope();
    if (scene_dirty_ && gfx_) render_scene(*gfx_);
    static int32_t idx[MAX_HOT];
    int n = kf_collect(f, idx, MAX_HOT);
    if (n == 0) return false;
    int cur = -1;
    if (kf_on_ && kf_win_ == f) for (int i = 0; i < n; ++i) if (hot_[idx[i]].kind == kf_.kind && hot_[idx[i]].arg == kf_.arg) cur = i;
    int nx = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + (dir > 0 ? 1 : n - 1)) % n;
    kf_ = {hot_[idx[nx]].kind, hot_[idx[nx]].arg};
    kf_win_ = f; kf_on_ = true; kf_count_ = n; kf_index_ = nx;
    // O Narrador le da arvore de acessibilidade (no focado), nao do rotulo solto
    int node = a11y_focus_node();
    char d[96];
    if (node >= 0) a11y::describe(a11y_tree(), node, d, sizeof(d)); else describe_hot(hot_[idx[nx]], d, sizeof(d));
    kstd::strcpy_safe(kf_desc_, d, sizeof(kf_desc_));
    narrate(d);
    scene_dirty_ = true;
    return true;
}

// Enter/Espaco: clique sintetico no centro do controle focado (o app nao sabe a diferenca)
inline bool DesktopEnvironment::kf_activate() {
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
    kf_ = keep; kf_win_ = win; kf_on_ = kf_scope() == win;
    render_scene(*gfx_);                                   // estado novo (ex.: interruptor) para o anuncio
    int node = a11y_focus_node();
    if (node >= 0) {
        const a11y::Node& nd = a11y_tree().nodes[node];
        char d[96]; a11y::describe(nd, d, sizeof(d)); kstd::strcpy_safe(kf_desc_, d, sizeof(kf_desc_));
        if (nd.state & a11y::ST_CHECKABLE) narrate((nd.state & a11y::ST_CHECKED) ? "ligado" : "desligado");
    }
    scene_dirty_ = true;
    return true;
}

inline Rect DesktopEnvironment::kf_rect() const {
    if (!kf_on_ || kf_win_ != kf_scope()) return {0, 0, 0, 0};
    for (int32_t i = hot_count_ - 1; i >= 0; --i) if (hot_[i].kind == kf_.kind && hot_[i].arg == kf_.arg) return hot_[i].r;
    return {0, 0, 0, 0};
}

inline float DesktopEnvironment::motion_t(uint64_t t0, uint32_t ms) const {
    if (!settings_->animations || ms == 0) return 1.0f;
    float t = static_cast<float>(now_ms_ - t0) / static_cast<float>(ms);
    return t < 0 ? 0 : (t > 1 ? 1 : t);
}

// anuncios por tick: janela focada, Alt+Tab, mosaico da central
inline void DesktopEnvironment::narrator_tick() {
    audio::tap().pump();
    if (!audio::narrator().enabled) return;
    int f = focused();
    if (f != nar_win_) {
        nar_win_ = f;
        if (f >= 0) { char m[96]; kstd::strcpy_safe(m, display_app_name(f), sizeof(m)); kstd::strcat_safe(m, ", janela", sizeof(m)); narrate(m); }
    }
    if (popup_ == Popup::ALTTAB && alttab_sel_ != nar_alttab_ && alttab_sel_ < alttab_n_) {
        nar_alttab_ = alttab_sel_;
        narrate(display_app_name(alttab_ids_[alttab_sel_]));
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

// v1.13: grava uma janela e acompanha quando ela e arrastada
inline bool DesktopEnvironment::record_window(int id) {
    if (id < 0 || id >= WIN_COUNT || !visible(id)) return false;
    if (!start_recording(windows_[id].r)) return false;
    rec_follow_ = id;
    return true;
}

inline bool DesktopEnvironment::start_recording(Rect area) {
    if (rec_.active()) return true;
    rec_follow_ = -1;
    if (scene_dirty_) render_scene(*gfx_);
    if (!rec_.start(*gfx_, area, now_ms_, rec_fmt_, &audio::tap())) { toast("Não foi possível iniciar a gravação (memória)", Tone::ERR); return false; }
    narrate(rec_fmt_ == srec::MP4 ? "Gravando a tela com som" : "Gravando a tela em GIF");
    rec_sec_ = now_ms_ / 1000;
    scene_dirty_ = true;
    return true;
}

inline bool DesktopEnvironment::stop_recording(bool auto_stop) {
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
inline int DesktopEnvironment::count_gif_frames(const kbuf& b) {
    int n = 0;
    for (size_t i = 0; i + 2 < b.size; ++i) if (static_cast<uint8_t>(b.data[i]) == 0x21 && static_cast<uint8_t>(b.data[i + 1]) == 0xF9 && b.data[i + 2] == 4) ++n;
    return n;
}

// Captura: tela inteira ou janela em foco (com a sombra de fora). Sem ponteiro e sem filtros.
inline bool DesktopEnvironment::take_screenshot(bool window_only) {
    Rect r = gfx_->screen();
    int f = focused();
    if (window_only) {
        if (f < 0 || !windows_[f].open || windows_[f].minimized) { toast("Nenhuma janela em foco para capturar", Tone::WARN); return false; }
        r = windows_[f].r;
    }
    return take_screenshot_rect(r, window_only ? "Captura da janela" : "Captura de tela");
}

inline bool DesktopEnvironment::take_screenshot_rect(Rect r, const char* title) {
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

inline void DesktopEnvironment::clip_activate(int i) {
    if (i < 0 || i >= clips_.count()) return;
    clips_.paste_to(i, clipboard());
    close_popups();
    toast("Copiado do histórico", Tone::OK);
}

// v4.5 a11y: como o Windows, so oferece escalas cuja area logica fica >= 1024x576
// (1280x720 -> 100/125%; 1366x768 -> 125%; 1920x1080 -> 150%; 2048x1152+ -> 200%).
// Celular/tablet (toque, retrato) seguem a escala que pedirem: o layout deles e o compacto.
inline int DesktopEnvironment::max_ui_scale() const {
    devc::Kind k = devc::classify(sw(), sh(), devc::state().touch_seen, devc::state().hw_hint);
    if (k == devc::Kind::PHONE || k == devc::Kind::TABLET || devc::force_compact(k)) return 4;
    static constexpr int32_t PCT[5] = {0, 100, 125, 150, 200};
    int32_t lo = kstd::min_i32(sw(), sh()), hi = kstd::max_i32(sw(), sh());
    int best = 1;
    for (int i = 2; i <= 4; ++i) if (hi * 100 / PCT[i] >= 1024 && lo * 100 / PCT[i] >= 576) best = i;
    return best;
}

inline void DesktopEnvironment::update_scale() {
    int32_t pct;
    if (settings_->ui_scale >= 1 && settings_->ui_scale <= 4) {
        int mx = max_ui_scale();
        if (settings_->ui_scale > mx) settings_->ui_scale = static_cast<uint8_t>(mx);
    }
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

inline Rect DesktopEnvironment::work_area() const {
    int32_t top = MB() + px(6);
    int32_t bottom = sh() - DOCK_H() - px(14);
    int32_t m = px(6);
    return {m, top, sw() - 2 * m, bottom - top};
}

inline HitId DesktopEnvironment::hit_test(int32_t x, int32_t y) const {
    for (int32_t i = hot_count_ - 1; i >= 0; --i) {
        if (hot_[i].r.contains(x, y)) return {hot_[i].kind, hot_[i].arg};
    }
    return {};
}

inline void DesktopEnvironment::layout_windows() {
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

inline bool DesktopEnvironment::visible(int id) const {
    const Window& w = windows_[id];
    return w.open && !w.minimized && w.desktop == desk_;
}

inline int DesktopEnvironment::focused() const {
    for (int i = WIN_COUNT - 1; i >= 0; --i) {
        int id = order_[i];
        if (visible(id) && windows_[id].anim != 2 && windows_[id].anim != 3) return id;
    }
    return -1;
}

inline void DesktopEnvironment::raise(int id) {
    int pos = 0;
    for (int i = 0; i < WIN_COUNT; ++i) if (order_[i] == id) pos = i;
    for (int i = pos; i < WIN_COUNT - 1; ++i) order_[i] = order_[i + 1];
    order_[WIN_COUNT - 1] = static_cast<uint8_t>(id);
}

inline void DesktopEnvironment::focus_window(int id) {
    const int prev = focused();
    if (id < 0 || id >= WIN_COUNT) {
        flightlog::log_focus(prev, (prev >= 0 && prev < WIN_COUNT) ? window_title(prev) : "none",
                             id, "INVALID", "focus_window_oob", false);
        return;
    }
    if (prev != id) {
        flightlog::log_focus(prev, (prev >= 0 && prev < WIN_COUNT) ? window_title(prev) : "none",
                             id, window_title(id), "focus_window", true);
    }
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

inline void DesktopEnvironment::close_window(int id) {
    if (id < 0 || id >= WIN_COUNT) {
        FLOG_MISROUTE("close_window", "0..WIN_COUNT-1", "out_of_bounds", "id de janela invalido");
        return;
    }
    Window& w = windows_[id];
    if (!w.open) return;
    flightlog::log_kv(flightlog::Level::INFO, flightlog::Cat::UI, "WINDOW_CLOSE", "win", window_title(id));
    if (settings_->animations && visible(id)) { w.anim = 2; w.anim_t0 = now_ms_; }
    else { w.open = false; w.anim = 0; }
    w.minimized = false;
    if (capture_app_ == id) capture_app_ = -1;
    if (drag_win_ == id) drag_win_ = -1;
    scene_dirty_ = true;
}

inline void DesktopEnvironment::minimize_window(int id) {
    Window& w = windows_[id];
    if (!w.open || w.minimized) return;
    if (settings_->animations) { w.anim = 3; w.anim_t0 = now_ms_; }
    else w.minimized = true;
    scene_dirty_ = true;
}

inline void DesktopEnvironment::cycle_focus() {
    for (int i = 0; i < WIN_COUNT; ++i) {
        int id = order_[i];
        if (visible(id) && id != focused()) { focus_window(id); return; }
    }
    if (focused() < 0) focus_window(WIN_EXPLORER);
}

inline void DesktopEnvironment::toggle_maximize(int id) {
    Window& w = windows_[id];
    if (compact()) return;
    if (w.maximized) { w.r = w.restore; w.maximized = false; }
    else { w.restore = w.r; w.r = work_area(); w.maximized = true; }
    scene_dirty_ = true;
}

// Snap Layouts: 0 maximizar, 1 esquerda, 2 direita, 3..6 quartos, 7..9 tercos, 10/11 2/3 + 1/3.
inline Rect DesktopEnvironment::snap_rect(int zone) const {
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

inline void DesktopEnvironment::snap_window(int id, int zone) {
    if (id < 0 || compact()) return;
    Window& w = windows_[id];
    if (!w.maximized) w.restore = w.r;
    w.r = snap_rect(zone);
    w.maximized = zone == 0;
    focus_window(id);
}

inline void DesktopEnvironment::snap_focused(int zone) {
    int f = focused();
    if (f < 0) return;
    if (zone == 0 && windows_[f].maximized) { toggle_maximize(f); return; }
    snap_window(f, zone);
}

// Areas de trabalho virtuais
inline void DesktopEnvironment::switch_desktop(int d) {
    if (d < 0 || d >= desk_count_ || d == desk_) return;
    desk_ = d;
    if (popup_ != Popup::TASKVIEW) close_popups();
    char m[48] = "Área de trabalho ";
    kstd::cat_u64(m, static_cast<uint64_t>(d + 1), sizeof(m));
    toast(m);
    scene_dirty_ = true;
}

inline void DesktopEnvironment::add_desktop() {
    if (desk_count_ >= MAX_DESKTOPS) { toast("Limite de 4 áreas de trabalho", Tone::WARN); return; }
    ++desk_count_;
    switch_desktop(desk_count_ - 1);
}

inline void DesktopEnvironment::show_desktop() {
    bool any = false;
    for (int i = 0; i < WIN_COUNT; ++i) if (visible(i)) { minimize_window(i); any = true; }
    if (!any) for (int i = 0; i < WIN_COUNT; ++i) if (windows_[i].open && windows_[i].minimized && windows_[i].desktop == desk_) focus_window(i);
}

inline void DesktopEnvironment::open_popup(Popup p) {
    popup_ = p;
    popup_t0_ = now_ms_;
    if (p == Popup::SPOTLIGHT) { spot_q_[0] = 0; spot_sel_ = 0; }
    if (p == Popup::START) { start_q_[0] = 0; start_sel_ = 0; start_all_ = false; }
    if (p == Popup::DOCK_SEARCH) { dock_q_[0] = 0; dock_sel_ = 0; dock_tab_ = 0; }
    if (p == Popup::CLIPBOARD) clip_sel_ = 0;
    if (p == Popup::CONTROL) cc_focus_ = -1;
    scene_dirty_ = true;
}

inline void DesktopEnvironment::close_popups() {
    if (popup_ == Popup::ALTTAB) { commit_alttab(); return; }
    popup_ = Popup::NONE;
    menu_open_ = -1;
    snap_hover_win_ = -1;
    scene_dirty_ = true;
}

inline void DesktopEnvironment::alttab_step() {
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

inline void DesktopEnvironment::commit_alttab() {
    popup_ = Popup::NONE;
    if (alttab_sel_ >= 0 && alttab_sel_ < alttab_n_) focus_window(alttab_ids_[alttab_sel_]);
    scene_dirty_ = true;
}

// Teclas com popup aberto. true = consumida.
inline bool DesktopEnvironment::popup_key(const InputEvent& ev) {
    // v4.5 a11y: painel Wi-Fi/Bluetooth navegavel por Tab/Shift+Tab/Enter/Espaco; Esc sai do foco e depois fecha
    if (popup_ == Popup::WIFI_FLYOUT || popup_ == Popup::BT_FLYOUT) {
        bool sh = (ev.mods & Mod::SHIFT) != 0;
        if (ev.key == Key::TAB && !(ev.mods & Mod::CTRL)) { kf_move(sh ? -1 : 1); return true; }
        if (kf_active() && (ev.key == Key::ENTER || (ev.key == Key::CHAR && ev.cp == ' ' && !wifi_pass_open_))) { kf_activate(); return true; }
        if (kf_active() && ev.key == Key::ESC) { kf_on_ = false; scene_dirty_ = true; return true; }
    }
    if (popup_ == Popup::WIFI_FLYOUT && wifi_pass_open_) {
        if (ev.key == Key::ESC) { wifi_pass_open_ = false; wifi_pass_show_ = false; wipe_wifi_pass(); wifi_flyout_msg_[0] = 0; return true; }
        if (ev.key == Key::ENTER) { submit_wifi_pass(); return true; }
        if (ev.key == Key::BACKSPACE) {
            size_t n = kstd::strlen(wifi_pass_buf_);
            if (n > 0) wifi_pass_buf_[n - 1] = 0;
            return true;
        }
        if (ev.key == Key::CHAR && ev.cp >= 32 && ev.cp < 127) {
            size_t n = kstd::strlen(wifi_pass_buf_);
            if (n + 1 < sizeof(wifi_pass_buf_)) { wifi_pass_buf_[n] = static_cast<char>(ev.cp); wifi_pass_buf_[n + 1] = 0; }
            return true;
        }
        return true;
    }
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

inline void DesktopEnvironment::utf8_pop(char* s) {
    size_t n = kstd::strlen(s);
    if (!n) return;
    --n;
    while (n > 0 && (static_cast<uint8_t>(s[n]) & 0xC0) == 0x80) --n;
    s[n] = 0;
}

inline bool DesktopEnvironment::ci_starts(const char* hay, const char* needle) {
    size_t i = 0;
    while (needle[i] && hay[i] && fold(static_cast<uint8_t>(hay[i])) == fold(static_cast<uint8_t>(needle[i]))) ++i;
    return needle[i] == 0;
}

inline bool DesktopEnvironment::ci_contains(const char* hay, const char* needle) {
    if (!needle || !*needle) return true;
    size_t n = kstd::strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i] && fold(static_cast<uint8_t>(p[i])) == fold(static_cast<uint8_t>(needle[i]))) ++i;
        if (i == n) return true;
    }
    return false;
}

inline bool DesktopEnvironment::ci_fuzzy(const char* hay, const char* needle) {
    if (!needle || !*needle) return true;
    if (!hay) return false;
    const char* p = needle;
    for (; *hay && *p; ++hay) {
        if (fold(static_cast<uint8_t>(*hay)) == fold(static_cast<uint8_t>(*p))) ++p;
    }
    return *p == '\0';
}

inline int32_t DesktopEnvironment::search(const char* q, SearchHit* out, int32_t cap) {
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
            const char* dname = display_app_name(id);
            bool starts = ci_contains(dname, q) && ci_starts(dname, q);
            bool named = ci_contains(dname, q) || ci_contains(ai.title, q);
            bool kw = ci_contains(ai.keywords, q);
            bool fz = (kstd::strlen(q) >= 2) && ci_fuzzy(dname, q);
            bool take = pass == 0 ? starts
                      : pass == 1 ? (named && !starts)
                      : pass == 2 ? (kw && !named)
                      : (fz && !named && !kw);
            if (!take) continue;
            SearchHit& h = out[n++];
            h.kind = 0; h.id = id;
            kstd::strcpy_safe(h.label, dname, sizeof(h.label));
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
inline int32_t DesktopEnvironment::search_filtered(const char* q, int32_t tab, SearchHit* out, int32_t cap) {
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

// [FASE2-R2 dedup Nota 7] Despacho comum de um hit de busca — antes
// duplicado ipsis litteris em `activate_search()` e
// `activate_dock_search()` (so o dock tem o ramo `kind == 4` web).
inline void DesktopEnvironment::activate_hit(const SearchHit& h, const char* qq) {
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

inline void DesktopEnvironment::activate_search(const char* q, int32_t sel) {
    char qq[96];
    kstd::strcpy_safe(qq, q, sizeof(qq));
    SearchHit hits[12];
    int32_t n = search(qq, hits, 12);
    if (n == 0) { close_popups(); return; }
    SearchHit h = hits[kstd::clamp_i32(sel, 0, n - 1)];
    close_popups();
    activate_hit(h, qq);
}

inline void DesktopEnvironment::activate_dock_search(const char* q, int32_t tab, int32_t sel) {
    char qq[96];
    kstd::strcpy_safe(qq, q, sizeof(qq));
    SearchHit hits[12];
    int32_t n = search_filtered(qq, tab, hits, 12);
    if (n == 0) { close_popups(); return; }
    SearchHit h = hits[kstd::clamp_i32(sel, 0, n - 1)];
    close_popups();
    if (h.kind == 4) {
        char url[320];
        browser_app_.search_url(qq, url, sizeof(url));
        focus_window(WIN_BROWSER);
        browser_app_.navigate(url, true);
    } else activate_hit(h, qq);
}

inline void DesktopEnvironment::add_menu(const char* l, uint16_t ic, int32_t a, const char* hint, bool sep) {
    if (menu_n_ < MAX_MENU) menu_items_[menu_n_++] = {l, ic, a, hint, sep};
}

inline void DesktopEnvironment::build_app_menu(int which) {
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

inline void DesktopEnvironment::build_logo_menu() {
    menu_n_ = 0;
    add_menu("Sobre este computador", gfont::ICON_INFO, ACT_ABOUT, nullptr, true);
    add_menu("Configurações…", gfont::ICON_SETTINGS, ACT_SETTINGS, "Win+I");
    add_menu("Monitor do Sistema", gfont::ICON_CPU_GRAPH, ACT_FORCE_QUIT, "F3", true);
    add_menu("Bloquear a tela", gfont::ICON_LOCK, ACT_LOCK, "Win+L");
    add_menu("Reiniciar…", gfont::ICON_REFRESH, ACT_REBOOT);
    add_menu("Desligar…", gfont::ICON_POWER, ACT_SHUTDOWN);
}

inline void DesktopEnvironment::build_power_menu() {
    menu_n_ = 0;
    add_menu("Bloquear", gfont::ICON_LOCK, ACT_LOCK);
    add_menu("Reiniciar", gfont::ICON_REFRESH, ACT_REBOOT);
    add_menu("Desligar", gfont::ICON_POWER, ACT_SHUTDOWN);
}

inline void DesktopEnvironment::open_context_menu(bool on_file) {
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

inline void DesktopEnvironment::do_action(int32_t a) {
    int f = focused();
    const bool known_action = (a >= ACT_KEY_BASE) || (a > ACT_NONE && a <= ACT_ROTATE_90);
    flightlog::log_action("menu/hotkey", a,
                          a >= ACT_KEY_BASE ? "ACT_KEY_CTRL" : (known_action ? "ACT_SYS" : "ACT_UNKNOWN"),
                          f, known_action,
                          known_action ? "" : "codigo de acao desconhecido/desviado");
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
        case ACT_REBOOT: write_diag("reinicio pelo menu"); hal::reboot(*info_); toast("Firmware recusou o reinício", Tone::ERR); break;
        case ACT_SHUTDOWN: write_diag("desligamento pelo menu"); hal::shutdown(*info_); toast("Firmware recusou o desligamento", Tone::ERR); break;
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

inline void DesktopEnvironment::handle_mouse(const InputEvent& ev) {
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
    auto log_mouse_click = [&](const HitId& hh, uint8_t btn, bool is_handled, const char* note_s) {
        const char* lbl = "";
        for (int32_t i = hot_count_ - 1; i >= 0; --i) {
            if (hot_[i].kind == hh.kind && hot_[i].arg == hh.arg && hot_[i].r.contains(cursor_x_, cursor_y_)) {
                lbl = hot_[i].label;
                break;
            }
        }
        const int fwin = focused();
        const bool modal_on = (screen_ == SystemScreen::LOCK_SCREEN) || (overlay_ != Overlay::NONE);
        bool invalid_t = false;
        if (hh.kind == Hit::APP) {
            int app_id = hh.arg >> 16;
            if (app_id < 0 || app_id >= WIN_COUNT || !apps_[app_id]) invalid_t = true;
        }
        flightlog::ClickEvent ce{};
        ce.x = cursor_x_;
        ce.y = cursor_y_;
        ce.button = btn;
        ce.pressed = true;
        ce.is_touch = last_touch_;
        ce.hit_kind = uitrace::hit_name(hh.kind);
        ce.hit_arg = hh.arg;
        ce.hit_label = lbl;
        ce.focused_win = fwin;
        ce.focused_name = (fwin >= 0 && fwin < WIN_COUNT) ? window_title(fwin) : "none";
        ce.screen = (screen_ == SystemScreen::BOOT_SPLASH) ? "BOOT_SPLASH"
                  : (screen_ == SystemScreen::LOCK_SCREEN) ? "LOCK_SCREEN" : "DESKTOP";
        ce.overlay = (overlay_ == Overlay::NONE) ? "NONE"
                   : (overlay_ == Overlay::HELP) ? "HELP"
                   : (overlay_ == Overlay::STRESS) ? "STRESS"
                   : (overlay_ == Overlay::VIEWER) ? "VIEWER"
                   : (overlay_ == Overlay::ARCHIVE) ? "ARCHIVE"
                   : (overlay_ == Overlay::WIFI_PAGE) ? "WIFI_PAGE" : "BT_PAGE";
        ce.popup = (popup_ == Popup::NONE) ? "NONE" : "POPUP_ACTIVE";
        ce.handled = is_handled;
        ce.modal_active = modal_on;
        ce.hit_is_background_win = uitrace::is_background_window_hit(hh.kind);
        ce.invalid_target = invalid_t;
        ce.note = note_s;
        flightlog::log_click(ce);
    };
    if (pressed && !pet_click) {
        press_hit_ = hit_test(cursor_x_, cursor_y_);
        const bool handled_l = (press_hit_.kind != Hit::NONE) || (screen_ != SystemScreen::DESKTOP);
        log_mouse_click(press_hit_, 1, handled_l, "");
        click(press_hit_);
    } else if (pressed && pet_click) {
        log_mouse_click(HitId{Hit::NONE, 0}, 1, true, "pet_companion");
    }
    if (rpressed) {
        HitId rh = hit_test(cursor_x_, cursor_y_);
        log_mouse_click(rh, 2, true, "context_or_right");
        right_click(rh);
    }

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

inline void DesktopEnvironment::wheel(int32_t d) {
    if (overlay_ == Overlay::WIFI_PAGE || overlay_ == Overlay::BT_PAGE) { page_scroll_by(-d * px(40)); return; }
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

inline void DesktopEnvironment::right_click(HitId h) {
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

inline void DesktopEnvironment::slider_drag(HitId h) {
    Rect r = hit_rect(h.kind, h.arg);
    if (r.empty()) return;
    if (h.kind == Hit::CC_SLIDER) {
        int32_t v = Ui::slider_value(r, cursor_x_, true, ui_pct_);
        if (h.arg == 0) {
            settings_->volume = static_cast<uint8_t>(v / 10);
            if (player_) player_->set_volume(settings_->volume);
            if (inspiron_audio::hda().ready()) inspiron_audio::hda().set_volume(settings_->volume);
        }
        else if (h.arg == 1) { settings_->mouse_speed = static_cast<uint8_t>(kstd::clamp_i32(1 + v * 9 / 1000, 1, 10)); }
        else if (h.arg == 2) { set_night_strength(static_cast<uint8_t>(kstd::clamp_i32(v / 10, 1, 100))); }
        else if (h.arg == 3) {
            if (inspiron_panel::panel().ready()) inspiron_panel::panel().set_brightness_pct(static_cast<uint8_t>(kstd::clamp_i32(v / 10, 5, 100)));
        }
    } else if (h.kind == Hit::APP) {
        int app = h.arg >> 16;
        if (app >= 0 && app < WIN_COUNT && apps_[app]) apps_[app]->click(h.arg & 0xFFFF, cursor_x_, cursor_y_);
    }
    scene_dirty_ = true;
}

inline void DesktopEnvironment::click(HitId h) {
    scene_dirty_ = true;
    if (screen_ == SystemScreen::BOOT_SPLASH) { finish_boot(); return; }
    if (screen_ == SystemScreen::LOCK_SCREEN) {
        if (h.kind == Hit::LOCK_BTN) try_password();
        else lock_pw_.focus = true;
        return;
    }
    if (overlay_ == Overlay::WIFI_PAGE || overlay_ == Overlay::BT_PAGE) {
        // v4.6 telas em tela cheia: so Voltar e o interruptor do dialogo sao proprios. Os demais
        // alvos (WIFI_*, BT_*, PAGE_BT_DISCONNECT) seguem para os mesmos handlers do flyout abaixo.
        if (h.kind == Hit::PAGE_BACK) { close_net_page(); return; }
        if (h.kind == Hit::PAGE_WIFI_DLG_AUTO) { wifi_pass_auto_ = !wifi_pass_auto_; scene_dirty_ = true; return; }
        if (h.kind == Hit::PAGE_WIFI_WPS_PBC) { submit_wifi_wps(true); return; }
        if (h.kind == Hit::PAGE_WIFI_WPS_PIN) { submit_wifi_wps(false); return; }
        if (h.kind == Hit::PAGE_WIFI_WPS_GENPIN) { submit_wifi_wps(false, true); return; }
        if (h.kind == Hit::PAGE_WIFI_HIDDEN) {
            auto& wfh = wifi_ath9k::qca9565();
            if (!wfh.initialized() || !wfh.radio_enabled()) { kstd::strcpy_safe(wifi_flyout_msg_, "Ligue o Wi-Fi para entrar numa rede oculta.", sizeof(wifi_flyout_msg_)); scene_dirty_ = true; return; }
            wifi_hidden_mode_ = true; wifi_hidden_pass_focus_ = false;
            wifi_pass_ssid_[0] = 0; wifi_pass_buf_[0] = 0; wifi_pass_show_ = false; wifi_pass_auto_ = true;
            wifi_flyout_msg_[0] = 0; wifi_pass_open_ = true; kf_on_ = false; scene_dirty_ = true;
            return;
        }
        if (h.kind == Hit::PAGE_WIFI_FIELD_SSID) { wifi_hidden_pass_focus_ = false; scene_dirty_ = true; return; }
        if (h.kind == Hit::PAGE_WIFI_FIELD_PASS) { wifi_hidden_pass_focus_ = true; scene_dirty_ = true; return; }
    } else if (overlay_ != Overlay::NONE) {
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
        case Hit::STATUS_VOL: toggle_popup(Popup::CONTROL); return;
        case Hit::STATUS_NET:
            ensure_v4_wireless_ready();
            wifi_pass_open_ = false; wifi_flyout_msg_[0] = 0;
            toggle_popup(Popup::WIFI_FLYOUT);
            return;
        case Hit::STATUS_BT:
            ensure_v4_wireless_ready();
            toggle_popup(Popup::BT_FLYOUT);
            return;
        case Hit::STATUS_GIRALINK: {
            // v4.5 GiraLink L1: toque na pilula alterna o acesso remoto.
            // Ligado -> kill switch imediato: desliga, apaga a sessao e
            // persiste /gira/link_off. Desligado -> religa (toque local na
            // tela; nunca remotamente — o agente desligado nao escuta a rede).
            const giralink::AgentStatus& gl = kernel_giralink_status();
            if (gl.enabled) kernel_giralink_kill();
            else kernel_giralink_enable();
            return;
        }
        case Hit::WIFI_TOGGLE: {
            ensure_v4_wireless_ready();
            auto& wf = wifi_ath9k::qca9565();
            if (!wf.initialized()) {
                kstd::strcpy_safe(wifi_flyout_msg_, "Sem driver WPA2 ativo. Use Ethernet ou USB.", sizeof(wifi_flyout_msg_));
                return;
            }
            wf.set_radio_enabled(!wf.radio_enabled());
            wifi_pass_open_ = false;
            kstd::strcpy_safe(wifi_flyout_msg_, wf.radio_enabled() ? "Wi-Fi ligado." : "Wi-Fi desligado.", sizeof(wifi_flyout_msg_));
            if (wf.radio_enabled()) refresh_wifi_scan();
            return;
        }
        case Hit::WIFI_REFRESH: {
            ensure_v4_wireless_ready();
            auto& wf = wifi_ath9k::qca9565();
            if (!wf.initialized()) {
                kstd::strcpy_safe(wifi_flyout_msg_, "Sem driver WPA2 ativo. Use Ethernet ou USB.", sizeof(wifi_flyout_msg_));
                return;
            }
            refresh_wifi_scan();
            kstd::strcpy_safe(wifi_flyout_msg_, wf.scan_count() ? "Lista de redes atualizada." : "Nenhuma rede detectada.", sizeof(wifi_flyout_msg_));
            return;
        }
        case Hit::WIFI_NET_CLICK: {
            ensure_v4_wireless_ready();
            auto& wf = wifi_ath9k::qca9565();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < wf.scan_count()) {
                const auto& n = wf.scan_list()[h.arg];
                if (n.connected) {
                    kstd::strcpy_safe(wifi_flyout_msg_, "Conectada. Use Desconectar no cartao acima.", sizeof(wifi_flyout_msg_));
                } else if (n.saved || n.security == wifi_ath9k::Security::OPEN) {
                    // Rede salva: senha vem do cofre/RAM (connect_start revela sob demanda).
                    // Rede aberta: sem senha e sem perfil cifrado (so RAM ate o reboot).
                    wifi_begin_connect(n.ssid, "", n.security != wifi_ath9k::Security::OPEN, false);
                } else {
                    kstd::strcpy_safe(wifi_pass_ssid_, n.ssid, sizeof(wifi_pass_ssid_));
                    wifi_pass_buf_[0] = 0;
                    wifi_hidden_mode_ = false;
                    wifi_pass_open_ = true; kf_on_ = false; wifi_pass_show_ = false;
                    wifi_flyout_msg_[0] = 0;
                }
            }
            return;
        }
        case Hit::WIFI_SAVED_CONNECT: {
            ensure_v4_wireless_ready();
            auto& wf = wifi_ath9k::qca9565();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < wifi_ath9k::Ath9kPcieDriver::MAX_SAVED) {
                const auto& sp = wf.saved_list()[h.arg];
                if (sp.used) {
                    if (wf.connected() && kstd::streq(wf.active_ssid(), sp.ssid)) { kstd::strcpy_safe(wifi_flyout_msg_, "Já conectado a esta rede.", sizeof(wifi_flyout_msg_)); return; }
                    char ssid[33]; kstd::strcpy_safe(ssid, sp.ssid, sizeof(ssid));
                    char pass[65]; kstd::strcpy_safe(pass, sp.passphrase, sizeof(pass));
                    wifi_begin_connect(ssid, pass, false, sp.hidden);
                    volatile char* vp = pass; for (size_t i = 0; i < sizeof(pass); ++i) vp[i] = 0;
                }
            }
            return;
        }
        case Hit::WIFI_DISCONNECT: {
            auto& wf = wifi_ath9k::qca9565();
            if (wf.connected()) {
                kstd::strcpy_safe(wifi_user_disc_, wf.active_ssid(), sizeof(wifi_user_disc_));
                wf.disconnect();
                kstd::strcpy_safe(wifi_flyout_msg_, "Desconectado de ", sizeof(wifi_flyout_msg_));
                kstd::strcat_safe(wifi_flyout_msg_, wifi_user_disc_, sizeof(wifi_flyout_msg_));
                kstd::strcat_safe(wifi_flyout_msg_, ".", sizeof(wifi_flyout_msg_));
                narrate(wifi_flyout_msg_);
            } else if (wifi_pending_) {
                // "Cancelar conexão": aborta de verdade a tentativa no driver (SAE/WPS/handshake/DHCP);
                // so limpar o aviso da tela deixava o driver ocupado e o proximo connect voltava BUSY.
                wf.disconnect();
                kstd::strcpy_safe(wifi_flyout_msg_, "Conexão cancelada.", sizeof(wifi_flyout_msg_));
                narrate(wifi_flyout_msg_);
            }
            wifi_pending_ = false;
            scene_dirty_ = true;
            return;
        }
        case Hit::WIFI_SAVED_AUTO: {
            auto& wf = wifi_ath9k::qca9565();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < wifi_ath9k::Ath9kPcieDriver::MAX_SAVED) {
                const auto& sp = wf.saved_list()[h.arg];
                if (sp.used) {
                    const bool on = !sp.auto_connect;
                    char ssid[33]; kstd::strcpy_safe(ssid, sp.ssid, sizeof(ssid));
                    wf.set_auto_connect(ssid, on);
                    if (wifi_vault_.unlocked()) wifi_vault_.set_auto_connect(ssid, on, static_cast<uint32_t>(now_ms_));
                    kstd::strcpy_safe(wifi_flyout_msg_, on ? "Conectar automaticamente: ligado." : "Conectar automaticamente: desligado.", sizeof(wifi_flyout_msg_));
                }
            }
            return;
        }
        case Hit::WIFI_PASS_SHOW: wifi_pass_show_ = !wifi_pass_show_; return;
        case Hit::WIFI_SAVED_FORGET: {
            ensure_v4_wireless_ready();
            auto& wf = wifi_ath9k::qca9565();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < wifi_ath9k::Ath9kPcieDriver::MAX_SAVED) {
                const auto& sp = wf.saved_list()[h.arg];
                if (sp.used) {
                    wf.forget_network(sp.ssid, static_cast<uint32_t>(now_ms_), &persist::store());
                    kstd::strcpy_safe(wifi_flyout_msg_, "Rede esquecida.", sizeof(wifi_flyout_msg_));
                }
            }
            return;
        }
        case Hit::WIFI_PASS_OK: submit_wifi_pass(); return;
        case Hit::WIFI_PASS_CANCEL: wifi_pass_open_ = false; wipe_wifi_pass(); wifi_flyout_msg_[0] = 0; return;
        case Hit::BT_SSP_ACCEPT: case Hit::BT_SSP_REJECT: {
            auto& bt = bt_stack::stack();
            const bool ok = bt.confirm_ssp(h.kind == Hit::BT_SSP_ACCEPT, static_cast<uint32_t>(now_ms_));
            kstd::strcpy_safe(bt_flyout_msg_, h.kind == Hit::BT_SSP_ACCEPT ? (ok ? "Codigo confirmado. Concluindo pareamento…" : "Prazo da confirmacao expirou.")
                                                                         : "Pareamento recusado.", sizeof(bt_flyout_msg_));
            narrate(bt_flyout_msg_);
            return;
        }
        case Hit::BT_REMOVE: {
            auto& bt = bt_stack::stack();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < bt.max_devices() && bt.devices()[h.arg].used) {
                uint8_t a[6]; for (int k = 0; k < 6; ++k) a[k] = bt.devices()[h.arg].bdaddr[k];
                if (bt.pan_state().active) bt.disable_pan_tethering();
                bt.ssp().forget(a);
                bt.saved_devices().forget(a, static_cast<uint32_t>(now_ms_));
                bt.mark_unpaired(a);
                kstd::strcpy_safe(bt_flyout_msg_, "Dispositivo removido (chave de pareamento apagada).", sizeof(bt_flyout_msg_));
                narrate(bt_flyout_msg_);
            }
            return;
        }
        case Hit::BT_TOGGLE: {
            ensure_v4_wireless_ready();
            auto& bt = bt_stack::stack();
            bt.set_powered(!bt.powered());
            if (bt.powered()) refresh_bt_scan();
            return;
        }
        case Hit::BT_REFRESH:
            ensure_v4_wireless_ready();
            refresh_bt_scan();
            // Sem transporte HCI ligado ao Desktop, a busca nao produz resultados: a mensagem diz isso
            // (nunca uma lista inventada). Os pares so aparecem por add_discovered() do controlador.
            kstd::strcpy_safe(bt_flyout_msg_, bt_stack::stack().powered()
                ? "Procura feita. Sem dispositivos novos: a busca depende do controlador Bluetooth."
                : "Ligue o Bluetooth para procurar dispositivos.", sizeof(bt_flyout_msg_));
            return;
        case Hit::PAGE_OPEN:
            open_net_page(h.arg);
            return;
        case Hit::PAGE_BT_DISCONNECT: {
            // Desconecta o enlace e mantem o pareamento (netpg::bt_disconnect). Sem transporte HCI,
            // o comando e recusado e nada muda na tela.
            auto& bt = bt_stack::stack();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < bt.max_devices() && bt.devices()[h.arg].used) {
                uint8_t a[6];
                for (int k = 0; k < 6; ++k) a[k] = bt.devices()[h.arg].bdaddr[k];
                netpg::bt_disconnect(bt, a, bt_flyout_msg_, sizeof(bt_flyout_msg_));
                narrate(bt_flyout_msg_);
            }
            return;
        }
        case Hit::BT_PAIR_CLICK: {
            ensure_v4_wireless_ready();
            auto& bt = bt_stack::stack();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < bt.max_devices() && bt.devices()[h.arg].used) {
                // [WIFI-BT 2026-12-08] Pareamento SSP (C1 P0-3): o clique
                // inicia o Secure Simple Pairing com confirmacao numerica
                // de 6 digitos; a conclusao (confirmacao + link key salva
                // cifrada) passa por `feed_ssp_event()`/`confirm_ssp()`.
                // O caminho de 1 clique sem SSP foi removido da pilha:
                // sem sink HCI ligado, o pareamento recusa em vez de
                // marcar pareado.
                if (bt.devices()[h.arg].paired) { kstd::strcpy_safe(bt_flyout_msg_, "Ja pareado. Use Remover para esquecer.", sizeof(bt_flyout_msg_)); return; }
                const bool ok = bt.pair_via_ssp(bt.devices()[h.arg].bdaddr);
                kstd::strcpy_safe(bt_flyout_msg_, ok ? "Pareando… confirme o codigo nos dois aparelhos." : "Nao foi possivel iniciar o pareamento (controlador HCI indisponivel).", sizeof(bt_flyout_msg_));
            }
            return;
        }
        case Hit::BT_PAN_TOGGLE: {
            ensure_v4_wireless_ready();
            auto& bt = bt_stack::stack();
            if (h.arg >= 0 && static_cast<size_t>(h.arg) < bt.max_devices() && bt.devices()[h.arg].used) {
                if (bt.pan_state().active) bt.disable_pan_tethering();
                else bt.enable_pan_tethering(bt.devices()[h.arg].bdaddr);
            }
            return;
        }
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
        case Hit::SPOT_BOX: case Hit::START_SEARCH: return;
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
        case Hit::EXP_SEARCH: focus_window(WIN_EXPLORER); exp_search_focus_ = true; break;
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

inline void DesktopEnvironment::control_tile(int32_t i) {
    switch (i) {
        case 0: close_popups(); focus_window(WIN_SETTINGS); settings_app_.go_page(3); return;   // rede
        case 1: { auto& bt = bt_stack::stack(); bt.set_powered(!bt.powered()); break; }        // bluetooth
        case 2: dnd_ = !dnd_; break;                                                           // nao perturbe
        case 3: settings_->theme = settings_->theme == 1 ? 0 : 1; apply_appearance(); return;  // modo escuro
        case 4: toggle_night_light(); return;                                                  // luz noturna
        case 5: settings_->transparency = !settings_->transparency; break;                     // transparencia
        case 6: settings_->animations = !settings_->animations; break;                         // animacoes
        case 7: cycle_color_filter(); return;                                                  // filtro de cor
        case 8: zoom_step(zoom_q8_ >= 1024 ? -4 : +1); return;                                 // lupa
        case 9: close_popups(); render_scene(*gfx_); take_screenshot(false); return;           // captura
        case 10: close_popups(); toggle_recording(); return;                                   // gravar tela
        case 11: begin_area_select(); return;                                                  // capturar area
        default: break;
    }
    scene_dirty_ = true;
}

inline void DesktopEnvironment::dock_action(int32_t id) {
    if (id < 0 || id >= WIN_COUNT) return;
    Window& w = windows_[id];
    if (w.open && !w.minimized && focused() == id && w.desktop == desk_) minimize_window(id);
    else focus_window(id);
}

// As trocas de tela vao para a serial: quem le o registro (ou um roteiro de teste) sabe em
// que tela as teclas vao cair. Uma tecla na abertura so a pula, e na tela de bloqueio so
// Enter, letras, Tab e Super desbloqueiam; o resto e ignorado.
inline void DesktopEnvironment::finish_boot() {
    if (screen_ != SystemScreen::BOOT_SPLASH) return;
    boot_progress_ = 100;
    screen_ = SystemScreen::LOCK_SCREEN;
    scene_dirty_ = true;
    hal::serial_write("[GiraOS Elite] Tela: bloqueio\n");
}

inline void DesktopEnvironment::unlock() {
    if (screen_ == SystemScreen::DESKTOP) return;
    screen_ = SystemScreen::DESKTOP;
    scene_dirty_ = true;
    notify("Bem-vindo ao " GIRAOS_NOME, "Win/F10: Iniciar · Ctrl+Espaço: busca · F1: atalhos");
    if (info_ && info_->cfg_open_installer && !installer_auto_done_) {
        installer_auto_done_ = true;
        focus_window(WIN_INSTALLER);
        notify("Instalador", "Preparado pelo GiraOS Setup do Windows: escolha o disco e confirme para substituir o Windows.", Tone::WARN);
        hal::serial_write("[GiraOS Elite] Instalador aberto automaticamente (giraos.cfg instalador=1)\n");
    }
    hal::serial_write("[GiraOS Elite] Tela: sessao iniciada\n");
}

inline void DesktopEnvironment::make_initials(const char* name, char out[4]) {
    int n = 0; bool start = true;
    for (const char* p = name; *p && n < 2; ++p) {
        if (*p == ' ') { start = true; continue; }
        if (start && static_cast<uint8_t>(*p) < 0x80) { char c = *p; if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32); out[n++] = c; }
        start = false;
    }
    out[n] = 0;
    if (!n) kstd::strcpy_safe(out, "GO", 4);
}

inline void DesktopEnvironment::apply_installed_account(const BootInfo& info) {
    if (!info.cfg_name[0]) return;
    UserProfile& up = user_profile();
    if (!kstd::streq(up.name, "Administrador")) return;      // nome escolhido depois no sistema vence
    kstd::strcpy_safe(up.name, info.cfg_name, sizeof(up.name));
    make_initials(up.name, up.initials);
}

inline void DesktopEnvironment::try_password() {
    uint64_t now = hal::ticks_per_second() ? hal::read_ticks() * 1000 / hal::ticks_per_second() : 0;
    if (!lock_needs_password()) {
        if (lock_pw_.len == 0) {
            lock_msg_[0] = 0;
            unlock();
            return;
        }
        lock_pw_.clear();
        lock_shake_t0_ = now ? now : 1;
        kstd::strcpy_safe(lock_msg_, "Conta sem senha. Deixe vazio e pressione Enter.", sizeof(lock_msg_));
        return;
    }
    if (now < lock_block_until_) { kstd::strcpy_safe(lock_msg_, "Muitas tentativas. Aguarde 30 segundos.", sizeof(lock_msg_)); return; }
    if (lock_pw_.len == 0) {
        lock_shake_t0_ = now ? now : 1;
        kstd::strcpy_safe(lock_msg_, "Digite sua senha ou PIN para entrar.", sizeof(lock_msg_));
        return;
    }
    if (pbkdf2::verify(lock_pw_.buf, info_->cfg_pw)) {
        // [WIFI-BT 2026-12-08] Destrava o cofre de redes salvas com a
        // senha da conta ANTES de apagar o buffer: a senha em claro so
        // existe aqui, neste instante. Falha (ex.: sem entropia) deixa
        // o cofre bloqueado e o login prossegue — fail-closed. Depois
        // do destrave, perfis em RAM migram para o cofre e a lista de
        // salvas e reconstruida a partir dele (flyout apos o reboot).
        bind_wifi_vault();
        wifi_vault_.unlock_with_password(lock_pw_.buf);
        if (wifi_vault_.unlocked()) {
            auto& wf = wifi_qca95xx::qca9565();
            wf.migrate_ram_profiles_to_vault();
            wf.sync_saved_from_vault();
        }
        lock_pw_.clear(); lock_fails_ = 0; lock_msg_[0] = 0;
        unlock();
        return;
    }
    ++lock_fails_;
    lock_pw_.clear();
    lock_shake_t0_ = now ? now : 1;
    if (lock_fails_ >= 5) {                                  // 30 s, dobrando a cada nova serie
        uint64_t pen = 30000ull << (lock_fails_ - 5 > 4 ? 4 : lock_fails_ - 5);
        lock_block_until_ = now + pen;
        kstd::strcpy_safe(lock_msg_, "Senha ou PIN incorreto. Aguarde 30 segundos.", sizeof(lock_msg_));
    } else kstd::strcpy_safe(lock_msg_, "Senha ou PIN incorreto. Tente novamente.", sizeof(lock_msg_));
    hal::serial_write("[GiraOS Elite] Tela de bloqueio: senha incorreta\n");
}

inline void DesktopEnvironment::lock_key(const InputEvent& ev) {
    lock_pw_.focus = true;
    int r = lock_pw_.key(ev);
    if (r == 2) try_password();
    else if (r == 3) { lock_pw_.clear(); lock_msg_[0] = 0; lock_pw_.focus = true; }
    else if (r == 1) lock_msg_[0] = 0;
}

inline void DesktopEnvironment::lock() {
    lock_pw_.clear(); lock_msg_[0] = 0;
    screen_ = SystemScreen::LOCK_SCREEN; overlay_ = Overlay::NONE; popup_ = Popup::NONE; drag_win_ = -1; scene_dirty_ = true;
    hal::serial_write("[GiraOS Elite] Tela: bloqueio\n");
}

inline void DesktopEnvironment::push_note(const char* title, const char* msg, Tone tone, int app) {
    // Nao perturbe (como Foco no macOS / One UI): nao mostra o aviso, mas guarda no historico.
    bool quiet = dnd_ && tone != Tone::ERR;
    Note tmp{};
    if (!quiet) for (int i = MAX_NOTES - 1; i > 0; --i) notes_[i] = notes_[i - 1];
    Note& n = quiet ? tmp : notes_[0];
    kstd::strcpy_safe(n.title, title ? title : (app >= 0 ? display_app_name(app) : "GiraOS"), sizeof(n.title));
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

inline void DesktopEnvironment::overlay_key(const InputEvent& ev) {
    if (overlay_ == Overlay::WIFI_PAGE || overlay_ == Overlay::BT_PAGE) { page_key(ev); return; }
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

inline void DesktopEnvironment::handle_shell_action() {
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
        case ShellAction::REBOOT: write_diag("reinicio pelo Terminal"); hal::reboot(*info_); toast("Firmware recusou o reinício", Tone::ERR); break;
        case ShellAction::SHUTDOWN: write_diag("desligamento pelo Terminal"); hal::shutdown(*info_); toast("Firmware recusou o desligamento", Tone::ERR); break;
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
        case ShellAction::OPEN_INSTALLER: focus_window(WIN_INSTALLER); break;
        case ShellAction::DIAG: {
            diag::WriteResult r = write_diag("comando diagnostico no Terminal");
            char m[200] = "Relatorio: ";
            kstd::cat_u64(m, r.bytes / 1024, sizeof(m)); kstd::strcat_safe(m, " KiB", sizeof(m));
            con_->line(m, Tone::OK);
            if (r.data) { kstd::strcpy_safe(m, "  Particao GiraOS Data (unidade no Windows): ", sizeof(m)); kstd::strcat_safe(m, r.data_path, sizeof(m)); con_->line(m); }
            if (r.boot) { kstd::strcpy_safe(m, "  Volume de boot: ", sizeof(m)); kstd::strcat_safe(m, r.boot_path, sizeof(m)); con_->line(m); }
            if (r.vfs) con_->line("  No GiraOS: /sistema/logs/ultimo.md  (abra com: md /sistema/logs/ultimo.md)");
            if (!r.data && !r.boot) con_->line("  Nenhum volume FAT32 gravavel: o relatorio ficou so em /sistema/logs.", Tone::WARN);
            break;
        }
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

inline void DesktopEnvironment::log_stress_to_console() {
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

inline int32_t DesktopEnvironment::exp_list(kvec<int>& out) const {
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

inline int32_t DesktopEnvironment::exp_sel_pos(const int* list, int32_t n) const {
    for (int32_t i = 0; i < n; ++i) if (list[i] == exp_sel_) return i;
    return -1;
}

inline void DesktopEnvironment::explorer_paste() {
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

inline void DesktopEnvironment::explorer_key(const InputEvent& ev) {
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

inline const char* DesktopEnvironment::loc_path(int i) {
    static constexpr const char* P[NLOC] = {"/usuarios/admin", "/disco", "/apps", "/usuarios/admin/Documentos", "/", "/sistema", "/dispositivos", "/montado", "/tmp"};
    return P[i % NLOC];
}

inline const char* DesktopEnvironment::loc_name(int i) {
    static constexpr const char* N[NLOC] = {"Início", "Disco de boot", "Aplicativos", "Documentos", "Raiz", "Sistema", "Dispositivos", "Montado", "Temporário"};
    return N[i % NLOC];
}

inline uint16_t DesktopEnvironment::loc_icon(int i) {
    static constexpr uint16_t I[NLOC] = {gfont::ICON_HOME, gfont::ICON_DISK, gfont::ICON_APPS, gfont::ICON_FILE, gfont::ICON_FOLDER,
                                         gfont::ICON_CHIP, gfont::ICON_KEYBOARD, gfont::ICON_ARCHIVE, gfont::ICON_TRASH};
    return I[i % NLOC];
}

inline void DesktopEnvironment::exp_navigate(int dir, bool push) {
    if (dir < 0 || !fs_->is_valid(dir)) return;
    if (dir == exp_dir_) { exp_sel_ = -1; exp_scroll_ = 0; return; }
    if (push) {
        if (exp_back_n_ == 16) { for (int i = 0; i < 15; ++i) exp_back_[i] = exp_back_[i + 1]; --exp_back_n_; }
        exp_back_[exp_back_n_++] = exp_dir_;
        exp_fwd_n_ = 0;
    }
    exp_dir_ = dir; exp_sel_ = -1; exp_scroll_ = 0; exp_filter_[0] = 0;
}

inline void DesktopEnvironment::explorer_back() {
    if (!exp_back_n_) return;
    if (exp_fwd_n_ < 16) exp_fwd_[exp_fwd_n_++] = exp_dir_;
    int d = exp_back_[--exp_back_n_];
    if (fs_->is_valid(d)) exp_navigate(d, false);
}

inline void DesktopEnvironment::explorer_forward() {
    if (!exp_fwd_n_) return;
    int d = exp_fwd_[--exp_fwd_n_];
    if (exp_back_n_ < 16) exp_back_[exp_back_n_++] = exp_dir_;
    if (fs_->is_valid(d)) exp_navigate(d, false);
}

inline void DesktopEnvironment::go_location(int32_t i) {
    if (i < 0 || i >= NLOC) return;
    int d = fs_->resolve(loc_path(i), OmniFS::ROOT);
    if (d < 0 && i == 3) d = fs_->mkdirs(OmniFS::ROOT, loc_path(i));
    if (d < 0) { toast("Local indisponível", Tone::WARN); return; }
    exp_navigate(d);
}

inline void DesktopEnvironment::explorer_up() {
    if (exp_dir_ == OmniFS::ROOT) return;
    int child = exp_dir_;
    exp_navigate(fs_->parent_of(exp_dir_));
    exp_sel_ = child;
}

// Abre conforme o tipo reconhecido (bytes magicos + extensao).
inline void DesktopEnvironment::open_selected() {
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

inline void DesktopEnvironment::remember_recent(int node) {
    for (int i = 0; i < recent_n_; ++i) if (recent_[i] == node) { for (int k = i; k > 0; --k) recent_[k] = recent_[k - 1]; recent_[0] = node; return; }
    for (int k = MAX_RECENT - 1; k > 0; --k) recent_[k] = recent_[k - 1];
    recent_[0] = node;
    if (recent_n_ < MAX_RECENT) ++recent_n_;
}

inline void DesktopEnvironment::extract_selected() {
    int n = overlay_ == Overlay::ARCHIVE || viewer_node_ >= 0 ? viewer_node_ : exp_sel_;
    if (!fs_->is_valid(n)) n = exp_sel_;
    if (!fs_->is_valid(n)) return;
    if (apps::extract_node(*fs_, n, -1, *con_)) {
        toast("Extraído (detalhes no terminal)", Tone::OK);
        exp_dir_ = fs_->node(n).parent_idx;
    } else toast("Nada extraído", Tone::ERR);
}

inline void DesktopEnvironment::run_and_show(int node) {
    if (!fs_->is_valid(node)) return;
    bool ok = apps::run_node(*fs_, node, *con_);
    focus_window(WIN_TERMINAL);
    term_scroll_ = 0;
    toast(ok ? "Execução concluída (saída no terminal)" : "Execução falhou (veja o terminal)", ok ? Tone::OK : Tone::ERR);
}

inline void DesktopEnvironment::explorer_create(bool dir) {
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
inline void DesktopEnvironment::explorer_delete(bool from_click) {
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

inline void DesktopEnvironment::rename_selected() {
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

inline void DesktopEnvironment::ensure_sel_visible() {
    kvec<int>& list = scratch_;
    int32_t n = exp_list(list);
    int32_t p = exp_sel_pos(list.data, n);
    if (p < 0) return;
    int32_t cols = exp_view_ == 1 ? kstd::max_i32(1, exp_grid_cols_) : 1;
    int32_t row = p / cols;
    if (row < exp_scroll_) exp_scroll_ = row;
    if (row >= exp_scroll_ + exp_visible_rows_) exp_scroll_ = row - exp_visible_rows_ + 1;
}

inline void DesktopEnvironment::tasks_key(const InputEvent& ev) {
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

inline void DesktopEnvironment::spawn_job(JobType j) {
    uint32_t id = sched_->spawn_job(j);
    if (!id) { toast("Tabela de tarefas cheia", Tone::ERR); return; }
    const SovereignTask* t = sched_->tasks();
    for (size_t i = 0; i < TaskScheduler::MAX_TASKS; ++i) if (t[i].cap_id == id && t[i].state != TaskState::UNUSED) tm_sel_ = static_cast<int32_t>(i);
    char msg[48];
    kstd::strcpy_safe(msg, "Tarefa iniciada: CAP ", sizeof(msg));
    kstd::cat_u64(msg, id, sizeof(msg));
    toast(msg, Tone::OK);
}

inline void DesktopEnvironment::spawn_next() {
    static constexpr JobType ORDER[3] = {JobType::PRIMES, JobType::COLLATZ, JobType::HASH};
    spawn_job(ORDER[spawn_rot_++ % 3]);
}

inline void DesktopEnvironment::kill_selected() {
    const SovereignTask* t = sched_->tasks();
    if (tm_sel_ < 0 || tm_sel_ >= static_cast<int32_t>(TaskScheduler::MAX_TASKS) || t[tm_sel_].state == TaskState::UNUSED) { toast("Selecione uma tarefa", Tone::WARN); return; }
    if (t[tm_sel_].system_critical) { toast("Serviço crítico do núcleo: protegido", Tone::ERR); return; }
    sched_->terminate(t[tm_sel_].cap_id);
    toast("Tarefa encerrada", Tone::OK);
}

inline void DesktopEnvironment::pause_selected() {
    const SovereignTask* t = sched_->tasks();
    if (tm_sel_ < 0 || tm_sel_ >= static_cast<int32_t>(TaskScheduler::MAX_TASKS) || t[tm_sel_].state == TaskState::UNUSED) return;
    bool paused = t[tm_sel_].state == TaskState::PAUSED;
    if (!sched_->set_paused(t[tm_sel_].cap_id, !paused)) { toast("Somente workers podem ser pausados", Tone::WARN); return; }
    toast(paused ? "Tarefa retomada" : "Tarefa pausada", Tone::OK);
}

inline void DesktopEnvironment::terminal_key(const InputEvent& ev) {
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

// [WIFI-BT 2026-12-08] Entropia do cofre: crypto::Rng do kernel (seed de
// hardware no boot, kernel/main.cpp). fill_long_term_key recusa quando a
// forca nao e HARDWARE — o cofre falha fechado, nunca com chave fraca.
static bool wifi_vault_rng_fill(void* ctx, uint8_t* out, size_t n) {
    auto* r = static_cast<crypto::Rng*>(ctx);
    return r && r->fill_long_term_key(out, n);
}

// Liga o cofre de redes salvas ao driver e ao app Wi-Fi. Idempotente; o
// destrave acontece no login (try_password), nunca aqui.
inline void DesktopEnvironment::bind_wifi_vault() {
    if (wifi_vault_bound_) return;
    wifi_vault_bound_ = true;
    wifi_vault_.bind(wifi_saved::backend_for(&persist::store()));
    wifi_vault_.set_entropy(&wifi_vault_rng_fill, &crypto::rng());
    wifi_qca95xx::qca9565().set_saved_store(&wifi_vault_);
    wifi_app_.bind(&wifi_qca95xx::qca9565(), &wifi_vault_);
}

inline void DesktopEnvironment::ensure_v4_wireless_ready() {
    bind_wifi_vault();
    if (wifi_vault_.unlocked()) {
        auto& wf = wifi_qca95xx::qca9565();
        wf.migrate_ram_profiles_to_vault();
        wf.sync_saved_from_vault();
    }
    shell_v4::init_subsystems();
    if (v4_wireless_bootstrapped_) return;
    v4_wireless_bootstrapped_ = true;
    // v4.7: Bluetooth nativo (AR3012 no xHCI; firmware ar3k/ verificado em /disco/firmware/manifest.txt)
    {
        static fwverify::Reader rd{this, [](void* ctx, const char* path, uint8_t* buf, size_t cap, size_t* out) -> bool {
            auto* self = static_cast<DesktopEnvironment*>(ctx);
            if (!self->fs_) return false;
            const int f = self->fs_->resolve(path, OmniFS::ROOT);
            if (f < 0) return false;
            const uint64_t sz = self->fs_->node(f).size_bytes;
            if (sz > cap) return false;
            size_t got = 0;
            if (!self->fs_->read_stream(f, 0, buf, static_cast<size_t>(sz), got)) return false;
            *out = got;
            return got == sz;
        }};
        (void)btnative::native().start(static_cast<xhci::Bus*>(hal::usb_bus()), &rd,
                                       [](const uint8_t* d, size_t n, uint8_t o[32]) { crypto::Sha256::hash(d, n, o); },
                                       bt_stack::stack());
    }
    // v4.1 (zero dados falsos): nao inicializa driver Wi-Fi com MMIO stub nem injeta redes inventadas.
    // O flyout de Wi-Fi reflete o estado real de wifi_ath9k::qca9565().
    refresh_wifi_scan();
}

inline void DesktopEnvironment::refresh_wifi_scan() {
    auto& wf = wifi_ath9k::qca9565();
    if (!wf.initialized() || !wf.radio_enabled()) return;
    // Apenas beacons reais entregues pelo driver ativo (on_rx_frame); zero redes sinteticas.
    // start_scan() limpa a lista; o poll() do tick acumula os beacons ouvidos.
    wf.start_scan(static_cast<uint32_t>(now_ms_));
    wifi_last_scan_ms_ = now_ms_ ? now_ms_ : 1;
    for (int i = 0; i < 4; ++i) wf.poll(static_cast<uint32_t>(now_ms_));   // beacons ja na fila de RX
    scene_dirty_ = true;
}

inline void DesktopEnvironment::refresh_bt_scan() {
    auto& bt = bt_stack::stack();
    if (!bt.powered()) return;
    // Apenas dispositivos reais descobertos pelo controlador Bluetooth HCI (zero mocks hardcoded).
    // v4.7: dispara o Inquiry de verdade no AR3012 nativo; os resultados chegam por add_discovered().
    (void)btnative::native().inquiry();
    scene_dirty_ = true;
}

inline void DesktopEnvironment::wifi_begin_connect(const char* ssid, const char* pass, bool save, bool hidden) {
    auto& wf = wifi_ath9k::qca9565();
    if (!wf.initialized() || !wf.radio_enabled()) {
        kstd::strcpy_safe(wifi_flyout_msg_, "Wi-Fi indisponível neste aparelho.", sizeof(wifi_flyout_msg_));
        return;
    }
    if (wf.connected() && !kstd::streq(wf.active_ssid(), ssid)) wf.disconnect();   // troca de rede, como no Windows
    if (wifi_user_disc_[0] && kstd::streq(wifi_user_disc_, ssid)) wifi_user_disc_[0] = 0;
    const auto r = wf.connect_start(ssid, pass, save, static_cast<uint32_t>(now_ms_), hidden);
    if (r == wifi_qca95xx::ConnectResult::ALREADY_CONNECTED) {
        kstd::strcpy_safe(wifi_flyout_msg_, "Já conectado a esta rede.", sizeof(wifi_flyout_msg_));
        return;
    }
    if (r != wifi_qca95xx::ConnectResult::STARTED) {
        wifi_keep_auto_off_ = false;
        // v4.6: motivo em portugues e sem a senha (netpg::connect_error_text: texto fixo)
        netpg::connect_error_text(r, wf.last_error(), wifi_flyout_msg_, sizeof(wifi_flyout_msg_));
        return;
    }
    wifi_pending_ = true; wifi_pending_auto_ = false; wifi_pending_hidden_ = hidden;
    kstd::strcpy_safe(wifi_pending_ssid_, ssid, sizeof(wifi_pending_ssid_));
    kstd::strcpy_safe(wifi_flyout_msg_, "Conectando a ", sizeof(wifi_flyout_msg_));
    kstd::strcat_safe(wifi_flyout_msg_, ssid, sizeof(wifi_flyout_msg_));
    kstd::strcat_safe(wifi_flyout_msg_, "…", sizeof(wifi_flyout_msg_));
    scene_dirty_ = true;
}

inline void DesktopEnvironment::wifi_tick() {
    if (screen_ != SystemScreen::DESKTOP && screen_ != SystemScreen::LOCK_SCREEN) return;
    auto& wf = wifi_ath9k::qca9565();
    if (!wf.initialized()) return;
    const uint32_t now = static_cast<uint32_t>(now_ms_);
    const size_t before = wf.scan_count();
    const bool was_conn = wf.connected();
    const auto st = wf.poll(now);
    if (wf.scan_count() != before || wf.connected() != was_conn) scene_dirty_ = true;
    if (!wf.radio_enabled()) { wifi_pending_ = false; return; }
    // varredura periodica: a cada 30 s com o painel aberto, a cada 60 s fechado
    const uint64_t every = popup_ == Popup::WIFI_FLYOUT ? 30000u : 60000u;
    if (!wifi_pending_ && !wf.scanning() && (!wifi_last_scan_ms_ || now_ms_ - wifi_last_scan_ms_ >= every)) refresh_wifi_scan();
    if (wifi_pending_) {
        if (st == wifi_qca95xx::ConnState::CONNECTED || wf.connected()) {
            wifi_pending_ = false;
            char ipb[24] = "";
            net::format_ip(wf.ip(), ipb, sizeof(ipb));
            kstd::strcpy_safe(wifi_flyout_msg_, "Conectado a ", sizeof(wifi_flyout_msg_));
            kstd::strcat_safe(wifi_flyout_msg_, wf.active_ssid(), sizeof(wifi_flyout_msg_));
            if (wf.ip()) { kstd::strcat_safe(wifi_flyout_msg_, " · IP ", sizeof(wifi_flyout_msg_)); kstd::strcat_safe(wifi_flyout_msg_, ipb, sizeof(wifi_flyout_msg_)); }
            if (wifi_keep_auto_off_ && !wifi_pending_auto_) {   // dialogo com "Conectar automaticamente" desligado
                wifi_keep_auto_off_ = false;
                (void)wf.set_auto_connect(wf.active_ssid(), false);
                if (wifi_vault_.unlocked()) (void)wifi_vault_.set_auto_connect(wf.active_ssid(), false, static_cast<uint32_t>(now_ms_));
            }
            if (wifi_pending_auto_) push_note("Wi-Fi", wifi_flyout_msg_, Tone::OK, -1);
            wifi_pass_open_ = false;
            wipe_wifi_pass();
            narrate(wifi_flyout_msg_);
            scene_dirty_ = true;
        } else if (st == wifi_qca95xx::ConnState::FAILED || st == wifi_qca95xx::ConnState::IDLE) {
            wifi_pending_ = false;
            const auto r = wf.connect_result();
            const bool bad_pass = r == wifi_qca95xx::ConnectResult::WRONG_PASSWORD || r == wifi_qca95xx::ConnectResult::INVALID_PASSWORD;
            kstd::strcpy_safe(wifi_flyout_msg_, bad_pass ? "Senha incorreta para " : "Falha ao conectar a ", sizeof(wifi_flyout_msg_));
            kstd::strcat_safe(wifi_flyout_msg_, wifi_pending_ssid_, sizeof(wifi_flyout_msg_));
            if (!bad_pass && wf.last_error()[0]) { kstd::strcat_safe(wifi_flyout_msg_, ": ", sizeof(wifi_flyout_msg_)); kstd::strcat_safe(wifi_flyout_msg_, wf.last_error(), sizeof(wifi_flyout_msg_)); }
            if (bad_pass && !wifi_pending_auto_) { kstd::strcpy_safe(wifi_pass_ssid_, wifi_pending_ssid_, sizeof(wifi_pass_ssid_)); wifi_pass_buf_[0] = 0; wifi_pass_open_ = true; kf_on_ = false; wifi_hidden_mode_ = wifi_pending_hidden_; wifi_hidden_pass_focus_ = true; }
            narrate(wifi_flyout_msg_);
            scene_dirty_ = true;
        }
        return;
    }
    // Reconexao automatica a redes conhecidas visiveis (no maximo a cada 15 s)
    if (!wf.connected() && wf.scan_count() && (!wifi_last_auto_ms_ || now_ms_ - wifi_last_auto_ms_ >= 15000u)) {
        wifi_last_auto_ms_ = now_ms_ ? now_ms_ : 1;
        char ssid[33] = "";
        const auto r = wf.reconnect_auto_start(now, ssid, sizeof(ssid), wifi_user_disc_);
        if (r == wifi_qca95xx::ConnectResult::STARTED) {
            wifi_pending_ = true; wifi_pending_auto_ = true;
            kstd::strcpy_safe(wifi_pending_ssid_, ssid, sizeof(wifi_pending_ssid_));
            kstd::strcpy_safe(wifi_flyout_msg_, "Conectando automaticamente a ", sizeof(wifi_flyout_msg_));
            kstd::strcat_safe(wifi_flyout_msg_, ssid, sizeof(wifi_flyout_msg_));
            kstd::strcat_safe(wifi_flyout_msg_, "…", sizeof(wifi_flyout_msg_));
            scene_dirty_ = true;
        }
    }
}

inline void DesktopEnvironment::submit_wifi_pass() {
    if (wifi_hidden_mode_) {   // "Outra rede (oculta)": nome digitado; senha vazia = rede aberta
        const size_t pl = kstd::strlen(wifi_pass_buf_);
        if (!wifi_pass_ssid_[0] || (pl != 0 && !netpg::pass_len_ok(pl))) {
            kstd::strcpy_safe(wifi_flyout_msg_, !wifi_pass_ssid_[0] ? "Digite o nome da rede." : "A senha precisa ter de 8 a 63 caracteres.", sizeof(wifi_flyout_msg_));
            scene_dirty_ = true;
            return;
        }
        wifi_keep_auto_off_ = !wifi_pass_auto_;
        wifi_begin_connect(wifi_pass_ssid_, wifi_pass_buf_, pl != 0, true);
        return;
    }
    // v4.6: WPA2-PSK aceita de 8 a 63 caracteres; a regra vale antes de qualquer tentativa.
    if (!netpg::pass_len_ok(kstd::strlen(wifi_pass_buf_))) {
        kstd::strcpy_safe(wifi_flyout_msg_, "A senha precisa ter de 8 a 63 caracteres.", sizeof(wifi_flyout_msg_));
        scene_dirty_ = true;
        return;
    }
    // Nao bloqueia a UI: inicia o fluxo e o tick acompanha (handshake WPA2 + DHCP).
    // A senha so e apagada do buffer quando a conexao conclui (ou o usuario cancela);
    // em senha errada o dialogo reabre vazio.
    wifi_keep_auto_off_ = !wifi_pass_auto_;
    wifi_begin_connect(wifi_pass_ssid_, wifi_pass_buf_, true, false);
}

// v4.6: WPS a partir do dialogo da rede. PBC nao usa o campo; PIN usa o campo como PIN do roteador
// (8 digitos, ultimo e o verificador). Nao bloqueia: o wifi_tick acompanha ate CONNECTED/FAILED e,
// no sucesso, o driver guarda a senha recebida como rede salva (connect_start(..., save=true)).
// Validado so contra o Registrar simulado; nunca contra um roteador real.
inline void DesktopEnvironment::submit_wifi_wps(bool pbc, bool gen_pin) {
    auto& wf = wifi_ath9k::qca9565();
    if (!wf.initialized() || !wf.radio_enabled()) {
        kstd::strcpy_safe(wifi_flyout_msg_, "Wi-Fi indisponível neste aparelho.", sizeof(wifi_flyout_msg_));
        scene_dirty_ = true;
        return;
    }
    char gen[9] = "";
    if (gen_pin) {
        // PIN novo a cada toque: 7 digitos sem vies (rejeita acima de 4.29e9, multiplo de 1e7) + digito verificador.
        // Nunca fica no campo da senha; aparece so na mensagem enquanto o WPS esta em andamento.
        uint32_t v = 0xFFFFFFFFu;
        for (int i = 0; i < 8 && v >= 4290000000u; ++i)
            if (!crypto::rng().fill_ephemeral(&v, sizeof(v))) v = 0xFFFFFFFFu;
        if (v >= 4290000000u) {
            kstd::strcpy_safe(wifi_flyout_msg_, "Sem fonte de aleatoriedade segura para gerar o PIN.", sizeof(wifi_flyout_msg_));
            scene_dirty_ = true;
            return;
        }
        v %= 10000000u;
        for (int i = 6; i >= 0; --i) { gen[i] = static_cast<char>('0' + v % 10u); v /= 10u; }
        gen[7] = static_cast<char>('0' + wps::checksum7(gen)); gen[8] = 0;
    }
    if (!pbc && !gen_pin && !wps::pin_valid(wifi_pass_buf_)) {
        kstd::strcpy_safe(wifi_flyout_msg_, "PIN do WPS inválido: são 8 dígitos e o último é o verificador.", sizeof(wifi_flyout_msg_));
        scene_dirty_ = true;
        return;
    }
    if (wifi_user_disc_[0] && kstd::streq(wifi_user_disc_, wifi_pass_ssid_)) wifi_user_disc_[0] = 0;
    const auto r = wf.connect_wps(wifi_pass_ssid_, pbc, pbc ? nullptr : gen_pin ? gen : wifi_pass_buf_, static_cast<uint32_t>(now_ms_));
    if (r != wifi_qca95xx::ConnectResult::STARTED) {
        volatile char* gz0 = gen; for (size_t i = 0; i < sizeof(gen); ++i) gz0[i] = 0;
        wifi_keep_auto_off_ = false;
        netpg::connect_error_text(r, wf.last_error(), wifi_flyout_msg_, sizeof(wifi_flyout_msg_));
        scene_dirty_ = true;
        return;
    }
    wifi_keep_auto_off_ = !wifi_pass_auto_;
    wifi_pending_ = true; wifi_pending_auto_ = false; wifi_pending_hidden_ = false;
    kstd::strcpy_safe(wifi_pending_ssid_, wifi_pass_ssid_, sizeof(wifi_pending_ssid_));
    if (gen_pin) {   // o PIN e a ultima palavra da mensagem: e o que o usuario digita no roteador
        kstd::strcpy_safe(wifi_flyout_msg_, "WPS: no roteador, adicione um aparelho por PIN e digite ", sizeof(wifi_flyout_msg_));
        kstd::strcat_safe(wifi_flyout_msg_, gen, sizeof(wifi_flyout_msg_));
        narrate(wifi_flyout_msg_);
    } else
        kstd::strcpy_safe(wifi_flyout_msg_, pbc ? "WPS: aperte o botão WPS no roteador (a janela é de 2 minutos)…"
                                               : "WPS: enviando o PIN ao roteador…", sizeof(wifi_flyout_msg_));
    volatile char* gz = gen; for (size_t i = 0; i < sizeof(gen); ++i) gz[i] = 0;
    scene_dirty_ = true;
}

inline float DesktopEnvironment::anim_t(const Window& w) const {
    if (!w.anim) return 1.0f;
    float t = static_cast<float>(now_ms_ - w.anim_t0) / static_cast<float>(ANIM_MS);
    return t < 0 ? 0 : (t > 1 ? 1 : t);
}

inline const char* DesktopEnvironment::skip_cps(const char* s, int32_t n) {
    while (n-- > 0 && *s) kstd::utf8_next(s);
    return s;
}

inline Color DesktopEnvironment::tone_color(Tone t) const {
    switch (t) {
        case Tone::ACCENT: return theme_.dark ? theme_.accent_text : theme_.accent;
        case Tone::OK:     return theme_.green;
        case Tone::WARN:   return theme_.orange;
        case Tone::ERR:    return theme_.red;
        case Tone::DIM:    return theme_.text3;
        default:           return theme_.term_text;
    }
}

inline Color DesktopEnvironment::category_color(const char* cat) {
    if (kstd::streq(cat, "audio")) return rgba(255, 90, 130);
    if (kstd::streq(cat, "compactado")) return rgba(255, 170, 40);
    if (kstd::streq(cat, "executavel") || kstd::streq(cat, "aplicativo")) return rgba(48, 200, 110);
    if (kstd::streq(cat, "codigo")) return rgba(120, 110, 255);
    if (kstd::streq(cat, "disco")) return rgba(255, 80, 160);
    if (kstd::streq(cat, "imagem")) return rgba(40, 190, 220);
    return rgba(120, 150, 200);
}

inline uint16_t DesktopEnvironment::category_icon(const char* cat, bool dir) {
    if (dir) return gfont::ICON_FOLDER;
    if (kstd::streq(cat, "audio")) return gfont::ICON_MUSIC;
    if (kstd::streq(cat, "compactado")) return gfont::ICON_ARCHIVE;
    if (kstd::streq(cat, "executavel") || kstd::streq(cat, "aplicativo")) return gfont::ICON_PACKAGE;
    if (kstd::streq(cat, "codigo")) return gfont::ICON_CODE;
    if (kstd::streq(cat, "disco")) return gfont::ICON_DISK;
    if (kstd::streq(cat, "imagem")) return gfont::ICON_IMAGE;
    return gfont::ICON_FILE;
}

inline void DesktopEnvironment::abrir_com_numero(void* ctx, int app, const char* num) {
    DesktopEnvironment& d = *static_cast<DesktopEnvironment*>(ctx);
    if (app == WIN_TELEFONE) d.telefone_app_.set_numero(num); else d.mensagens_app_.abrir_com(num);
    d.focus_window(app);
}

// ---- v4.6 telas dedicadas de Wi-Fi e Bluetooth em tela cheia (ui/net_pages.hpp) ------------
// Mesmos handlers do flyout (WIFI_*/BT_*): a pagina so muda a apresentacao, o teclado e a rolagem.
// v4.8 (Assistente): abre o endereco no Navegador.
inline void DesktopEnvironment::open_url(const char* url) {
    if (!url || !url[0]) return;
    focus_window(WIN_BROWSER);
    browser_app_.navigate(url, true);
}
// v4.8 (Assistente): roda UMA linha no GiraShell do desktop e captura a saida (nao aparece no terminal).
// shortcut: o GiraShell nao devolve codigo de saida; a saida em texto e o que a IA le.
inline bool DesktopEnvironment::run_shell(const char* line, kbuf& out) {
    kbuf* prev = con_->capture();
    con_->set_capture(&out, false);
    shell_.execute(line);
    con_->set_capture(prev, false);
    return true;
}

inline void DesktopEnvironment::open_net_page(int which) {
    if (screen_ != SystemScreen::DESKTOP) return;
    close_popups();
    overlay_ = which == 1 ? Overlay::BT_PAGE : Overlay::WIFI_PAGE;
    net_scroll_ = 0;
    kf_on_ = false;
    ensure_v4_wireless_ready();
    if (overlay_ == Overlay::WIFI_PAGE) refresh_wifi_scan();
    narrate(overlay_ == Overlay::BT_PAGE ? "Bluetooth, tela cheia. Tab percorre os controles, Esc volta."
                                         : "Wi-Fi, tela cheia. Tab percorre os controles, Esc volta.");
    scene_dirty_ = true;
}

inline void DesktopEnvironment::close_net_page() {
    // a senha digitada nao sobrevive ao fechamento da tela
    wipe_wifi_pass();
    wifi_pass_open_ = false;
    wifi_pass_show_ = false;
    wifi_pass_ssid_[0] = 0;
    overlay_ = Overlay::NONE;
    kf_on_ = false;
    net_scroll_ = 0;
    scene_dirty_ = true;
}

inline void DesktopEnvironment::page_scroll_by(int32_t dy) {
    const int32_t maxs = kstd::max_i32(0, net_layout_.content_h - net_layout_.body.h);
    net_scroll_ = kstd::clamp_i32(net_scroll_ + dy, 0, maxs);
    scene_dirty_ = true;
}

// Move o foco entre os alvos da pagina (Tab/setas). Os alvos da lista podem estar fora da
// area visivel: a pagina rola ate o alvo e redesenha, para que ele receba o clique/Enter.
inline bool DesktopEnvironment::page_move(int dir) {
    const netpg::PageLayout& L = net_layout_;
    const int n = static_cast<int>(L.n_focus);
    if (n == 0) return false;
    int cur = -1;
    if (kf_on_ && kf_win_ == KF_PAGE)
        for (int i = 0; i < n; ++i) if (L.focus[i].kind == kf_.kind && L.focus[i].arg == kf_.arg) { cur = i; break; }
    const int nx = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + (dir > 0 ? 1 : n - 1)) % n;
    kf_ = {L.focus[nx].kind, L.focus[nx].arg};
    kf_win_ = KF_PAGE; kf_on_ = true; kf_count_ = n; kf_index_ = nx;
    const netpg::FocusItem& it = L.focus[nx];
    if (!it.fixed) {
        if (it.full.y < L.body.y) page_scroll_by(it.full.y - L.body.y - px(12));
        else if (it.full.bottom() > L.body.bottom()) page_scroll_by(it.full.bottom() - L.body.bottom() + px(12));
    }
    render_scene(*gfx_);   // redesenha com a rolagem nova: o alvo passa a ter retangulo "quente"
    const int node = a11y_focus_node();
    char d[96];
    if (node >= 0) a11y::describe(a11y_tree(), node, d, sizeof(d));
    else d[0] = 0;
    kstd::strcpy_safe(kf_desc_, d, sizeof(kf_desc_));
    narrate(d);
    scene_dirty_ = true;
    return true;
}

// Teclado nas telas em tela cheia. Com um dialogo aberto (senha do Wi-Fi ou confirmacao SSP),
// o foco fica no dialogo: texto vai para o campo de senha, Esc cancela o dialogo (e nao a tela).
inline void DesktopEnvironment::page_key(const InputEvent& ev) {
    const bool wifi = overlay_ == Overlay::WIFI_PAGE;
    const bool bt_dialog = !wifi && bt_stack::stack().ssp().state() == btprof::SspState::WAIT_USER_CONFIRM;
    const bool dlg = wifi ? wifi_pass_open_ : bt_dialog;
    const bool shf = (ev.mods & Mod::SHIFT) != 0;
    if (ev.key == Key::ESC) {
        if (dlg) {
            if (wifi) { wifi_pass_open_ = false; wifi_pass_show_ = false; wipe_wifi_pass(); wifi_flyout_msg_[0] = 0; }
            else click(HitId{Hit::BT_SSP_REJECT, 0});
            scene_dirty_ = true;
            return;
        }
        close_net_page();
        return;
    }
    if (ev.key == Key::TAB) { page_move(shf ? -1 : 1); return; }
    if (ev.key == Key::DOWN || ev.key == Key::RIGHT) { page_move(1); return; }
    if (ev.key == Key::UP || ev.key == Key::LEFT) { page_move(-1); return; }
    if (ev.key == Key::PGDN) { page_scroll_by(net_layout_.body.h - px(48)); return; }
    if (ev.key == Key::PGUP) { page_scroll_by(-(net_layout_.body.h - px(48))); return; }
    if (ev.key == Key::ENTER) {
        if (kf_active()) { kf_activate(); return; }
        if (wifi && dlg && wifi_hidden_mode_ && !wifi_hidden_pass_focus_) {   // Enter no nome da rede: passa para a senha
            if (wifi_pass_ssid_[0]) wifi_hidden_pass_focus_ = true;
            else kstd::strcpy_safe(wifi_flyout_msg_, "Digite o nome da rede.", sizeof(wifi_flyout_msg_));
            scene_dirty_ = true;
            return;
        }
        if (wifi && dlg) click(HitId{Hit::WIFI_PASS_OK, 0});   // Enter sem foco no dialogo = conectar
        else page_move(1);
        return;
    }
    if (ev.key == Key::CHAR && ev.cp == ' ' && kf_active()) { kf_activate(); return; }   // Espaco ativa o botao focado (Windows/macOS/Android)
    if (dlg && wifi) {   // campo de senha: texto ASCII imprimivel, 63 no maximo (WPA2-PSK)
        if (wifi_hidden_mode_ && !wifi_hidden_pass_focus_) {   // nome da rede: ASCII, 32 no maximo
            // shortcut: SSID so ASCII (um SSID UTF-8 nao se digita aqui); upgrade quando houver teclado completo
            if (ev.key == Key::BACKSPACE) { utf8_pop(wifi_pass_ssid_); scene_dirty_ = true; return; }
            if (ev.key == Key::CHAR && ev.cp >= 0x20 && ev.cp <= 0x7E) {
                const size_t n = kstd::strlen(wifi_pass_ssid_);
                if (n < 32) { wifi_pass_ssid_[n] = static_cast<char>(ev.cp); wifi_pass_ssid_[n + 1] = 0; }
                scene_dirty_ = true;
            }
            return;
        }
        if (ev.key == Key::BACKSPACE) { utf8_pop(wifi_pass_buf_); scene_dirty_ = true; return; }
        if (ev.key == Key::CHAR && ev.cp >= 0x20 && ev.cp <= 0x7E) {
            const size_t n = kstd::strlen(wifi_pass_buf_);
            if (n < wifi_saved::MAX_PASSPHRASE && n + 1 < sizeof(wifi_pass_buf_)) {
                wifi_pass_buf_[n] = static_cast<char>(ev.cp);
                wifi_pass_buf_[n + 1] = 0;
            }
            scene_dirty_ = true;
        }
        return;
    }
    if (ev.key == Key::CHAR && ev.cp == ' ') { if (kf_active()) kf_activate(); else page_move(1); }
}
