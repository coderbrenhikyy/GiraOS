#pragma once
// Calendario do GiraOS Elite 1.0: grade mensal navegavel, relogio analogico,
// detalhes do dia (dia do ano, semana ISO, fase da lua) e lembretes.
#include "../app_base.hpp"

class CalendarApp final : public App {
public:
    static int32_t days_in_month(int32_t y, int32_t m) {
        static constexpr int8_t D[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if (m == 2) return ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : 28;
        return D[(m - 1) % 12];
    }
    static int32_t weekday(int32_t y, int32_t m, int32_t d) {
        int64_t days = wallclock::days_from_civil(y, static_cast<uint32_t>(m), static_cast<uint32_t>(d));
        return static_cast<int32_t>(((days + 4) % 7 + 7) % 7); // 0 = domingo
    }

    static int32_t iso_week(int32_t y, int32_t m, int32_t d) {
        int64_t serial = wallclock::days_from_civil(y, static_cast<uint32_t>(m), static_cast<uint32_t>(d));
        int32_t iso_wd = static_cast<int32_t>(((serial + 3) % 7 + 7) % 7); // 0 = segunda .. 6 = domingo
        int64_t thu = serial + (3 - iso_wd); // quinta-feira da mesma semana ISO define o ano ISO
        wallclock::DateTime tdt = wallclock::from_epoch(thu * 86400);
        int64_t jan1 = wallclock::days_from_civil(tdt.year, 1, 1);
        return static_cast<int32_t>((thu - jan1) / 7 + 1);
    }

    struct Event { int32_t y = 0; int8_t m = 0, d = 0; char text[64] = ""; };
    static constexpr int MAX_EVENTS = 64;

    // Grade do mes (usada tambem pelo flyout do relogio na barra de menus).
    static void draw_month(Ui& ui, Rect r, int32_t year, int32_t month, int32_t highlight, Hit kind, int32_t sel_day = 0, int app = -1, uint32_t event_mask = 0) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        static constexpr const char* WD[7] = {"D", "S", "T", "Q", "Q", "S", "S"};
        int32_t cw = r.w / 7, ch = (r.h - ui.px(24)) / 6;
        Font cf = ui.font(Type::caption), bf = ui.font(Type::body);
        for (int i = 0; i < 7; ++i) g.text_center({r.x + i * cw, r.y, cw, ui.px(20)}, WD[i], t.text3, cf);
        int32_t first = weekday(year, month, 1);
        int32_t n = days_in_month(year, month);
        for (int32_t d = 1; d <= n; ++d) {
            int32_t idx = first + d - 1;
            Rect c = {r.x + (idx % 7) * cw, r.y + ui.px(24) + (idx / 7) * ch, cw, ch};
            int32_t arg = app >= 0 ? app_ctrl(app, d) : d;
            bool hv = ui.hot(c, kind, arg);
            float cx = c.x + cw * 0.5f, cy = c.y + ch * 0.5f, rad = static_cast<float>(kstd::min_i32(cw, ch)) * 0.42f;
            if (d == highlight) g.fill_circle(cx, cy, rad, t.accent);
            else if (d == sel_day) g.stroke_circle(cx, cy, rad, 1.5f, t.accent);
            else if (hv) g.fill_circle(cx, cy, rad, t.hover);
            char s[4] = "";
            kstd::cat_u64(s, static_cast<uint64_t>(d), sizeof(s));
            bool weekend = (idx % 7) == 0 || (idx % 7) == 6;
            g.text_center(c, s, d == highlight ? t.on_accent : (weekend ? t.text2 : t.text), bf);
            if (d <= 31 && (event_mask & (1u << (d - 1)))) {
                g.fill_circle(cx, cy + rad * 0.65f, static_cast<float>(ui.px(2)), d == highlight ? t.on_accent : t.accent);
            }
        }
    }

    void on_open() override { if (!year_) today(); if (!ev_loaded_) load_events(); }
    int event_count() const { return nevents_; }
    bool add_event(int32_t y, int32_t m, int32_t d, const char* txt) {
        if (!txt || !txt[0] || nevents_ >= MAX_EVENTS) return false;
        Event& e = events_[nevents_++];
        e.y = y; e.m = static_cast<int8_t>(m); e.d = static_cast<int8_t>(d);
        kstd::strcpy_safe(e.text, txt, sizeof(e.text));
        save_events();
        return true;
    }

    bool key(const InputEvent& ev) override {
        if (input_focus_) {
            if (ev.key == Key::ESC) { input_focus_ = false; return true; }
            if (ev.key == Key::ENTER) {
                if (draft_[0]) {
                    wallclock::DateTime now = now_dt();
                    int32_t d = sel_ ? sel_ : static_cast<int32_t>(now.day);
                    add_event(year_, month_, kstd::min_i32(d, days_in_month(year_, month_)), draft_);
                    draft_[0] = 0; draft_len_ = 0;
                }
                input_focus_ = false;
                return true;
            }
            if (ev.key == Key::BACKSPACE) {
                if (draft_len_ > 0) {
                    --draft_len_;
                    while (draft_len_ > 0 && (static_cast<uint8_t>(draft_[draft_len_]) & 0xC0) == 0x80) --draft_len_;
                    draft_[draft_len_] = 0;
                }
                return true;
            }
            if (ev.key == Key::CHAR && !(ev.mods & Mod::CTRL) && ev.cp >= 0x20 && ev.cp != '|') {
                char u[5]; int n = kstd::utf8_encode(ev.cp, u);
                if (draft_len_ + n < static_cast<int>(sizeof(draft_)) - 1) {
                    for (int i = 0; i < n; ++i) draft_[draft_len_++] = u[i];
                    draft_[draft_len_] = 0;
                }
                return true;
            }
            return true;
        }
        if (ev.key == Key::LEFT) { shift_month(-1); return true; }
        if (ev.key == Key::RIGHT) { shift_month(+1); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'h') { today(); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'n') { input_focus_ = true; return true; }
        return false;
    }
    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 40); if (env_.desk) env_.desk->request_redraw(); }
    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1000) { shift_month(-1); input_focus_ = false; }
        else if (ctrl == 1001) { shift_month(+1); input_focus_ = false; }
        else if (ctrl == 1002) { today(); input_focus_ = false; }
        else if (ctrl == 1010) input_focus_ = true;
        else if (ctrl == 1011) {
            if (draft_[0]) {
                wallclock::DateTime now = now_dt();
                int32_t d = sel_ ? sel_ : static_cast<int32_t>(now.day);
                add_event(year_, month_, kstd::min_i32(d, days_in_month(year_, month_)), draft_);
                draft_[0] = 0; draft_len_ = 0;
            }
            input_focus_ = false;
        } else if (ctrl >= 1100 && ctrl < 1100 + MAX_EVENTS) {
            int idx = ctrl - 1100;
            if (idx >= 0 && idx < nevents_) {
                for (int i = idx; i + 1 < nevents_; ++i) events_[i] = events_[i + 1];
                --nevents_;
                save_events();
            }
        } else if (ctrl >= 1 && ctrl <= 31) { sel_ = ctrl; input_focus_ = false; }
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        if (!year_) today();
        if (!ev_loaded_) load_events();
        wallclock::DateTime now = now_dt();
        g.fill_rect(b, t.window);
        bool side = b.w >= ui.px(620);
        Rect cal = side ? Rect{b.x, b.y, b.w - ui.px(260), b.h} : b;
        int32_t pad = ui.px(20);
        char title[64];
        kstd::strcpy_safe(title, wallclock::month_pt(static_cast<uint32_t>(month_)), sizeof(title));
        if (title[0] >= 'a' && title[0] <= 'z') title[0] = static_cast<char>(title[0] - 32);
        kstd::strcat_safe(title, " ", sizeof(title));
        kstd::cat_u64(title, static_cast<uint64_t>(year_), sizeof(title));
        g.text(cal.x + pad, cal.y + ui.px(16), title, t.text, ui.font(Type::title_lg));
        int32_t bx = cal.right() - pad - ui.px(170);
        ui.button({bx, cal.y + ui.px(18), ui.px(70), ui.px(30)}, "Hoje", Hit::APP, app_ctrl(WIN_CALENDAR, 1002));
        ui.icon_button({bx + ui.px(80), cal.y + ui.px(18), ui.px(36), ui.px(30)}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_CALENDAR, 1000));
        ui.icon_button({bx + ui.px(120), cal.y + ui.px(18), ui.px(36), ui.px(30)}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_CALENDAR, 1001));
        int32_t hl = (year_ == now.year && month_ == static_cast<int32_t>(now.month)) ? static_cast<int32_t>(now.day) : 0;
        uint32_t mask = 0;
        for (int i = 0; i < nevents_; ++i)
            if (events_[i].y == year_ && events_[i].m == month_ && events_[i].d >= 1 && events_[i].d <= 31)
                mask |= (1u << (events_[i].d - 1));
        draw_month(ui, {cal.x + pad, cal.y + ui.px(70), cal.w - 2 * pad, cal.h - ui.px(90)}, year_, month_, hl, Hit::APP, sel_, WIN_CALENDAR, mask);
        if (!side) return;
        Rect sd = {cal.right(), b.y, b.right() - cal.right(), b.h};
        g.fill_rect(sd, t.window_alt);
        g.vline(sd.x, sd.y, sd.bottom(), t.divider);
        // relogio analogico
        float cx = sd.x + sd.w * 0.5f, cy = sd.y + ui.px(96), R = static_cast<float>(ui.px(74));
        g.fill_circle(cx, cy, R, t.card);
        g.stroke_circle(cx, cy, R, 1.5f, t.border_strong);
        for (int i = 0; i < 60; ++i) {
            float s, c;
            gfont::sincos_deg(i * 6.0f, s, c);
            float r0 = i % 5 == 0 ? R - ui.px(10) : R - ui.px(5);
            g.line(cx + s * r0, cy - c * r0, cx + s * (R - ui.px(3)), cy - c * (R - ui.px(3)), i % 5 == 0 ? 2.0f : 1.0f, i % 5 == 0 ? t.text : t.text3);
        }
        auto hand = [&](float deg, float len, float w, Color col) { float s, c; gfont::sincos_deg(deg, s, c); g.line(cx, cy, cx + s * len, cy - c * len, w, col); };
        hand((now.hour % 12) * 30.0f + now.minute * 0.5f, R * 0.5f, 4.0f, t.text);
        hand(now.minute * 6.0f + now.second * 0.1f, R * 0.75f, 3.0f, t.text);
        hand(now.second * 6.0f, R * 0.82f, 1.5f, t.red);
        g.fill_circle(cx, cy, 4, t.red);
        // detalhes do dia selecionado
        int32_t d = kstd::min_i32(sel_ ? sel_ : static_cast<int32_t>(now.day), days_in_month(year_, month_));
        int32_t y = sd.y + ui.px(184);
        char line[96];
        int32_t wd = weekday(year_, month_, d);
        kstd::strcpy_safe(line, wallclock::weekday_pt(static_cast<uint32_t>(wd)), sizeof(line));
        if (line[0] >= 'a' && line[0] <= 'z') line[0] = static_cast<char>(line[0] - 32);
        g.text(sd.x + ui.px(16), y, line, t.text, ui.font(Type::subtitle), sd.w - ui.px(24));
        y += ui.px(24);
        line[0] = 0;
        kstd::cat_u64(line, static_cast<uint64_t>(d), sizeof(line)); kstd::strcat_safe(line, " de ", sizeof(line));
        kstd::strcat_safe(line, wallclock::month_pt(static_cast<uint32_t>(month_)), sizeof(line));
        g.text(sd.x + ui.px(16), y, line, t.text2, ui.font(Type::body));
        y += ui.px(28);
        int64_t doy = wallclock::days_from_civil(year_, static_cast<uint32_t>(month_), static_cast<uint32_t>(d)) - wallclock::days_from_civil(year_, 1, 1) + 1;
        kstd::strcpy_safe(line, "Dia ", sizeof(line)); kstd::cat_u64(line, static_cast<uint64_t>(doy), sizeof(line));
        kstd::strcat_safe(line, " · Semana ", sizeof(line)); kstd::cat_u64(line, static_cast<uint64_t>(iso_week(year_, month_, d)), sizeof(line));
        g.text(sd.x + ui.px(16), y, line, t.text2, ui.font(Type::caption)); y += ui.px(20);
        // fase da lua (ciclo sinodico de 29,53 dias a partir de 06/01/2000)
        int64_t days = wallclock::days_from_civil(year_, static_cast<uint32_t>(month_), static_cast<uint32_t>(d)) - wallclock::days_from_civil(2000, 1, 6);
        int32_t ph = static_cast<int32_t>(((days * 1000) % 29530 + 29530) % 29530) / 1000;
        static constexpr const char* PH[8] = {"Lua nova", "Crescente", "Quarto crescente", "Crescente gibosa", "Lua cheia", "Minguante gibosa", "Quarto minguante", "Minguante"};
        kstd::strcpy_safe(line, "Lua: ", sizeof(line)); kstd::strcat_safe(line, PH[(ph * 8 + 14) / 30 % 8], sizeof(line));
        g.text(sd.x + ui.px(16), y, line, t.text2, ui.font(Type::caption), sd.w - ui.px(24));
        y += ui.px(26);
        g.hline(sd.x + ui.px(16), sd.right() - ui.px(16), y, t.divider);
        y += ui.px(10);
        g.text(sd.x + ui.px(16), y, "Lembretes do dia", t.text, ui.font(Type::body_med));
        y += ui.px(24);
        // campo para novo lembrete
        Rect inp = {sd.x + ui.px(16), y, sd.w - ui.px(66), ui.px(28)};
        ui.hot(inp, Hit::APP, app_ctrl(WIN_CALENDAR, 1010));
        g.fill_round(inp, ui.px(6), t.input);
        g.stroke_round(inp, ui.px(6), input_focus_ ? t.accent : t.border);
        g.text(inp.x + ui.px(8), g.vcenter(inp, ui.font(Type::caption)), draft_[0] ? draft_ : "Novo lembrete…", draft_[0] ? t.text : t.text3, ui.font(Type::caption), inp.w - ui.px(14));
        ui.button({inp.right() + ui.px(6), y, ui.px(28), ui.px(28)}, "+", Hit::APP, app_ctrl(WIN_CALENDAR, 1011), Ui::Btn::PRIMARY);
        y += ui.px(36);
        int shown = 0;
        const int32_t list_top = y;
        Rect saved_clip = g.clip();
        g.set_clip(Rect{sd.x, list_top, sd.w, sd.bottom() - list_top}.intersect(saved_clip));   // a lista rola dentro da area
        for (int i = 0; i < nevents_; ++i) {
            if (events_[i].y != year_ || events_[i].m != month_ || events_[i].d != d) continue;
            Rect er = {sd.x + ui.px(16), y - scroll_, sd.w - ui.px(32), ui.px(26)};
            g.fill_round(er, ui.px(6), t.card);
            g.text(er.x + ui.px(8), g.vcenter(er, ui.font(Type::caption)), events_[i].text, t.text, ui.font(Type::caption), er.w - ui.px(30));
            ui.icon_button({er.right() - ui.px(24), er.y + ui.px(2), ui.px(22), ui.px(22)}, gfont::ICON_CLOSE, Hit::APP, app_ctrl(WIN_CALENDAR, 1100 + i));
            y += ui.px(30); ++shown;
        }
        g.set_clip(saved_clip);
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, (y - list_top) - (sd.bottom() - list_top)));
        if (!shown) g.text(sd.x + ui.px(16), y, "Sem lembretes para esta data.", t.text3, ui.font(Type::caption), sd.w - ui.px(32));
    }

private:
    wallclock::DateTime now_dt() const {
        int64_t e = wallclock::boot_epoch(env_.info->boot_time) + static_cast<int64_t>(env_.stats->uptime_sec) + env_.settings->tz_offset_min * 60;
        return wallclock::from_epoch(e);
    }
    void today() { wallclock::DateTime n = now_dt(); year_ = n.year; month_ = static_cast<int32_t>(n.month); sel_ = static_cast<int32_t>(n.day); }
    void shift_month(int d) {
        month_ += d;
        if (month_ < 1) { month_ = 12; --year_; }
        if (month_ > 12) { month_ = 1; ++year_; }
        sel_ = 0;
    }
    void load_events() {
        ev_loaded_ = true;
        nevents_ = 0;
        if (!env_.fs) return;
        int f = env_.fs->resolve("/disco/calendario/eventos.txt", OmniFS::ROOT);
        if (f < 0) return;
        const char* p = env_.fs->node(f).content;
        while (*p && nevents_ < MAX_EVENTS) {
            const char* eol = p;
            while (*eol && *eol != '\n') ++eol;
            // YYYY-MM-DD|texto
            int64_t y = 0, m = 0, d = 0;
            const char* sep = nullptr;
            for (const char* q = p; q < eol; ++q) if (*q == '|') { sep = q; break; }
            if (sep && sep - p >= 8) {
                char num[8];
                auto rd = [&](const char* a, size_t len, int64_t& out) {
                    if (len >= sizeof(num)) return false;
                    for (size_t i = 0; i < len; ++i) num[i] = a[i];
                    num[len] = 0;
                    return kstd::parse_i64(num, out);
                };
                if (p[4] == '-' && p[7] == '-' && rd(p, 4, y) && rd(p + 5, 2, m) && rd(p + 8, 2, d) && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
                    Event& e = events_[nevents_++];
                    e.y = static_cast<int32_t>(y); e.m = static_cast<int8_t>(m); e.d = static_cast<int8_t>(d);
                    size_t tl = static_cast<size_t>(eol - (sep + 1));
                    if (tl >= sizeof(e.text)) tl = sizeof(e.text) - 1;
                    memcpy(e.text, sep + 1, tl);
                    e.text[tl] = 0;
                }
            }
            p = *eol ? eol + 1 : eol;
        }
    }
    void save_events() {
        if (!env_.fs) return;
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/calendario");
        if (dir < 0) return;
        kbuf out;
        for (int i = 0; i < nevents_; ++i) {
            out.append_i64(events_[i].y); out.push('-');
            if (events_[i].m < 10) out.push('0');
            out.append_i64(events_[i].m); out.push('-');
            if (events_[i].d < 10) out.push('0');
            out.append_i64(events_[i].d); out.push('|');
            out.append(events_[i].text); out.push('\n');
        }
        int f = fs.find_child(dir, "eventos.txt");
        if (f < 0) f = fs.create(dir, "eventos.txt", false, "");
        if (f >= 0 && fs.write_bin(f, out.data, out.size, false) == FsError::OK) persist_to_boot_volume(fs, env_.info, f);
        out.release();
    }
    int32_t year_ = 0, month_ = 1, sel_ = 0;
    int32_t scroll_ = 0;                                   // rolagem da lista de lembretes do dia
    Event   events_[MAX_EVENTS]{};
    int     nevents_ = 0;
    bool    ev_loaded_ = false, input_focus_ = false;
    char    draft_[64] = "";
    int     draft_len_ = 0;
};

