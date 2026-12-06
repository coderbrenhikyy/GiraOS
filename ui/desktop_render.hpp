#pragma once
// Renderizacao do desktop GiraOS Elite 1.0 (incluido por desktop.hpp).

namespace dk {
inline float ease_out(float t) { float u = 1 - t; return 1 - u * u * u; }
inline Rect scale_rect(Rect r, float s) {
    int32_t w = static_cast<int32_t>(r.w * s), h = static_cast<int32_t>(r.h * s);
    return {r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h};
}
inline Rect lerp_rect(Rect a, Rect b, float t) {
    auto l = [t](int32_t x, int32_t y) { return static_cast<int32_t>(x + (y - x) * t); };
    return {l(a.x, b.x), l(a.y, b.y), l(a.w, b.w), l(a.h, b.h)};
}
inline void fmt_size(uint64_t b, char* out, size_t n) {
    out[0] = 0;
    if (b < 1024) { kstd::cat_u64(out, b, n); kstd::strcat_safe(out, " B", n); return; }
    if (b < 1024 * 1024) { kstd::cat_u64(out, (b + 512) / 1024, n); kstd::strcat_safe(out, " KB", n); return; }
    uint64_t t = b * 10 / (1024 * 1024);
    kstd::cat_u64(out, t / 10, n); kstd::strcat_safe(out, ",", n); kstd::cat_u64(out, t % 10, n); kstd::strcat_safe(out, " MB", n);
}
} // namespace dk

// Catavento do logotipo (pas giradas por 'angle').
inline void DesktopEnvironment::pinwheel(Compositor& g, float cx, float cy, float size, float angle_deg, uint8_t alpha) {
    Color cols[4] = {theme_.accent, rgba(175, 82, 222), rgba(255, 55, 135), rgba(50, 200, 210)};
    float k = size / 1000.0f;
    for (int b = 0; b < 4; ++b) {
        float base = angle_deg + b * 90.0f;
        float s, c;
        gfont::sincos_deg(base + 90.0f, s, c);
        float bx = 190 * c, by = 190 * s; // centro da pa (relativo ao centro, y para cima)
        float pts[40];
        int n = 0;
        for (int i = 0; i <= 18; ++i) {
            float th = base + 90.0f + 180.0f * i / 18.0f;
            gfont::sincos_deg(th, s, c);
            float x = bx + 210 * c, y = by + 210 * s;
            pts[n * 2] = cx + x * k; pts[n * 2 + 1] = cy - y * k; ++n;
        }
        pts[n * 2] = cx; pts[n * 2 + 1] = cy; ++n;
        g.fill_poly(pts, n, with_alpha(cols[b], alpha));
    }
}

// ================================================================ boot / bloqueio
// Girassol minimalista em fundo preto: as sementes nascem em espiral de
// filotaxia (angulo aureo, 137,5°) e as petalas desabrocham uma a uma — o
// proprio desabrochar e a barra de progresso. Tudo vetorial, desenhado aqui.
inline void DesktopEnvironment::sunflower(Compositor& g, float cx, float cy, float radius, float p, float spin_deg) {
    auto clamp01 = [](float v) { return v < 0 ? 0.0f : (v > 1 ? 1.0f : v); };
    float disk = radius * 0.40f;
    // petalas: duas coroas (13 atras, mais escuras; 21 na frente) — numeros de Fibonacci
    struct Ring { int n; float len, width, start, span, off; Color base, tip; };
    const Ring rings[2] = {
        {13, 1.00f, 0.40f, 0.30f, 0.40f, 0.5f, rgba(178, 98, 6), rgba(214, 132, 14)},
        {21, 0.92f, 0.26f, 0.40f, 0.46f, 0.0f, rgba(244, 170, 18), rgba(255, 208, 64)},
    };
    for (const Ring& rg : rings) {
        for (int k = 0; k < rg.n; ++k) {
            // ordem de abertura em espiral: segue o angulo aureo, nao a ordem do circulo
            float order = static_cast<float>((k * 8) % rg.n) / static_cast<float>(rg.n);
            float gr = clamp01((p - rg.start - order * rg.span) / 0.16f);
            if (gr <= 0) continue;
            float e = dk::ease_out(gr);
            float ang = spin_deg + (static_cast<float>(k) + rg.off) * 360.0f / rg.n;
            float sn, cs;
            gfont::sincos_deg(ang, sn, cs);
            float r0 = disk * 0.80f, r1 = disk + (radius - disk) * rg.len * e;
            float hw = (radius * rg.width) * (0.55f + 0.45f * e);
            // contorno da petala: elipse alongada com ponta suave
            float pts[2 * 32];
            int n = 0;
            for (int side = 0; side < 2; ++side) {
                for (int i = 0; i <= 14; ++i) {
                    int ii = side == 0 ? i : 14 - i;
                    if (side == 1 && (ii == 14 || ii == 0)) continue;
                    float t = static_cast<float>(ii) / 14.0f;
                    float st, ct;
                    gfont::sincos_deg(t * 180.0f, st, ct);
                    float w = hw * 0.5f * gfont::fsqrt(st) * (1.0f - 0.35f * t * t);
                    float d = r0 + (r1 - r0) * t;
                    float sgn = side == 0 ? 1.0f : -1.0f;
                    pts[n * 2] = cx + cs * d - sn * w * sgn;
                    pts[n * 2 + 1] = cy + sn * d + cs * w * sgn;
                    ++n;
                }
            }
            uint8_t al = static_cast<uint8_t>(255 * clamp01(gr * 2.0f));
            // petalas alternam um tom (separacao visual sem contorno)
            Color pc = mix(rg.base, rg.tip, static_cast<uint32_t>((k & 1 ? 110.0f : 175.0f) * e));
            g.fill_poly(pts, n, with_alpha(pc, al));
        }
    }
    // miolo: disco escuro + sementes em filotaxia
    float dp = clamp01(p / 0.40f);
    if (dp <= 0) return;
    g.fill_circle(cx, cy, disk * (0.55f + 0.45f * dk::ease_out(dp)), rgba(44, 26, 14));
    constexpr int SEEDS = 110;
    int shown = static_cast<int>(SEEDS * dp);
    for (int i = 1; i <= shown; ++i) {
        float fr = static_cast<float>(i) / SEEDS;
        float rr = disk * 0.93f * gfont::fsqrt(fr);
        float sn, cs;
        gfont::sincos_deg(spin_deg * 0.5f + static_cast<float>(i) * 137.50776f, sn, cs);
        float dot = disk * (0.045f + 0.035f * gfont::fsqrt(fr));
        // sementes novas acendem e depois assentam na cor final
        float fresh = clamp01((static_cast<float>(shown - i)) / 12.0f);
        Color c = mix(rgba(232, 168, 64), rgba(112, 64, 26), static_cast<uint32_t>(255.0f * fresh * (0.4f + 0.6f * fr)));
        g.fill_circle(cx + cs * rr, cy + sn * rr, dot, c);
    }
}

inline void DesktopEnvironment::render_boot(Compositor& g) {
    g.fill_rect(g.screen(), rgba(0, 0, 0));
    float p = kstd::clamp_i32(boot_progress_, 0, 100) / 100.0f;
    float t = static_cast<float>(now_ms_ % 1000000);
    float radius = static_cast<float>(px(46));
    float cx = sw() * 0.5f, cy = sh() * 0.5f - px(14);
    sunflower(g, cx, cy, radius, p * 1.08f, -t * 0.004f);
    // assinatura discreta no fim
    if (p > 0.70f) {
        uint8_t a = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>((p - 0.70f) / 0.25f * 150.0f), 0, 150));
        g.text_center({0, static_cast<int32_t>(cy + radius) + px(30), sw(), px(18)}, "GiraOS", rgba(255, 255, 255, a), F(Font{13, Weight::MEDIUM, false}));
    }
}

inline void DesktopEnvironment::render_lock(Compositor& g) {
    g.mica(g.screen(), 0, rgba(0, 0, 0, theme_.dark ? 110 : 70));
    wallclock::DateTime dt = Shell::now_local(*info_, *settings_, stats_->uptime_sec);
    char hm[16], date[96];
    wallclock::format_hms(dt, hm, sizeof(hm), false);
    wallclock::format_date_long(dt, date, sizeof(date));
    Color white = rgba(250, 250, 252);
    // topo: identificacao e status
    char top[128];
    kstd::strcpy_safe(top, hal::arch_name(), sizeof(top));
    kstd::strcat_safe(top, "  ·  " GIRAOS_NOME "  ·  modo ", sizeof(top));
    kstd::strcat_safe(top, hal::boot_mode_name(), sizeof(top));
    g.text(px(20), px(14), top, rgba(255, 255, 255, 200), F(Type::body_med), sw() / 2);
    int32_t ix = sw() - px(36);
    g.icon(ix, px(12), px(18), gfont::ICON_POWER, rgba(255, 255, 255, 210)); ix -= px(30);
    g.icon(ix, px(12), px(18), gfont::ICON_VOLUME, rgba(255, 255, 255, 210)); ix -= px(30);
    g.icon(ix, px(12), px(18), gfont::ICON_WIFI, rgba(255, 255, 255, net::stack().up() ? 220 : 95));
    {
        char bat[24];
        power::manager().format_topbar(bat, sizeof(bat));
        Font bf = F(Type::caption);
        int32_t bw = g.text_width(bat, bf) + px(14);
        Rect br = {ix - bw - px(10), px(11), bw, px(20)};
        g.fill_round(br, px(10), rgba(255, 255, 255, 36));
        g.text_center(br, bat, rgba(255, 255, 255, 235), bf);
    }
    // data acima do horario (estilo macOS)
    bool small = sh() * 100 / ui_pct_ < 640;
    Font big{static_cast<uint16_t>(px(small ? 72 : 104)), Weight::LIGHT, false};
    int32_t cy = sh() / 2 - px(small ? 130 : 200);
    g.text_center({0, cy, sw(), px(28)}, date, rgba(255, 255, 255, 230), F(Font{17, Weight::MEDIUM, false}));
    g.text_center({0, cy + px(28), sw(), px(small ? 84 : 120)}, hm, white, big);
    // usuario (suporta foto estatica e GIF animado em tempo real)
    int32_t av = px(84);
    int32_t ay = sh() - px(small ? 210 : 260);
    Rect avatar = {(sw() - av) / 2, ay, av, av};
    g.shadow(avatar, av / 2, px(18), 90, px(4));
    draw_avatar(g, avatar, theme_.accent, F(Font{30, Weight::SEMIBOLD, false}));
    if (user_profile().is_animated())
        g.stroke_round(avatar.inset(-px(2)), (av + px(4)) / 2, with_alpha(theme_.accent, 210), 2.0f);
    lock_avatar_ = avatar;
    g.text_center({0, avatar.bottom() + px(12), sw(), px(26)}, user_profile().name, white, F(Type::subtitle));
    int32_t bw = px(240), bh = px(40);
    Rect btn = {(sw() - bw) / 2, avatar.bottom() + px(48), bw, bh};
    bool hv = ui_.hot(btn, Hit::LOCK_BTN);
    g.acrylic(btn, bh / 2, rgba(255, 255, 255, hv ? 90 : 55));
    g.stroke_round(btn, bh / 2, rgba(255, 255, 255, 90));
    g.text_center(btn, "Entrar", white, F(Type::body_med));
    g.icon(btn.right() - px(32), btn.y + (bh - px(18)) / 2, px(18), gfont::ICON_CHEV_RIGHT, white);
    g.text_center({0, sh() - px(40), sw(), px(20)}, hal::has_mouse() ? "Pressione Enter ou clique para entrar" : "Pressione Enter para entrar",
                  rgba(255, 255, 255, 170), F(Type::caption));
}

// ================================================================ desktop
inline void DesktopEnvironment::render_desktop(Compositor& g) {
    ui_.hot(g.screen(), Hit::DESKTOP_BG, 0);
    render_desktop_icons(g);
    int f = focused();
    for (int i = 0; i < WIN_COUNT; ++i) {
        int id = order_[i];
        const Window& w = windows_[id];
        if (!w.open || w.desktop != desk_) continue;
        if (w.minimized && w.anim != 4) continue;
        render_window(g, id, id == f);
    }
    if (snap_preview_ >= 0 && drag_win_ >= 0) {
        Rect s = snap_rect(snap_preview_).inset(px(4));
        g.acrylic(s, px(12), with_alpha(theme_.accent, 50));
        g.stroke_round(s, px(12), with_alpha(theme_.accent, 200), 2.0f);
    }
    render_menubar(g);
    render_dock(g);
    render_notes_toasts(g);
    if (pet_.cfg.enabled && screen_ == SystemScreen::DESKTOP) pet_.render(g, theme_, ui_pct_, F(Type::caption), F(Type::body));
    if (popup_ != Popup::NONE) render_popup(g);
    if (overlay_ != Overlay::NONE) render_overlay(g);
}

// [v2.2 fix] Teclado virtual ABNT2 como overlay na parte inferior da tela.
// Desenha as 6 fileiras de vkeyboard::row() com os rotulos do layout;
// Shift/Caps/AltGr ativos usam a cor de destaque e o acento morto
// pendente ganha borda de destaque. A geometria vem de
// vkeyboard_key_rect() — a mesma do hit-test — entao o que se ve e o
// que se toca. O dock fica coberto pelo teclado enquanto ele esta
// visivel (comportamento padrao de teclado virtual).
inline void DesktopEnvironment::render_vkeyboard(Compositor& g) {
    Rect kb = vkeyboard_rect();
    vkbd_rect_ = kb;
    g.fill_rect(kb, with_alpha(theme_.window_alt, 245));
    g.hline(kb.x, kb.right(), kb.y, theme_.divider);
    Font lf = F(Type::body);
    for (int r = 0; r < vkeyboard::ROW_COUNT; ++r) {
        int n = 0;
        const vkeyboard::KeyDef* keys = vkeyboard::row(vkbd_.layer(), r, n);
        for (int c = 0; c < n; ++c) {
            Rect kr;
            if (!vkeyboard_key_rect(kb, r, c, kr)) continue;
            const vkeyboard::KeyDef& k = keys[c];
            bool active = (k.special == vkeyboard::Special::SHIFT && vkbd_.shift()) ||
                          (k.special == vkeyboard::Special::CAPS && vkbd_.caps()) ||
                          (k.special == vkeyboard::Special::ALTGR && vkbd_.altgr());
            bool dead = (k.special == vkeyboard::Special::DEAD_ACUTE && vkbd_.dead_pending() == vkeyboard::DEAD_ACUTE) ||
                        (k.special == vkeyboard::Special::DEAD_GRAVE && vkbd_.dead_pending() == vkeyboard::DEAD_GRAVE) ||
                        (k.special == vkeyboard::Special::DEAD_CIRC && vkbd_.dead_pending() == vkeyboard::DEAD_CIRC) ||
                        (k.special == vkeyboard::Special::DEAD_TILDE && vkbd_.dead_pending() == vkeyboard::DEAD_TILDE) ||
                        (k.special == vkeyboard::Special::DEAD_DIAERESIS && vkbd_.dead_pending() == vkeyboard::DEAD_DIAERESIS);
            Color fill = active ? theme_.accent : (k.special == vkeyboard::Special::SPACE ? theme_.input : theme_.card);
            g.fill_round(kr, px(6), fill);
            if (dead) g.stroke_round(kr, px(6), theme_.accent, 2.0f);
            else g.stroke_round(kr, px(6), theme_.border, 1.0f);
            Color fg = active ? theme_.on_accent : theme_.text;
            g.text_center(kr, k.label, fg, lf);
        }
    }
}

inline void DesktopEnvironment::render_desktop_icons(Compositor& g) {
    int dir = fs_->resolve("/apps", OmniFS::ROOT);
    if (dir < 0) return;
    kvec<int>& kids = scratch_;
    fs_->children_of(dir, kids);
    Rect wa = work_area();
    int32_t cw = px(88), ch = px(92), isz = px(52);
    int32_t x = wa.right() - cw - px(8), y = wa.y + px(8);
    Font lf = F(Type::caption);
    for (size_t i = 0; i < kids.size; ++i) {
        const OmniNode& n = fs_->node(kids[i]);
        if (n.is_dir) continue;
        if (y + ch > wa.bottom()) { y = wa.y + px(8); x -= cw + px(6); if (x < wa.x) break; }
        Rect cell = {x, y, cw, ch};
        bool hv = ui_.hot(cell, Hit::APP_ICON, kids[i]);
        if (hv || last_icon_ == kids[i]) g.fill_round(cell, px(8), rgba(255, 255, 255, hv ? 36 : 26));
        uint32_t h = 2166136261u;
        for (const char* p = n.name; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 16777619u; }
        Color top = rgba(static_cast<uint8_t>(90 + (h & 0x7F)), static_cast<uint8_t>(90 + ((h >> 8) & 0x7F)), static_cast<uint8_t>(140 + ((h >> 16) & 0x5F)));
        ui_.app_icon({x + (cw - isz) / 2, y + px(6), isz, isz}, gfont::ICON_PACKAGE, top, darken(top, 110));
        char label[40];
        kstd::strcpy_safe(label, n.name, sizeof(label));
        for (char* p = label; *p; ++p) if (*p == '.') { *p = 0; break; }
        Rect lr = {x + px(2), y + px(6) + isz + px(6), cw - px(4), px(16)};
        g.text_center(lr.offset(0, 1), label, rgba(0, 0, 0, 140), lf);
        g.text_center(lr, label, rgba(255, 255, 255), lf);
        y += ch + px(4);
    }
}

// ================================================================ barra de menus
inline void DesktopEnvironment::render_menubar(Compositor& g) {
    Rect bar = {0, 0, sw(), MB()};
    bool glass = settings_->transparency && !power::manager().saver_mode();
    if (glass) g.acrylic(bar, 0, theme_.bar_tint);
    else g.fill_rect(bar, with_alpha(theme_.window_alt, 255));
    g.hline(0, sw(), MB() - 1, theme_.divider);
    Color fg = theme_.text;
    Font bf = F(Type::body);
    int32_t x = px(10);
    // logo (menu do sistema) — usa ui_.logo() (4 circulos leves em vez de 80 arestas)
    Rect lr = {x, px(3), px(34), MB() - px(6)};
    bool lh = ui_.hot(lr, Hit::MENUBAR_LOGO);
    if (lh || popup_ == Popup::LOGO_MENU) g.fill_round(lr, px(5), theme_.hover);
    ui_.logo(lr.x + (lr.w - px(18)) / 2, lr.y + (lr.h - px(18)) / 2, px(18));
    x = lr.right() + px(6);
    int f = focused();
    const char* app = f >= 0 ? app_info(f).name : "Área de Trabalho";
    Font bold = F(Type::body_bold);
    x = g.text(x, g.vcenter(bar, bold), app, fg, bold) + px(14);
    static constexpr const char* MENUS[5] = {"Arquivo", "Editar", "Exibir", "Janela", "Ajuda"};
    bool narrow = sw() * 100 / ui_pct_ < 900;
    for (int i = 0; i < 5 && !narrow; ++i) {
        int32_t w = g.text_width(MENUS[i], bf) + px(18);
        Rect mr = {x, px(3), w, MB() - px(6)};
        bool hv = ui_.hot(mr, Hit::MENUBAR_MENU, i);
        if ((popup_ == Popup::APP_MENU && menu_open_ == i) || hv) g.fill_round(mr, px(5), theme_.hover);
        g.text_center(mr, MENUS[i], fg, bf);
        x += w;
    }
    // direita: relogio, central de controle, busca, volume, rede, bateria/energia, metricas
    wallclock::DateTime dt = Shell::now_local(*info_, *settings_, stats_->uptime_sec);
    static constexpr const char* WD[7] = {"dom", "seg", "ter", "qua", "qui", "sex", "sáb"};
    static constexpr const char* MO[12] = {"jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez"};
    // data em peso normal + hora em negrito com algarismos tabulares (nao "pula")
    char date[24];
    kstd::strcpy_safe(date, WD[dt.weekday % 7], sizeof(date));
    kstd::strcat_safe(date, " ", sizeof(date));
    kstd::cat_u64(date, dt.day, sizeof(date));
    kstd::strcat_safe(date, " ", sizeof(date));
    kstd::strcat_safe(date, MO[(dt.month + 11) % 12], sizeof(date));
    char hm[8];
    wallclock::format_hms(dt, hm, sizeof(hm), false);
    Font tf = F(Type::body_bold);
    tf.tnum = true;
    int32_t dw = g.text_width(date, bf), tw = g.text_width(hm, tf), sp = px(8);
    int32_t rx = sw() - px(8);
    int32_t cw = dw + sp + tw + px(16);
    Rect cr = {rx - cw, px(3), cw, MB() - px(6)};
    bool ch = ui_.hot(cr, Hit::STATUS_CLOCK);
    if (ch || popup_ == Popup::CALENDAR) g.fill_round(cr, px(5), theme_.hover);
    int32_t ty = g.vcenter(cr, bf);
    g.text(cr.x + px(8), ty, date, theme_.text2, bf);
    g.text(cr.x + px(8) + dw + sp, g.vcenter(cr, tf), hm, fg, tf);
    rx = cr.x - px(2);
    auto status_icon = [&](uint16_t ic, Hit k, bool on = true) {
        Rect r = {rx - px(30), px(3), px(30), MB() - px(6)};
        bool hv = ui_.hot(r, k);
        if (hv || (k == Hit::STATUS_CC && popup_ == Popup::CONTROL) || (k == Hit::STATUS_SEARCH && popup_ == Popup::SPOTLIGHT)) g.fill_round(r, px(5), theme_.hover);
        Color c = fg;
        if (!on) c.a = static_cast<uint8_t>(c.a * 2 / 5);   // apagado: sem endereco IP
        g.icon_center(r, px(16), ic, c);
        rx = r.x;
        return r;
    };
    // icone da Central de Controle: duas chaves estilizadas
    {
        Rect r = {rx - px(30), px(3), px(30), MB() - px(6)};
        bool hv = ui_.hot(r, Hit::STATUS_CC);
        if (hv || popup_ == Popup::CONTROL) g.fill_round(r, px(5), theme_.hover);
        int32_t pw = px(14), ph = px(6);
        Rect p1 = {r.x + (r.w - pw) / 2, r.y + r.h / 2 - ph - px(1), pw, ph};
        Rect p2 = {p1.x, r.y + r.h / 2 + px(1), pw, ph};
        g.stroke_round(p1, ph / 2, fg, 1.3f);
        g.stroke_round(p2, ph / 2, fg, 1.3f);
        g.fill_circle(p1.x + ph * 0.5f, p1.y + ph * 0.5f, ph * 0.38f, fg);
        g.fill_circle(p2.right() - ph * 0.5f, p2.y + ph * 0.5f, ph * 0.38f, fg);
        rx = r.x;
    }
    if (rec_.active()) {   // v1.12: indicador de gravacao (clique para parar), como no macOS
        uint64_t sec = rec_.elapsed_ms(now_ms_) / 1000;
        char t[16] = "";
        kstd::cat_u64(t, sec / 60, sizeof(t)); kstd::strcat_safe(t, ":", sizeof(t)); kstd::cat_u64_pad(t, sec % 60, 2, sizeof(t));
        Font cf = F(Type::caption);
        int32_t tw2 = g.text_width(t, cf);
        Rect r = {rx - (tw2 + px(30)), px(4), tw2 + px(26), MB() - px(8)};
        ui_.hot(r, Hit::STATUS_REC);
        g.fill_round(r, r.h / 2, rgba(220, 38, 38, 230));
        g.fill_circle(static_cast<float>(r.x + px(10)), static_cast<float>(r.y + r.h / 2), static_cast<float>(px(3)), rgba(255, 255, 255, 255));
        g.text(r.x + px(18), g.vcenter(r, cf), t, rgba(255, 255, 255, 255), cf);
        rx = r.x - px(4);
    }
    status_icon(gfont::ICON_SEARCH, Hit::STATUS_SEARCH);
    status_icon(gfont::ICON_VOLUME, Hit::STATUS_VOL);
    status_icon(gfont::ICON_WIFI, Hit::STATUS_NET, net::stack().up());
    // Indicador real de bateria / energia (clique abre Ajustes > Energia e Bateria)
    {
        const auto& ps = power::manager().snapshot();
        char bat[20];
        power::manager().format_topbar(bat, sizeof(bat));
        Font cf = F(Type::caption);
        int32_t bw_glyph = ps.has_battery ? px(22) : px(14);
        int32_t lw = g.text_width(bat, cf);
        int32_t pw = bw_glyph + lw + px(14);
        Rect pr = {rx - pw, px(3), pw, MB() - px(6)};
        if (pr.x > x + px(8)) {
            bool hv = ui_.hot(pr, Hit::STATUS_POWER);
            if (hv) g.fill_round(pr, px(5), theme_.hover);
            if (ps.has_battery) {
                Rect body = {pr.x + px(5), pr.y + (pr.h - px(11)) / 2, px(18), px(11)};
                g.stroke_round(body, px(2), fg, 1.2f);
                g.fill_rect(body.right(), body.y + px(3), px(2), px(5), fg);
                int32_t pct = ps.pct >= 0 ? ps.pct : 100;
                Color fc = (ps.state == power::State::CHARGING || ps.state == power::State::FULL) ? theme_.green :
                           (pct <= 20 ? theme_.red : (ps.profile == power::Profile::POWER_SAVER ? theme_.orange : fg));
                int32_t fw = static_cast<int32_t>((body.w - px(4)) * pct / 100);
                if (fw > 0) g.fill_rect(body.x + px(2), body.y + px(2), fw, body.h - px(4), fc);
                g.text(body.right() + px(5), g.vcenter(pr, cf), bat, fg, cf);
            } else {
                Color ic = ps.profile == power::Profile::POWER_SAVER ? theme_.orange : (ps.profile == power::Profile::PERFORMANCE ? theme_.accent : fg);
                g.icon(pr.x + px(4), pr.y + (pr.h - px(13)) / 2, px(13), gfont::ICON_POWER, ic);
                g.text(pr.x + px(19), g.vcenter(pr, cf), bat, theme_.text2, cf);
            }
            rx = pr.x - px(2);
        }
    }
    if (settings_->show_fps) {
        char m[48] = "";
        kstd::cat_u64(m, stats_->fps, sizeof(m)); kstd::strcat_safe(m, " FPS · CPU ", sizeof(m));
        kstd::cat_u64(m, stats_->cpu_pct_x10 / 10, sizeof(m)); kstd::strcat_safe(m, "%", sizeof(m));
        int32_t w = g.text_width(m, F(Type::caption));
        if (rx - w - px(12) > x) g.text(rx - w - px(10), g.vcenter(bar, F(Type::caption)), m, theme_.text2, F(Type::caption));
    }
    // indicador de area de trabalho virtual
    if (desk_count_ > 1 && !narrow) {
        char d[16] = "";
        kstd::cat_u64(d, static_cast<uint64_t>(desk_ + 1), sizeof(d));
        kstd::strcat_safe(d, "/", sizeof(d));
        kstd::cat_u64(d, static_cast<uint64_t>(desk_count_), sizeof(d));
        int32_t w = g.text_width(d, F(Type::caption)) + px(12);
        int32_t dx = rx - w - px(settings_->show_fps ? 130 : 10);
        if (dx > x) {
            Rect dr = {dx, px(7), w, MB() - px(14)};
            g.stroke_round(dr, px(4), theme_.text2);
            g.text_center(dr, d, theme_.text2, F(Type::caption));
        }
    }
}

// ================================================================ dock (pilula inferior + aba de pesquisa)
inline void DesktopEnvironment::render_dock(Compositor& g) {
    static constexpr uint8_t PIN[] = {WIN_EXPLORER, WIN_BROWSER, WIN_TERMINAL, WIN_IDE, WIN_NOTES, WIN_PLAYER, WIN_CALC, WIN_PAINT, WIN_TASKS, WIN_SETTINGS};
    constexpr int NPIN = static_cast<int>(sizeof(PIN));
    int items[WIN_COUNT + 3];
    int n = 0;
    items[n++] = -1; // Iniciar
    items[n++] = -2; // Aba de pesquisa integrada na pilula inferior (v1.4)
    for (int i = 0; i < NPIN; ++i) items[n++] = PIN[i];
    int sep = n;
    for (int id = 0; id < WIN_COUNT; ++id) {
        bool pinned = false;
        for (int i = 0; i < NPIN; ++i) if (PIN[i] == id) pinned = true;
        if (!pinned && windows_[id].open) items[n++] = id;
    }
    int32_t base = DOCK_ICON(), gap = px(8), pad = px(16);
    bool wide_search = (sw() * 100 / ui_pct_) >= 960;
    int32_t search_w = wide_search ? px(154) : base;
    auto calc_need = [&](int32_t b, int32_t sw_item) {
        return (n - 1) * b + sw_item + (n - 1) * gap + 2 * pad + (sep < n ? px(14) : 0);
    };
    int32_t need = calc_need(base, search_w);
    if (need > sw() - px(16)) {
        wide_search = false;
        search_w = base;
        need = calc_need(base, search_w);
    }
    if (need > sw() - px(16)) {
        base = kstd::max_i32(px(28), (sw() - px(16) - 2 * pad - (n - 1) * gap - (sep < n ? px(14) : 0)) / n);
        search_w = base;
        need = calc_need(base, search_w);
    }
    int32_t dh = base + px(18);
    int32_t pill = dh / 2;   // formato pilula: raio = metade da altura
    Rect dock = {(sw() - need) / 2, sh() - dh - px(10), need, dh};
    dock_zone_ = {dock.x - base, dock.y - base, dock.w + 2 * base, dock.h + base + px(8)};
    bool mag = settings_->dock_magnify && dock_zone_.contains(cursor_x_, cursor_y_) && popup_ == Popup::NONE && overlay_ == Overlay::NONE;
    dock_was_magnified_ = mag;
    g.shadow(dock, pill, px(26), 100, px(8));
    if (settings_->transparency) g.acrylic(dock, pill, theme_.dock_tint);
    else g.fill_round(dock, pill, theme_.window_alt);
    // brilho superior sutil (vidro) + contorno
    g.stroke_round(dock.inset(1), pill - 1, with_alpha(rgba(255, 255, 255), theme_.dark ? 22 : 60));
    g.stroke_round(dock, pill, theme_.border_strong);
    int f = focused();
    int32_t x = dock.x + pad;
    Font tf = F(Type::caption);
    int tip = -3;
    Rect tip_r{0, 0, 0, 0};
    for (int i = 0; i < n; ++i) {
        if (i == sep && sep < n) { g.vline(x + px(3), dock.y + px(12), dock.bottom() - px(12), theme_.border_strong); x += px(14); }
        int id = items[i];
        int32_t item_w = (id == -2) ? search_w : base;
        float scale = 1.0f;
        float cxi = x + item_w * 0.5f;
        if (mag && id != -2) {
            float d = (cursor_x_ - cxi) / (base * 1.7f);
            float e = 1.0f - d * d;
            if (e > 0) scale = 1.0f + 0.42f * e * e;
        }
        int32_t sz = static_cast<int32_t>(base * scale);
        Rect ir = {static_cast<int32_t>(cxi) - sz / 2, dock.bottom() - px(8) - sz, sz, sz};
        Rect hot_r = {x - gap / 2, dock.y, item_w + gap, dock.h};
        bool hv;
        if (id == -1) {
            hv = ui_.hot(hot_r, Hit::DOCK_START);
            g.shadow(ir, sz * 23 / 100, kstd::max_i32(2, sz / 8), 60, kstd::max_i32(1, sz / 24));
            g.fill_round_vgradient(ir, sz * 23 / 100, theme_.dark ? rgba(70, 70, 82) : rgba(255, 255, 255), theme_.dark ? rgba(32, 32, 40) : rgba(226, 228, 236));
            g.stroke_round(ir, sz * 23 / 100, theme_.border_strong);
            pinwheel(g, ir.x + sz * 0.5f, ir.y + sz * 0.5f, sz * 0.78f, 0);
            if (hv) { tip = -1; tip_r = ir; }
        } else if (id == -2) {
            // Aba de pesquisa embutida na pilula inferior
            int32_t sh_h = wide_search ? kstd::max_i32(px(34), base - px(8)) : base;
            Rect sr = {x, dock.y + (dock.h - sh_h) / 2, item_w, sh_h};
            int32_t srad = sh_h / 2;
            hv = ui_.hot(hot_r, Hit::DOCK_SEARCH);
            bool active = popup_ == Popup::DOCK_SEARCH;
            Color bg = active ? with_alpha(theme_.accent, theme_.dark ? 64 : 44)
                              : (hv ? theme_.card_hover : (theme_.dark ? rgba(255, 255, 255, 22) : rgba(255, 255, 255, 190)));
            g.fill_round(sr, srad, bg);
            g.stroke_round(sr, srad, active ? theme_.accent : theme_.border_strong, active ? 1.6f : 1.0f);
            if (wide_search) {
                g.icon(sr.x + px(12), sr.y + (sr.h - px(16)) / 2, px(16), gfont::ICON_SEARCH, active ? theme_.accent_text : theme_.text2);
                const char* txt = (active && dock_q_[0]) ? dock_q_ : "Pesquisar";
                g.text(sr.x + px(34), g.vcenter(sr, F(Type::body)), txt, (active && dock_q_[0]) ? theme_.text : theme_.text3, F(Type::body), sr.w - px(44));
            } else {
                g.icon_center(sr, kstd::max_i32(px(16), sr.w * 46 / 100), gfont::ICON_SEARCH, active ? theme_.accent_text : theme_.text);
            }
            if (hv) { tip = -2; tip_r = sr; }
        } else {
            const AppInfo& ai = app_info(id);
            hv = ui_.hot(hot_r, Hit::DOCK, id);
            ui_.app_icon(ir, ai.icon, ai.top, ai.bottom);
            if (hv && ui_.is_pressed(Hit::DOCK, id)) g.fill_round(ir, sz * 23 / 100, rgba(0, 0, 0, 60));
            if (windows_[id].open) {
                bool act = f == id;
                g.fill_circle(cxi, static_cast<float>(dock.bottom() - px(4)), static_cast<float>(px(act ? 3 : 2)), act ? theme_.accent : theme_.text2);
            }
            if (hv) { tip = id; tip_r = ir; }
        }
        x += item_w + gap;
    }
    // dica com o nome (estilo macOS)
    if (tip != -3 && popup_ == Popup::NONE) {
        const char* name = tip == -1 ? "Iniciar" : (tip == -2 ? "Pesquisar" : app_info(tip).name);
        int32_t w = g.text_width(name, tf) + px(18), h = px(24);
        Rect tr = {tip_r.x + tip_r.w / 2 - w / 2, tip_r.y - h - px(10), w, h};
        tr.x = kstd::clamp_i32(tr.x, px(4), sw() - w - px(4));
        g.shadow(tr, px(6), px(8), 60, px(2));
        g.acrylic(tr, px(6), theme_.menu_tint);
        g.stroke_round(tr, px(6), theme_.border);
        g.text_center(tr, name, theme_.text, tf);
    }
}

// ================================================================ janelas
inline void DesktopEnvironment::render_window(Compositor& g, int id, bool focus) {
    const Window& w = windows_[id];
    Rect r = w.r;
    int32_t rad = w.maximized ? px(8) : px(12);
    float t = anim_t(w);
    bool ghost = false;
    if (w.anim == 1 || w.anim == 4) { r = dk::scale_rect(r, 0.90f + 0.10f * dk::ease_out(t)); ghost = t < 1; }
    else if (w.anim == 2) { r = dk::scale_rect(r, 1.0f - 0.10f * dk::ease_out(t)); ghost = true; }
    else if (w.anim == 3) {
        Rect target = {sw() / 2 - px(24), sh() - px(60), px(48), px(48)};
        Rect d = hit_rect(Hit::DOCK, id);
        if (!d.empty()) target = d;
        r = dk::lerp_rect(r, target, dk::ease_out(t));
        ghost = true;
    }
    const AppInfo& ai = app_info(id);
    if (ghost) {
        // quadro de animacao: superficie + icone (barato, sem renderizar o conteudo)
        uint8_t a = static_cast<uint8_t>(w.anim == 2 || w.anim == 3 ? 255 - static_cast<int>(t * 200) : 120 + static_cast<int>(t * 135));
        g.shadow(r, rad, px(20), static_cast<uint8_t>(a / 2), px(6));
        g.fill_round(r, rad, with_alpha(id == WIN_TERMINAL ? theme_.term_bg : theme_.window, a));
        g.stroke_round(r, rad, theme_.border);
        int32_t isz = kstd::min_i32(px(64), kstd::min_i32(r.w, r.h) / 2);
        if (isz > px(12)) ui_.app_icon({r.cx() - isz / 2, r.cy() - isz / 2, isz, isz}, ai.icon, ai.top, ai.bottom, false);
        return;
    }
    g.shadow(r, rad, focus ? px(36) : px(20), focus ? (theme_.dark ? 150 : 95) : (theme_.dark ? 90 : 55), focus ? px(12) : px(6));
    ui_.hot(r, Hit::WIN_BODY, id);
    Rect tb = {r.x, r.y, r.w, TB()};
    Color body = id == WIN_TERMINAL ? theme_.term_bg : theme_.window;
    if (settings_->transparency && focus) g.mica(tb, rad, theme_.titlebar_tint, corner::TOP);
    else g.fill_round(tb, rad, theme_.window_alt, corner::TOP);
    g.fill_round({r.x, r.y + TB(), r.w, r.h - TB()}, rad, body, corner::BOTTOM);
    g.hline(r.x + 1, r.right() - 1, r.y + TB() - 1, theme_.divider);
    ui_.hot(tb, Hit::WIN_TITLE, id);
    // semaforo estilo macOS
    static constexpr Color LIGHTS[3] = {{255, 95, 87, 255}, {254, 188, 46, 255}, {40, 200, 64, 255}};
    static constexpr Hit HITS[3] = {Hit::WIN_CLOSE, Hit::WIN_MIN, Hit::WIN_MAX};
    static constexpr uint16_t GLY[3] = {gfont::ICON_CLOSE, gfont::ICON_MINIMIZE, gfont::ICON_FULLSCREEN};
    bool group_hover = hover_.arg == id && (hover_.kind == Hit::WIN_CLOSE || hover_.kind == Hit::WIN_MIN || hover_.kind == Hit::WIN_MAX);
    for (int i = 0; i < 3; ++i) {
        float cx = static_cast<float>(r.x + px(20) + i * px(20)), cy = static_cast<float>(r.y + TB() / 2);
        float rr = static_cast<float>(px(6)) + 0.5f;
        Rect hr = {static_cast<int32_t>(cx - rr - px(3)), static_cast<int32_t>(cy - rr - px(4)), static_cast<int32_t>(2 * rr + px(6)), static_cast<int32_t>(2 * rr + px(8))};
        ui_.hot(hr, HITS[i], id);
        Color c = (focus || group_hover) ? LIGHTS[i] : (theme_.dark ? rgba(78, 78, 86) : rgba(206, 206, 212));
        g.fill_circle(cx, cy, rr, c);
        g.stroke_circle(cx, cy, rr - 0.5f, 1.0f, rgba(0, 0, 0, 40));
        if (group_hover) {
            int32_t gs = px(9);
            g.icon(static_cast<int32_t>(cx) - gs / 2, static_cast<int32_t>(cy) - gs / 2, gs, GLY[i], rgba(60, 20, 10, 200), Weight::BOLD);
        }
    }
    // titulo centralizado com icone
    Font tf = F(Type::body_med);
    const char* title = window_title(id);
    int32_t isz = px(16);
    int32_t tw = g.text_width(title, tf);
    int32_t avail = r.w - px(150);
    int32_t total = kstd::min_i32(tw, avail) + isz + px(8);
    int32_t tx = r.x + (r.w - total) / 2;
    if (tx < r.x + px(80)) tx = r.x + px(80);
    ui_.app_icon({tx, r.y + (TB() - isz) / 2, isz, isz}, ai.icon, ai.top, ai.bottom, false);
    g.text(tx + isz + px(8), g.vcenter(tb, tf), title, focus ? theme_.text : theme_.text2, tf, avail);
    // corpo
    Rect bd = {r.x + 1, r.y + TB(), r.w - 2, r.h - TB() - 1};
    Rect saved = g.clip();
    g.set_clip(bd.intersect(saved));
    if (id == WIN_EXPLORER) render_explorer(g, bd, focus);
    else if (id == WIN_TASKS) render_tasks(g, bd, focus);
    else if (id == WIN_IDE) ide_.render(g, bd, focus, theme_, S());
    else if (id == WIN_TERMINAL) render_terminal(g, bd, focus, id);
    else if (apps_[id]) apps_[id]->render(ui_, bd, focus);
    g.set_clip(saved);
    g.stroke_round(r, rad, focus ? theme_.border_strong : theme_.border);
    if (!w.maximized && !compact()) ui_.hot({r.right() - px(14), r.bottom() - px(14), px(16), px(16)}, Hit::WIN_RESIZE, id);
}

// ================================================================ explorador
inline void DesktopEnvironment::render_explorer(Compositor& g, Rect b, bool focus) {
    const Theme& t = theme_;
    Font bf = F(Type::body), cf = F(Type::caption);
    bool narrow = b.w < px(560);
    int32_t side_w = narrow ? 0 : px(190);
    // barra lateral translucida (Finder)
    if (side_w) {
        Rect side = {b.x, b.y, side_w, b.h};
        if (settings_->transparency) g.mica(side, 0, t.sidebar); else g.fill_rect(side, t.window_alt);
        g.vline(side.right() - 1, side.y, side.bottom(), t.divider);
        int32_t y = side.y + px(12);
        for (int i = 0; i < NLOC; ++i) {
            if (i == 0) { ui_.section(side.x + px(14), y, "FAVORITOS"); y += px(20); }
            if (i == 4) { y += px(6); ui_.section(side.x + px(14), y, "LOCAIS"); y += px(20); }
            Rect it = {side.x + px(8), y, side_w - px(16), px(28)};
            if (it.bottom() > side.bottom()) break;
            int d = fs_->resolve(loc_path(i), OmniFS::ROOT);
            bool cur = d >= 0 && d == exp_dir_;
            bool hv = ui_.hot(it, Hit::EXP_SIDE, i);
            if (cur) g.fill_round(it, px(6), focus ? t.selected : t.hover);
            else if (hv) g.fill_round(it, px(6), t.hover);
            g.icon(it.x + px(8), it.y + (it.h - px(16)) / 2, px(16), loc_icon(i), cur ? (t.dark ? t.accent_text : t.accent) : t.accent);
            g.text(it.x + px(32), g.vcenter(it, bf), loc_name(i), t.text, bf, it.w - px(36));
            y += px(30);
        }
    }
    Rect main = {b.x + side_w, b.y, b.w - side_w, b.h};
    // barra de ferramentas
    int32_t th = px(46);
    Rect tbr = {main.x, main.y, main.w, th};
    g.fill_rect(tbr, t.window);
    g.hline(main.x, main.right(), tbr.bottom() - 1, t.divider);
    int32_t bx = main.x + px(8), by = tbr.y + (th - px(28)) / 2, bs = px(28);
    ui_.icon_button({bx, by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::EXP_BACK); bx += bs + px(2);
    ui_.icon_button({bx, by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::EXP_FWD); bx += bs + px(2);
    ui_.icon_button({bx, by, bs, bs}, gfont::ICON_ARROW_UP, Hit::EXP_UP); bx += bs + px(8);
    int32_t rx = main.right() - px(8);
    ui_.icon_button({rx - bs, by, bs, bs}, gfont::ICON_TRASH, Hit::EXP_DEL); rx -= bs + px(2);
    ui_.icon_button({rx - bs, by, bs, bs}, gfont::ICON_FOLDER, Hit::EXP_MKDIR); rx -= bs + px(2);
    ui_.icon_button({rx - bs, by, bs, bs}, gfont::ICON_PLUS, Hit::EXP_NEW); rx -= bs + px(8);
    if (main.w >= px(520)) {
        int32_t sw_ = kstd::min_i32(px(180), main.w / 4);
        Rect sr = {rx - sw_, by, sw_, bs};
        ui_.hot(sr, Hit::EXP_SEARCH);
        ui_.text_field(sr, exp_filter_, "Buscar", exp_search_focus_ && focus, gfont::ICON_SEARCH, !caret_phase_);
        rx = sr.x - px(8);
        ui_.icon_button({rx - bs, by, bs, bs}, gfont::ICON_APPS, Hit::EXP_VIEW, 1, exp_view_ == 1); rx -= bs + px(2);
        ui_.icon_button({rx - bs, by, bs, bs}, gfont::ICON_LIST, Hit::EXP_VIEW, 0, exp_view_ == 0); rx -= bs + px(8);
    }
    // caminho (breadcrumb)
    char p[160];
    fs_->build_path(exp_dir_, p, sizeof(p));
    const char* leaf = fs_->node(exp_dir_).name;
    if (exp_dir_ == OmniFS::ROOT) leaf = "Raiz";
    Font bb = F(Type::body_bold);
    int32_t lx = g.text(bx, g.vcenter(tbr, bb) - px(7), leaf, t.text, bb, kstd::max_i32(0, rx - bx));
    (void)lx;
    g.text(bx, g.vcenter(tbr, cf) + px(8), p, t.text3, cf, kstd::max_i32(0, rx - bx));
    // painel de visualizacao (largo)
    bool show_prev = main.w >= px(760);
    int32_t prev_w = show_prev ? px(240) : 0;
    int32_t status_h = px(26);
    Rect content = {main.x, tbr.bottom(), main.w - prev_w, main.bottom() - tbr.bottom() - status_h};
    kvec<int>& entries = scratch_;
    int32_t n = exp_list(entries);
    if (exp_sel_pos(entries.data, n) < 0 && n > 0 && exp_sel_ != -1) exp_sel_ = -1;
    Rect saved = g.clip();
    g.set_clip(content.intersect(saved));
    if (exp_view_ == 0) {
        // lista com colunas clicaveis (ordenacao)
        int32_t rh = px(28);
        Rect hdr = {content.x + px(12), content.y + px(6), content.w - px(24), px(20)};
        int32_t col_size = content.w >= px(420) ? px(90) : 0;
        int32_t col_type = content.w >= px(360) ? px(110) : 0;
        int32_t name_w = hdr.w - col_size - col_type;
        auto col_hdr = [&](Rect hr, const char* lbl, int col, bool right_align) {
            bool hv = ui_.hot(hr, Hit::EXP_SORT, col);
            char buf[32];
            kstd::strcpy_safe(buf, lbl, sizeof(buf));
            if (exp_sort_col_ == col) kstd::strcat_safe(buf, exp_sort_desc_ ? " ▼" : " ▲", sizeof(buf));
            Color c = (exp_sort_col_ == col || hv) ? t.text : t.text3;
            if (right_align) g.text_right(hr.right(), hr.y, buf, c, cf);
            else g.text(hr.x, hr.y, buf, c, cf);
        };
        col_hdr({hdr.x + px(28), hdr.y, kstd::max_i32(px(40), name_w - px(32)), hdr.h}, "Nome", 0, false);
        if (col_type) col_hdr({hdr.x + name_w, hdr.y, col_type - px(4), hdr.h}, "Tipo", 1, false);
        if (col_size) col_hdr({hdr.right() - col_size, hdr.y, col_size, hdr.h}, "Tamanho", 2, true);
        Rect rows = {content.x + px(6), hdr.bottom() + px(2), content.w - px(12), content.bottom() - hdr.bottom() - px(4)};
        exp_visible_rows_ = kstd::max_i32(1, rows.h / rh);
        exp_scroll_ = kstd::clamp_i32(exp_scroll_, 0, kstd::max_i32(0, n - exp_visible_rows_));
        if (n == 0) g.text_center({rows.x, rows.y + px(30), rows.w, px(24)}, exp_filter_[0] ? "Nenhum item corresponde à busca" : "Pasta vazia — N cria um arquivo", t.text3, bf);
        for (int32_t i = exp_scroll_; i < n && i < exp_scroll_ + exp_visible_rows_; ++i) {
            int idx = entries[i];
            const OmniNode& nd = fs_->node(idx);
            Rect row = {rows.x, rows.y + (i - exp_scroll_) * rh, rows.w - px(8), rh - px(2)};
            bool sel = idx == exp_sel_;
            bool hv = ui_.hot(row, Hit::EXP_ROW, idx);
            ui_.row_bg(row, sel, hv, focus);
            archive::TypeInfo ti = nd.is_dir ? archive::TypeInfo{archive::Kind::UNKNOWN, "Pasta", "pasta"} : apps::type_of(*fs_, idx);
            if (!nd.is_dir && img::is_image_name(nd.name)) ti = archive::TypeInfo{archive::Kind::BINARY, "Imagem", "imagem"};
            Color ic = nd.is_dir ? (t.dark ? rgba(100, 170, 255) : rgba(40, 120, 230)) : category_color(ti.category);
            g.icon(row.x + px(8), row.y + (row.h - px(16)) / 2, px(16), category_icon(ti.category, nd.is_dir), ic);
            g.text(row.x + px(32), g.vcenter(row, bf), nd.name, t.text, bf, name_w - px(36));
            if (col_type) g.text(hdr.x + name_w, g.vcenter(row, cf), nd.is_dir ? "Pasta" : (nd.system_protected ? "Sistema" : ti.label), t.text2, cf, col_type - px(8));
            if (col_size && !nd.is_dir) { char sz[24]; dk::fmt_size(nd.size_bytes, sz, sizeof(sz)); g.text_right(hdr.right(), g.vcenter(row, cf), sz, t.text2, cf); }
        }
        ui_.scrollbar({content.right() - px(7), rows.y, px(4), rows.h}, n, exp_visible_rows_, exp_scroll_);
    } else {
        // grade de icones
        int32_t cw = px(104), chh = px(100);
        int32_t cols = kstd::max_i32(1, (content.w - px(16)) / cw);
        exp_grid_cols_ = cols;
        int32_t rows_vis = kstd::max_i32(1, (content.h - px(8)) / chh);
        exp_visible_rows_ = rows_vis;
        int32_t total_rows = (n + cols - 1) / cols;
        exp_scroll_ = kstd::clamp_i32(exp_scroll_, 0, kstd::max_i32(0, total_rows - rows_vis));
        int32_t ox = content.x + (content.w - cols * cw) / 2;
        for (int32_t i = exp_scroll_ * cols; i < n && i < (exp_scroll_ + rows_vis) * cols; ++i) {
            int idx = entries[i];
            const OmniNode& nd = fs_->node(idx);
            int32_t r0 = i / cols - exp_scroll_, c0 = i % cols;
            Rect cell = {ox + c0 * cw + px(4), content.y + px(8) + r0 * chh, cw - px(8), chh - px(6)};
            bool sel = idx == exp_sel_;
            bool hv = ui_.hot(cell, Hit::EXP_ROW, idx);
            if (sel) g.fill_round(cell, px(8), focus ? t.selected : t.hover);
            else if (hv) g.fill_round(cell, px(8), t.hover);
            archive::TypeInfo ti = nd.is_dir ? archive::TypeInfo{archive::Kind::UNKNOWN, "Pasta", "pasta"} : apps::type_of(*fs_, idx);
            if (!nd.is_dir && img::is_image_name(nd.name)) ti = archive::TypeInfo{archive::Kind::BINARY, "Imagem", "imagem"};
            Color ic = nd.is_dir ? (t.dark ? rgba(100, 170, 255) : rgba(40, 120, 230)) : category_color(ti.category);
            int32_t is = px(44);
            g.icon(cell.x + (cell.w - is) / 2, cell.y + px(8), is, category_icon(ti.category, nd.is_dir), ic, Weight::MEDIUM);
            g.text_center({cell.x + px(4), cell.y + px(58), cell.w - px(8), px(20)}, nd.name, t.text, cf);
        }
    }
    g.set_clip(saved);
    // pre-visualizacao + inspetor SHA-256
    if (show_prev) {
        Rect pv = {content.right(), content.y, prev_w, content.h};
        g.fill_rect(pv, t.window_alt);
        g.vline(pv.x, pv.y, pv.bottom(), t.divider);
        if (fs_->is_valid(exp_sel_)) {
            const OmniNode& nd = fs_->node(exp_sel_);
            archive::TypeInfo ti = nd.is_dir ? archive::TypeInfo{archive::Kind::UNKNOWN, "Pasta", "pasta"} : apps::type_of(*fs_, exp_sel_);
            if (!nd.is_dir && img::is_image_name(nd.name)) ti = archive::TypeInfo{archive::Kind::BINARY, "Imagem", "imagem"};
            int32_t is = px(64);
            Color ic = nd.is_dir ? (t.dark ? rgba(100, 170, 255) : rgba(40, 120, 230)) : category_color(ti.category);
            g.icon(pv.x + (pv.w - is) / 2, pv.y + px(20), is, category_icon(ti.category, nd.is_dir), ic, Weight::MEDIUM);
            g.text_center({pv.x + px(10), pv.y + px(92), pv.w - px(20), px(22)}, nd.name, t.text, F(Type::body_bold));
            char info[96];
            if (nd.is_dir) { info[0] = 0; kstd::cat_u64(info, fs_->child_count(exp_sel_), sizeof(info)); kstd::strcat_safe(info, " itens", sizeof(info)); }
            else { kstd::strcpy_safe(info, ti.label, sizeof(info)); kstd::strcat_safe(info, " · ", sizeof(info)); char sz[24]; dk::fmt_size(nd.size_bytes, sz, sizeof(sz)); kstd::strcat_safe(info, sz, sizeof(info)); }
            g.text_center({pv.x + px(10), pv.y + px(116), pv.w - px(20), px(18)}, info, t.text2, cf);
            if (!nd.is_dir) {
                ui_.button({pv.x + px(16), pv.y + px(144), pv.w - px(32), px(30)}, "Abrir", Hit::EXP_OPEN, 0, Ui::Btn::PRIMARY);
                // SHA-256 resumido para arquivos <= 2 MiB (verificacao de integridade rapida)
                int32_t ty_prev = pv.y + px(184);
                if (nd.size_bytes <= (2ULL << 20)) {
                    uint8_t dig[32];
                    crypto::Sha256::hash(nd.content, static_cast<size_t>(nd.size_bytes), dig);
                    static constexpr char H[] = "0123456789abcdef";
                    char sh[32] = "SHA-256: ";
                    size_t p = 9;
                    for (int k = 0; k < 8 && p + 2 < sizeof(sh); ++k) { sh[p++] = H[dig[k] >> 4]; sh[p++] = H[dig[k] & 15]; }
                    sh[p] = 0;
                    kstd::strcat_safe(sh, "…", sizeof(sh));
                    g.text(pv.x + px(14), ty_prev, sh, t.text3, F(Font{11, Weight::REGULAR, true}), pv.w - px(28));
                    ty_prev += px(18);
                }
                Rect txt = {pv.x + px(14), ty_prev, pv.w - px(28), pv.bottom() - ty_prev - px(8)};
                Rect c2 = g.clip();
                g.set_clip(txt.intersect(c2));
                if (archive::looks_text(reinterpret_cast<const uint8_t*>(nd.content), nd.size_bytes < 512 ? nd.size_bytes : 512)) g.text_wrapped(txt, nd.content, t.text2, cf);
                else g.text_wrapped(txt, "Conteúdo binário — “Abrir” usa o aplicativo adequado.", t.text3, cf);
                g.set_clip(c2);
            }
        } else {
            g.text_center({pv.x, pv.y + pv.h / 2 - px(10), pv.w, px(20)}, "Nenhuma seleção", t.text3, bf);
        }
    }
    // barra de status
    Rect st = {main.x, main.bottom() - status_h, main.w, status_h};
    g.fill_rect(st, t.window_alt);
    g.hline(st.x, st.right(), st.y, t.divider);
    char s[96] = "";
    kstd::cat_u64(s, static_cast<uint64_t>(n), sizeof(s));
    kstd::strcat_safe(s, n == 1 ? " item" : " itens", sizeof(s));
    if (fs_->is_valid(exp_sel_)) { kstd::strcat_safe(s, " · selecionado: ", sizeof(s)); kstd::strcat_safe(s, fs_->node(exp_sel_).name, sizeof(s)); }
    g.text(st.x + px(12), g.vcenter(st, cf), s, t.text2, cf, st.w - px(24));
}

// ================================================================ monitor do sistema
inline void DesktopEnvironment::render_tasks(Compositor& g, Rect b, bool focus) {
    const Theme& t = theme_;
    Font bf = F(Type::body), cf = F(Type::caption), mf = F(Type::body_med);
    g.fill_rect(b, t.window);
    int32_t pad = px(14);
    static constexpr const char* TABS[3] = {"Processos", "Desempenho", "Sistema"};
    Rect seg = {b.x + (b.w - kstd::min_i32(px(360), b.w - 2 * pad)) / 2, b.y + px(10), kstd::min_i32(px(360), b.w - 2 * pad), px(30)};
    ui_.segmented(seg, TABS, 3, tm_tab_, Hit::TM_TAB);
    Rect area = {b.x + pad, seg.bottom() + px(12), b.w - 2 * pad, b.bottom() - seg.bottom() - px(12) - pad};
    const SovereignTask* tk = sched_->tasks();
    if (tm_sel_ < 0 || tm_sel_ >= static_cast<int32_t>(TaskScheduler::MAX_TASKS) || tk[tm_sel_].state == TaskState::UNUSED) {
        tm_sel_ = -1;
        for (size_t i = 0; i < TaskScheduler::MAX_TASKS; ++i) if (tk[i].state != TaskState::UNUSED) { tm_sel_ = static_cast<int32_t>(i); break; }
    }
    if (tm_tab_ == 0) {
        int32_t btn_h = px(30);
        Rect table = {area.x, area.y, area.w, area.h - btn_h - px(10)};
        ui_.card(table);
        bool wide = table.w >= px(520);
        int32_t c_cap = table.x + px(14), c_name = c_cap + px(64), c_state = c_name + px(170), c_cpu = c_state + px(110), c_prog = c_cpu + px(80);
        auto tm_hdr = [&](int32_t hx, int32_t hw, const char* lbl, int col) {
            bool hv = ui_.hot({hx, table.y + px(6), hw, px(24)}, Hit::TM_SORT, col);
            char buf[24];
            kstd::strcpy_safe(buf, lbl, sizeof(buf));
            if (tm_sort_col_ == col) kstd::strcat_safe(buf, tm_sort_desc_ ? " ▼" : " ▲", sizeof(buf));
            g.text(hx, table.y + px(10), buf, (tm_sort_col_ == col || hv) ? t.text : t.text3, cf);
        };
        tm_hdr(c_cap, px(60), "CAP", 0);
        tm_hdr(c_name, px(164), "Tarefa", 1);
        g.text(c_state, table.y + px(10), "Estado", t.text3, cf);
        tm_hdr(c_cpu, px(76), "CPU %", 2);
        if (wide) g.text(c_prog, table.y + px(10), "Progresso", t.text3, cf);
        g.hline(table.x + px(8), table.right() - px(8), table.y + px(32), t.divider);
        Rect rows = {table.x + px(4), table.y + px(36), table.w - px(8), table.h - px(40)};
        int32_t rh = px(28);
        int32_t visible_n = kstd::max_i32(1, rows.h / rh);
        int32_t order[TaskScheduler::MAX_TASKS];
        int32_t ntasks = 0;
        for (size_t i = 0; i < TaskScheduler::MAX_TASKS; ++i) if (tk[i].state != TaskState::UNUSED) order[ntasks++] = static_cast<int32_t>(i);
        if (tm_sort_col_ != 0 || tm_sort_desc_) {
            auto tcmp = [&](int32_t a, int32_t b) {
                int d = 0;
                if (tm_sort_col_ == 1) d = kstd::strcasecmp(tk[a].name, tk[b].name);
                else if (tm_sort_col_ == 2) d = tk[a].cpu_pct_x10 < tk[b].cpu_pct_x10 ? -1 : (tk[a].cpu_pct_x10 > tk[b].cpu_pct_x10 ? 1 : 0);
                else d = tk[a].cap_id < tk[b].cap_id ? -1 : (tk[a].cap_id > tk[b].cap_id ? 1 : 0);
                return tm_sort_desc_ ? (d > 0) : (d < 0);
            };
            for (int32_t i = 1; i < ntasks; ++i) {
                int32_t v = order[i], j = i;
                while (j > 0 && tcmp(v, order[j - 1])) { order[j] = order[j - 1]; --j; }
                order[j] = v;
            }
        }
        int32_t sel_rank = 0;
        for (int32_t k = 0; k < ntasks; ++k) if (order[k] == tm_sel_) { sel_rank = k; break; }
        if (sel_rank < tm_scroll_) tm_scroll_ = sel_rank;
        if (sel_rank >= tm_scroll_ + visible_n) tm_scroll_ = sel_rank - visible_n + 1;
        tm_scroll_ = kstd::clamp_i32(tm_scroll_, 0, kstd::max_i32(0, ntasks - visible_n));
        Rect saved = g.clip();
        g.set_clip(rows.intersect(saved));
        for (int32_t k = tm_scroll_; k < ntasks && k < tm_scroll_ + visible_n; ++k) {
            int32_t i = order[k];
            int32_t r = k - tm_scroll_;
            Rect row = {rows.x, rows.y + r * rh, rows.w, rh - px(2)};
            bool sel = i == tm_sel_;
            bool hv = ui_.hot(row, Hit::TM_ROW, i);
            ui_.row_bg(row, sel, hv, focus);
            int32_t y = g.vcenter(row, bf);
            char num[40];
            kstd::u64_to_str(tk[i].cap_id, num);
            g.text(c_cap, y, num, t.text2, bf);
            g.text(c_name, y, tk[i].name, t.text, mf, px(160));
            const char* st = Shell::state_name(tk[i]);
            Color sc = tk[i].kind == TaskKind::KERNEL ? t.text3 : tk[i].state == TaskState::FAULTED ? t.red : (tk[i].state == TaskState::PAUSED ? t.orange : t.green);
            g.fill_circle(static_cast<float>(c_state + px(4)), static_cast<float>(row.y + row.h / 2), static_cast<float>(px(3)), sc);
            g.text(c_state + px(12), y, st, t.text2, bf, px(96));
            num[0] = 0;
            kstd::cat_u64(num, tk[i].cpu_pct_x10 / 10, sizeof(num)); kstd::strcat_safe(num, ",", sizeof(num));
            kstd::cat_u64(num, tk[i].cpu_pct_x10 % 10, sizeof(num));
            g.text(c_cpu, y, num, t.text, bf);
            if (wide) { Shell::progress(tk[i], num, sizeof(num)); g.text(c_prog, y, num, t.text2, cf, table.right() - c_prog - px(10)); }
        }
        g.set_clip(saved);
        int32_t by = area.bottom() - btn_h;
        bool sel_paused = tm_sel_ >= 0 && tk[tm_sel_].state == TaskState::PAUSED;
        int32_t bw = px(130);
        ui_.button({area.x, by, bw, btn_h}, "Nova tarefa", Hit::TM_NEW, 0, Ui::Btn::PRIMARY, gfont::ICON_PLUS);
        ui_.button({area.x + bw + px(8), by, bw, btn_h}, sel_paused ? "Retomar" : "Pausar", Hit::TM_PAUSE, 0, Ui::Btn::SECONDARY, sel_paused ? gfont::ICON_PLAY : gfont::ICON_PAUSE);
        ui_.button({area.right() - bw, by, bw, btn_h}, "Encerrar", Hit::TM_KILL, 0, Ui::Btn::DANGER, gfont::ICON_CLOSE);
    } else if (tm_tab_ == 1) {
        // graficos de CPU e memoria
        int32_t gh = kstd::max_i32(px(90), (area.h - px(110)) / 2);
        auto chart = [&](Rect r, const uint8_t* hist, const char* title, uint32_t value_pct_x10, Color c) {
            ui_.card(r);
            char hdr[64];
            kstd::strcpy_safe(hdr, title, sizeof(hdr));
            kstd::strcat_safe(hdr, "  ", sizeof(hdr));
            kstd::cat_u64(hdr, value_pct_x10 / 10, sizeof(hdr)); kstd::strcat_safe(hdr, ",", sizeof(hdr));
            kstd::cat_u64(hdr, value_pct_x10 % 10, sizeof(hdr)); kstd::strcat_safe(hdr, "%", sizeof(hdr));
            g.text(r.x + px(14), r.y + px(10), hdr, t.text, F(Type::body_bold));
            Rect plot = {r.x + px(14), r.y + px(36), r.w - px(28), r.h - px(48)};
            for (int k = 1; k < 4; ++k) g.hline(plot.x, plot.right(), plot.y + plot.h * k / 4, t.divider);
            float px0 = 0, py0 = 0;
            for (int i = 0; i < 60; ++i) {
                float xx = plot.x + plot.w * i / 59.0f, yy = plot.bottom() - plot.h * hist[i] / 100.0f;
                g.fill_rect(static_cast<int32_t>(xx), static_cast<int32_t>(yy), kstd::max_i32(1, plot.w / 59 + 1), plot.bottom() - static_cast<int32_t>(yy), with_alpha(c, 40));
                if (i) g.line(px0, py0, xx, yy, 1.8f, c);
                px0 = xx; py0 = yy;
            }
        };
        chart({area.x, area.y, area.w, gh}, stats_->cpu_history, kt::available() ? "Processador (média das CPUs)" : "Processador", stats_->cpu_pct_x10, t.accent);
        if (kt::available()) {
            // uso de cada CPU na ultima janela de 1 s (ajusta largura dinamicamente para >4 CPUs sem cortar)
            const kt::System& ks = kt::sys();
            int32_t n = kstd::min_i32(static_cast<int32_t>(ks.ncpu), 16);
            int32_t avail_w = kstd::max_i32(px(80), area.w / 2 - px(20));
            int32_t gap = n > 8 ? px(4) : px(6);
            int32_t bw = kstd::clamp_i32((avail_w - (n - 1) * gap) / kstd::max_i32(1, n), px(22), px(54));
            int32_t bh = px(8);
            int32_t x0 = area.right() - px(14) - n * (bw + gap) + gap;
            for (int32_t c = 0; c < n; ++c) {
                const kt::Cpu& kc = ks.cpu[c];
                int32_t x = x0 + c * (bw + gap);
                char lb[16] = "C";
                kstd::cat_u64(lb, static_cast<uint64_t>(c), sizeof(lb));
                g.text(x, area.y + px(8), lb, t.text2, cf, bw);
                Rect bar = {x, area.y + px(26), bw, bh};
                g.fill_round(bar, bh / 2, t.divider);
                int32_t fw = static_cast<int32_t>(static_cast<int64_t>(bw) * (kc.online ? kc.busy_pct_x10 : 0) / 1000);
                if (fw > 0) g.fill_round({bar.x, bar.y, kstd::max_i32(bh, fw), bh}, bh / 2, kc.online ? t.accent : t.red);
            }
        }
        uint64_t cap = kheap().capacity();
        uint32_t mp = cap ? static_cast<uint32_t>(kheap().used() * 1000 / cap) : 0;
        chart({area.x, area.y + gh + px(10), area.w, gh}, mem_history_, "Memória (heap do kernel)", mp, t.purple);
        // indicadores (inclui perfil de energia / bateria)
        Rect kp = {area.x, area.y + 2 * gh + px(20), area.w, area.bottom() - (area.y + 2 * gh + px(20))};
        int32_t cw = (kp.w - 3 * px(10)) / 4;
        struct KPI { const char* label; char value[32]; };
        const auto& ps = power::manager().snapshot();
        KPI k[4] = {{"Quadros/s", ""}, {"Tempo de quadro", ""}, {"Energia", ""}, {"Tempo ligado", ""}};
        kstd::cat_u64(k[0].value, stats_->fps, 32); kstd::strcat_safe(k[0].value, "/", 32); kstd::cat_u64(k[0].value, ps.target_hz, 32);
        kstd::cat_u64(k[1].value, stats_->frame_us / 1000, 32); kstd::strcat_safe(k[1].value, ",", 32); kstd::cat_u64(k[1].value, (stats_->frame_us % 1000) / 100, 32); kstd::strcat_safe(k[1].value, " ms", 32);
        if (ps.has_battery && ps.pct >= 0) {
            kstd::cat_u64(k[2].value, static_cast<uint64_t>(ps.pct), 32); kstd::strcat_safe(k[2].value, "%", 32);
        } else if (ps.has_thermal && ps.cpu_temp_c >= 0) {
            kstd::cat_u64(k[2].value, static_cast<uint64_t>(ps.cpu_temp_c), 32); kstd::strcat_safe(k[2].value, " °C", 32);
        } else {
            kstd::strcpy_safe(k[2].value, power::profile_short(ps.profile), 32);
        }
        uint64_t up = stats_->uptime_sec;
        kstd::cat_u64(k[3].value, up / 3600, 32); kstd::strcat_safe(k[3].value, "h ", 32); kstd::cat_u64_pad(k[3].value, (up / 60) % 60, 2, 32); kstd::strcat_safe(k[3].value, "m", 32);
        for (int i = 0; i < 4; ++i) {
            Rect c = {kp.x + i * (cw + px(10)), kp.y, cw, kp.h};
            if (c.h < px(40)) break;
            ui_.card(c);
            g.text(c.x + px(12), c.y + px(8), k[i].label, t.text2, cf, c.w - px(16));
            g.text(c.x + px(12), c.y + px(24), k[i].value, t.text, F(Font{18, Weight::SEMIBOLD, false}), c.w - px(16));
        }
    } else {
        // informacoes do sistema
        ui_.card(area);
        struct KV { const char* k; char v[120]; };
        KV kv[13];
        kv[0].k = "Sistema"; kstd::strcpy_safe(kv[0].v, GIRAOS_NOME " (bare-metal, UEFI)", 120);
        kv[1].k = "Arquitetura"; kstd::strcpy_safe(kv[1].v, hal::arch_name(), 120);
        kv[2].k = "Processador"; kstd::strcpy_safe(kv[2].v, info_->cpu_vendor, 120);
        kv[3].k = "Recursos"; kstd::strcpy_safe(kv[3].v, hal::cpu_features(), 120);
        kv[4].k = "Núcleos"; kv[4].v[0] = 0; kstd::cat_u64(kv[4].v, hal::cpu_count(), 120); kstd::strcat_safe(kv[4].v, " (ACPI MADT)", 120);
        if (kt::available()) { kstd::strcat_safe(kv[4].v, " · ", 120); kstd::cat_u64(kv[4].v, kt::online_cpus(), 120); kstd::strcat_safe(kv[4].v, " em uso", 120); }
        kv[5].k = "Memória"; kv[5].v[0] = 0; kstd::cat_u64(kv[5].v, info_->total_ram_bytes >> 20, 120); kstd::strcat_safe(kv[5].v, " MiB · heap ", 120);
        kstd::cat_u64(kv[5].v, kheap().used() >> 20, 120); kstd::strcat_safe(kv[5].v, "/", 120); kstd::cat_u64(kv[5].v, kheap().capacity() >> 20, 120); kstd::strcat_safe(kv[5].v, " MiB em uso", 120);
        kv[6].k = "Vídeo"; kv[6].v[0] = 0; kstd::cat_u64(kv[6].v, info_->fb.width, 120); kstd::strcat_safe(kv[6].v, "×", 120); kstd::cat_u64(kv[6].v, info_->fb.height, 120);
        kstd::strcat_safe(kv[6].v, " · escala ", 120); kstd::cat_u64(kv[6].v, static_cast<uint64_t>(ui_pct_), 120); kstd::strcat_safe(kv[6].v, "%", 120);
        kv[7].k = "Firmware"; kstd::strcpy_safe(kv[7].v, info_->firmware_vendor, 120);
        kv[8].k = "Modo de boot"; kstd::strcpy_safe(kv[8].v, hal::boot_mode_name(), 120); kstd::strcat_safe(kv[8].v, " — ", 120); kstd::strcat_safe(kv[8].v, boot_mode_reason_str(info_->boot_mode_reason), 120);
        kv[9].k = "Entrada"; kstd::strcpy_safe(kv[9].v, hal::hw_bus_info(), 120);
        kv[10].k = "Áudio"; kstd::strcpy_safe(kv[10].v, hal::audio_status(), 120);
        kv[11].k = "Núcleo do SO"; kstd::strcpy_safe(kv[11].v, hal::kernel_status(), 120);
        kv[12].k = "Energia"; kstd::strcpy_safe(kv[12].v, power::manager().snapshot().status_text, 120);
        kstd::strcat_safe(kv[12].v, " · ", 120); kstd::strcat_safe(kv[12].v, power::profile_short(power::manager().profile()), 120);
        int32_t y = area.y + px(12);
        int32_t kw = kstd::min_i32(px(130), area.w / 3);
        for (const KV& e : kv) {
            if (y + px(24) > area.bottom()) break;
            g.text(area.x + px(16), y, e.k, t.text2, bf, kw);
            g.text(area.x + px(16) + kw, y, e.v, t.text, bf, area.w - kw - px(32));
            y += px(26);
            g.hline(area.x + px(16), area.right() - px(16), y - px(4), t.divider);
        }
    }
}

// ================================================================ terminal
inline void DesktopEnvironment::render_terminal(Compositor& g, Rect b, bool focus, int id) {
    ui_.hot(b, Hit::TERM_BODY, id);
    g.fill_rect(b, theme_.term_bg);
    Font mf = F(Type::mono);
    int32_t pad = px(12);
    Rect txt = b.inset(pad);
    int32_t cw = g.mono_advance(mf);
    int32_t cols = kstd::max_i32(20, txt.w / cw);
    con_->set_columns(cols);
    int32_t lh = g.line_height(mf) + px(1);
    term_rows_ = kstd::max_i32(2, txt.h / lh);
    int32_t total = con_->line_count();
    int32_t hist_rows = term_rows_ - 1;
    term_scroll_ = kstd::clamp_i32(term_scroll_, 0, kstd::max_i32(0, total - hist_rows));
    int32_t first = kstd::max_i32(0, total - hist_rows - term_scroll_);
    int32_t drawn = 0;
    for (int32_t i = 0; i < hist_rows && first + i < total; ++i, ++drawn) {
        Tone tone;
        const char* l = con_->text_at(first + i, tone);
        g.text(txt.x, txt.y + i * lh, l, tone_color(tone), mf, txt.w);
    }
    char pr[160];
    shell_.prompt(pr, sizeof(pr));
    int32_t prompt_cps = static_cast<int32_t>(kstd::utf8_len(pr));
    int32_t cur = shell_.cursor_cp();
    int32_t offset = kstd::max_i32(0, prompt_cps + cur + 1 - cols);
    int32_t y = txt.y + kstd::min_i32(drawn, hist_rows) * lh;
    if (term_scroll_ > 0) {
        char ind[64] = "— rolagem: ";
        kstd::cat_u64(ind, static_cast<uint64_t>(term_scroll_), sizeof(ind));
        kstd::strcat_safe(ind, " linhas (PgDn volta) —", sizeof(ind));
        g.text(txt.x, y, ind, theme_.orange, mf, txt.w);
        return;
    }
    const char* pp = skip_cps(pr, offset);
    int32_t skipped_in_prompt = kstd::min_i32(offset, prompt_cps);
    int32_t x = g.text(txt.x, y, pp, theme_.dark ? theme_.accent_text : theme_.accent, F(Font{13, Weight::SEMIBOLD, true}));
    const char* ip = skip_cps(shell_.input(), offset - skipped_in_prompt);
    g.text(x, y, ip, theme_.term_text, mf, txt.right() - x);
    if (focus && !caret_phase_) {
        int32_t cx = txt.x + (prompt_cps + cur - offset) * cw;
        g.fill_rect(cx, y + px(1), kstd::max_i32(2, px(2)), lh - px(2), theme_.accent);
    }
}

// ================================================================ notificacoes
inline void DesktopEnvironment::render_notes_toasts(Compositor& g) {
    int32_t w = kstd::min_i32(px(350), sw() - px(24));
    int32_t y = MB() + px(10);
    for (int i = 0; i < MAX_NOTES; ++i) {
        const Note& n = notes_[i];
        if (!n.until) continue;
        int32_t h = px(66);
        float t = static_cast<float>(now_ms_ - n.t0) / 220.0f;
        if (t > 1) t = 1;
        int32_t slide = static_cast<int32_t>((1 - dk::ease_out(t)) * px(60));
        Rect r = {sw() - w - px(12) + slide, y, w, h};
        g.shadow(r, px(14), px(20), 90, px(6));
        if (settings_->transparency) g.acrylic(r, px(14), theme_.menu_tint); else g.fill_round(r, px(14), theme_.card);
        g.stroke_round(r, px(14), theme_.border);
        ui_.hot(r, Hit::NOTIF, i);
        int32_t is = px(36);
        if (n.app >= 0 && n.app < WIN_COUNT) { const AppInfo& ai = app_info(n.app); ui_.app_icon({r.x + px(14), r.y + (h - is) / 2, is, is}, ai.icon, ai.top, ai.bottom, false); }
        else { Rect ir = {r.x + px(14), r.y + (h - is) / 2, is, is}; g.fill_round(ir, px(8), theme_.dark ? rgba(60, 60, 70) : rgba(230, 230, 236)); pinwheel(g, ir.x + is * 0.5f, ir.y + is * 0.5f, is * 0.8f, 0); }
        Color tc = n.tone == Tone::ERR ? theme_.red : (n.tone == Tone::WARN ? theme_.orange : (n.tone == Tone::OK ? theme_.green : theme_.text));
        int32_t tx = r.x + px(14) + is + px(12);
        g.text(tx, r.y + px(13), n.title, n.tone == Tone::NORMAL ? theme_.text : tc, F(Type::body_bold), r.right() - tx - px(12));
        g.text(tx, r.y + px(34), n.msg, theme_.text2, F(Type::body), r.right() - tx - px(12));
        y += h + px(8);
    }
}

// ================================================================ popups
inline void DesktopEnvironment::render_menu(Compositor& g, int32_t x, int32_t y) {
    Font bf = F(Type::body), cf = F(Type::caption);
    int32_t ih = px(28), w = px(200);
    for (int i = 0; i < menu_n_; ++i) {
        int32_t lw = g.text_width(menu_items_[i].label, bf) + px(64) + (menu_items_[i].hint ? g.text_width(menu_items_[i].hint, cf) + px(20) : 0);
        if (lw > w) w = lw;
    }
    int32_t h = px(10);
    for (int i = 0; i < menu_n_; ++i) h += ih + (menu_items_[i].sep_after ? px(9) : 0);
    x = kstd::clamp_i32(x, px(4), sw() - w - px(4));
    y = kstd::clamp_i32(y, MB(), sh() - h - px(4));
    Rect r = {x, y, w, h};
    g.shadow(r, px(10), px(22), 110, px(8));
    if (settings_->transparency) g.acrylic(r, px(10), theme_.menu_tint); else g.fill_round(r, px(10), theme_.card);
    g.stroke_round(r, px(10), theme_.border_strong);
    int32_t yy = y + px(5);
    for (int i = 0; i < menu_n_; ++i) {
        const MenuItem& m = menu_items_[i];
        Rect it = {x + px(5), yy, w - px(10), ih};
        bool hv = ui_.hot(it, Hit::MENU_ITEM, i);
        if (hv) menu_sel_ = i;
        bool sel = menu_sel_ == i;
        if (sel) g.fill_round(it, px(6), theme_.accent);
        Color fg = sel ? theme_.on_accent : theme_.text;
        if (m.icon != 0xFFFF) g.icon(it.x + px(10), it.y + (ih - px(16)) / 2, px(16), m.icon, sel ? theme_.on_accent : theme_.text2);
        g.text(it.x + px(34), g.vcenter(it, bf), m.label, fg, bf);
        if (m.hint) g.text_right(it.right() - px(10), g.vcenter(it, cf), m.hint, sel ? with_alpha(theme_.on_accent, 200) : theme_.text3, cf);
        yy += ih;
        if (m.sep_after) { g.hline(x + px(12), r.right() - px(12), yy + px(4), theme_.divider); yy += px(9); }
    }
}

inline void DesktopEnvironment::render_search_results(Compositor& g, Rect area, const char* q, int32_t sel, int32_t tab) {
    SearchHit hits[12];
    int32_t n = tab >= 0 ? search_filtered(q, tab, hits, 12) : search(q, hits, 12);
    int32_t rh = px(44);
    int32_t maxr = kstd::max_i32(1, area.h / rh);
    if (n == 0) { g.text_center({area.x, area.y + px(10), area.w, px(24)}, "Nenhum resultado", theme_.text3, F(Type::body)); return; }
    sel = kstd::clamp_i32(sel, 0, n - 1);
    if (popup_ == Popup::SPOTLIGHT) spot_sel_ = sel;
    else if (popup_ == Popup::DOCK_SEARCH) dock_sel_ = sel;
    else start_sel_ = sel;
    for (int32_t i = 0; i < n && i < maxr; ++i) {
        const SearchHit& h = hits[i];
        Rect row = {area.x, area.y + i * rh, area.w, rh - px(4)};
        bool hv = ui_.hot(row, Hit::SPOT_RESULT, i);
        bool s = i == sel;
        if (s) g.fill_round(row, px(8), theme_.accent);
        else if (hv) g.fill_round(row, px(8), theme_.hover);
        Color fg = s ? theme_.on_accent : theme_.text, fg2 = s ? with_alpha(theme_.on_accent, 200) : theme_.text3;
        int32_t is = px(28);
        Rect ir = {row.x + px(8), row.y + (row.h - is) / 2, is, is};
        if (h.kind == 0) { const AppInfo& ai = app_info(h.id); ui_.app_icon(ir, ai.icon, ai.top, ai.bottom, false); }
        else if (h.kind == 1) { const OmniNode& nd = fs_->node(h.id); archive::TypeInfo ti = nd.is_dir ? archive::TypeInfo{archive::Kind::UNKNOWN, "Pasta", "pasta"} : apps::type_of(*fs_, h.id); g.icon(ir.x + px(4), ir.y + px(4), is - px(8), category_icon(ti.category, nd.is_dir), s ? fg : category_color(ti.category)); }
        else if (h.kind == 2) { const AppInfo& ai = app_info(WIN_CALC); ui_.app_icon(ir, ai.icon, ai.top, ai.bottom, false); }
        else if (h.kind == 4) { const AppInfo& ai = app_info(WIN_BROWSER); ui_.app_icon(ir, ai.icon, ai.top, ai.bottom, false); }
        else if (h.kind == 5) { const AppInfo& ai = app_info(WIN_TERMINAL); ui_.app_icon(ir, ai.icon, ai.top, ai.bottom, false); }
        else g.icon(ir.x + px(4), ir.y + px(4), is - px(8), gfont::ICON_RUN, s ? fg : theme_.accent);
        Font lf = h.kind == 2 ? F(Type::subtitle) : F(Type::body_med);
        g.text(ir.right() + px(12), g.vcenter(row, lf), h.label, fg, lf, row.w * 58 / 100);
        g.text_right(row.right() - px(12), g.vcenter(row, F(Type::caption)), h.detail, fg2, F(Type::caption));
    }
}

inline void DesktopEnvironment::render_start(Compositor& g) {
    float t = dk::ease_out(kstd::min_i32(static_cast<int32_t>(now_ms_ - popup_t0_), static_cast<int32_t>(ANIM_MS)) / static_cast<float>(ANIM_MS));
    int32_t w = kstd::min_i32(px(640), sw() - px(24));
    int32_t h = kstd::min_i32(px(660), sh() - MB() - DOCK_H() - px(40));
    Rect r = {(sw() - w) / 2, sh() - DOCK_H() - px(20) - h + static_cast<int32_t>((1 - t) * px(40)), w, h};
    ui_.hot(g.screen(), Hit::MENU_BG);
    g.shadow(r, px(16), px(36), 140, px(12));
    if (settings_->transparency) g.acrylic(r, px(16), theme_.menu_tint); else g.fill_round(r, px(16), theme_.card);
    g.stroke_round(r, px(16), theme_.border_strong);
    ui_.hot(r, Hit::START_SEARCH);
    int32_t pad = px(28);
    Rect sr = {r.x + pad, r.y + px(24), r.w - 2 * pad, px(38)};
    ui_.hot(sr, Hit::START_SEARCH);
    ui_.text_field(sr, start_q_, "Pesquisar aplicativos, arquivos e ações", true, gfont::ICON_SEARCH, !caret_phase_);
    Rect body = {r.x + pad, sr.bottom() + px(20), r.w - 2 * pad, r.bottom() - px(70) - sr.bottom() - px(20)};
    if (start_q_[0]) {
        render_search_results(g, body, start_q_, start_sel_);
    } else {
        Font sf = F(Type::body_bold);
        g.text(body.x + px(6), body.y, start_all_ ? "Todos os aplicativos" : "Fixados", theme_.text, sf);
        Rect ab = {body.right() - px(130), body.y - px(4), px(130), px(26)};
        ui_.button(ab, start_all_ ? "‹ Voltar" : "Todos os apps ›", Hit::START_ALL, 0, Ui::Btn::SECONDARY);
        int32_t cols = kstd::max_i32(3, kstd::min_i32(6, body.w / px(96)));
        int32_t cw = body.w / cols, ch = px(88);
        static constexpr uint8_t PIN[] = {WIN_EXPLORER, WIN_BROWSER, WIN_TERMINAL, WIN_IDE, WIN_SETTINGS, WIN_NOTES, WIN_CALC, WIN_CALENDAR,
                                          WIN_PAINT, WIN_IMAGES, WIN_LUME, WIN_CAMERA, WIN_STUDIO, WIN_PLATFORM, WIN_USAGE, WIN_CONNECT, WIN_INSTALLER, WIN_PLAYER, WIN_TASKS, WIN_GAME, WIN_ABOUT};
        int32_t gy = body.y + px(34);
        int32_t rows_avail = kstd::max_i32(1, (start_all_ ? body.bottom() : body.y + body.h * 52 / 100) - gy) / ch;
        int nshow = kstd::min_i32(static_cast<int32_t>(sizeof(PIN)), rows_avail * cols);
        Font lf = F(Type::caption);
        for (int i = 0; i < nshow; ++i) {
            int id = PIN[i];
            const AppInfo& ai = app_info(id);
            Rect cell = {body.x + (i % cols) * cw, gy + (i / cols) * ch, cw, ch - px(4)};
            bool hv = ui_.hot(cell, Hit::START_APP, id);
            if (hv) g.fill_round(cell.inset(px(2)), px(8), theme_.hover);
            int32_t is = px(44);
            ui_.app_icon({cell.x + (cell.w - is) / 2, cell.y + px(8), is, is}, ai.icon, ai.top, ai.bottom);
            g.text_center({cell.x + px(2), cell.y + px(58), cell.w - px(4), px(18)}, ai.name, theme_.text, lf);
        }
        if (!start_all_) {
            int32_t ry = gy + rows_avail * ch + px(10);
            g.text(body.x + px(6), ry, "Recomendados", theme_.text, sf);
            ry += px(30);
            int32_t rw = body.w / 2;
            int shown = 0;
            for (int i = 0; i < recent_n_ && shown < 6; ++i) {
                if (!fs_->is_valid(recent_[i])) continue;
                const OmniNode& nd = fs_->node(recent_[i]);
                Rect cell = {body.x + (shown % 2) * rw, ry + (shown / 2) * px(48), rw - px(8), px(44)};
                if (cell.bottom() > body.bottom() + px(10)) break;
                bool hv = ui_.hot(cell, Hit::START_FILE, recent_[i]);
                if (hv) g.fill_round(cell, px(8), theme_.hover);
                archive::TypeInfo ti = apps::type_of(*fs_, recent_[i]);
                g.icon(cell.x + px(10), cell.y + (cell.h - px(24)) / 2, px(24), category_icon(ti.category, nd.is_dir), category_color(ti.category));
                g.text(cell.x + px(44), cell.y + px(5), nd.name, theme_.text, F(Type::body_med), cell.w - px(50));
                g.text(cell.x + px(44), cell.y + px(23), ti.label, theme_.text3, lf, cell.w - px(50));
                ++shown;
            }
            if (!shown) g.text(body.x + px(6), ry, "Os arquivos que você abrir aparecerão aqui.", theme_.text3, F(Type::body));
        }
    }
    // rodape: usuario e energia
    Rect foot = {r.x + 1, r.bottom() - px(64), r.w - 2, px(63)};
    g.fill_round(foot, px(16), theme_.dark ? rgba(0, 0, 0, 50) : rgba(0, 0, 0, 14), corner::BOTTOM);
    g.hline(r.x + 1, r.right() - 1, foot.y, theme_.divider);
    Rect ur = {foot.x + pad - px(8), foot.y + px(12), px(200), px(40)};
    bool uh = ui_.hot(ur, Hit::START_USER);
    if (uh) g.fill_round(ur, px(8), theme_.hover);
    Rect av = {ur.x + px(8), ur.y + px(6), px(28), px(28)};
    draw_avatar(g, av, theme_.accent, F(Font{11, Weight::SEMIBOLD, false}));
    start_avatar_ = av;
    g.text(av.right() + px(10), g.vcenter(ur, F(Type::body_med)), user_profile().name, theme_.text, F(Type::body_med), ur.w - px(56));
    Rect pw = {foot.right() - pad - px(32), foot.y + px(14), px(36), px(36)};
    ui_.icon_button(pw, gfont::ICON_POWER, Hit::START_POWER);
}

inline void DesktopEnvironment::render_spotlight(Compositor& g) {
    int32_t w = kstd::min_i32(px(680), sw() - px(24));
    SearchHit tmp[12];
    int32_t n = spot_q_[0] ? search(spot_q_, tmp, 12) : 0;
    int32_t rows = kstd::min_i32(n, 8);
    int32_t h = px(60) + (spot_q_[0] ? px(12) + kstd::max_i32(1, rows) * px(44) : 0);
    Rect r = {(sw() - w) / 2, sh() / 5, w, h};
    ui_.hot(g.screen(), Hit::MENU_BG);
    g.shadow(r, px(16), px(40), 150, px(14));
    if (settings_->transparency) g.acrylic(r, px(16), theme_.menu_tint); else g.fill_round(r, px(16), theme_.card);
    g.stroke_round(r, px(16), theme_.border_strong);
    ui_.hot(r, Hit::SPOT_BOX);
    Rect field = {r.x, r.y, r.w, px(60)};
    g.icon(field.x + px(20), field.y + (field.h - px(24)) / 2, px(24), gfont::ICON_SEARCH, theme_.text2, Weight::MEDIUM);
    Font qf = F(Font{22, Weight::REGULAR, false});
    int32_t tx = field.x + px(58);
    int32_t ty = g.vcenter(field, qf);
    int32_t ex = tx;
    if (spot_q_[0]) ex = g.text(tx, ty, spot_q_, theme_.text, qf, field.w - px(80));
    else g.text(tx, ty, "Busca Gira · > comando · = cálculo", theme_.text3, qf);
    if (!caret_phase_) g.fill_rect(ex + px(1), field.y + px(16), kstd::max_i32(2, px(2)), field.h - px(32), theme_.accent);
    if (spot_q_[0]) {
        g.hline(r.x + px(10), r.right() - px(10), field.bottom(), theme_.divider);
        render_search_results(g, {r.x + px(8), field.bottom() + px(8), r.w - px(16), r.bottom() - field.bottom() - px(12)}, spot_q_, spot_sel_);
    }
}

// Painel flutuante da aba de pesquisa da pilula inferior (v1.4).
inline void DesktopEnvironment::render_dock_search(Compositor& g) {
    float t = dk::ease_out(kstd::min_i32(static_cast<int32_t>(now_ms_ - popup_t0_), static_cast<int32_t>(ANIM_MS)) / static_cast<float>(ANIM_MS));
    int32_t w = kstd::min_i32(px(620), sw() - px(24));
    int32_t h = kstd::min_i32(px(500), sh() - MB() - DOCK_H() - px(36));
    Rect r = {(sw() - w) / 2, sh() - DOCK_H() - px(22) - h + static_cast<int32_t>((1 - t) * px(32)), w, h};
    ui_.hot(g.screen(), Hit::MENU_BG);
    g.shadow(r, px(16), px(36), 140, px(12));
    if (settings_->transparency) g.acrylic(r, px(16), theme_.menu_tint); else g.fill_round(r, px(16), theme_.card);
    g.stroke_round(r, px(16), theme_.border_strong);
    ui_.hot(r, Hit::SPOT_BOX);

    int32_t pad = px(20);
    Rect sr = {r.x + pad, r.y + px(18), r.w - 2 * pad, px(40)};
    ui_.text_field(sr, dock_q_, "Pesquisar apps, arquivos, cálculos ou na web…", true, gfont::ICON_SEARCH, !caret_phase_);

    // Abas de filtro (Tab alterna pelo teclado)
    static constexpr const char* TABS[5] = {"Tudo", "Apps", "Arquivos", "Ações", "Web"};
    int32_t ty = sr.bottom() + px(12);
    int32_t tx = r.x + pad;
    Font tf = F(Type::caption);
    for (int i = 0; i < 5; ++i) {
        int32_t tw = g.text_width(TABS[i], tf) + px(22);
        Rect tb = {tx, ty, tw, px(28)};
        bool hv = ui_.hot(tb, Hit::DOCK_SEARCH_TAB, i);
        bool on = dock_tab_ == i;
        if (on) g.fill_round(tb, px(14), theme_.accent);
        else if (hv) g.fill_round(tb, px(14), theme_.hover);
        else g.fill_round(tb, px(14), theme_.dark ? rgba(255, 255, 255, 14) : rgba(0, 0, 0, 10));
        g.text_center(tb, TABS[i], on ? theme_.on_accent : theme_.text2, tf);
        tx += tw + px(6);
    }

    int32_t sep_y = ty + px(36);
    g.hline(r.x + pad, r.right() - pad, sep_y, theme_.divider);
    Rect body = {r.x + pad, sep_y + px(10), r.w - 2 * pad, r.bottom() - sep_y - px(24)};

    if (dock_q_[0]) {
        render_search_results(g, body, dock_q_, dock_sel_, dock_tab_);
    } else if (dock_tab_ == 4) {
        g.text(body.x + px(4), body.y + px(6), "Busca rápida na web", theme_.text, F(Type::body_bold));
        char hint[96] = "Digite qualquer assunto e pressione Enter para buscar no ";
        kstd::strcat_safe(hint, BrowserApp::ENGINE_NAMES[browser_app_.search_engine()], sizeof(hint));
        kstd::strcat_safe(hint, ".", sizeof(hint));
        g.text(body.x + px(4), body.y + px(30), hint, theme_.text2, F(Type::body), body.w - px(8));
        ui_.button({body.x + px(4), body.y + px(66), px(210), px(34)}, "Abrir Navegador Gira", Hit::DOCK_SEARCH_WEB, 0, Ui::Btn::PRIMARY, gfont::ICON_GLOBE);
    } else {
        g.text(body.x + px(4), body.y, "Acesso rápido", theme_.text, F(Type::body_bold));
        static constexpr uint8_t QUICK[6] = {WIN_BROWSER, WIN_SETTINGS, WIN_TERMINAL, WIN_IDE, WIN_LUME, WIN_REVELA};
        int32_t cols = kstd::max_i32(3, kstd::min_i32(6, body.w / px(90)));
        int32_t cw = body.w / cols, ch = px(82);
        int32_t gy = body.y + px(28);
        for (int i = 0; i < 6 && i < cols; ++i) {
            int id = QUICK[i];
            const AppInfo& ai = app_info(id);
            Rect cell = {body.x + i * cw, gy, cw, ch};
            bool hv = ui_.hot(cell, Hit::START_APP, id);
            if (hv) g.fill_round(cell.inset(px(2)), px(8), theme_.hover);
            int32_t is = px(40);
            ui_.app_icon({cell.x + (cell.w - is) / 2, cell.y + px(6), is, is}, ai.icon, ai.top, ai.bottom);
            g.text_center({cell.x + px(2), cell.y + px(52), cell.w - px(4), px(18)}, ai.name, theme_.text, F(Type::caption));
        }
        int32_t ry = gy + ch + px(14);
        if (ry + px(40) < body.bottom()) {
            g.text(body.x + px(4), ry, "Recentes", theme_.text, F(Type::body_bold));
            ry += px(26);
            int shown = 0;
            for (int i = 0; i < recent_n_ && shown < 4; ++i) {
                if (!fs_->is_valid(recent_[i])) continue;
                const OmniNode& nd = fs_->node(recent_[i]);
                Rect cell = {body.x, ry + shown * px(36), body.w, px(32)};
                if (cell.bottom() > body.bottom()) break;
                bool hv = ui_.hot(cell, Hit::START_FILE, recent_[i]);
                if (hv) g.fill_round(cell, px(6), theme_.hover);
                archive::TypeInfo ti = apps::type_of(*fs_, recent_[i]);
                g.icon(cell.x + px(8), cell.y + (cell.h - px(18)) / 2, px(18), category_icon(ti.category, nd.is_dir), category_color(ti.category));
                g.text(cell.x + px(34), g.vcenter(cell, F(Type::body)), nd.name, theme_.text, F(Type::body), cell.w * 60 / 100);
                g.text_right(cell.right() - px(8), g.vcenter(cell, F(Type::caption)), ti.label, theme_.text3, F(Type::caption));
                ++shown;
            }
            if (!shown) g.text(body.x + px(4), ry, "Digite para buscar apps, arquivos, cálculos (ex.: 2+2*10) ou pesquisar na web.", theme_.text3, F(Type::caption), body.w - px(8));
        }
    }
}

inline void DesktopEnvironment::render_control(Compositor& g) {
    int32_t w = kstd::min_i32(px(350), sw() - px(16));
    Rect r = {sw() - w - px(10), MB() + px(6), w, 0};
    int32_t pad = px(12);
    // v1.12: 12 mosaicos (+2 da v2.0 = 14); em telas baixas (ex.: 768 px) ficam compactos para o cartao caber inteiro
    int32_t tile_h = sh() < px(900) ? px(46) : px(56), tgap = sh() < px(900) ? px(6) : px(8), cols = 2, cw = (w - 2 * pad - px(8)) / cols;
    struct Tile { const char* name; const char* sub; uint16_t icon; bool on; };
    char net[48] = "Sem rede";
    bool net_on = net::stack().up();
    if (net_on) net::format_ip(net::stack().ip(), net, sizeof(net));
    else if (net::stack().has_nic() && net::stack().link()) kstd::strcpy_safe(net, "Obtendo IP…", sizeof(net));
    char nl[40] = "Desligada", zm[16] = "Desligada", rec[24] = "Win+Alt+R";
    if (night_eff_) { nl[0] = 0; kstd::cat_u64(nl, static_cast<uint64_t>(dfx::night_kelvin(night_eff_)), sizeof(nl)); kstd::strcat_safe(nl, " K", sizeof(nl)); }
    if (settings_->night_mode != nsched::MANUAL) {   // v1.12: agendada
        int32_t a = 0, b = 0;
        if (!night_eff_ && nsched::window_of(*settings_, local_now(), a, b)) { char t[8]; nsched::fmt_hm(a, t, sizeof(t)); kstd::strcpy_safe(nl, "Liga às ", sizeof(nl)); kstd::strcat_safe(nl, t, sizeof(nl)); }
        kstd::strcat_safe(nl, settings_->night_mode == nsched::SUN ? " · sol" : " · agenda", sizeof(nl));
    }
    if (rec_.active()) {
        uint64_t sec = rec_.elapsed_ms(now_ms_) / 1000;
        kstd::strcpy_safe(rec, "Gravando ", sizeof(rec)); kstd::cat_u64(rec, sec / 60, sizeof(rec)); kstd::strcat_safe(rec, ":", sizeof(rec)); kstd::cat_u64_pad(rec, sec % 60, 2, sizeof(rec));
    }
    if (zoom_q8_ > 256) { zm[0] = 0; kstd::cat_u64(zm, static_cast<uint64_t>(zoom_q8_ / 256), sizeof(zm)); if (zoom_q8_ % 256) kstd::strcat_safe(zm, ",5", sizeof(zm)); kstd::strcat_safe(zm, "x", sizeof(zm)); }
    constexpr int NT = CC_TILES;
    Tile tiles[NT] = {
        {"Rede", net, gfont::ICON_WIFI, net_on},
        {"Modo escuro", settings_->theme == 1 ? "Desligado" : "Ligado", gfont::ICON_MOON, settings_->theme != 1},
        {"Transparência", settings_->transparency ? "Mica + Acrylic" : "Desligada", gfont::ICON_SNAP, settings_->transparency},
        {"Animações", settings_->animations ? "Ligadas" : "Desligadas", gfont::ICON_STAR, settings_->animations},
        {"Não perturbe", dnd_ ? "Avisos no histórico" : "Desligado", gfont::ICON_BELL, dnd_},
        {"Luz noturna", nl, gfont::ICON_SUN, night_eff_ != 0},
        {"Filtro de cor", dfx::filter_name(settings_->color_filter), gfont::ICON_FILTER, settings_->color_filter != 0},
        {"Lupa", zm, gfont::ICON_SEARCH, zoom_q8_ > 256},
        {"Captura de tela", "Ctrl+Shift+3", gfont::ICON_CAMERA, false},
        {"Salvar ajustes", "na NVRAM do UEFI", gfont::ICON_SAVE, false},
        {"Gravar tela", rec, gfont::ICON_FILM, rec_.active()},
        {"Capturar área", "Ctrl+Shift+4", gfont::ICON_APERTURE, false},
        {"Mostrar FPS", settings_->show_fps ? "Ligado" : "Desligado", gfont::ICON_CPU_GRAPH, settings_->show_fps},   // v2.0
        {"Ampliar dock", settings_->dock_magnify ? "Ligado" : "Desligado", gfont::ICON_SEARCH, settings_->dock_magnify},   // v2.0
    };
    int32_t rows = (NT + 1) / 2;
    bool playing = player_ && player_->queue().size > 0;
    r.h = pad + rows * (tile_h + tgap) + px(60) + px(58) * ((settings_->night_light || settings_->night_mode != nsched::MANUAL) ? 3 : 2) + px(44) + px(70) + (playing ? px(70) : 0) + pad;
    r.h = kstd::min_i32(r.h, sh() - r.y - px(10));
    ui_.hot(g.screen(), Hit::MENU_BG);
    g.shadow(r, px(16), px(30), 130, px(10));
    if (settings_->transparency && !power::manager().saver_mode()) g.acrylic(r, px(16), theme_.menu_tint); else g.fill_round(r, px(16), theme_.card);
    g.stroke_round(r, px(16), theme_.border_strong);
    ui_.hot(r, Hit::SPOT_BOX);
    Font nf = F(Type::body_med), sf = F(Type::caption);
    for (int i = 0; i < NT; ++i) {
        Rect tr = {r.x + pad + (i % cols) * (cw + px(8)), r.y + pad + (i / cols) * (tile_h + tgap), cw, tile_h};
        bool hv = ui_.hot(tr, Hit::CC_TILE, i);
        g.fill_round(tr, px(12), hv ? theme_.card_hover : (theme_.dark ? rgba(255, 255, 255, 16) : rgba(255, 255, 255, 170)));
        g.stroke_round(tr, px(12), theme_.border);
        float ccx = static_cast<float>(tr.x + px(26)), ccy = static_cast<float>(tr.y + tile_h / 2);
        g.fill_circle(ccx, ccy, static_cast<float>(px(16)), tiles[i].on ? theme_.accent : (theme_.dark ? rgba(255, 255, 255, 30) : rgba(0, 0, 0, 20)));
        g.icon(static_cast<int32_t>(ccx) - px(9), static_cast<int32_t>(ccy) - px(9), px(18), tiles[i].icon, tiles[i].on ? theme_.on_accent : theme_.text);
        int32_t ty1 = tile_h >= px(56) ? px(10) : px(5);
        g.text(tr.x + px(50), tr.y + ty1, tiles[i].name, theme_.text, nf, tr.w - px(56));
        g.text(tr.x + px(50), tr.y + ty1 + px(20), tiles[i].sub, theme_.text2, sf, tr.w - px(56));
        if (i == cc_focus_) {   // v1.12: anel de foco do teclado (2 px na cor de destaque, por fora)
            Rect fr = {tr.x - px(3), tr.y - px(3), tr.w + px(6), tr.h + px(6)};
            g.stroke_round(fr, px(14), theme_.accent, 2.0f);
        }
    }
    int32_t y = r.y + pad + rows * (tile_h + tgap);
    // Cartao de Energia e Bateria (v1.5): perfil funcional em 3 modos
    {
        const auto& ps = power::manager().snapshot();
        Rect pc = {r.x + pad, y, w - 2 * pad, px(54)};
        g.fill_round(pc, px(12), theme_.dark ? rgba(255, 255, 255, 16) : rgba(255, 255, 255, 170));
        g.stroke_round(pc, px(12), theme_.border);
        g.text(pc.x + px(12), pc.y + px(5), ps.status_text, theme_.text2, sf, pc.w - px(24));
        static constexpr const char* PN[3] = {"Equilibrado", "Economia", "Desempenho"};
        ui_.segmented({pc.x + px(8), pc.y + px(24), pc.w - px(16), px(24)}, PN, 3, static_cast<int32_t>(ps.profile), Hit::CC_POWER);
        y += px(60);
    }
    auto slider_card = [&](const char* label, int32_t value, int32_t id, uint16_t icon) {
        Rect c = {r.x + pad, y, w - 2 * pad, px(52)};
        g.fill_round(c, px(12), theme_.dark ? rgba(255, 255, 255, 16) : rgba(255, 255, 255, 170));
        g.stroke_round(c, px(12), theme_.border);
        g.text(c.x + px(12), c.y + px(6), label, theme_.text, nf);
        ui_.slider({c.x + px(12), c.y + px(26), c.w - px(24), px(22)}, value, Hit::CC_SLIDER, id, icon);
        y += px(58);
    };
    slider_card("Som", settings_->volume * 10, 0, gfont::ICON_VOLUME);
    slider_card("Velocidade do ponteiro", (settings_->mouse_speed - 1) * 1000 / 9, 1, gfont::ICON_CHEV_RIGHT);
    if (settings_->night_light || settings_->night_mode != nsched::MANUAL) slider_card("Intensidade da luz noturna", settings_->night_light * 10, 2, gfont::ICON_SUN);
    // cores de destaque
    g.text(r.x + pad + px(4), y + px(2), "Cor de destaque", theme_.text2, sf);
    int32_t dot = px(22);
    for (int i = 0; i < 8; ++i) {
        Rect d = {r.x + pad + i * (dot + px(14)), y + px(18), dot, dot};
        bool hv = ui_.hot(d.inset(-px(3)), Hit::CC_ACCENT, i);
        g.fill_circle(d.x + dot * 0.5f, d.y + dot * 0.5f, dot * 0.5f, Accents::LIST[i]);
        if (settings_->accent == i || hv) g.stroke_circle(d.x + dot * 0.5f, d.y + dot * 0.5f, dot * 0.5f + px(3), 2.0f, theme_.text);
    }
    y += px(44);
    // papeis de parede
    g.text(r.x + pad + px(4), y + px(2), "Papel de parede", theme_.text2, sf);
    int32_t tw = (w - 2 * pad - 5 * px(6)) / 6, th = px(36);
    static constexpr Color WP[6][2] = {{{20, 30, 90, 255}, {80, 140, 255, 255}}, {{40, 20, 80, 255}, {200, 120, 255, 255}}, {{214, 112, 86, 255}, {60, 24, 60, 255}},
                                       {{8, 40, 74, 255}, {60, 160, 220, 255}}, {{58, 60, 66, 255}, {16, 16, 19, 255}}, {{255, 210, 200, 255}, {196, 214, 255, 255}}};
    for (int i = 0; i < 6; ++i) {
        Rect c = {r.x + pad + i * (tw + px(6)), y + px(20), tw, th};
        bool hv = ui_.hot(c, Hit::CC_WALL, i);
        g.fill_round_vgradient(c, px(6), WP[i][0], WP[i][1]);
        if (settings_->wallpaper == i) g.stroke_round(c.inset(-px(3)), px(8), theme_.accent, 2.0f);
        else if (hv) g.stroke_round(c.inset(-px(2)), px(7), theme_.text2, 1.5f);
    }
    y += px(66);
    if (playing && y + px(62) <= r.bottom()) {
        Rect c = {r.x + pad, y, w - 2 * pad, px(60)};
        g.fill_round(c, px(12), theme_.dark ? rgba(255, 255, 255, 16) : rgba(255, 255, 255, 170));
        const AppInfo& ai = app_info(WIN_PLAYER);
        ui_.app_icon({c.x + px(10), c.y + px(10), px(40), px(40)}, ai.icon, ai.top, ai.bottom, false);
        int cur = player_->current_node();
        g.text(c.x + px(60), c.y + px(12), fs_->is_valid(cur) ? fs_->node(cur).name : "GiraAudio", theme_.text, nf, c.w - px(170));
        g.text(c.x + px(60), c.y + px(32), player_->state() == audio::PlayState::PLAYING ? "Tocando" : "Pausado", theme_.text2, sf);
        static constexpr uint16_t MI[3] = {gfont::ICON_PREV, gfont::ICON_PLAY, gfont::ICON_NEXT};
        for (int i = 0; i < 3; ++i) {
            uint16_t ic = (i == 1 && player_->state() == audio::PlayState::PLAYING) ? static_cast<uint16_t>(gfont::ICON_PAUSE) : MI[i];
            ui_.icon_button({c.right() - px(110) + i * px(34), c.y + px(14), px(32), px(32)}, ic, Hit::CC_MEDIA, i);
        }
    }
}

inline void DesktopEnvironment::render_calendar_flyout(Compositor& g) {
    int32_t w = kstd::min_i32(px(330), sw() - px(16));
    wallclock::DateTime dt = Shell::now_local(*info_, *settings_, stats_->uptime_sec);
    int32_t h = px(330) + kstd::min_i32(hist_n_, 3) * px(58) + px(30);
    Rect r = {sw() - w - px(10), MB() + px(6), w, kstd::min_i32(h, sh() - MB() - px(20))};
    ui_.hot(g.screen(), Hit::MENU_BG);
    g.shadow(r, px(16), px(30), 130, px(10));
    if (settings_->transparency) g.acrylic(r, px(16), theme_.menu_tint); else g.fill_round(r, px(16), theme_.card);
    g.stroke_round(r, px(16), theme_.border_strong);
    ui_.hot(r, Hit::SPOT_BOX);
    char title[64];
    kstd::strcpy_safe(title, wallclock::month_pt(dt.month), sizeof(title));
    title[0] = static_cast<char>(title[0] >= 'a' && title[0] <= 'z' ? title[0] - 32 : title[0]);
    kstd::strcat_safe(title, " de ", sizeof(title));
    kstd::cat_u64(title, static_cast<uint64_t>(dt.year), sizeof(title));
    g.text(r.x + px(18), r.y + px(14), title, theme_.text, F(Type::subtitle));
    CalendarApp::draw_month(ui_, {r.x + px(12), r.y + px(46), w - px(24), px(260)}, dt.year, static_cast<int32_t>(dt.month), static_cast<int32_t>(dt.day), Hit::CAL_DAY);
    int32_t y = r.y + px(318);
    g.hline(r.x + px(12), r.right() - px(12), y, theme_.divider);
    g.text(r.x + px(18), y + px(8), hist_n_ ? "Notificações" : "Sem notificações", theme_.text2, F(Type::body_med));
    y += px(34);
    for (int i = 0; i < hist_n_ && i < 3; ++i) {
        Rect c = {r.x + px(12), y, w - px(24), px(52)};
        if (c.bottom() > r.bottom() - px(6)) break;
        g.fill_round(c, px(10), theme_.dark ? rgba(255, 255, 255, 16) : rgba(255, 255, 255, 170));
        g.text(c.x + px(12), c.y + px(7), hist_[i].title, theme_.text, F(Type::body_bold), c.w - px(24));
        g.text(c.x + px(12), c.y + px(27), hist_[i].msg, theme_.text2, F(Type::caption), c.w - px(24));
        y += px(58);
    }
}

inline void DesktopEnvironment::render_snap_flyout(Compositor& g) {
    if (snap_win_ < 0 || snap_win_ >= WIN_COUNT || !visible(snap_win_)) { popup_ = Popup::NONE; return; }
    Rect wr = windows_[snap_win_].r;
    struct Layout { uint8_t n; uint8_t zones[4]; };
    static constexpr Layout LAYS[6] = {{2, {1, 2}}, {2, {10, 11}}, {3, {7, 8, 9}}, {4, {3, 4, 5, 6}}, {3, {1, 4, 6}}, {1, {0}}};
    int32_t cell_w = px(84), cell_h = px(56), gap = px(10), pad = px(12);
    int32_t w = 3 * cell_w + 2 * gap + 2 * pad, h = 2 * cell_h + gap + 2 * pad + px(22);
    Rect r = {kstd::clamp_i32(wr.x + px(40), px(4), sw() - w - px(4)), wr.y + TB(), w, h};
    ui_.hot(g.screen(), Hit::MENU_BG);
    g.shadow(r, px(12), px(24), 120, px(8));
    if (settings_->transparency) g.acrylic(r, px(12), theme_.menu_tint); else g.fill_round(r, px(12), theme_.card);
    g.stroke_round(r, px(12), theme_.border_strong);
    ui_.hot(r, Hit::SPOT_BOX);
    g.text(r.x + pad, r.y + px(8), "Layouts de Snap", theme_.text2, F(Type::caption));
    Rect a = work_area();
    for (int l = 0; l < 6; ++l) {
        Rect cell = {r.x + pad + (l % 3) * (cell_w + gap), r.y + pad + px(18) + (l / 3) * (cell_h + gap), cell_w, cell_h};
        g.fill_round(cell, px(6), theme_.dark ? rgba(255, 255, 255, 14) : rgba(0, 0, 0, 10));
        for (int z = 0; z < LAYS[l].n; ++z) {
            int zone = LAYS[l].zones[z];
            Rect sr = snap_rect(zone);
            Rect m = {cell.x + px(3) + (sr.x - a.x) * (cell.w - px(6)) / a.w, cell.y + px(3) + (sr.y - a.y) * (cell.h - px(6)) / a.h,
                      kstd::max_i32(px(4), sr.w * (cell.w - px(6)) / a.w - px(2)), kstd::max_i32(px(4), sr.h * (cell.h - px(6)) / a.h - px(2))};
            bool hv = ui_.hot(m, Hit::SNAP_ZONE, zone);
            g.fill_round(m, px(4), hv ? theme_.accent : (theme_.dark ? rgba(255, 255, 255, 46) : rgba(0, 0, 0, 34)));
        }
    }
}

inline void DesktopEnvironment::render_alttab(Compositor& g) {
    int32_t cs = px(96), gap = px(14), pad = px(18);
    int32_t n = alttab_n_;
    int32_t w = kstd::min_i32(n * (cs + gap) - gap + 2 * pad, sw() - px(20));
    int32_t per_row = kstd::max_i32(1, (w - 2 * pad + gap) / (cs + gap));
    int32_t rows = (n + per_row - 1) / per_row;
    int32_t h = rows * (cs + px(26)) + 2 * pad;
    Rect r = {(sw() - w) / 2, (sh() - h) / 2, w, h};
    g.shadow(r, px(18), px(40), 150, px(12));
    if (settings_->transparency) g.acrylic(r, px(18), theme_.menu_tint); else g.fill_round(r, px(18), theme_.card);
    g.stroke_round(r, px(18), theme_.border_strong);
    for (int32_t i = 0; i < n; ++i) {
        int id = alttab_ids_[i];
        const AppInfo& ai = app_info(id);
        Rect c = {r.x + pad + (i % per_row) * (cs + gap), r.y + pad + (i / per_row) * (cs + px(26)), cs, cs + px(20)};
        ui_.hot(c, Hit::ALTTAB_ITEM, i);
        if (i == alttab_sel_) { g.fill_round(c.inset(-px(4)), px(14), theme_.hover); g.stroke_round(c.inset(-px(4)), px(14), theme_.accent, 2.5f); }
        int32_t is = px(64);
        ui_.app_icon({c.x + (cs - is) / 2, c.y + px(6), is, is}, ai.icon, ai.top, ai.bottom);
        g.text_center({c.x, c.y + px(76), cs, px(18)}, ai.name, theme_.text, F(Type::caption));
    }
}

// v1.12: selecao de area para captura (macOS Cmd+Shift+4, Windows Win+Shift+S)
inline void DesktopEnvironment::render_area_select(Compositor& g) {
    Rect sc = g.screen();
    Color dim = rgba(0, 0, 0, 110), line = rgba(255, 255, 255, 230);
    Font cf = F(Type::caption);
    if (sel_.drag) {
        Rect r = area_rect().intersect(sc);
        g.fill_rect(sc.x, sc.y, sc.w, r.y - sc.y, dim);                                 // acima
        g.fill_rect(sc.x, r.y + r.h, sc.w, sc.y + sc.h - (r.y + r.h), dim);             // abaixo
        g.fill_rect(sc.x, r.y, r.x - sc.x, r.h, dim);                                   // esquerda
        g.fill_rect(r.x + r.w, r.y, sc.x + sc.w - (r.x + r.w), r.h, dim);               // direita
        g.fill_rect(r.x, r.y, r.w, 1, line); g.fill_rect(r.x, r.y + r.h - 1, r.w, 1, line);
        g.fill_rect(r.x, r.y, 1, r.h, line); g.fill_rect(r.x + r.w - 1, r.y, 1, r.h, line);
        for (int k = 0; k < 4; ++k) {   // alcas nos cantos
            int32_t hx = (k & 1) ? r.x + r.w - px(4) : r.x - px(2), hy = (k & 2) ? r.y + r.h - px(4) : r.y - px(2);
            g.fill_rect(hx, hy, px(6), px(6), line);
        }
        char t[32] = "";
        kstd::cat_u64(t, static_cast<uint64_t>(r.w), sizeof(t)); kstd::strcat_safe(t, " × ", sizeof(t)); kstd::cat_u64(t, static_cast<uint64_t>(r.h), sizeof(t));
        int32_t tw = g.text_width(t, cf) + px(14);
        Rect lb = {kstd::min_i32(r.x + r.w + px(6), sc.w - tw - px(4)), kstd::min_i32(r.y + r.h + px(6), sc.h - px(26)), tw, px(22)};
        g.fill_round(lb, px(6), rgba(20, 20, 24, 220));
        g.text_center(lb, t, rgba(255, 255, 255, 255), cf);
    } else {
        g.fill_rect(sc, rgba(0, 0, 0, 60));
        g.fill_rect(cursor_x_, sc.y, 1, sc.h, rgba(255, 255, 255, 150));   // mira
        g.fill_rect(sc.x, cursor_y_, sc.w, 1, rgba(255, 255, 255, 150));
        char t[32] = "";
        kstd::cat_u64(t, static_cast<uint64_t>(cursor_x_), sizeof(t)); kstd::strcat_safe(t, ", ", sizeof(t)); kstd::cat_u64(t, static_cast<uint64_t>(cursor_y_), sizeof(t));
        int32_t tw = g.text_width(t, cf) + px(14);
        Rect lb = {kstd::min_i32(cursor_x_ + px(10), sc.w - tw - px(4)), kstd::min_i32(cursor_y_ + px(10), sc.h - px(26)), tw, px(22)};
        g.fill_round(lb, px(6), rgba(20, 20, 24, 220));
        g.text_center(lb, t, rgba(255, 255, 255, 255), cf);
    }
    const char* hint = sel_rec_ ? "Gravar área: arraste para selecionar  ·  Clique: janela  ·  Enter: tela inteira  ·  Espaço: janela em foco  ·  Esc: cancelar"
                                : "Arraste para selecionar  ·  Clique: janela  ·  Enter: tela inteira  ·  Espaço: janela em foco  ·  Esc: cancelar";
    Font hf = F(Type::body);
    int32_t hw = g.text_width(hint, hf) + px(28);
    Rect hr = {(sc.w - hw) / 2, MB() + px(14), hw, px(34)};
    g.fill_round(hr, hr.h / 2, rgba(20, 20, 24, 225));
    g.text_center(hr, hint, rgba(255, 255, 255, 255), hf);
}

// v1.11: historico da area de transferencia (Win+V)
inline void DesktopEnvironment::render_clipboard(Compositor& g) {
    int32_t w = kstd::min_i32(px(380), sw() - px(20));
    int32_t n = clips_.count();
    int32_t ih = px(46), pad = px(12);
    int32_t h = pad + px(34) + (n ? kstd::min_i32(n, 8) * (ih + px(6)) : px(60)) + px(26) + pad;
    Rect r = {(sw() - w) / 2, kstd::max_i32(MB() + px(10), (sh() - h) / 2), w, h};
    ui_.hot(g.screen(), Hit::MENU_BG);
    g.shadow(r, px(16), px(30), 140, px(10));
    if (settings_->transparency && !power::manager().saver_mode()) g.acrylic(r, px(16), theme_.menu_tint); else g.fill_round(r, px(16), theme_.card);
    g.stroke_round(r, px(16), theme_.border_strong);
    ui_.hot(r, Hit::SPOT_BOX);
    Font tf = F(Type::body_bold), bf = F(Type::body), cf = F(Type::caption);
    g.icon(r.x + pad, r.y + pad + px(2), px(18), gfont::ICON_COPY, theme_.accent);
    g.text(r.x + pad + px(26), r.y + pad, "Área de transferência", theme_.text, tf);
    if (n) {
        Rect cl = {r.right() - pad - px(96), r.y + pad - px(2), px(96), px(26)};
        if (ui_.hot(cl, Hit::CLIP_CLEAR)) g.fill_round(cl, px(6), theme_.hover);
        g.text_center(cl, "Limpar tudo", theme_.accent, cf);
    }
    int32_t y = r.y + pad + px(34);
    if (!n) {
        g.text_center({r.x, y + px(8), r.w, px(20)}, "Nada copiado ainda", theme_.text2, bf);
        g.text_center({r.x, y + px(30), r.w, px(18)}, "Textos copiados com Ctrl+C aparecem aqui", theme_.text3, cf);
    }
    for (int32_t i = 0; i < n && i < 8; ++i) {
        Rect it = {r.x + pad, y, r.w - 2 * pad, ih};
        bool hv = ui_.hot(it, Hit::CLIP_ITEM, i);
        bool sel = i == clip_sel_;
        g.fill_round(it, px(10), sel ? theme_.hover : (hv ? theme_.card_hover : (theme_.dark ? rgba(255, 255, 255, 14) : rgba(255, 255, 255, 160))));
        if (sel) g.stroke_round(it, px(10), theme_.accent, 1.5f);
        char pv[96];
        clips_.preview(i, pv, sizeof(pv));
        g.text(it.x + px(12), it.y + px(6), pv[0] ? pv : "(espaços)", theme_.text, bf, it.w - px(56));
        char sz[40] = "";
        kstd::cat_u64(sz, clips_.size(i), sizeof(sz)); kstd::strcat_safe(sz, clips_.size(i) == 1 ? " caractere" : " bytes", sizeof(sz));
        if (clips_.pinned(i)) kstd::strcat_safe(sz, " · fixado", sizeof(sz));
        g.text(it.x + px(12), it.y + px(26), sz, theme_.text3, cf, it.w - px(56));
        Rect pin = {it.right() - px(36), it.y + (ih - px(28)) / 2, px(28), px(28)};
        if (ui_.hot(pin, Hit::CLIP_PIN, i)) g.fill_round(pin, px(6), theme_.hover);
        g.icon(pin.x + px(5), pin.y + px(5), px(18), clips_.pinned(i) ? gfont::ICON_STAR_FILL : gfont::ICON_STAR, clips_.pinned(i) ? theme_.accent : theme_.text2);
        y += ih + px(6);
    }
    g.text(r.x + pad, r.bottom() - pad - px(16), "Enter cola · P fixa · Del remove · L limpa · Esc fecha", theme_.text3, cf, r.w - 2 * pad);
}

inline void DesktopEnvironment::render_taskview(Compositor& g) {
    g.mica(g.screen(), 0, rgba(0, 0, 0, theme_.dark ? 150 : 110));
    ui_.hot(g.screen(), Hit::MENU_BG);
    // faixa de areas de trabalho
    int32_t tw = kstd::min_i32(px(220), (sw() - px(80)) / (desk_count_ + 1)), th = tw * sh() / kstd::max_i32(1, sw());
    int32_t total = (desk_count_ + (desk_count_ < MAX_DESKTOPS ? 1 : 0)) * (tw + px(20)) - px(20);
    int32_t x = (sw() - total) / 2, y = MB() + px(30);
    const uint32_t* wp = gfx_->wallpaper_pixels();
    for (int d = 0; d < desk_count_; ++d) {
        Rect c = {x, y, tw, th};
        bool hv = ui_.hot({c.x, c.y, c.w, c.h + px(26)}, Hit::DESK_SWITCH, d);
        if (wp) g.blit_scaled(c, wp, sw(), sh(), sw());
        // janelas desta area em miniatura
        for (int i = 0; i < WIN_COUNT; ++i) {
            int id = order_[i];
            const Window& w = windows_[id];
            if (!w.open || w.minimized || w.desktop != d) continue;
            Rect m = {c.x + w.r.x * c.w / sw(), c.y + w.r.y * c.h / sh(), kstd::max_i32(4, w.r.w * c.w / sw()), kstd::max_i32(4, w.r.h * c.h / sh())};
            g.fill_round(m, px(3), with_alpha(theme_.window, 235));
            g.stroke_round(m, px(3), theme_.border_strong);
        }
        g.stroke_round(c, px(8), d == desk_ ? theme_.accent : (hv ? rgba(255, 255, 255, 160) : rgba(255, 255, 255, 60)), d == desk_ ? 3.0f : 1.5f);
        char label[32] = "Área ";
        kstd::cat_u64(label, static_cast<uint64_t>(d + 1), sizeof(label));
        g.text_center({c.x, c.bottom() + px(6), c.w, px(20)}, label, rgba(255, 255, 255), F(Type::body_med));
        x += tw + px(20);
    }
    if (desk_count_ < MAX_DESKTOPS) {
        Rect c = {x, y, tw, th};
        bool hv = ui_.hot(c, Hit::DESK_ADD);
        g.fill_round(c, px(8), rgba(255, 255, 255, hv ? 50 : 26));
        g.stroke_round(c, px(8), rgba(255, 255, 255, 80), 1.5f);
        g.icon_center(c, px(28), gfont::ICON_PLUS, rgba(255, 255, 255));
        g.text_center({c.x, c.bottom() + px(6), c.w, px(20)}, "Nova área", rgba(255, 255, 255), F(Type::body_med));
    }
    // janelas da area atual em cartoes
    int ids[WIN_COUNT];
    int n = 0;
    for (int i = WIN_COUNT - 1; i >= 0; --i) { int id = order_[i]; if (windows_[id].open && windows_[id].desktop == desk_) ids[n++] = id; }
    Rect area = {px(40), y + th + px(60), sw() - px(80), sh() - (y + th + px(60)) - DOCK_H() - px(30)};
    if (n == 0) { g.text_center(area, "Nenhuma janela nesta área de trabalho", rgba(255, 255, 255, 200), F(Type::subtitle)); return; }
    int32_t cols = n <= 2 ? n : (n <= 6 ? 3 : 4);
    int32_t rows = (n + cols - 1) / cols;
    int32_t cw = kstd::min_i32(px(360), (area.w - (cols - 1) * px(24)) / cols);
    int32_t ch = kstd::min_i32(cw * 2 / 3 + px(30), (area.h - (rows - 1) * px(24)) / kstd::max_i32(1, rows));
    int32_t gx = area.x + (area.w - (cols * cw + (cols - 1) * px(24))) / 2;
    for (int i = 0; i < n; ++i) {
        int id = ids[i];
        const AppInfo& ai = app_info(id);
        Rect c = {gx + (i % cols) * (cw + px(24)), area.y + (i / cols) * (ch + px(24)), cw, ch - px(28)};
        bool hv = ui_.hot({c.x, c.y, c.w, ch}, Hit::TASKVIEW_WIN, id);
        g.shadow(c, px(10), px(20), 120, px(6));
        g.fill_round(c, px(10), id == WIN_TERMINAL ? theme_.term_bg : theme_.window);
        g.fill_round({c.x, c.y, c.w, px(24)}, px(10), theme_.window_alt, corner::TOP);
        for (int k = 0; k < 3; ++k) g.fill_circle(static_cast<float>(c.x + px(14) + k * px(14)), static_cast<float>(c.y + px(12)), static_cast<float>(px(4)), k == 0 ? rgba(255, 95, 87) : (k == 1 ? rgba(254, 188, 46) : rgba(40, 200, 64)));
        int32_t is = kstd::min_i32(px(56), c.h / 2);
        ui_.app_icon({c.x + (c.w - is) / 2, c.y + px(24) + (c.h - px(24) - is) / 2, is, is}, ai.icon, ai.top, ai.bottom);
        g.stroke_round(c, px(10), hv ? theme_.accent : theme_.border_strong, hv ? 2.5f : 1.0f);
        g.text_center({c.x, c.bottom() + px(6), c.w, px(20)}, ai.title, rgba(255, 255, 255), F(Type::body_med));
        if (windows_[id].minimized) g.text_center({c.x, c.bottom() - px(26), c.w, px(18)}, "minimizada", theme_.text3, F(Type::caption));
    }
}

inline void DesktopEnvironment::render_popup(Compositor& g) {
    switch (popup_) {
        case Popup::START: render_start(g); break;
        case Popup::SPOTLIGHT: render_spotlight(g); break;
        case Popup::DOCK_SEARCH: render_dock_search(g); break;
        case Popup::CONTROL: render_control(g); break;
        case Popup::CALENDAR: render_calendar_flyout(g); break;
        case Popup::SNAP: render_snap_flyout(g); break;
        case Popup::ALTTAB: render_alttab(g); break;
        case Popup::TASKVIEW: render_taskview(g); break;
        case Popup::CLIPBOARD: render_clipboard(g); break;
        case Popup::LOGO_MENU: ui_.hot(g.screen(), Hit::MENU_BG); render_menu(g, px(8), MB() + px(2)); break;
        case Popup::APP_MENU: {
            ui_.hot(g.screen(), Hit::MENU_BG);
            Rect m = hit_rect(Hit::MENUBAR_MENU, menu_open_);
            // reemite as entradas da barra para permitir trocar de menu com o mouse
            static constexpr const char* MENUS[5] = {"Arquivo", "Editar", "Exibir", "Janela", "Ajuda"};
            (void)MENUS;
            render_menu(g, m.empty() ? px(120) : m.x, MB() + px(2));
            break;
        }
        case Popup::CONTEXT: case Popup::POWER: ui_.hot(g.screen(), Hit::MENU_BG); render_menu(g, ctx_x_, ctx_y_ - (popup_ == Popup::POWER ? px(110) : 0)); break;
        default: break;
    }
}

// ================================================================ overlays modais
inline Rect DesktopEnvironment::overlay_panel(Compositor& g, int32_t w, int32_t h, const char* title, uint16_t icon) {
    g.fill_rect(g.screen(), rgba(0, 0, 0, 110));
    ui_.hot(g.screen(), Hit::OVERLAY_BG);
    w = kstd::min_i32(w, sw() - px(24));
    h = kstd::min_i32(h, sh() - px(24));
    Rect r = {(sw() - w) / 2, (sh() - h) / 2, w, h};
    g.shadow(r, px(14), px(40), 160, px(14));
    if (settings_->transparency) g.mica(r, px(14), theme_.titlebar_tint); else g.fill_round(r, px(14), theme_.window_alt);
    g.fill_round({r.x, r.y + px(52), r.w, r.h - px(52)}, px(14), theme_.window, corner::BOTTOM);
    g.stroke_round(r, px(14), theme_.border_strong);
    ui_.hot(r, Hit::OVERLAY_BODY);
    g.icon(r.x + px(18), r.y + px(16), px(20), icon, theme_.dark ? theme_.accent_text : theme_.accent, Weight::MEDIUM);
    g.text(r.x + px(48), r.y + px(15), title, theme_.text, F(Type::subtitle), r.w - px(110));
    Rect x = {r.right() - px(42), r.y + px(12), px(28), px(28)};
    ui_.icon_button(x, gfont::ICON_CLOSE, Hit::OVERLAY_CLOSE);
    g.hline(r.x + 1, r.right() - 1, r.y + px(52), theme_.divider);
    return r;
}

inline void DesktopEnvironment::render_overlay(Compositor& g) {
    Font bf = F(Type::body), cf = F(Type::caption);
    if (overlay_ == Overlay::HELP) {
        Rect r = overlay_panel(g, kstd::min_i32(px(860), sw() - px(20)), kstd::min_i32(px(640), sh() - px(20)), "Atalhos do GiraOS Elite", gfont::ICON_KEYBOARD);
        struct Row { const char* k; const char* v; };
        static constexpr Row ROWS[] = {
            {"Win / F10", "menu Iniciar"}, {"Ctrl+Espaço", "busca universal (apps, arquivos, contas)"},
            {"Alt+Tab", "alternar janelas"}, {"Win+Tab / F8", "visão de tarefas e áreas de trabalho"},
            {"Ctrl+Alt+← →", "trocar de área de trabalho"}, {"Win+← → ↑ ↓", "snap à esquerda/direita, maximizar, minimizar"},
            {"Win+D", "mostrar a área de trabalho"}, {"Win+L / Ctrl+Alt+L", "bloquear"},
            {"F2 F3 F4", "Arquivos · Monitor · Terminal"}, {"F6 F7", "GiraStudio · Música"},
            {"F9 / Win+A", "Central de Controle"}, {"Ctrl+W / Alt+F4", "fechar a janela"},
            {"Arquivos", "N novo · M pasta · Del excluir · V grade · / buscar"}, {"Arquivos", "E executar · X extrair · I inspecionar · O abrir na IDE"},
            {"GiraStudio", "F5 compilar e executar · Ctrl+S salvar · F12 definição"}, {"Terminal", "'ajuda' lista os comandos do GiraShell"},
            {"Mouse", "arraste o título · borda da tela faz snap · 2 cliques maximiza"}, {"Botão verde", "segure o mouse para ver os Layouts de Snap"},
            {"Ctrl+Shift+3", "captura da tela inteira"}, {"Ctrl+Shift+4 / Win+Shift+S", "captura de área (Espaço: janela)"},
            {"Ctrl+Shift+5", "captura da janela em foco"}, {"Win+Alt+R", "gravar a tela em MP4 com som"}, {"Win+Shift+R", "gravar uma área"}, {"Win+Ctrl+Enter", "ligar o Narrador"}, {"Tab / Shift+Tab", "percorrer os controles do app"},
            {"Win+V", "histórico da área de transferência"}, {"Win + / Win −", "lupa (Win+Esc desliga)"},
            {"Ctrl+Alt+N", "luz noturna"}, {"Win+Ctrl+C", "filtro de cor"},
        };
        constexpr int32_t NR = static_cast<int32_t>(sizeof(ROWS) / sizeof(ROWS[0]));
        int32_t colw = (r.w - px(48)) / 2;
        int32_t rows_per_col = (NR + 1) / 2;
        int32_t rh = kstd::max_i32(px(18), kstd::min_i32(px(48), (r.h - px(90)) / rows_per_col));
        Font kf = F(Type::body_med);
        for (int32_t i = 0; i < NR; ++i) {
            int32_t col = i / rows_per_col, row = i % rows_per_col;
            int32_t x = r.x + px(24) + col * colw, y = r.y + px(68) + row * rh;
            if (y + px(16) > r.bottom() - px(10)) continue;
            Rect kb = {x, y, kstd::min_i32(g.text_width(ROWS[i].k, cf) + px(14), colw / 2), px(22)};
            g.fill_round(kb, px(5), theme_.dark ? rgba(255, 255, 255, 22) : rgba(0, 0, 0, 14));
            g.text_center(kb, ROWS[i].k, theme_.text, cf);
            g.text(kb.right() + px(10), y + px(2), ROWS[i].v, theme_.text2, bf, colw - (kb.w + px(18)));
            (void)kf;
        }
    } else if (overlay_ == Overlay::STRESS) {
        Rect r = overlay_panel(g, px(600), px(360), "Relatório da suíte de estresse", gfont::ICON_CPU_GRAPH);
        int32_t x = r.x + px(22), y = r.y + px(70), w = r.w - px(44);
        char l[128];
        auto status = [&](bool ok, bool skipped, const char* title, const char* detail) {
            Color c = skipped ? theme_.orange : (ok ? theme_.green : theme_.red);
            g.fill_circle(static_cast<float>(x + px(8)), static_cast<float>(y + px(9)), static_cast<float>(px(7)), c);
            g.icon(x + px(3), y + px(4), px(10), ok ? gfont::ICON_CHECK : gfont::ICON_CLOSE, rgba(255, 255, 255), Weight::BOLD);
            g.text(x + px(26), y, title, theme_.text, F(Type::body_med), px(160));
            g.text(x + px(200), y, detail, theme_.text2, bf, w - px(200));
            y += px(32);
        };
        l[0] = '\0';
        kstd::cat_u64(l, stress_.mm.bytes_tested >> 10, sizeof(l)); kstd::strcat_safe(l, " KiB · escrita ", sizeof(l));
        kstd::cat_u64(l, stress_.mm.write_mbps, sizeof(l)); kstd::strcat_safe(l, " · cópia ", sizeof(l));
        kstd::cat_u64(l, stress_.mm.copy_mbps, sizeof(l)); kstd::strcat_safe(l, " MiB/s", sizeof(l));
        status(stress_.mm.ok, stress_.mm.skipped, "Memória física", l);
        l[0] = '\0';
        kstd::cat_u64(l, stress_.sched.ops, sizeof(l)); kstd::strcat_safe(l, " operações, zero vazamento", sizeof(l));
        status(stress_.sched.ok, stress_.sched.skipped, "Escalonador", l);
        l[0] = '\0';
        kstd::cat_u64(l, stress_.fs.ops, sizeof(l)); kstd::strcat_safe(l, " operações em /tmp", sizeof(l));
        status(stress_.fs.ok, stress_.fs.skipped, "OmniFS", l);
        l[0] = '\0';
        kstd::cat_u64(l, stress_.render_us, sizeof(l)); kstd::strcat_safe(l, " µs/quadro · ", sizeof(l));
        kstd::cat_u64(l, stress_.fill_mpix, sizeof(l)); kstd::strcat_safe(l, " Mpix/s", sizeof(l));
        status(true, false, "Composição", l);
        l[0] = '\0';
        kstd::cat_u64(l, stress_.present_mbps, sizeof(l)); kstd::strcat_safe(l, " MiB/s para a VRAM", sizeof(l));
        status(gfx_->double_buffered(), !gfx_->double_buffered(), "Apresentação", l);
        kstd::strcpy_safe(l, "Tempo total: ", sizeof(l));
        kstd::cat_u64(l, stress_.elapsed_us / 1000, sizeof(l)); kstd::strcat_safe(l, ",", sizeof(l));
        kstd::cat_u64_pad(l, (stress_.elapsed_us % 1000) / 10, 2, sizeof(l)); kstd::strcat_safe(l, " ms · ", sizeof(l));
        kstd::strcat_safe(l, hal::cpu_features(), sizeof(l));
        g.text(x, y + px(6), l, theme_.dark ? theme_.accent_text : theme_.accent, bf, w);
        g.text(x, r.bottom() - px(28), "Esc fecha · resultados também no Terminal", theme_.text3, cf, w);
    } else if (overlay_ == Overlay::VIEWER) {
        if (!fs_->is_valid(viewer_node_)) { overlay_ = Overlay::NONE; return; }
        const OmniNode& nd = fs_->node(viewer_node_);
        char title[96];
        kstd::strcpy_safe(title, nd.name, sizeof(title));
        Rect r = overlay_panel(g, px(820), px(600), title, viewer_md_ ? gfont::ICON_BOOK : gfont::ICON_FILE);
        Rect txt = {r.x + px(24), r.y + px(66), r.w - px(48), r.h - px(100)};
        Rect c = g.clip();
        g.set_clip(txt);
        int32_t lines;
        int32_t lh = px(15) * S();
        int32_t vis = txt.h / kstd::max_i32(1, lh);
        if (viewer_md_) {
            md::Renderer mr;
            md::Theme th{Palette::TEXT_PRIMARY, theme_.accent, Palette::TEXT_DIM, Color{8, 10, 16, 255}, Color{130, 220, 160, 255}, Palette::ACCENT_CYAN};
            if (!theme_.dark) th = md::Theme{theme_.text, theme_.accent, theme_.text3, rgba(236, 236, 240), rgba(20, 130, 60), theme_.blue};
            int32_t total = mr.render(g, txt, nd.content, nd.size_bytes, viewer_scroll_ * lh, th, S(), true);
            lines = total / kstd::max_i32(1, lh) + 1;
        } else {
            Font mf = F(Type::mono);
            lh = g.line_height(mf);
            vis = txt.h / kstd::max_i32(1, lh);
            lines = g.text_wrapped(txt, nd.content, theme_.text, mf, viewer_scroll_, lh);
        }
        g.set_clip(c);
        viewer_scroll_ = kstd::clamp_i32(viewer_scroll_, 0, kstd::max_i32(0, lines - vis));
        char foot[96] = "";
        char sz[24];
        dk::fmt_size(nd.size_bytes, sz, sizeof(sz));
        kstd::strcat_safe(foot, sz, sizeof(foot)); kstd::strcat_safe(foot, " · ", sizeof(foot));
        kstd::cat_u64(foot, static_cast<uint64_t>(lines), sizeof(foot)); kstd::strcat_safe(foot, viewer_md_ ? " linhas renderizadas · setas rolam · Esc fecha" : " linhas · setas rolam · Esc fecha", sizeof(foot));
        g.text(r.x + px(24), r.bottom() - px(28), foot, theme_.text3, cf, r.w - px(48));
    } else if (overlay_ == Overlay::ARCHIVE) {
        if (!fs_->is_valid(viewer_node_)) { overlay_ = Overlay::NONE; return; }
        const OmniNode& nd = fs_->node(viewer_node_);
        if (arc_cached_ != viewer_node_) { arc_con_.clear(); arc_con_.set_columns(96); apps::inspect_node(*fs_, viewer_node_, arc_con_); arc_cached_ = viewer_node_; }
        archive::TypeInfo ti = apps::type_of(*fs_, viewer_node_);
        bool is_arc = ti.kind == archive::Kind::ZIP || ti.kind == archive::Kind::TAR || ti.kind == archive::Kind::GZIP || ti.kind == archive::Kind::TARGZ || ti.kind == archive::Kind::RAR;
        char title[96];
        kstd::strcpy_safe(title, is_arc ? "Compactado — " : "Executável — ", sizeof(title));
        kstd::strcat_safe(title, nd.name, sizeof(title));
        Rect r = overlay_panel(g, px(820), px(540), title, is_arc ? gfont::ICON_ARCHIVE : gfont::ICON_PACKAGE);
        Rect txt = {r.x + px(24), r.y + px(66), r.w - px(48), r.h - px(130)};
        Font mf = F(Type::mono);
        int32_t lh = g.line_height(mf);
        int32_t vis = txt.h / kstd::max_i32(1, lh);
        int32_t total = arc_con_.line_count();
        viewer_scroll_ = kstd::clamp_i32(viewer_scroll_, 0, kstd::max_i32(0, total - vis));
        Rect c = g.clip();
        g.set_clip(txt);
        for (int32_t i = 0; i < vis && viewer_scroll_ + i < total; ++i) {
            Tone tn;
            const char* l = arc_con_.text_at(viewer_scroll_ + i, tn);
            g.text(txt.x, txt.y + i * lh, l, tn == Tone::NORMAL ? theme_.text : tone_color(tn), mf, txt.w);
        }
        g.set_clip(c);
        Rect bt = {r.x + px(24), r.bottom() - px(50), px(190), px(32)};
        ui_.button(bt, is_arc ? "Extrair aqui (X)" : "Executar (E)", is_arc ? Hit::ARC_EXTRACT : Hit::ARC_RUN, 0, Ui::Btn::PRIMARY, is_arc ? gfont::ICON_DOWNLOAD : gfont::ICON_PLAY);
        g.text(bt.right() + px(16), g.vcenter(bt, cf), "setas rolam · Esc fecha", theme_.text3, cf, r.right() - bt.right() - px(30));
    }
}

