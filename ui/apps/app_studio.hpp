#pragma once
// Estudio (v1.2): criacao musical — faixas, piano roll, grade de bateria,
// instrumentos (inclusive o Trautonio), mixer, efeitos, tocar e exportar WAV.
// O motor de som esta em kernel/audio/studio.hpp.
#include "../app_base.hpp"
#include "../../kernel/audio/studio.hpp"
#include "../../kernel/audio/player.hpp"

class StudioApp final : public App {
public:
    enum Tab : uint8_t { T_INST = 0, T_MIXER, T_FX, TABS };
    enum : int32_t {
        C_PLAY = 1, C_LOOP, C_EXPORT, C_SAVE, C_DEMO, C_ADD, C_DEL, C_OCT_UP, C_OCT_DN, C_BPM, C_TAP, C_SCALE, C_PANELSW = 13, C_BARS = 20, C_LEN = 30, C_TAB = 40,
        C_TRACK = 50, C_MUTE = 60, C_SOLO = 70, C_GRID = 80, C_WAVE = 90, C_P = 100, C_MIX = 200, C_FXP = 300
    };
    static constexpr const char* DIR = "/usuarios/admin/Estudio";

    void set_player(audio::Player* p) { pl_ = p; }
    studio::Song& song() { return song_; }
    int  selected() const { return sel_; }
    void select(int i) { if (i >= 0 && i < song_.ntracks) sel_ = i; redraw(); }
    bool playing() const { return playing_; }
    const char* last_export() const { return export_path_; }
    int  last_frames() const { return static_cast<int>(frames_); }
    float last_peak() const { return peak_; }
    void set_tab(Tab t) { tab_ = t; redraw(); }
    int  scale_mode() const { return scale_mode_; }
    void tap_tempo() {
        if (last_tap_ms_ && now_ > last_tap_ms_ && now_ - last_tap_ms_ < 2000) {
            float b = 60000.0f / static_cast<float>(now_ - last_tap_ms_);
            if (b >= 60.0f && b <= 180.0f) song_.bpm = static_cast<float>(static_cast<int>(b + 0.5f));
        }
        last_tap_ms_ = now_;
        redraw();
    }

    void on_open() override { if (!song_.ntracks) { studio::demo(song_); sel_ = 3; base_ = 64; } }

    // Renderiza e toca (via o player do sistema, como um WAV temporario).
    bool play() {
        if (!env_.fs) return false;
        kbuf w;
        if (!render_wav(loop_ ? 4 : 1, w)) { notify("Não foi possível renderizar", Tone::ERR); return false; }
        int f = write_file(DIR, ".previa.wav", w.data, w.size, false);
        w.release();
        if (f < 0) return false;
        playing_ = true;
        play_t0_ = now_;
        play_ms_ = static_cast<uint64_t>(static_cast<double>(song_.frames()) * (loop_ ? 4 : 1) * 1000.0 / studio::SR);
        if (pl_) { pl_->set_volume(env_.settings ? env_.settings->volume : 80); pl_->play_node(f); }
        else notify("Sem saída de áudio: a prévia foi gerada, mas não há como tocar", Tone::WARN);
        redraw();
        return true;
    }
    void stop() { playing_ = false; if (pl_) pl_->stop(); redraw(); }
    bool export_wav() {
        kbuf w;
        if (!render_wav(1, w)) { notify("Falha ao renderizar", Tone::ERR); return false; }
        char name[64];
        safe(song_.name, name, sizeof(name) - 5);
        kstd::strcat_safe(name, ".wav", sizeof(name));
        bool ok = write_file("/disco/exportados", name, w.data, w.size, true) >= 0;
        w.release();
        if (ok) { kstd::strcpy_safe(export_path_, "/disco/exportados/", sizeof(export_path_)); kstd::strcat_safe(export_path_, name, sizeof(export_path_)); }
        notify(ok ? "Música exportada em WAV" : "Falha ao exportar", ok ? Tone::OK : Tone::ERR);
        return ok;
    }
    bool save_project() {
        kbuf b;
        studio::save_text(song_, b);
        char name[64];
        safe(song_.name, name, sizeof(name) - 9);
        kstd::strcat_safe(name, ".gstudio", sizeof(name));
        bool ok = write_file(DIR, name, b.data, b.size, true) >= 0;
        b.release();
        notify(ok ? "Projeto salvo" : "Falha ao salvar", ok ? Tone::OK : Tone::ERR);
        return ok;
    }
    bool open_node(int node) override {
        if (!env_.fs || !env_.fs->is_valid(node)) return false;
        const OmniNode& n = env_.fs->node(node);
        studio::Song s;
        if (!studio::load_text(n.content, static_cast<size_t>(n.size_bytes), s)) return false;
        song_ = s; sel_ = 0;
        return true;
    }

    bool key(const InputEvent& ev) override {
        if (ev.type != InputEvent::Type::KEY || ev.released) return false;
        if (ev.key == Key::CHAR && ev.cp == ' ') { if (playing_) stop(); else play(); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 't') { tap_tempo(); return true; }
        if (ev.key == Key::UP && sel_ > 0) { --sel_; redraw(); return true; }
        if (ev.key == Key::DOWN && sel_ + 1 < song_.ntracks) { ++sel_; redraw(); return true; }
        return false;
    }
    bool animating() const override { return playing_; }
    void tick(uint64_t now_ms) override {
        now_ = now_ms;
        if (playing_ && now_ms - play_t0_ > play_ms_ + 300) playing_ = false;
    }
    void pointer(int32_t, int32_t, uint8_t, bool, bool up) override { if (up) held_ = -1; }
    void click(int32_t ctrl, int32_t mx, int32_t my) override;
    void render(Ui& ui, Rect body, bool focused) override;
    int  playhead_step() const {
        if (!playing_ || !play_ms_) return -1;
        double step_ms = song_.step_frames() * 1000.0 / studio::SR;
        return static_cast<int>(static_cast<double>(now_ - play_t0_) / step_ms) % song_.steps();
    }

private:
    studio::Song  song_{};
    audio::Player* pl_ = nullptr;
    int      sel_ = 0, base_ = 60, new_len_ = 2, held_ = -1, scale_mode_ = 0; bool panel_mode_ = false; // 0=Livre, 1=C Maior, 2=A Menor, 3=Pentatonica
    Tab      tab_ = T_INST;
    bool     loop_ = false, playing_ = false;
    uint64_t now_ = 0, play_t0_ = 0, play_ms_ = 0, last_tap_ms_ = 0;
    int32_t  pct_ = 100;
    Rect     grid_r_{0, 0, 0, 0};
    int32_t  grid_rows_ = 0, grid_cols_ = 0;
    Rect     sl_[32] = {};
    Rect     bpm_r_{0, 0, 0, 0};
    char     export_path_[160] = "";
    size_t   frames_ = 0;
    float    peak_ = 0;

    static bool in_scale(int pitch, int mode) {
        if (mode == 0) return true;
        int n = pitch % 12;
        if (mode == 1 || mode == 2) return n == 0 || n == 2 || n == 4 || n == 5 || n == 7 || n == 9 || n == 11;
        return n == 0 || n == 2 || n == 4 || n == 7 || n == 9; // pentatonica C
    }

    void redraw() { if (env_.desk) env_.desk->request_redraw(); }
    void notify(const char* m, Tone t = Tone::NORMAL) { if (env_.desk) env_.desk->notify("Estúdio", m, t); }
    static void safe(const char* in, char* out, size_t n) {
        if (!out || n == 0) return;
        size_t k = 0;
        size_t i = 0;
        for (; in && in[i] && k + 1 < n; ++i) {
            char c = in[i];
            if (static_cast<uint8_t>(c) < 32 || c == '/' || c == '\\' || c == ':') c = '_';
            out[k++] = c;
        }
        // So remove sequencia UTF-8 final se o corte deixou o ultimo caractere incompleto.
        if (k > 0) {
            size_t start = k;
            while (start > 0 && (static_cast<uint8_t>(out[start - 1]) & 0xC0) == 0x80) --start;
            if (start > 0) {
                uint8_t lead = static_cast<uint8_t>(out[start - 1]);
                size_t need = 1;
                if ((lead & 0xE0) == 0xC0) need = 2;
                else if ((lead & 0xF0) == 0xE0) need = 3;
                else if ((lead & 0xF8) == 0xF0) need = 4;
                if (need > 1) {
                    size_t have = k - (start - 1);
                    if (have < need) k = start - 1;
                } else if (start < k) {
                    // Bytes de continuacao soltos sem byte inicial valido
                    k = start;
                }
            } else {
                k = 0;
            }
        }
        out[k] = 0;
    }
    bool render_wav(int repeat, kbuf& out) {
        int16_t* pcm = nullptr;
        size_t frames = 0;
        float pk = 0;
        if (!studio::Renderer::render(song_, repeat, pcm, frames, &pk)) return false;
        bool ok = studio::Renderer::wav(pcm, frames, out);
        kfree(pcm);
        frames_ = frames; peak_ = pk;
        return ok;
    }
    int write_file(const char* dir, const char* name, const void* d, size_t n, bool persist) {
        OmniFS& fs = *env_.fs;
        int di = fs.mkdirs(OmniFS::ROOT, dir);
        if (di < 0) return -1;
        int f = fs.find_child(di, name);
        if (f < 0) f = fs.create(di, name, false, "");
        if (f < 0 || fs.write_bin(f, d, n, false) != FsError::OK) return -1;
        if (persist) persist_to_boot_volume(fs, env_.info, f);
        return f;
    }
    struct PDef { const char* label; float studio::Track::* f; float lo, hi; };
    static int params_for(studio::Inst i, const PDef*& out) {
        using T = studio::Track;
        static constexpr PDef SYN[] = {{"Corte do filtro", &T::cutoff, 0, 1}, {"Ressonância", &T::reso, 0, 1}, {"Envelope do filtro", &T::env_amt, 0, 1},
                                       {"Ataque", &T::attack, 0, 1}, {"Decaimento", &T::decay, 0, 1.5f}, {"Sustentação", &T::sustain, 0, 1},
                                       {"Liberação", &T::release, 0, 1.5f}, {"Desafinação", &T::detune, 0, 1}, {"Saturação", &T::drive, 0, 1}};
        static constexpr PDef TRA[] = {{"Subharmônico f/2", nullptr, 0, 1}, {"Subharmônico f/3", nullptr, 0, 1}, {"Subharmônico f/4", nullptr, 0, 1},
                                       {"Subharmônico f/5", nullptr, 0, 1}, {"Formantes (vogal)", &T::formant, 0, 1}, {"Portamento", &T::glide, 0, 0.5f},
                                       {"Ataque", &T::attack, 0, 1}, {"Sustentação", &T::sustain, 0, 1}, {"Liberação", &T::release, 0, 1.5f}};
        static constexpr PDef PIA[] = {{"Liberação", &T::release, 0, 2}, {"Saturação", &T::drive, 0, 1}};
        static constexpr PDef BAS[] = {{"Corte do filtro", &T::cutoff, 0, 1}, {"Ressonância", &T::reso, 0, 1}, {"Envelope do filtro", &T::env_amt, 0, 1},
                                       {"Decaimento", &T::decay, 0, 1.5f}, {"Sustentação", &T::sustain, 0, 1}, {"Liberação", &T::release, 0, 1}, {"Saturação", &T::drive, 0, 1}};
        static constexpr PDef DRM[] = {{"Saturação", &T::drive, 0, 1}};
        switch (i) {
            case studio::Inst::SYNTH: out = SYN; return 9;
            case studio::Inst::TRAUTONIUM: out = TRA; return 9;
            case studio::Inst::PIANO: out = PIA; return 2;
            case studio::Inst::BASS: out = BAS; return 7;
            default: out = DRM; return 1;
        }
    }
    float* pparam(studio::Track& t, const PDef& d, int idx) { return d.f ? &(t.*(d.f)) : &t.sub[idx]; }
    void grid_click(int32_t mx, int32_t my) {
        if (sel_ < 0 || sel_ >= song_.ntracks || grid_r_.w <= 0) return;
        studio::Track& t = song_.tracks[sel_];
        int col = (mx - grid_r_.x) * grid_cols_ / grid_r_.w;
        int row = (my - grid_r_.y) * grid_rows_ / grid_r_.h;
        if (col < 0 || col >= grid_cols_ || row < 0 || row >= grid_rows_) return;
        int pitch = t.inst == studio::Inst::DRUMS ? row : base_ + (grid_rows_ - 1 - row);
        int found = t.find(col, pitch);
        if (found >= 0) t.remove(found);
        else t.add(col, t.inst == studio::Inst::DRUMS ? 1 : new_len_, pitch, 100);
    }
};

inline void StudioApp::click(int32_t ctrl, int32_t mx, int32_t my) {
    bool repeat = held_ == ctrl;
    held_ = ctrl;
    bool slider = ctrl == C_BPM || (ctrl >= C_P && ctrl < C_P + 24) || (ctrl >= C_MIX && ctrl < C_MIX + 64) || (ctrl >= C_FXP && ctrl < C_FXP + 8);
    if (repeat && !slider) return;
    studio::Track* t = sel_ >= 0 && sel_ < song_.ntracks ? &song_.tracks[sel_] : nullptr;
    auto sv = [&](Rect r) { return static_cast<float>(Ui::slider_value(r, mx, false, pct_)) / 1000.0f; };
    if (ctrl == C_PLAY) { if (playing_) stop(); else play(); }
    else if (ctrl == C_LOOP) loop_ = !loop_;
    else if (ctrl == C_TAP) tap_tempo();
    else if (ctrl == C_SCALE) scale_mode_ = (scale_mode_ + 1) % 4;
    else if (ctrl == C_EXPORT) export_wav();
    else if (ctrl == C_SAVE) save_project();
    else if (ctrl == C_DEMO) { studio::demo(song_); sel_ = 3; base_ = 64; }
    else if (ctrl == C_PANELSW) { panel_mode_ = !panel_mode_; }
    else if (ctrl == C_ADD && song_.ntracks < studio::MAX_TRACKS) {
        studio::Track& n = song_.tracks[song_.ntracks];
        n = studio::Track{};
        n.inst = static_cast<studio::Inst>(song_.ntracks % static_cast<int>(studio::Inst::COUNT));
        kstd::strcpy_safe(n.name, studio::inst_name(n.inst), sizeof(n.name));
        sel_ = song_.ntracks++;
    } else if (ctrl == C_DEL && t && song_.ntracks > 1) {
        for (int i = sel_; i + 1 < song_.ntracks; ++i) song_.tracks[i] = song_.tracks[i + 1];
        --song_.ntracks;
        if (sel_ >= song_.ntracks) sel_ = song_.ntracks - 1;
    } else if (ctrl == C_OCT_UP) base_ = kstd::min_i32(base_ + 12, 96);
    else if (ctrl == C_OCT_DN) base_ = kstd::max_i32(base_ - 12, 12);
    else if (ctrl == C_BPM && bpm_r_.w > 0) song_.bpm = static_cast<float>(static_cast<int>(60 + sv(bpm_r_) * 120));
    else if (ctrl >= C_BARS && ctrl < C_BARS + 4) { static constexpr int B[4] = {1, 2, 4, 8}; song_.bars = B[ctrl - C_BARS]; }
    else if (ctrl >= C_LEN && ctrl < C_LEN + 4) { static constexpr int L[4] = {1, 2, 4, 8}; new_len_ = L[ctrl - C_LEN]; }
    else if (ctrl >= C_TAB && ctrl < C_TAB + static_cast<int32_t>(TABS)) tab_ = static_cast<Tab>(ctrl - C_TAB);
    else if (ctrl >= C_TRACK && ctrl < C_TRACK + studio::MAX_TRACKS) { sel_ = ctrl - C_TRACK; if (song_.tracks[sel_].inst != studio::Inst::DRUMS) { int lo = 127; for (int i = 0; i < song_.tracks[sel_].nnotes; ++i) if (song_.tracks[sel_].notes[i].pitch < lo) lo = song_.tracks[sel_].notes[i].pitch; if (lo < 127) base_ = kstd::clamp_i32(lo / 12 * 12, 12, 96); } }
    else if (ctrl >= C_MUTE && ctrl < C_MUTE + studio::MAX_TRACKS) song_.tracks[ctrl - C_MUTE].mute = !song_.tracks[ctrl - C_MUTE].mute;
    else if (ctrl >= C_SOLO && ctrl < C_SOLO + studio::MAX_TRACKS) song_.tracks[ctrl - C_SOLO].solo = !song_.tracks[ctrl - C_SOLO].solo;
    else if (ctrl == C_GRID) grid_click(mx, my);
    else if (ctrl >= C_WAVE && ctrl < C_WAVE + 4 && t) t->wave = static_cast<uint8_t>(ctrl - C_WAVE);
    else if (ctrl >= C_P && ctrl < C_P + 24 && t && sl_[ctrl - C_P].w > 0) {
        const PDef* d = nullptr;
        int n = params_for(t->inst, d);
        int i = ctrl - C_P;
        if (i < n) *pparam(*t, d[i], i) = d[i].lo + (d[i].hi - d[i].lo) * sv(sl_[i]);
    } else if (ctrl >= C_MIX && ctrl < C_MIX + 64) {
        int ti = (ctrl - C_MIX) / 4, k = (ctrl - C_MIX) % 4;
        int si = ti * 4 + k;
        if (ti < song_.ntracks && si >= 0 && si < 32 && sl_[si].w > 0) {
            studio::Track& m = song_.tracks[ti];
            float v = sv(sl_[si]);
            if (k == 0) m.vol = v * 1.2f; else if (k == 1) m.pan = v * 2 - 1; else if (k == 2) m.rev = v; else m.dly = v;
        }
    } else if (ctrl >= C_FXP && ctrl < C_FXP + 4 && sl_[ctrl - C_FXP].w > 0) {
        float v = sv(sl_[ctrl - C_FXP]);
        int k = ctrl - C_FXP;
        if (k == 0) song_.rev_size = v; else if (k == 1) song_.dly_beats = 0.25f + v * 1.25f; else if (k == 2) song_.dly_fb = v * 0.9f; else song_.master = v * 1.2f;
    }
    redraw();
}

inline void StudioApp::render(Ui& ui, Rect b, bool focused) {
    (void)focused;
    pct_ = ui.pct;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    if (!song_.ntracks) on_open();
    for (auto& r : sl_) r = {0, 0, 0, 0};
    bpm_r_ = {0, 0, 0, 0};
    g.fill_rect(b, t.dark ? rgba(22, 22, 28) : rgba(236, 236, 242));
    // ---- barra de transporte
    // v4.5 a11y: janela estreita (< 900 px logicos: 640x480 ou texto ampliado) — transporte em
    // 2 linhas e o painel direito alterna com o editor (botao "Painel"/"Editor") em vez de sobrepor.
    const bool narrow = b.w < ui.px(900);
    Rect top = {b.x, b.y, b.w, ui.px(narrow ? 88 : 48)};
    g.fill_rect(top, t.dark ? rgba(30, 30, 38) : rgba(246, 246, 250));
    g.hline(top.x, top.right(), top.bottom() - 1, t.divider);
    int32_t x = top.x + ui.px(12), by = top.y + ui.px(8), bh = ui.px(32);
    ui.button({x, by, ui.px(96), bh}, playing_ ? "Parar" : "Tocar", Hit::APP, app_ctrl(WIN_STUDIO, C_PLAY), Ui::Btn::PRIMARY, playing_ ? gfont::ICON_STOP : gfont::ICON_PLAY);
    x += ui.px(102);
    ui.button({x, by, ui.px(88), bh}, loop_ ? "Loop ×4" : "Uma vez", Hit::APP, app_ctrl(WIN_STUDIO, C_LOOP), loop_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, gfont::ICON_REPEAT);
    x += ui.px(94);
    char bpm[24] = "";
    kstd::cat_u64(bpm, static_cast<uint64_t>(song_.bpm), sizeof(bpm));
    kstd::strcat_safe(bpm, " BPM", sizeof(bpm));
    g.text(x, g.vcenter(top, ui.font(Type::body_bold)), bpm, t.text, ui.font(Type::body_bold));
    bpm_r_ = {x + ui.px(68), by + ui.px(6), ui.px(110), ui.px(20)};
    ui.slider(bpm_r_, static_cast<int32_t>((song_.bpm - 60) * 1000 / 120), Hit::APP, app_ctrl(WIN_STUDIO, C_BPM));
    x = bpm_r_.right() + ui.px(8);
    ui.button({x, by, ui.px(52), bh}, "Tap", Hit::APP, app_ctrl(WIN_STUDIO, C_TAP));
    x += ui.px(60);
    static constexpr const char* BN[4] = {"1", "2", "4", "8"};
    static constexpr int BV[4] = {1, 2, 4, 8};
    g.text(x, g.vcenter(top, ui.font(Type::caption)), "Comp.", t.text2, ui.font(Type::caption));
    x += ui.px(44);
    for (int i = 0; i < 4; ++i) {
        Rect r = {x + i * ui.px(28), by + ui.px(2), ui.px(26), ui.px(28)};
        bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_STUDIO, C_BARS + i));
        g.fill_round(r, ui.px(6), song_.bars == BV[i] ? t.accent : (hv ? t.hover : t.card));
        g.text_center(r, BN[i], song_.bars == BV[i] ? t.on_accent : t.text, ui.font(Type::body_med));
    }
    if (narrow) {
        int32_t lx = top.x + ui.px(12), by2 = by + ui.px(40);
        ui.button({lx, by2, ui.px(70), bh}, "Demo", Hit::APP, app_ctrl(WIN_STUDIO, C_DEMO)); lx += ui.px(76);
        ui.button({lx, by2, ui.px(78), bh}, "Salvar", Hit::APP, app_ctrl(WIN_STUDIO, C_SAVE), Ui::Btn::SECONDARY, gfont::ICON_SAVE); lx += ui.px(84);
        ui.button({lx, by2, ui.px(124), bh}, "Exportar WAV", Hit::APP, app_ctrl(WIN_STUDIO, C_EXPORT), Ui::Btn::SECONDARY, gfont::ICON_DOWNLOAD); lx += ui.px(130);
        ui.button({lx, by2, ui.px(96), bh}, panel_mode_ ? "Editor" : "Painel", Hit::APP, app_ctrl(WIN_STUDIO, C_PANELSW), panel_mode_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
    } else {
        int32_t rx = top.right() - ui.px(12);
        rx -= ui.px(124); ui.button({rx, by, ui.px(124), bh}, "Exportar WAV", Hit::APP, app_ctrl(WIN_STUDIO, C_EXPORT), Ui::Btn::SECONDARY, gfont::ICON_DOWNLOAD);
        rx -= ui.px(84); ui.button({rx, by, ui.px(78), bh}, "Salvar", Hit::APP, app_ctrl(WIN_STUDIO, C_SAVE), Ui::Btn::SECONDARY, gfont::ICON_SAVE);
        rx -= ui.px(76); ui.button({rx, by, ui.px(70), bh}, "Demo", Hit::APP, app_ctrl(WIN_STUDIO, C_DEMO));
    }
    // ---- faixas
    int32_t lw = ui.px(narrow ? 170 : 220), rw = narrow ? 0 : ui.px(270);
    Rect left = {b.x, top.bottom(), lw, b.bottom() - top.bottom()};
    g.fill_rect(left, t.dark ? rgba(26, 26, 32) : rgba(242, 242, 246));
    g.vline(left.right() - 1, left.y, left.bottom(), t.divider);
    static constexpr Color TC[5] = {{120, 160, 255, 255}, {200, 120, 255, 255}, {255, 190, 90, 255}, {90, 210, 160, 255}, {255, 110, 120, 255}};
    int32_t y = left.y + ui.px(8);
    for (int i = 0; i < song_.ntracks; ++i) {
        const studio::Track& tr = song_.tracks[i];
        Rect r = {left.x + ui.px(8), y, left.w - ui.px(16), ui.px(52)};
        bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_STUDIO, C_TRACK + i));
        g.fill_round(r, ui.px(8), i == sel_ ? t.accent_soft : (hv ? t.hover : t.card));
        g.fill_round({r.x + ui.px(6), r.y + ui.px(8), ui.px(4), r.h - ui.px(16)}, ui.px(2), TC[static_cast<int>(tr.inst) % 5]);
        g.text(r.x + ui.px(18), r.y + ui.px(8), tr.name, t.text, ui.font(Type::body_med), r.w - ui.px(90));
        g.text(r.x + ui.px(18), r.y + ui.px(28), studio::inst_name(tr.inst), t.text3, ui.font(Type::caption), r.w - ui.px(90));
        Rect m = {r.right() - ui.px(62), r.y + ui.px(14), ui.px(26), ui.px(24)}, so = {r.right() - ui.px(32), r.y + ui.px(14), ui.px(26), ui.px(24)};
        bool mh = ui.hot(m, Hit::APP, app_ctrl(WIN_STUDIO, C_MUTE + i)), sh = ui.hot(so, Hit::APP, app_ctrl(WIN_STUDIO, C_SOLO + i));
        g.fill_round(m, ui.px(5), tr.mute ? t.red : (mh ? t.hover : t.window));
        g.text_center(m, "M", tr.mute ? rgba(255, 255, 255) : t.text2, ui.font(Type::caption));
        g.fill_round(so, ui.px(5), tr.solo ? t.yellow : (sh ? t.hover : t.window));
        g.text_center(so, "S", tr.solo ? rgba(40, 30, 0) : t.text2, ui.font(Type::caption));
        y += ui.px(58);
    }
    if (song_.ntracks < studio::MAX_TRACKS) ui.button({left.x + ui.px(8), y, (left.w - ui.px(22)) / 2, ui.px(30)}, "+ Faixa", Hit::APP, app_ctrl(WIN_STUDIO, C_ADD));
    if (song_.ntracks > 1) ui.button({left.x + ui.px(14) + (left.w - ui.px(22)) / 2, y, (left.w - ui.px(22)) / 2, ui.px(30)}, "Remover", Hit::APP, app_ctrl(WIN_STUDIO, C_DEL));
    // ---- editor
    Rect ed = {left.right(), top.bottom(), b.w - lw - rw, b.bottom() - top.bottom()};
    grid_r_ = {0, 0, 0, 0};
    if (narrow && panel_mode_) rw = ed.w;   // painel ocupa o lugar do editor
    if (!(narrow && panel_mode_) && sel_ >= 0 && sel_ < song_.ntracks) {
        studio::Track& tr = song_.tracks[sel_];
        bool drums = tr.inst == studio::Inst::DRUMS;
        Rect hd = {ed.x + ui.px(12), ed.y + ui.px(8), ed.w - ui.px(24), ui.px(30)};
        g.text(hd.x, g.vcenter(hd, ui.font(Type::subtitle)), drums ? "Grade de bateria" : "Piano roll", t.text, ui.font(Type::subtitle));
        if (!drums) {
            int32_t hx = hd.right();
            hx -= ui.px(30); ui.icon_button({hx, hd.y, ui.px(28), ui.px(28)}, gfont::ICON_CHEV_UP, Hit::APP, app_ctrl(WIN_STUDIO, C_OCT_UP));
            hx -= ui.px(32); ui.icon_button({hx, hd.y, ui.px(28), ui.px(28)}, gfont::ICON_CHEV_DOWN, Hit::APP, app_ctrl(WIN_STUDIO, C_OCT_DN));
            static constexpr const char* SCALES[4] = {"Livre", "C Maior", "A Menor", "Pentat."};
            hx -= ui.px(74);
            ui.button({hx, hd.y, ui.px(68), ui.px(28)}, SCALES[scale_mode_ % 4], Hit::APP, app_ctrl(WIN_STUDIO, C_SCALE), scale_mode_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            static constexpr const char* LN[4] = {"1/16", "1/8", "1/4", "1/2"};
            static constexpr int LV[4] = {1, 2, 4, 8};
            for (int i = 3; i >= 0; --i) {
                hx -= ui.px(44);
                Rect r = {hx, hd.y, ui.px(40), ui.px(28)};
                bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_STUDIO, C_LEN + i));
                g.fill_round(r, ui.px(6), new_len_ == LV[i] ? t.accent : (hv ? t.hover : t.card));
                g.text_center(r, LN[i], new_len_ == LV[i] ? t.on_accent : t.text, ui.font(Type::caption));
            }
        }
        int rows = drums ? studio::DRUM_VOICES : 24;
        int cols = song_.steps();
        int32_t kw = ui.px(drums ? 104 : 44);
        Rect gr = {ed.x + ui.px(12) + kw, hd.bottom() + ui.px(10), ed.w - ui.px(24) - kw, ed.bottom() - hd.bottom() - ui.px(22)};
        if (drums) gr.h = kstd::min_i32(gr.h, rows * ui.px(40));
        grid_r_ = gr; grid_rows_ = rows; grid_cols_ = cols;
        float cw = static_cast<float>(gr.w) / static_cast<float>(cols), rh = static_cast<float>(gr.h) / static_cast<float>(rows);
        static constexpr bool BLACK[12] = {false, true, false, true, false, false, true, false, true, false, true, false};
        static constexpr const char* NN[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        for (int r = 0; r < rows; ++r) {
            int32_t ry = gr.y + static_cast<int32_t>(static_cast<float>(r) * rh), rh2 = static_cast<int32_t>(static_cast<float>(r + 1) * rh) - static_cast<int32_t>(static_cast<float>(r) * rh);
            int pitch = drums ? r : base_ + (rows - 1 - r);
            bool blk = !drums && BLACK[pitch % 12];
            bool sc_hi = !drums && scale_mode_ != 0 && in_scale(pitch, scale_mode_);
            Color rbg = sc_hi ? (t.dark ? rgba(42, 52, 66) : rgba(232, 242, 255))
                      : (blk ? (t.dark ? rgba(28, 28, 34) : rgba(222, 222, 230)) : (t.dark ? rgba(36, 36, 44) : rgba(248, 248, 252)));
            g.fill_rect(gr.x, ry, gr.w, rh2, rbg);
            Rect key = {gr.x - kw, ry, kw - ui.px(2), rh2 - 1};
            g.fill_rect(key, blk ? rgba(40, 40, 46) : rgba(236, 236, 240));
            char lab[24];
            if (drums) kstd::strcpy_safe(lab, studio::drum_name(r), sizeof(lab));
            else { kstd::strcpy_safe(lab, NN[pitch % 12], sizeof(lab)); kstd::cat_u64(lab, static_cast<uint64_t>(pitch / 12 - 1), sizeof(lab)); }
            if (drums || pitch % 12 == 0 || rh2 >= ui.px(14)) g.text(key.x + ui.px(4), g.vcenter(key, ui.font(Type::caption)), lab, blk ? rgba(220, 220, 226) : rgba(50, 50, 56), ui.font(Type::caption), key.w - ui.px(6));
            g.hline(gr.x, gr.right(), ry, t.dark ? rgba(255, 255, 255, 12) : rgba(0, 0, 0, 14));
        }
        for (int c = 0; c <= cols; ++c) {
            int32_t cx = gr.x + static_cast<int32_t>(static_cast<float>(c) * cw);
            Color lc = c % 16 == 0 ? (t.dark ? rgba(255, 255, 255, 70) : rgba(0, 0, 0, 60)) : c % 4 == 0 ? (t.dark ? rgba(255, 255, 255, 30) : rgba(0, 0, 0, 30)) : (t.dark ? rgba(255, 255, 255, 10) : rgba(0, 0, 0, 10));
            g.vline(cx, gr.y, gr.bottom(), lc);
        }
        Color nc = TC[static_cast<int>(tr.inst) % 5];
        for (int i = 0; i < tr.nnotes; ++i) {
            const studio::Note& n = tr.notes[i];
            int r = drums ? n.pitch : (rows - 1) - (n.pitch - base_);
            if (r < 0 || r >= rows || n.step >= cols) continue;
            int32_t nx = gr.x + static_cast<int32_t>(static_cast<float>(n.step) * cw) + 1, ny = gr.y + static_cast<int32_t>(static_cast<float>(r) * rh) + 1;
            int32_t nw = static_cast<int32_t>(static_cast<float>(kstd::min_i32(n.len, cols - n.step)) * cw) - 2, nh = static_cast<int32_t>(rh) - 2;
            g.fill_round({nx, ny, kstd::max_i32(3, nw), kstd::max_i32(3, nh)}, ui.px(3), with_alpha(nc, static_cast<uint8_t>(120 + n.vel)));
        }
        int ph = playhead_step();
        if (ph >= 0) g.fill_rect(gr.x + static_cast<int32_t>(static_cast<float>(ph) * cw), gr.y, kstd::max_i32(2, static_cast<int32_t>(cw)), gr.h, rgba(255, 255, 255, 50));
        ui.hot(gr, Hit::APP, app_ctrl(WIN_STUDIO, C_GRID));
    }
    // ---- painel direito
    if (rw <= 0) return;
    Rect rp = {b.right() - rw, top.bottom(), rw, b.bottom() - top.bottom()};
    g.fill_rect(rp, t.dark ? rgba(26, 26, 32) : rgba(242, 242, 246));
    g.vline(rp.x, rp.y, rp.bottom(), t.divider);
    static constexpr const char* TN[TABS] = {"Instrumento", "Mixer", "Efeitos"};
    int32_t tw = (rp.w - ui.px(24)) / TABS;
    for (int i = 0; i < TABS; ++i) {
        Rect r = {rp.x + ui.px(12) + i * tw, rp.y + ui.px(10), tw - ui.px(4), ui.px(28)};
        bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_STUDIO, C_TAB + i));
        g.fill_round(r, ui.px(6), i == tab_ ? t.accent : (hv ? t.hover : t.card));
        g.text_center(r, TN[i], i == tab_ ? t.on_accent : t.text, ui.font(Type::caption));
    }
    y = rp.y + ui.px(50);
    int32_t px0 = rp.x + ui.px(14), pw = rp.w - ui.px(28);
    auto slider = [&](const char* label, float v01, int32_t ctrl, int idx, const char* val) {
        if (y + ui.px(40) > rp.bottom()) return;
        g.text(px0, y, label, t.text, ui.font(Type::caption), pw - ui.px(60));
        if (val) g.text_right(px0 + pw, y, val, t.accent, ui.font(Type::caption));
        Rect s = {px0, y + ui.px(16), pw, ui.px(20)};
        ui.slider(s, static_cast<int32_t>(v01 * 1000), Hit::APP, app_ctrl(WIN_STUDIO, ctrl));
        if (idx >= 0 && idx < 32) sl_[idx] = s;
        y += ui.px(42);
    };
    if (sel_ >= 0 && sel_ < song_.ntracks) {
        studio::Track& tr = song_.tracks[sel_];
        if (tab_ == T_INST) {
            g.text(px0, y, studio::inst_name(tr.inst), t.text, ui.font(Type::subtitle));
            y += ui.px(26);
            if (tr.inst == studio::Inst::TRAUTONIUM) { g.text_wrapped({px0, y, pw, ui.px(52)}, "Inspirado no Mixtur-Trautonium: subharmônicos e formantes. Aproximação, não modelo do circuito.", t.text3, ui.font(Type::caption)); y += ui.px(56); }
            if (tr.inst == studio::Inst::SYNTH) {
                static constexpr const char* WN[4] = {"Serra", "Quadr.", "Triâng.", "Seno"};
                int32_t ww = (pw - ui.px(12)) / 4;
                for (int i = 0; i < 4; ++i) {
                    Rect r = {px0 + i * (ww + ui.px(4)), y, ww, ui.px(26)};
                    bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_STUDIO, C_WAVE + i));
                    g.fill_round(r, ui.px(6), tr.wave == i ? t.accent : (hv ? t.hover : t.card));
                    g.text_center(r, WN[i], tr.wave == i ? t.on_accent : t.text, ui.font(Type::caption));
                }
                y += ui.px(34);
            }
            const PDef* d = nullptr;
            int n = params_for(tr.inst, d);
            for (int i = 0; i < n; ++i) { float* pv = pparam(tr, d[i], i); slider(d[i].label, (*pv - d[i].lo) / (d[i].hi - d[i].lo), C_P + i, i, nullptr); }
        } else if (tab_ == T_MIXER) {
            for (int i = 0; i < song_.ntracks && i < 8; ++i) {
                studio::Track& m = song_.tracks[i];
                if (y + ui.px(60) > rp.bottom()) break;
                g.text(px0, y, m.name, t.text, ui.font(Type::body_med), pw);
                y += ui.px(20);
                int32_t q = (pw - ui.px(18)) / 4;
                static constexpr const char* ML[4] = {"Vol", "Pan", "Rev", "Dly"};
                float vals[4] = {m.vol / 1.2f, (m.pan + 1) / 2, m.rev, m.dly};
                for (int k = 0; k < 4; ++k) {
                    Rect s = {px0 + k * (q + ui.px(6)), y + ui.px(14), q, ui.px(18)};
                    g.text(s.x, y, ML[k], t.text3, ui.font(Type::caption));
                    ui.slider(s, static_cast<int32_t>(vals[k] * 1000), Hit::APP, app_ctrl(WIN_STUDIO, C_MIX + i * 4 + k));
                    sl_[i * 4 + k] = s;
                }
                y += ui.px(42);
            }
        } else {
            char v[32];
            kstd::cat_u64((v[0] = 0, v), static_cast<uint64_t>(song_.rev_size * 100), sizeof(v)); kstd::strcat_safe(v, "%", sizeof(v));
            slider("Reverb: tamanho da sala", song_.rev_size, C_FXP + 0, 0, v);
            v[0] = 0; kstd::cat_u64(v, static_cast<uint64_t>(song_.dly_beats * 100), sizeof(v)); kstd::strcat_safe(v, "% do tempo", sizeof(v));
            slider("Delay: tempo (sincronizado)", (song_.dly_beats - 0.25f) / 1.25f, C_FXP + 1, 1, v);
            v[0] = 0; kstd::cat_u64(v, static_cast<uint64_t>(song_.dly_fb * 100), sizeof(v)); kstd::strcat_safe(v, "%", sizeof(v));
            slider("Delay: realimentação", song_.dly_fb / 0.9f, C_FXP + 2, 2, v);
            v[0] = 0; kstd::cat_u64(v, static_cast<uint64_t>(song_.master * 100), sizeof(v)); kstd::strcat_safe(v, "%", sizeof(v));
            slider("Volume mestre (com limitador)", song_.master / 1.2f, C_FXP + 3, 3, v);
            if (export_path_[0]) { y += ui.px(8); g.text(px0, y, "Último WAV:", t.text2, ui.font(Type::caption)); g.text(px0, y + ui.px(18), export_path_, t.accent, ui.font(Type::caption), pw); }
        }
    }
}

