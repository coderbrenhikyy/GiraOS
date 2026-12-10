#pragma once
// Tempo de uso (v1.2): tempo por app hoje e nos ultimos 7 dias, limite diario,
// pausa da contagem — e os controles do companheiro (Gaspar, o ganso).
// Os dados ficam no desktop (UsageTracker e Companion); este app so mostra e ajusta.
#include "../app_base.hpp"
#include "../companion.hpp"

class UsageApp final : public App {
public:
    enum Tab : uint8_t { T_TODAY = 0, T_WEEK, T_PET, T_LIMIT, TABS };
    enum : int32_t {
        C_TAB = 1, C_PET_ON = 10, C_PET_PAUSE, C_PET_PRINTS, C_PET_NOTES, C_PET_CHASE, C_PET_TALK, C_PET_SPEED, C_PET_SIZE, C_PET_BREAK,
        C_PET_KEY = 20, C_PET_NOTE_NOW = 30, C_LIMIT = 40, C_PAUSE, C_RESET, C_RESET_CONFIRM, C_RESET_CANCEL,
        C_POMO_TOGGLE = 50, C_POMO_RESET, C_EXPORT_MD
    };
    void bind(UsageTracker* u, Companion* c, int32_t* walk_hint) { usage_ = u; pet_ = c; (void)walk_hint; }
    void set_tab(Tab t) { tab_ = t; confirm_ = false; redraw(); }
    Tab tab() const { return tab_; }
    bool pomo_running() const { return pomo_run_; }
    uint32_t pomo_left() const { return pomo_left_; }
    bool export_report() {
        if (!env_.fs || !usage_) return false;
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/uso");
        if (dir < 0) return false;
        kbuf md;
        md.append("# Relatório de Tempo de Uso — GiraOS\n\n");
        char d[48];
        fmt_dur(d, sizeof(d), usage_->days[0].total);
        md.append("- **Hoje:** "); md.append(d); md.push('\n');
        fmt_dur(d, sizeof(d), usage_->session_secs);
        md.append("- **Sessão atual:** "); md.append(d); md.push('\n');
        md.append("- **Sessões Pomodoro concluídas:** "); md.append_u64(pomo_done_); md.append("\n\n## Aplicativos hoje\n\n");
        for (int i = 0; i <= WIN_COUNT; ++i) {
            if (!usage_->days[0].secs[i]) continue;
            md.append("- ");
            md.append(i < WIN_COUNT ? app_info(i).name : "Área de trabalho");
            md.append(": ");
            fmt_dur(d, sizeof(d), usage_->days[0].secs[i]);
            md.append(d); md.push('\n');
        }
        int f = fs.find_child(dir, "relatorio.md");
        if (f < 0) f = fs.create(dir, "relatorio.md", false, "");
        bool ok = f >= 0 && fs.write_bin(f, md.data, md.size, false) == FsError::OK;
        md.release();
        if (ok) persist_to_boot_volume(fs, env_.info, f);
        if (env_.desk) env_.desk->notify("Tempo de uso", ok ? "Relatório salvo na pasta de uso do disco." : "Não foi possível exportar o relatório. Verifique se o armazenamento permite gravação.", ok ? Tone::OK : Tone::ERR);
        return ok;
    }
    // efeitos colaterais que o desktop executa (ligar o ganso precisa da area de trabalho)
    bool take_pet_toggle() { bool t = pet_toggle_; pet_toggle_ = false; return t; }
    bool take_settings_changed() { bool t = settings_changed_; settings_changed_ = false; return t; }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        (void)my;
        bool repeat = ctrl == held_;
        held_ = ctrl;
        bool slider = ctrl == C_PET_SPEED || ctrl == C_PET_SIZE || ctrl == C_PET_BREAK || ctrl == C_LIMIT;
        if (repeat && !slider) return;
        if (!usage_ || !pet_) return;
        CompanionSettings& c = pet_->cfg;
        if (ctrl >= C_TAB && ctrl < C_TAB + static_cast<int32_t>(TABS)) { tab_ = static_cast<Tab>(ctrl - C_TAB); confirm_ = false; }
        else if (ctrl == C_PET_ON) pet_toggle_ = true;
        else if (ctrl == C_PET_PAUSE) pet_->paused = !pet_->paused;
        else if (ctrl == C_PET_PRINTS) { c.footprints = !c.footprints; if (!c.footprints) pet_->nprints = 0; }
        else if (ctrl == C_PET_NOTES) c.notes = !c.notes;
        else if (ctrl == C_PET_CHASE) c.chase = !c.chase;
        else if (ctrl == C_PET_TALK) c.talk = !c.talk;
        else if (ctrl == C_PET_SPEED && sr_[0].w > 0) c.speed = static_cast<uint8_t>(1 + Ui::slider_value(sr_[0], mx, false, pct_) * 2 / 1000);
        else if (ctrl == C_PET_SIZE && sr_[1].w > 0) c.size = static_cast<uint8_t>(1 + Ui::slider_value(sr_[1], mx, false, pct_) * 2 / 1000);
        else if (ctrl == C_PET_BREAK && sr_[2].w > 0) c.break_minutes = static_cast<uint16_t>(10 + Ui::slider_value(sr_[2], mx, false, pct_) * 110 / 1000);
        else if (ctrl >= C_PET_KEY && ctrl < C_PET_KEY + 4) c.hotkey = static_cast<uint8_t>(ctrl - C_PET_KEY);
        else if (ctrl == C_PET_NOTE_NOW) pet_->bring_note("Oi! Eu sou o Gaspar. Lembre de piscar, beber água e alongar os ombros.");
        else if (ctrl == C_LIMIT && sr_[3].w > 0) { int32_t v = Ui::slider_value(sr_[3], mx, false, pct_) * 480 / 1000; usage_->limit_min = static_cast<uint32_t>(v < 10 ? 0 : (v + 5) / 15 * 15); usage_->limit_warned = false; usage_->dirty = true; }
        else if (ctrl == C_PAUSE) { usage_->paused = !usage_->paused; usage_->dirty = true; }
        else if (ctrl == C_RESET) confirm_ = true;
        else if (ctrl == C_RESET_CONFIRM) { usage_->reset(); confirm_ = false; }
        else if (ctrl == C_RESET_CANCEL) confirm_ = false;
        else if (ctrl == C_POMO_TOGGLE) pomo_run_ = !pomo_run_;
        else if (ctrl == C_POMO_RESET) { pomo_run_ = false; pomo_break_ = false; pomo_left_ = 25 * 60; }
        else if (ctrl == C_EXPORT_MD) export_report();
        if (ctrl >= C_PET_PAUSE && ctrl <= C_PET_KEY + 3) settings_changed_ = true;
        redraw();
    }
    void pointer(int32_t, int32_t, uint8_t, bool, bool up) override { if (up) held_ = -1; }
    bool animating() const override { return tab_ == T_TODAY || pomo_run_; }       // relogio de hoje / pomodoro anda
    void tick(uint64_t now_ms) override {
        uint64_t sec = now_ms / 1000;
        if (sec != last_s_) {
            uint64_t dt = last_s_ ? kstd::min_u64(sec - last_s_, 10) : 1;
            last_s_ = sec;
            if (pomo_run_) {
                if (pomo_left_ > dt) pomo_left_ -= static_cast<uint32_t>(dt);
                else {
                    if (!pomo_break_) {
                        ++pomo_done_;
                        pomo_break_ = true;
                        pomo_left_ = 5 * 60;
                        if (env_.desk) env_.desk->notify("Foco (Pomodoro)", "Ciclo de 25 min concluído! Hora de 5 min de pausa.", Tone::OK);
                    } else {
                        pomo_break_ = false;
                        pomo_left_ = 25 * 60;
                        pomo_run_ = false;
                        if (env_.desk) env_.desk->notify("Foco (Pomodoro)", "Pausa encerrada. Pronto para o próximo ciclo.", Tone::NORMAL);
                    }
                }
                redraw();
            } else if (tab_ == T_TODAY) redraw();
        }
    }

    void render(Ui& ui, Rect b, bool focused) override;

private:
    UsageTracker* usage_ = nullptr;
    Companion*    pet_ = nullptr;
    Tab      tab_ = T_TODAY;
    int32_t  held_ = -1, pct_ = 100;
    bool     pet_toggle_ = false, settings_changed_ = false, confirm_ = false;
    bool     pomo_run_ = false, pomo_break_ = false;
    uint32_t pomo_left_ = 25 * 60, pomo_done_ = 0;
    uint64_t last_s_ = 0;
    Rect     sr_[4] = {};

    void redraw() { if (env_.desk) env_.desk->request_redraw(); }
    static void fmt_dur(char* o, size_t n, uint32_t s) {
        o[0] = 0;
        uint32_t h = s / 3600, m = (s / 60) % 60;
        if (h) { kstd::cat_u64(o, h, n); kstd::strcat_safe(o, " h ", n); }
        kstd::cat_u64(o, m, n); kstd::strcat_safe(o, " min", n);
        if (!h && s < 60) { o[0] = 0; kstd::cat_u64(o, s, n); kstd::strcat_safe(o, " s", n); }
    }
};

inline void UsageApp::render(Ui& ui, Rect b, bool focused) {
    (void)focused;
    pct_ = ui.pct;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(b, t.window);
    for (auto& r : sr_) r = {0, 0, 0, 0};
    if (!usage_ || !pet_) return;
    // abas
    static constexpr const char* TN[TABS] = {"Hoje", "7 dias", "Companheiro", "Limites"};
    int32_t tw = (b.w - ui.px(40)) / TABS;
    for (int i = 0; i < TABS; ++i) {
        Rect r = {b.x + ui.px(20) + i * tw, b.y + ui.px(14), tw - ui.px(6), ui.px(30)};
        bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_USAGE, C_TAB + i));
        g.fill_round(r, ui.px(8), i == tab_ ? t.accent : (hv ? t.hover : t.card));
        g.text_center(r, TN[i], i == tab_ ? t.on_accent : t.text, ui.font(Type::body_med));
    }
    int32_t x = b.x + ui.px(24), w = b.w - ui.px(48), y = b.y + ui.px(64);
    char buf[96];
    const UsageDay& d0 = usage_->days[0];
    auto row_toggle = [&](const char* label, const char* sub, bool on, int32_t ctrl) {
        Rect r = {x, y, w, ui.px(52)};
        ui.card(r, ui.px(8));
        g.text(r.x + ui.px(16), r.y + ui.px(9), label, t.text, ui.font(Type::body_med), r.w - ui.px(90));
        if (sub) g.text(r.x + ui.px(16), r.y + ui.px(29), sub, t.text3, ui.font(Type::caption), r.w - ui.px(90));
        ui.toggle({r.right() - ui.px(60), r.y + (r.h - ui.px(24)) / 2, ui.px(44), ui.px(24)}, on, Hit::APP, app_ctrl(WIN_USAGE, ctrl), label);
        y += ui.px(58);
    };
    auto row_slider = [&](const char* label, const char* value, int32_t v1000, int32_t ctrl, int idx) {
        Rect r = {x, y, w, ui.px(56)};
        ui.card(r, ui.px(8));
        g.text(r.x + ui.px(16), r.y + ui.px(8), label, t.text, ui.font(Type::body_med));
        g.text_right(r.right() - ui.px(16), r.y + ui.px(8), value, t.accent, ui.font(Type::body_med));
        sr_[idx] = {r.x + ui.px(16), r.y + ui.px(30), r.w - ui.px(32), ui.px(20)};
        ui.next_label = label; ui.slider(sr_[idx], kstd::clamp_i32(v1000, 0, 1000), Hit::APP, app_ctrl(WIN_USAGE, ctrl));
        y += ui.px(62);
    };
    if (tab_ == T_TODAY) {
        fmt_dur(buf, sizeof(buf), d0.total);
        g.text(x, y, buf, t.text, ui.font(Type::title_lg));
        char ses[64] = "Sessão atual: ";
        char d[32];
        fmt_dur(d, sizeof(d), usage_->session_secs);
        kstd::strcat_safe(ses, d, sizeof(ses));
        if (usage_->paused) kstd::strcat_safe(ses, " · contagem pausada", sizeof(ses));
        g.text(x, y + ui.px(38), ses, t.text3, ui.font(Type::caption));
        // cartao Pomodoro ao lado direito
        if (w >= ui.px(420)) {
            Rect pm = {x + w - ui.px(250), y - ui.px(2), ui.px(250), ui.px(56)};
            ui.card(pm, ui.px(10));
            char ptime[16] = "";
            uint32_t pm_m = pomo_left_ / 60, pm_s = pomo_left_ % 60;
            if (pm_m < 10) kstd::strcat_safe(ptime, "0", sizeof(ptime));
            kstd::cat_u64(ptime, pm_m, sizeof(ptime)); kstd::strcat_safe(ptime, ":", sizeof(ptime));
            if (pm_s < 10) kstd::strcat_safe(ptime, "0", sizeof(ptime));
            kstd::cat_u64(ptime, pm_s, sizeof(ptime));
            g.text(pm.x + ui.px(12), pm.y + ui.px(7), pomo_break_ ? "Pausa (5 min)" : "Foco (Pomodoro)", pomo_break_ ? t.green : t.text2, ui.font(Type::caption));
            g.text(pm.x + ui.px(12), pm.y + ui.px(24), ptime, pomo_run_ ? t.accent : t.text, ui.font(Font{18, Weight::BOLD, true, gfont::Family::UI, true}));
            ui.button({pm.right() - ui.px(116), pm.y + ui.px(14), ui.px(72), ui.px(28)}, pomo_run_ ? "Pausar" : "Iniciar", Hit::APP, app_ctrl(WIN_USAGE, C_POMO_TOGGLE), pomo_run_ ? Ui::Btn::SECONDARY : Ui::Btn::PRIMARY);
            ui.icon_button({pm.right() - ui.px(38), pm.y + ui.px(14), ui.px(28), ui.px(28)}, gfont::ICON_REFRESH, Hit::APP, app_ctrl(WIN_USAGE, C_POMO_RESET));
        }
        y += ui.px(66);
        // apps em ordem decrescente
        int order[WIN_COUNT + 1];
        int n = 0;
        for (int i = 0; i <= WIN_COUNT; ++i) if (d0.secs[i]) order[n++] = i;
        for (int a = 0; a < n; ++a) for (int b2 = a + 1; b2 < n; ++b2) if (d0.secs[order[b2]] > d0.secs[order[a]]) { int tmp = order[a]; order[a] = order[b2]; order[b2] = tmp; }
        uint32_t mx = n ? d0.secs[order[0]] : 1;
        if (!n) g.text(x, y, "Nada contado ainda hoje.", t.text2, ui.font(Type::body));
        for (int k = 0; k < n && y + ui.px(30) < b.bottom(); ++k) {
            int id = order[k];
            const char* name = id < WIN_COUNT ? app_info(id).name : "Área de trabalho";
            if (id < WIN_COUNT) {
                const AppInfo& ai = app_info(id);
                Rect ic = {x, y, ui.px(24), ui.px(24)};
                g.fill_round_vgradient(ic, ui.px(6), ai.top, ai.bottom);
                g.icon_center(ic, ui.px(14), ai.icon, rgba(255, 255, 255));
            }
            g.text(x + ui.px(34), y + ui.px(3), name, t.text, ui.font(Type::body), ui.px(150));
            int32_t bx = x + ui.px(190), bw = kstd::max_i32(ui.px(24), w - ui.px(190) - ui.px(90));
            int32_t fill = static_cast<int32_t>(static_cast<uint64_t>(d0.secs[id]) * static_cast<uint64_t>(bw) / mx);
            g.fill_round({bx, y + ui.px(8), bw, ui.px(8)}, ui.px(4), t.card);
            g.fill_round({bx, y + ui.px(8), kstd::max_i32(ui.px(4), fill), ui.px(8)}, ui.px(4), t.accent);
            fmt_dur(buf, sizeof(buf), d0.secs[id]);
            g.text_right(x + w, y + ui.px(3), buf, t.text2, ui.font(Type::caption));
            y += ui.px(32);
        }
    } else if (tab_ == T_WEEK) {
        g.text(x, y, "Últimos 7 dias", t.text, ui.font(Type::subtitle));
        y += ui.px(36);
        int32_t ch = kstd::max_i32(ui.px(40), b.bottom() - y - ui.px(60));
        uint32_t mx = 60;
        for (const auto& d : usage_->days) if (d.total > mx) mx = d.total;
        int32_t bw = w / UsageTracker::DAYS;
        static constexpr const char* WD[7] = {"qui", "sex", "sáb", "dom", "seg", "ter", "qua"};   // 1/1/1970 foi quinta
        for (int i = 0; i < UsageTracker::DAYS; ++i) {
            int k = UsageTracker::DAYS - 1 - i;                 // hoje na direita
            const UsageDay& d = usage_->days[k];
            int32_t bx = x + i * bw + ui.px(8);
            int32_t bh = static_cast<int32_t>(static_cast<uint64_t>(d.total) * static_cast<uint64_t>(ch) / mx);
            g.fill_round({bx, y, bw - ui.px(16), ch}, ui.px(6), t.card);
            if (bh > 0) g.fill_round({bx, y + ch - bh, bw - ui.px(16), bh}, ui.px(6), k == 0 ? t.accent : with_alpha(t.accent, 150));
            int32_t day = d.day >= 0 ? d.day : (usage_->days[0].day >= 0 ? usage_->days[0].day - k : -1);
            const char* lab = day >= 0 ? WD[day % 7] : "—";
            g.text_center({bx, y + ch + ui.px(6), bw - ui.px(16), ui.px(18)}, k == 0 ? "hoje" : lab, t.text2, ui.font(Type::caption));
            if (d.total) { fmt_dur(buf, sizeof(buf), d.total); g.text_center({bx, y + ch + ui.px(24), bw - ui.px(16), ui.px(18)}, buf, t.text3, ui.font(Type::caption)); }
        }
    } else if (tab_ == T_PET) {
        CompanionSettings& c = pet_->cfg;
        char sub[96] = "Atalho: Shift+";
        kstd::strcat_safe(sub, Companion::hotkey_name(c.hotkey), sizeof(sub));
        kstd::strcat_safe(sub, " liga e desliga a qualquer momento", sizeof(sub));
        row_toggle("Gaspar, o ganso", sub, c.enabled, C_PET_ON);
        g.text(x, y + ui.px(6), "Tecla do atalho (sempre com Shift):", t.text2, ui.font(Type::caption), ui.px(220));
        for (int i = 0; i < 4; ++i) {
            Rect kr = {x + ui.px(230) + i * ui.px(64), y, ui.px(58), ui.px(28)};
            bool hv = ui.hot(kr, Hit::APP, app_ctrl(WIN_USAGE, C_PET_KEY + i));
            g.fill_round(kr, ui.px(6), c.hotkey == i ? t.accent : (hv ? t.hover : t.card));
            g.text_center(kr, Companion::hotkey_name(static_cast<uint8_t>(i)), c.hotkey == i ? t.on_accent : t.text, ui.font(Type::body_med));
        }
        y += ui.px(38);
        // opcoes em duas colunas
        struct Opt { const char* label; bool on; int32_t ctrl; };
        const Opt opts[6] = {{"Pausar (fica parado)", pet_->paused, C_PET_PAUSE}, {"Deixar pegadas", c.footprints, C_PET_PRINTS}, {"Bilhetes de pausa", c.notes, C_PET_NOTES},
                             {"Seguir o cursor (só segue)", c.chase, C_PET_CHASE}, {"Balões de fala", c.talk, C_PET_TALK}, {"", false, -1}};
        int32_t cw = (w - ui.px(8)) / 2;
        for (int i = 0; i < 5; ++i) {
            Rect r = {x + (i % 2) * (cw + ui.px(8)), y + (i / 2) * ui.px(44), cw, ui.px(38)};
            ui.card(r, ui.px(8));
            g.text(r.x + ui.px(12), g.vcenter(r, ui.font(Type::caption)), opts[i].label, t.text, ui.font(Type::caption), r.w - ui.px(70));
            ui.toggle({r.right() - ui.px(54), r.y + (r.h - ui.px(22)) / 2, ui.px(42), ui.px(22)}, opts[i].on, Hit::APP, app_ctrl(WIN_USAGE, opts[i].ctrl), opts[i].label);
        }
        y += ui.px(44) * 3 + ui.px(4);
        static constexpr const char* SP[3] = {"devagar", "normal", "rápido"};
        static constexpr const char* SZ[3] = {"pequeno", "médio", "grande"};
        int32_t sp_idx = kstd::clamp_i32(static_cast<int32_t>(c.speed) - 1, 0, 2);
        int32_t sz_idx = kstd::clamp_i32(static_cast<int32_t>(c.size) - 1, 0, 2);
        int32_t br_min = kstd::clamp_i32(static_cast<int32_t>(c.break_minutes), 10, 120);
        row_slider("Velocidade", SP[sp_idx], sp_idx * 500, C_PET_SPEED, 0);
        row_slider("Tamanho", SZ[sz_idx], sz_idx * 500, C_PET_SIZE, 1);
        char bm[24] = "";
        kstd::cat_u64(bm, static_cast<uint64_t>(br_min), sizeof(bm));
        kstd::strcat_safe(bm, " min de uso contínuo", sizeof(bm));
        row_slider("Bilhete de pausa depois de", bm, (br_min - 10) * 1000 / 110, C_PET_BREAK, 2);
        if (c.enabled && y + ui.px(34) < b.bottom()) ui.button({x, y, ui.px(200), ui.px(32)}, "Pedir um bilhete agora", Hit::APP, app_ctrl(WIN_USAGE, C_PET_NOTE_NOW));
    } else {
        char lim[48] = "sem limite";
        if (usage_->limit_min) { lim[0] = 0; fmt_dur(lim, sizeof(lim), usage_->limit_min * 60); }
        row_slider("Limite diário (aviso)", lim, static_cast<int32_t>(usage_->limit_min * 1000 / 480), C_LIMIT, 3);
        row_toggle("Pausar a contagem", "Nada é contado enquanto estiver ligado", usage_->paused, C_PAUSE);
        g.text(x, y + ui.px(4), "Os dados ficam salvos apenas neste computador.", t.text3, ui.font(Type::caption), w);
        y += ui.px(30);
        if (!confirm_) {
            ui.button({x, y, ui.px(180), ui.px(32)}, "Zerar os dados", Hit::APP, app_ctrl(WIN_USAGE, C_RESET));
            ui.button({x + ui.px(192), y, ui.px(210), ui.px(32)}, "Exportar relatório", Hit::APP, app_ctrl(WIN_USAGE, C_EXPORT_MD), Ui::Btn::SECONDARY, gfont::ICON_DOWNLOAD);
        } else {
            g.text(x, y + ui.px(8), "Apagar todo o histórico?", t.red, ui.font(Type::body_med));
            ui.button({x + ui.px(200), y, ui.px(120), ui.px(32)}, "Sim, zerar", Hit::APP, app_ctrl(WIN_USAGE, C_RESET_CONFIRM), Ui::Btn::PRIMARY);
            ui.button({x + ui.px(330), y, ui.px(100), ui.px(32)}, "Cancelar", Hit::APP, app_ctrl(WIN_USAGE, C_RESET_CANCEL));
        }
    }
}

