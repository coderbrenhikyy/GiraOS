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

    // Grade do mes (usada tambem pelo flyout do relogio na barra de menus).
    static void draw_month(Ui& ui, Rect r, int32_t year, int32_t month, int32_t highlight, Hit kind, int32_t sel_day = 0, int app = -1) {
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
        }
    }

    void on_open() override { if (!year_) today(); }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::LEFT) { shift_month(-1); return true; }
        if (ev.key == Key::RIGHT) { shift_month(+1); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'h') { today(); return true; }
        return false;
    }
    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1000) shift_month(-1);
        else if (ctrl == 1001) shift_month(+1);
        else if (ctrl == 1002) today();
        else if (ctrl >= 1 && ctrl <= 31) sel_ = ctrl;
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        if (!year_) today();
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
        draw_month(ui, {cal.x + pad, cal.y + ui.px(70), cal.w - 2 * pad, cal.h - ui.px(90)}, year_, month_, hl, Hit::APP, sel_, WIN_CALENDAR);
        if (!side) return;
        Rect sd = {cal.right(), b.y, b.right() - cal.right(), b.h};
        g.fill_rect(sd, t.window_alt);
        g.vline(sd.x, sd.y, sd.bottom(), t.divider);
        // relogio analogico
        float cx = sd.x + sd.w * 0.5f, cy = sd.y + ui.px(110), R = static_cast<float>(ui.px(84));
        g.fill_circle(cx, cy, R, t.card);
        g.stroke_circle(cx, cy, R, 1.5f, t.border_strong);
        for (int i = 0; i < 60; ++i) {
            float s, c;
            gfont::sincos_deg(i * 6.0f, s, c);
            float r0 = i % 5 == 0 ? R - ui.px(12) : R - ui.px(6);
            g.line(cx + s * r0, cy - c * r0, cx + s * (R - ui.px(3)), cy - c * (R - ui.px(3)), i % 5 == 0 ? 2.0f : 1.0f, i % 5 == 0 ? t.text : t.text3);
        }
        auto hand = [&](float deg, float len, float w, Color col) { float s, c; gfont::sincos_deg(deg, s, c); g.line(cx, cy, cx + s * len, cy - c * len, w, col); };
        hand((now.hour % 12) * 30.0f + now.minute * 0.5f, R * 0.5f, 4.0f, t.text);
        hand(now.minute * 6.0f + now.second * 0.1f, R * 0.75f, 3.0f, t.text);
        hand(now.second * 6.0f, R * 0.82f, 1.5f, t.red);
        g.fill_circle(cx, cy, 4, t.red);
        // detalhes do dia selecionado
        int32_t d = sel_ ? sel_ : static_cast<int32_t>(now.day);
        int32_t y = sd.y + ui.px(220);
        char line[96];
        int32_t wd = weekday(year_, month_, kstd::min_i32(d, days_in_month(year_, month_)));
        kstd::strcpy_safe(line, wallclock::weekday_pt(static_cast<uint32_t>(wd)), sizeof(line));
        if (line[0] >= 'a' && line[0] <= 'z') line[0] = static_cast<char>(line[0] - 32);
        g.text(sd.x + ui.px(20), y, line, t.text, ui.font(Type::subtitle), sd.w - ui.px(30));
        y += ui.px(26);
        line[0] = 0;
        kstd::cat_u64(line, static_cast<uint64_t>(d), sizeof(line)); kstd::strcat_safe(line, " de ", sizeof(line));
        kstd::strcat_safe(line, wallclock::month_pt(static_cast<uint32_t>(month_)), sizeof(line));
        g.text(sd.x + ui.px(20), y, line, t.text2, ui.font(Type::body));
        y += ui.px(34);
        int64_t doy = wallclock::days_from_civil(year_, static_cast<uint32_t>(month_), static_cast<uint32_t>(d)) - wallclock::days_from_civil(year_, 1, 1) + 1;
        kstd::strcpy_safe(line, "Dia do ano: ", sizeof(line)); kstd::cat_u64(line, static_cast<uint64_t>(doy), sizeof(line));
        g.text(sd.x + ui.px(20), y, line, t.text2, ui.font(Type::body)); y += ui.px(24);
        kstd::strcpy_safe(line, "Semana: ", sizeof(line)); kstd::cat_u64(line, static_cast<uint64_t>((doy + 6 - (wd + 6) % 7 + 3) / 7), sizeof(line));
        g.text(sd.x + ui.px(20), y, line, t.text2, ui.font(Type::body)); y += ui.px(24);
        // fase da lua (ciclo sinodico de 29,53 dias a partir de 06/01/2000)
        int64_t days = wallclock::days_from_civil(year_, static_cast<uint32_t>(month_), static_cast<uint32_t>(d)) - wallclock::days_from_civil(2000, 1, 6);
        int32_t ph = static_cast<int32_t>(((days * 1000) % 29530 + 29530) % 29530) / 1000;
        static constexpr const char* PH[8] = {"Lua nova", "Crescente", "Quarto crescente", "Crescente gibosa", "Lua cheia", "Minguante gibosa", "Quarto minguante", "Minguante"};
        kstd::strcpy_safe(line, "Fase da lua: ", sizeof(line)); kstd::strcat_safe(line, PH[(ph * 8 + 14) / 30 % 8], sizeof(line));
        g.text(sd.x + ui.px(20), y, line, t.text2, ui.font(Type::body), sd.w - ui.px(30));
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
    int32_t year_ = 0, month_ = 1, sel_ = 0;
};
