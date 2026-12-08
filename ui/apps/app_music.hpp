#pragma once
// Música (GiraAudio 2) — player no visual do sistema:
//  * capa generativa (cores e formas derivadas da faixa) e fundo ambiente;
//  * transporte completo: aleatório, anterior, tocar/pausar, próxima, repetir
//    (fila / uma faixa), barra de progresso arrastável, volume;
//  * abas: Fila, Biblioteca (/disco/musicas), Equalizador de 3 bandas com
//    predefinições (biquads no motor de áudio) e Visualizador de espectro.
#include "../app_base.hpp"
#include "../../kernel/audio/player.hpp"

class MusicApp final : public App {
public:
    enum Tab : uint8_t { QUEUE = 0, LIBRARY = 1, EQ = 2, VISUAL = 3, LYRICS = 4 };
    void set_player(audio::Player* p) { pl_ = p; }
    audio::Player* player() const { return pl_; }
    Tab tab() const { return tab_; }
    void set_tab(Tab t) { tab_ = t; redraw(); }
    int sleep_minutes_left() const { return sleep_end_ms_ > now_ ? static_cast<int>((sleep_end_ms_ - now_ + 59999) / 60000) : 0; }
    bool bass_boost() const { return bass_boost_; }

    // ------------------------------------------------------------ entrada
    bool key(const InputEvent& ev) override {
        if (!pl_ || ev.type != InputEvent::Type::KEY) return false;
        switch (ev.key) {
            case Key::CHAR:
                if (ev.cp == ' ') { play_pause(); return true; }
                if ((ev.cp | 0x20) == 'n') { pl_->next(); return true; }
                if ((ev.cp | 0x20) == 'p') { pl_->prev(); return true; }
                if ((ev.cp | 0x20) == 'r') { pl_->cycle_repeat(); return true; }
                if ((ev.cp | 0x20) == 'a') { pl_->set_shuffle(!pl_->shuffle()); return true; }
                if ((ev.cp | 0x20) == 'b') { toggle_bass(); return true; }
                if (ev.cp == '+' || ev.cp == '=') { set_volume(pl_->volume() + 5); return true; }
                if (ev.cp == '-') { set_volume(pl_->volume() - 5); return true; }
                return false;
            case Key::LEFT: pl_->seek_seconds(pl_->position_sec() > 5 ? pl_->position_sec() - 5 : 0); return true;
            case Key::RIGHT: pl_->seek_seconds(pl_->position_sec() + 5); return true;
            case Key::UP: if (pl_->queue().size) sel_ = kstd::max_i32(0, sel_ - 1); return true;
            case Key::DOWN: if (pl_->queue().size) sel_ = kstd::min_i32(static_cast<int32_t>(pl_->queue().size) - 1, sel_ + 1); return true;
            case Key::ENTER: if (sel_ >= 0 && static_cast<size_t>(sel_) < pl_->queue().size) pl_->play_index(sel_); return true;
            default: return false;
        }
    }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        (void)my;
        if (!pl_) return;
        switch (ctrl) {
            case C_PLAY: play_pause(); return;
            case C_PREV: pl_->prev(); return;
            case C_NEXT: pl_->next(); return;
            case C_SHUFFLE: pl_->set_shuffle(!pl_->shuffle()); return;
            case C_REPEAT: pl_->cycle_repeat(); return;
            case C_SLEEP: cycle_sleep(); return;
            case C_BASS: toggle_bass(); return;
            case C_SEEK: {
                uint32_t dur = pl_->duration_sec();
                if (dur && seek_r_.w > 0) {
                    int32_t v = kstd::clamp_i32(mx - seek_r_.x, 0, seek_r_.w);
                    pl_->seek_seconds(static_cast<uint32_t>(static_cast<uint64_t>(dur) * static_cast<uint64_t>(v) / static_cast<uint64_t>(seek_r_.w)));
                }
                return;
            }
            case C_VOLUME: if (vol_r_.w > 0) set_volume((mx - vol_r_.x) * 100 / vol_r_.w); return;
            case C_ADD_ALL: add_library(); return;
            case C_OPEN_FILES: if (env_.desk) env_.desk->open_app(WIN_EXPLORER); return;
            default: break;
        }
        if (ctrl >= C_TAB && ctrl < C_TAB + 5) { tab_ = static_cast<Tab>(ctrl - C_TAB); scroll_ = 0; return; }
        if (ctrl >= C_QROW && ctrl < C_QROW + 1000) { sel_ = ctrl - C_QROW; pl_->play_index(sel_); return; }
        if (ctrl >= C_LROW && ctrl < C_LROW + 1000) { play_library(ctrl - C_LROW); return; }
        if (ctrl >= C_EQ && ctrl < C_EQ + audio::Player::EQ_BANDS) {
            int b = ctrl - C_EQ;
            if (eq_r_[b].w > 0) {
                int32_t v = kstd::clamp_i32(mx - eq_r_[b].x, 0, eq_r_[b].w);
                pl_->set_eq(b, -12 + (v * 24 + eq_r_[b].w / 2) / eq_r_[b].w);
            }
            return;
        }
        if (ctrl >= C_PRESET && ctrl < C_PRESET + PRESETS) { for (int b = 0; b < 3; ++b) pl_->set_eq(b, PRESET_DB[ctrl - C_PRESET][b]); return; }
    }

    void wheel(int32_t delta) override { scroll_ = kstd::max_i32(0, scroll_ - delta * 3); }
    bool animating() const override { return pl_ && pl_->state() == audio::PlayState::PLAYING && now_ - last_frame_ >= 33; }
    void tick(uint64_t now_ms) override {
        now_ = now_ms;
        if (sleep_end_ms_ && now_ms >= sleep_end_ms_) {
            sleep_end_ms_ = 0;
            if (pl_ && pl_->state() == audio::PlayState::PLAYING) pl_->toggle();
            if (env_.desk) env_.desk->notify("Música", "Temporizador encerrado — reprodução pausada", Tone::OK);
            redraw();
        }
    }

    // Abre um arquivo de audio (Arquivos -> duplo clique).
    bool open_node(int node) override {
        if (!pl_ || !env_.fs || !audio::Player::is_audio(*env_.fs, node)) return false;
        size_t before = pl_->queue().size;
        if (pl_->enqueue(node) <= 0) return false;
        return pl_->play_index(static_cast<int>(before));
    }

    // ------------------------------------------------------------ desenho
    void render(Ui& ui, Rect body, bool focused) override {
        (void)focused;
        last_frame_ = now_;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        if (!pl_) { g.text_center(body, "GiraAudio indisponível", t.text3, ui.font(Type::body)); return; }
        uint32_t h = track_hash();
        Color c1, c2, c3;
        palette(h, c1, c2, c3);
        g.fill_rect(body, t.window);
        Rect amb = body;
        g.fill_round_vgradient(amb, 0, with_alpha(c1, t.dark ? 70 : 46), with_alpha(c2, t.dark ? 24 : 14));
        bool wide = body.w >= ui.px(720);
        int32_t pad = ui.px(24);
        int32_t lw = wide ? kstd::clamp_i32(body.w * 42 / 100, ui.px(320), ui.px(440)) : body.w;
        Rect left = {body.x + pad, body.y + pad, lw - pad * 2 + (wide ? pad : 0), body.h - pad * 2};
        render_now_playing(ui, left, h, c1, c2, c3, !wide);
        if (wide) {
            Rect right = {body.x + lw + ui.px(8), body.y + ui.px(16), body.right() - (body.x + lw + ui.px(8)) - ui.px(16), body.h - ui.px(32)};
            g.fill_round(right, ui.px(14), with_alpha(t.dark ? rgba(0, 0, 0) : rgba(255, 255, 255), t.dark ? 70 : 150));
            g.stroke_round(right, ui.px(14), t.border);
            render_tabs(ui, right.inset(ui.px(14)));
        }
    }

private:
    enum : int32_t {
        C_PLAY = 1, C_PREV, C_NEXT, C_SHUFFLE, C_REPEAT, C_SEEK, C_VOLUME, C_ADD_ALL, C_SLEEP, C_BASS, C_OPEN_FILES,
        C_TAB = 20, C_EQ = 40, C_PRESET = 50, C_QROW = 1000, C_LROW = 3000
    };
    static constexpr int PRESETS = 5;
    static constexpr const char* PRESET_NAME[PRESETS] = {"Plano", "Graves", "Vocal", "Agudos", "Loudness"};
    static constexpr int8_t PRESET_DB[PRESETS][3] = {{0, 0, 0}, {7, 0, -1}, {-2, 4, 1}, {-1, 0, 6}, {6, -2, 5}};

    void cycle_sleep() {
        static constexpr int MINS[4] = {0, 15, 30, 60};
        sleep_idx_ = (sleep_idx_ + 1) % 4;
        sleep_end_ms_ = MINS[sleep_idx_] ? now_ + static_cast<uint64_t>(MINS[sleep_idx_]) * 60000ULL : 0;
    }
    void toggle_bass() {
        bass_boost_ = !bass_boost_;
        if (pl_) pl_->set_eq(0, bass_boost_ ? kstd::min_i32(12, pl_->eq(0) + 6) : kstd::max_i32(-12, pl_->eq(0) - 6));
    }

    void play_pause() {
        if (pl_->state() == audio::PlayState::STOPPED) {
            if (!pl_->queue().size) add_library();
            else pl_->play_index(pl_->current() >= 0 ? pl_->current() : 0);
        } else pl_->toggle();
    }
    void set_volume(int v) {
        pl_->set_volume(v);
        if (env_.settings) env_.settings->volume = static_cast<uint8_t>(pl_->volume());
    }

    int library_dir() const {
        static constexpr const char* DIRS[] = {"/disco/musicas", "/disco/Musicas", "/disco/music", "/usuarios/admin/musicas"};
        for (const char* d : DIRS) { int n = env_.fs->resolve(d, OmniFS::ROOT); if (n >= 0) return n; }
        return -1;
    }
    void library(kvec<int>& out) const {
        out.clear();
        int dir = library_dir();
        if (dir < 0) return;
        kvec<int> kids;
        env_.fs->children_of(dir, kids);
        for (size_t i = 0; i < kids.size; ++i) if (audio::Player::is_audio(*env_.fs, kids[i])) out.push(kids[i]);
        kids.release();
    }
    void add_library() {
        int dir = library_dir();
        if (dir < 0) return;
        size_t before = pl_->queue().size;
        if (pl_->enqueue(dir) > 0 && pl_->state() == audio::PlayState::STOPPED) pl_->play_index(static_cast<int>(before));
    }
    void play_library(int i) {
        kvec<int> lib;
        library(lib);
        if (i >= 0 && static_cast<size_t>(i) < lib.size) {
            int node = lib[static_cast<size_t>(i)];
            for (size_t q = 0; q < pl_->queue().size; ++q)
                if (pl_->queue()[q] == node) { pl_->play_index(static_cast<int>(q)); lib.release(); return; }
            size_t before = pl_->queue().size;
            if (pl_->enqueue(node) > 0) pl_->play_index(static_cast<int>(before));
        }
        lib.release();
    }

    static void pretty_name(const char* file, char* out, size_t n) {
        size_t k = 0;
        bool up = true;
        for (const char* p = file; *p && k + 4 < n; ++p) {
            if (*p == '.') { const char* q = p; bool last = true; for (++q; *q; ++q) if (*q == '.') last = false; if (last) break; }
            char c = (*p == '_' || *p == '-') ? ' ' : *p;
            if (up && c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            up = c == ' ';
            out[k++] = c;
        }
        out[k] = 0;
    }
    static const char* ext_label(const char* name) {
        const char* dot = nullptr;
        for (const char* p = name; *p; ++p) if (*p == '.') dot = p;
        if (!dot) return "ÁUDIO";
        static char buf[8];
        size_t k = 0;
        for (const char* p = dot + 1; *p && k < 6; ++p) buf[k++] = static_cast<char>((*p >= 'a' && *p <= 'z') ? *p - 32 : *p);
        buf[k] = 0;
        return buf;
    }

    uint32_t track_hash() const {
        int node = pl_->current_node();
        uint32_t h = 2166136261u;
        const char* s = node >= 0 ? env_.fs->node(node).name : "GiraAudio";
        for (const char* p = s; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 16777619u; }
        return h;
    }
    static Color hsv(float hdeg, float s, float v) {
        while (hdeg < 0) hdeg += 360.0f;
        while (hdeg >= 360.0f) hdeg -= 360.0f;
        float c = v * s, hp = hdeg / 60.0f;
        float m2 = hp - 2.0f * static_cast<float>(static_cast<int>(hp / 2.0f));
        float d = m2 - 1.0f;
        float x = c * (1.0f - (d < 0 ? -d : d));
        float r = 0, gg = 0, b = 0;
        int sector = static_cast<int>(hp);
        switch (sector) {
            case 0: r = c; gg = x; break;
            case 1: r = x; gg = c; break;
            case 2: gg = c; b = x; break;
            case 3: gg = x; b = c; break;
            case 4: r = x; b = c; break;
            default: r = c; b = x; break;
        }
        float m = v - c;
        return rgba(static_cast<uint8_t>((r + m) * 255), static_cast<uint8_t>((gg + m) * 255), static_cast<uint8_t>((b + m) * 255));
    }
    static void palette(uint32_t h, Color& c1, Color& c2, Color& c3) {
        float base = static_cast<float>(h % 360);
        c1 = hsv(base, 0.62f, 0.95f);
        c2 = hsv(base + 38.0f + static_cast<float>((h >> 9) % 40), 0.70f, 0.62f);
        c3 = hsv(base + 180.0f, 0.45f, 1.0f);
    }

    void cover(Compositor& g, Rect r, uint32_t h, Color c1, Color c2, Color c3, int32_t rad) {
        g.fill_round_vgradient(r, rad, c1, c2);
        Rect saved = g.clip();
        g.set_clip(r.intersect(saved));
        uint32_t s = h;
        auto rnd = [&s]() { s = s * 1664525u + 1013904223u; return (s >> 8) & 0xFFFF; };
        for (int i = 0; i < 5; ++i) {
            float cx = r.x + r.w * (rnd() / 65535.0f), cy = r.y + r.h * (rnd() / 65535.0f);
            float rr = r.w * (0.12f + 0.32f * (rnd() / 65535.0f));
            Color c = (i & 1) ? with_alpha(c3, 70) : with_alpha(rgba(255, 255, 255), 40);
            g.fill_circle(cx, cy, rr, c);
        }
        for (int i = 0; i < 3; ++i) {
            float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
            float rr = r.w * (0.20f + 0.12f * i);
            g.arc(cx, cy, rr, r.w * 0.012f + 1.0f, static_cast<float>(rnd() % 360), 120.0f + static_cast<float>(rnd() % 160), with_alpha(rgba(255, 255, 255), 110));
        }
        g.set_clip(saved);
        g.stroke_round(r, rad, rgba(255, 255, 255, 40));
    }

    static void fmt_time(uint32_t t, char* o, size_t n) {
        o[0] = 0;
        kstd::cat_u64(o, t / 60, n);
        kstd::strcat_safe(o, ":", n);
        if (t % 60 < 10) kstd::strcat_safe(o, "0", n);
        kstd::cat_u64(o, t % 60, n);
    }

    void render_now_playing(Ui& ui, Rect r, uint32_t h, Color c1, Color c2, Color c3, bool compact) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        int32_t art = kstd::min_i32(r.w, r.h - ui.px(250));
        if (compact) art = kstd::min_i32(art, ui.px(210));
        art = kstd::max_i32(art, ui.px(90));
        Rect ar = {r.x + (r.w - art) / 2, r.y, art, art};
        g.shadow(ar, ui.px(14), ui.px(26), 120, ui.px(10));
        cover(g, ar, h, c1, c2, c3, ui.px(14));
        bool playing = pl_->state() == audio::PlayState::PLAYING;
        int32_t y = ar.bottom() + ui.px(16);
        int node = pl_->current_node();
        const audio::Decoder* dec = pl_->decoder();
        char title[128], artist[128], fmt[96];
        title[0] = artist[0] = fmt[0] = 0;
        if (dec && dec->meta().title[0]) kstd::strcpy_safe(title, dec->meta().title, sizeof(title));
        else if (node >= 0) pretty_name(env_.fs->node(node).name, title, sizeof(title));
        else kstd::strcpy_safe(title, "Nada tocando", sizeof(title));
        if (dec && dec->meta().artist[0]) kstd::strcpy_safe(artist, dec->meta().artist, sizeof(artist));
        else kstd::strcpy_safe(artist, node >= 0 ? "Artista desconhecido" : "Toque em ▶ para ouvir a sua biblioteca", sizeof(artist));
        if (dec) {
            kstd::strcpy_safe(fmt, dec->codec_name(), sizeof(fmt));
            kstd::strcat_safe(fmt, " · ", sizeof(fmt));
            uint32_t rate = dec->rate();
            kstd::cat_u64(fmt, rate / 1000, sizeof(fmt));
            if (rate % 1000) { kstd::strcat_safe(fmt, ",", sizeof(fmt)); kstd::cat_u64(fmt, (rate % 1000) / 100, sizeof(fmt)); }
            kstd::strcat_safe(fmt, " kHz · ", sizeof(fmt));
            kstd::strcat_safe(fmt, dec->source_channels() > 1 ? "estéreo" : "mono", sizeof(fmt));
        }
        Font tf = ui.font(Font{20, Weight::BOLD, false});
        g.text_center({r.x, y, r.w, ui.px(28)}, title, t.text, tf);
        y += ui.px(26);
        g.text_center({r.x, y, r.w, ui.px(20)}, artist, t.text2, ui.font(Type::body_med));
        y += ui.px(20);
        if (fmt[0]) {
            Font cf = ui.font(Font{11, Weight::SEMIBOLD, false});
            int32_t fw = g.text_width(fmt, cf) + ui.px(16);
            Rect chip = {r.x + (r.w - fw) / 2, y + ui.px(2), fw, ui.px(20)};
            g.fill_round(chip, chip.h / 2, with_alpha(t.text, 22));
            g.text_center(chip, fmt, t.text2, cf);
        }
        y += ui.px(30);
        // progresso
        uint32_t pos = pl_->position_sec(), dur = pl_->duration_sec();
        seek_r_ = {r.x, y, r.w, ui.px(14)};
        bool hv = ui.hot(seek_r_.inset(0, -ui.px(4)), Hit::APP, app_ctrl(WIN_PLAYER, C_SEEK));
        int32_t th = hv ? ui.px(6) : ui.px(4);
        Rect track = {seek_r_.x, seek_r_.y + (seek_r_.h - th) / 2, seek_r_.w, th};
        g.fill_round(track, th / 2, with_alpha(t.text, 40));
        int32_t fw = dur ? static_cast<int32_t>(static_cast<int64_t>(track.w) * kstd::min_i32(static_cast<int32_t>(pos), static_cast<int32_t>(dur)) / dur) : 0;
        if (fw > 0) g.fill_round({track.x, track.y, fw, th}, th / 2, hv ? t.accent : t.text);
        if (hv) g.fill_circle(static_cast<float>(track.x + fw), track.y + th * 0.5f, static_cast<float>(ui.px(7)), rgba(255, 255, 255));
        char a[16], b[16];
        fmt_time(pos, a, sizeof(a));
        uint32_t rem = dur > pos ? dur - pos : 0;
        b[0] = '-'; fmt_time(rem, b + 1, sizeof(b) - 1);
        Font nf = ui.font(Font{11, Weight::MEDIUM, false, gfont::Family::UI, true});
        g.text(r.x, y + ui.px(16), a, t.text3, nf);
        g.text_right(r.right(), y + ui.px(16), dur ? b : "--:--", t.text3, nf);
        y += ui.px(40);
        // transporte
        int32_t big = ui.px(54), sm = ui.px(38);
        int32_t total = big + 4 * sm + 4 * ui.px(12);
        int32_t x = r.x + (r.w - total) / 2;
        ui.icon_button({x, y + (big - sm) / 2, sm, sm}, gfont::ICON_SHUFFLE, Hit::APP, app_ctrl(WIN_PLAYER, C_SHUFFLE), pl_->shuffle());
        x += sm + ui.px(12);
        ui.icon_button({x, y + (big - sm) / 2, sm, sm}, gfont::ICON_PREV, Hit::APP, app_ctrl(WIN_PLAYER, C_PREV));
        x += sm + ui.px(12);
        Rect pb = {x, y, big, big};
        bool phv = ui.hot(pb, Hit::APP, app_ctrl(WIN_PLAYER, C_PLAY));
        g.shadow(pb, big / 2, ui.px(12), 90, ui.px(4));
        g.fill_circle(pb.x + big * 0.5f, pb.y + big * 0.5f, big * 0.5f, phv ? t.accent_hover : t.accent);
        uint16_t pic = playing ? static_cast<uint16_t>(gfont::ICON_PAUSE) : static_cast<uint16_t>(gfont::ICON_PLAY);
        g.icon_center(pb, big * 46 / 100, pic, t.on_accent, Weight::BOLD);
        x += big + ui.px(12);
        ui.icon_button({x, y + (big - sm) / 2, sm, sm}, gfont::ICON_NEXT, Hit::APP, app_ctrl(WIN_PLAYER, C_NEXT));
        x += sm + ui.px(12);
        bool rep = pl_->repeat() != audio::Player::Repeat::OFF;
        ui.icon_button({x, y + (big - sm) / 2, sm, sm}, pl_->repeat() == audio::Player::Repeat::ONE ? gfont::ICON_REPEAT_ONE : gfont::ICON_REPEAT,
                       Hit::APP, app_ctrl(WIN_PLAYER, C_REPEAT), rep);
        y += big + ui.px(14);
        // volume
        int32_t vw = kstd::min_i32(r.w, ui.px(300));
        Rect vr = {r.x + (r.w - vw) / 2, y, vw, ui.px(22)};
        g.icon(vr.x, vr.y + ui.px(2), ui.px(18), gfont::ICON_VOLUME, t.text3);
        vol_r_ = {vr.x + ui.px(28), vr.y, vr.w - ui.px(28), vr.h};
        ui.slider(vol_r_, pl_->volume() * 10, Hit::APP, app_ctrl(WIN_PLAYER, C_VOLUME));
        y += ui.px(28);
        // chips extras: Temporizador + Reforço de graves
        int32_t cw = (vw - ui.px(8)) / 2;
        char slbl[40] = "Temporizador: não";
        if (sleep_end_ms_ > now_) { kstd::strcpy_safe(slbl, "Temporizador: ", sizeof(slbl)); kstd::cat_u64(slbl, static_cast<uint64_t>(sleep_minutes_left()), sizeof(slbl)); kstd::strcat_safe(slbl, " min", sizeof(slbl)); }
        ui.button({vr.x, y, cw, ui.px(26)}, slbl, Hit::APP, app_ctrl(WIN_PLAYER, C_SLEEP), sleep_end_ms_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, gfont::ICON_CLOCK);
        ui.button({vr.x + cw + ui.px(8), y, cw, ui.px(26)}, bass_boost_ ? "Graves +6 dB" : "Reforço de graves", Hit::APP, app_ctrl(WIN_PLAYER, C_BASS), bass_boost_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
    }

    void render_tabs(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        static constexpr const char* TABS[5] = {"Fila", "Biblioteca", "EQ", "Visual", "Letras"};
        Rect seg = {r.x, r.y, r.w, ui.px(32)};
        g.fill_round(seg, ui.px(8), ui.t->dark ? rgba(255, 255, 255, 14) : rgba(0, 0, 0, 12));
        int32_t tw = seg.w / 5;
        for (int i = 0; i < 5; ++i) {
            Rect c = {seg.x + i * tw + ui.px(2), seg.y + ui.px(2), tw - ui.px(4), seg.h - ui.px(4)};
            bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_PLAYER, C_TAB + i));
            if (tab_ == i) { g.shadow(c, ui.px(6), ui.px(4), 40, ui.px(1)); g.fill_round(c, ui.px(6), ui.t->dark ? rgba(255, 255, 255, 34) : rgba(255, 255, 255)); }
            else if (hv) g.fill_round(c, ui.px(6), ui.t->hover);
            g.text_center(c, TABS[i], tab_ == i ? ui.t->text : ui.t->text2, ui.font(tab_ == i ? Type::caption : Type::caption));
        }
        Rect body = {r.x, seg.bottom() + ui.px(12), r.w, r.bottom() - seg.bottom() - ui.px(12)};
        Rect saved = g.clip();
        g.set_clip(body.intersect(saved));
        switch (tab_) {
            case QUEUE: render_queue(ui, body); break;
            case LIBRARY: render_library(ui, body); break;
            case EQ: render_eq(ui, body); break;
            case VISUAL: render_visual(ui, body); break;
            case LYRICS: render_lyrics(ui, body); break;
        }
        g.set_clip(saved);
    }

    void playing_bars(Compositor& g, int32_t x, int32_t y, int32_t h, Color c, int32_t px1) {
        uint8_t bands[8];
        pl_->spectrum(bands, 8);
        for (int i = 0; i < 3; ++i) {
            int32_t bh = kstd::max_i32(px1 * 2, h * (pl_->state() == audio::PlayState::PLAYING ? bands[1 + i * 2] : 60) / 255);
            g.fill_round({x + i * px1 * 4, y + h - bh, px1 * 3, bh}, px1, c);
        }
    }

    void track_row(Ui& ui, Rect rr, int idx, int node, bool current, int32_t ctrl) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        bool hv = ui.hot(rr, Hit::APP, app_ctrl(WIN_PLAYER, ctrl));
        ui.row_bg(rr, current || sel_ == idx, hv);
        const OmniNode& n = env_.fs->node(node);
        uint32_t hh = 2166136261u;
        for (const char* p = n.name; *p; ++p) { hh ^= static_cast<uint8_t>(*p); hh *= 16777619u; }
        Color a1, a2, a3;
        palette(hh, a1, a2, a3);
        int32_t th = rr.h - ui.px(10);
        Rect thumb = {rr.x + ui.px(6), rr.y + ui.px(5), th, th};
        cover(g, thumb, hh, a1, a2, a3, ui.px(6));
        if (current) { g.fill_round(thumb, ui.px(6), rgba(0, 0, 0, 110)); playing_bars(g, thumb.x + th / 2 - ui.px(5), thumb.y + th / 4, th / 2, rgba(255, 255, 255), ui.px(1) > 0 ? ui.px(1) + 1 : 2); }
        char name[128];
        pretty_name(n.name, name, sizeof(name));
        int32_t tx = thumb.right() + ui.px(12);
        g.text(tx, rr.y + ui.px(7), name, current ? t.accent_text : t.text, ui.font(current ? Type::body_bold : Type::body_med), rr.right() - tx - ui.px(80));
        char sz[32];
        sz[0] = 0;
        kstd::strcat_safe(sz, ext_label(n.name), sizeof(sz));
        kstd::strcat_safe(sz, " · ", sizeof(sz));
        uint64_t kb = (n.size_bytes + 512) / 1024;
        kstd::cat_u64(sz, kb, sizeof(sz));
        kstd::strcat_safe(sz, " KB", sizeof(sz));
        g.text(tx, rr.y + ui.px(25), sz, t.text3, ui.font(Type::caption));
    }

    void render_queue(Ui& ui, Rect r) {
        const kvec<int>& q = pl_->queue();
        if (!q.size) {
            ui.g->icon_center({r.x, r.y + ui.px(40), r.w, ui.px(48)}, ui.px(40), gfont::ICON_MUSIC, ui.t->text3);
            ui.g->text_center({r.x, r.y + ui.px(100), r.w, ui.px(20)}, "A fila está vazia", ui.t->text2, ui.font(Type::body_med));
            ui.button({r.x + (r.w - ui.px(220)) / 2, r.y + ui.px(132), ui.px(220), ui.px(34)}, "Tocar a biblioteca", Hit::APP, app_ctrl(WIN_PLAYER, C_ADD_ALL), Ui::Btn::PRIMARY, gfont::ICON_PLAY);
            return;
        }
        int32_t rh = ui.px(48);
        int32_t vis = r.h / rh;
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, static_cast<int32_t>(q.size) - vis));
        for (int32_t i = 0; i < vis + 1 && static_cast<size_t>(scroll_ + i) < q.size; ++i) {
            int idx = scroll_ + i;
            track_row(ui, {r.x, r.y + i * rh, r.w - ui.px(8), rh - ui.px(2)}, idx, q[static_cast<size_t>(idx)], idx == pl_->current(), C_QROW + idx);
        }
        ui.scrollbar({r.right() - ui.px(4), r.y, ui.px(4), r.h}, static_cast<int32_t>(q.size) * rh, r.h, scroll_ * rh);
    }

    void render_library(Ui& ui, Rect r) {
        kvec<int> lib;
        library(lib);
        Compositor& g = *ui.g;
        int dir = library_dir();
        char dpath[96] = "/disco/musicas";
        if (dir >= 0) env_.fs->build_path(dir, dpath, sizeof(dpath));
        char head[128] = "";
        kstd::cat_u64(head, lib.size, sizeof(head));
        kstd::strcat_safe(head, lib.size == 1 ? " faixa em " : " faixas em ", sizeof(head));
        kstd::strcat_safe(head, dpath, sizeof(head));
        g.text(r.x + ui.px(4), r.y + ui.px(6), head, ui.t->text2, ui.font(Type::body_med), r.w - ui.px(180));
        ui.button({r.right() - ui.px(170), r.y, ui.px(166), ui.px(30)}, "Tocar tudo", Hit::APP, app_ctrl(WIN_PLAYER, C_ADD_ALL), Ui::Btn::PRIMARY, gfont::ICON_PLAY);
        Rect list = {r.x, r.y + ui.px(42), r.w, r.h - ui.px(42)};
        int32_t rh = ui.px(48);
        int32_t vis = list.h / rh;
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, static_cast<int32_t>(lib.size) - vis));
        int cur = pl_->current_node();
        for (int32_t i = 0; i < vis + 1 && static_cast<size_t>(scroll_ + i) < lib.size; ++i) {
            int idx = scroll_ + i;
            int node = lib[static_cast<size_t>(idx)];
            track_row(ui, {list.x, list.y + i * rh, list.w - ui.px(8), rh - ui.px(2)}, -1000, node, node == cur, C_LROW + idx);
        }
        ui.scrollbar({list.right() - ui.px(4), list.y, ui.px(4), list.h}, static_cast<int32_t>(lib.size) * rh, list.h, scroll_ * rh);
        lib.release();
    }

    void render_eq(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        static constexpr const char* BANDS[3] = {"Graves · 100 Hz", "Médios · 1 kHz", "Agudos · 8 kHz"};
        int32_t y = r.y + ui.px(4);
        g.text(r.x + ui.px(4), y, "Predefinições", t.text2, ui.font(Type::body_bold));
        y += ui.px(24);
        int32_t bx = r.x;
        for (int p = 0; p < PRESETS; ++p) {
            int32_t w = g.text_width(PRESET_NAME[p], ui.font(Type::caption)) + ui.px(22);
            if (bx > r.x && bx + w > r.right()) { bx = r.x; y += ui.px(32); }
            bool on = true;
            for (int b = 0; b < 3; ++b) if (pl_->eq(b) != PRESET_DB[p][b]) on = false;
            ui.button({bx, y, w, ui.px(28)}, PRESET_NAME[p], Hit::APP, app_ctrl(WIN_PLAYER, C_PRESET + p), on ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            bx += w + ui.px(6);
        }
        y += ui.px(42);
        for (int b = 0; b < 3; ++b) {
            Rect card = {r.x, y, r.w - ui.px(4), ui.px(60)};
            ui.card(card, ui.px(10));
            g.text(card.x + ui.px(14), card.y + ui.px(10), BANDS[b], t.text, ui.font(Type::body_med));
            char db[16] = "";
            int v = pl_->eq(b);
            if (v > 0) kstd::strcat_safe(db, "+", sizeof(db));
            if (v < 0) { kstd::strcat_safe(db, "−", sizeof(db)); v = -v; }
            kstd::cat_u64(db, static_cast<uint64_t>(v), sizeof(db));
            kstd::strcat_safe(db, " dB", sizeof(db));
            Font nf = ui.font(Font{13, Weight::SEMIBOLD, false, gfont::Family::UI, true});
            g.text_right(card.right() - ui.px(14), card.y + ui.px(10), db, pl_->eq(b) ? t.accent_text : t.text3, nf);
            eq_r_[b] = {card.x + ui.px(14), card.y + ui.px(32), card.w - ui.px(28), ui.px(22)};
            g.vline(eq_r_[b].x + eq_r_[b].w / 2, eq_r_[b].y + ui.px(4), eq_r_[b].bottom() - ui.px(4), t.text3);
            ui.slider(eq_r_[b], (pl_->eq(b) + 12) * 1000 / 24, Hit::APP, app_ctrl(WIN_PLAYER, C_EQ + b));
            y += card.h + ui.px(8);
        }
        g.text(r.x + ui.px(4), y + ui.px(4), "Filtros biquad (graves/agudos em prateleira, médios em pico) em tempo real.", t.text3, ui.font(Type::caption), r.w - ui.px(8));
    }

    void render_visual(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        constexpr int N = 48;
        uint8_t bands[N];
        pl_->spectrum(bands, N);
        bool playing = pl_->state() == audio::PlayState::PLAYING;
        for (int i = 0; i < N; ++i) {
            int32_t v = playing ? bands[i] : 0;
            peak_[i] = kstd::max_i32(v, peak_[i] - 6);
        }
        Rect vr = r.inset(ui.px(6));
        int32_t mid = vr.y + vr.h * 62 / 100;
        int32_t bw = kstd::max_i32(2, vr.w / N);
        int32_t gap = kstd::max_i32(1, bw / 4);
        Color top = t.accent, bot = rgba(255, 55, 135);
        for (int i = 0; i < N; ++i) {
            int32_t hgt = kstd::max_i32(ui.px(2), (vr.h * 58 / 100) * peak_[i] / 255);
            int32_t x = vr.x + i * bw;
            Color c = mix(top, bot, static_cast<uint32_t>(i * 255 / N));
            g.fill_round({x, mid - hgt, bw - gap, hgt}, (bw - gap) / 2, c);
            int32_t refl = hgt * 35 / 100;
            g.fill_round({x, mid + ui.px(3), bw - gap, refl}, (bw - gap) / 2, with_alpha(c, 60));
        }
        if (!playing) g.text_center({r.x, mid - ui.px(60), r.w, ui.px(20)}, "Toque uma música para ver o espectro", t.text3, ui.font(Type::body));
    }

    // Le arquivo .lrc ao lado da faixa em reproducao e sincroniza pelo tempo atual.
    void render_lyrics(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        int node = pl_->current_node();
        if (node < 0 || !env_.fs) {
            int32_t cy = r.y + (r.h - ui.px(156)) / 2;
            if (cy < r.y + ui.px(16)) cy = r.y + ui.px(16);
            g.icon_center({r.x, cy, r.w, ui.px(44)}, ui.px(36), gfont::ICON_MUSIC, t.text3);
            g.text_center({r.x, cy + ui.px(52), r.w, ui.px(22)}, "Nenhuma faixa em reprodução", t.text2, ui.font(Type::body_med));
            g.text_center({r.x, cy + ui.px(78), r.w, ui.px(20)}, "Abra uma música para ver a letra sincronizada.", t.text3, ui.font(Type::caption));
            ui.button({r.x + (r.w - ui.px(180)) / 2, cy + ui.px(110), ui.px(180), ui.px(34)}, "Abrir Arquivos", Hit::APP, app_ctrl(WIN_PLAYER, C_OPEN_FILES), Ui::Btn::PRIMARY, gfont::ICON_FOLDER);
            return;
        }
        const OmniNode& nd = env_.fs->node(node);
        char lrc_name[80];
        kstd::strcpy_safe(lrc_name, nd.name, sizeof(lrc_name));
        char* dot = nullptr;
        for (char* p = lrc_name; *p; ++p) if (*p == '.') dot = p;
        if (dot) *dot = 0;
        kstd::strcat_safe(lrc_name, ".lrc", sizeof(lrc_name));
        int lrc = env_.fs->find_child(nd.parent_idx, lrc_name);
        if (lrc < 0 || env_.fs->node(lrc).is_dir) {
            g.text_center({r.x, r.y + r.h / 2 - ui.px(24), r.w, ui.px(22)}, "Sem arquivo de letra sincronizada", t.text2, ui.font(Type::body_med));
            char hint[120] = "Coloque ";
            kstd::strcat_safe(hint, lrc_name, sizeof(hint));
            kstd::strcat_safe(hint, " na mesma pasta da música.", sizeof(hint));
            g.text_center({r.x, r.y + r.h / 2 + ui.px(4), r.w, ui.px(20)}, hint, t.text3, ui.font(Type::caption));
            return;
        }
        const OmniNode& ln = env_.fs->node(lrc);
        struct Line { uint32_t sec; char text[96]; };
        Line lines[64];
        int nl = 0;
        const char* p = ln.content;
        const char* end = p + ln.size_bytes;
        while (p < end && nl < 64) {
            const char* e = p;
            while (e < end && *e != '\n') ++e;
            uint32_t sec = 0;
            const char* tp = p;
            if (e - p >= 7 && p[0] == '[' && p[1] >= '0' && p[1] <= '9' && p[2] >= '0' && p[2] <= '9' && p[3] == ':' && p[4] >= '0' && p[4] <= '9' && p[5] >= '0' && p[5] <= '9') {
                uint32_t mm = static_cast<uint32_t>((p[1] - '0') * 10 + (p[2] - '0'));
                uint32_t ss = static_cast<uint32_t>((p[4] - '0') * 10 + (p[5] - '0'));
                sec = mm * 60 + ss;
                while (tp < e && *tp != ']') ++tp;
                if (tp < e) ++tp;
                while (tp < e && *tp == ' ') ++tp;
            }
            size_t cp = static_cast<size_t>(e - tp);
            if (cp >= sizeof(lines[0].text)) cp = sizeof(lines[0].text) - 1;
            memcpy(lines[nl].text, tp, cp);
            lines[nl].text[cp] = 0;
            lines[nl].sec = sec;
            if (lines[nl].text[0]) ++nl;
            p = (e < end) ? e + 1 : end;
        }
        uint32_t pos = pl_->position_sec();
        int active = 0;
        for (int i = 0; i < nl; ++i) if (lines[i].sec <= pos) active = i;
        int32_t lh = ui.px(28);
        int32_t y = r.y + ui.px(12);
        int start = kstd::max_i32(0, active - 4);
        for (int i = start; i < nl && y + lh <= r.bottom(); ++i) {
            bool act = i == active;
            g.text(r.x + ui.px(8), y, lines[i].text, act ? t.accent_text : t.text2, ui.font(act ? Type::body_bold : Type::body), r.w - ui.px(16));
            y += lh;
        }
    }

    audio::Player* pl_ = nullptr;
    Tab tab_ = QUEUE;
    int32_t sel_ = -1, scroll_ = 0;
    int32_t peak_[48] = {0};
    Rect seek_r_{0, 0, 0, 0}, vol_r_{0, 0, 0, 0}, eq_r_[3]{};
    uint64_t now_ = 0, last_frame_ = 0, sleep_end_ms_ = 0;
    int sleep_idx_ = 0;
    bool bass_boost_ = false;
};

