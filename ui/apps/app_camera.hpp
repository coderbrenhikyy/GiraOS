#pragma once
// Camera (v1.2): app de fotografia com modos, controles manuais e recursos
// automaticos. Sem driver de camera real no sistema, a fonte disponivel e a
// camera virtual (simulacao, sempre identificada). Os controles que dependem
// de hardware ausente aparecem como indisponiveis, com o motivo.
// Motor: kernel/camera.hpp. Fotos: /disco/fotos/camera/IMG_0001.jpg ...
#include "../app_base.hpp"
#include "../../kernel/camera.hpp"
#include "../../kernel/photo/jpeg.hpp"
#include "../../kernel/photo/develop.hpp"

class CameraApp final : public App {
public:
    enum Mode : uint8_t { M_AUTO = 0, M_MANUAL, M_PORTRAIT, M_NIGHT, M_HDR, M_LONG, M_ASTRO, M_BURST, M_PANO, MODES };
    enum : int32_t {
        C_VIRTUAL = 1, C_SCENE = 10, C_DIRTY = 20, C_MODE = 30, C_SHUTTER = 50, C_TIMER, C_GRID, C_ZEBRA, C_VF, C_ISO = 60, C_SPEED, C_EV, C_FOCUS_AUTO, C_FOCUS,
        C_WB = 70, C_CONTRAST = 80, C_SAT, C_SHARP, C_LAST = 90, C_OPEN_FILES = 91
    };
    static constexpr int32_t PW = 320, PH = 240, CW = 800, CHH = 600;
    static constexpr const char* DIR = "/disco/fotos/camera";

    // ---- acesso (testes)
    bool   virtual_on() const { return virt_; }
    void   set_virtual(bool on) { virt_ = on; if (on) { frames_ = 0; preview_now(); } redraw(); }
    void   set_scene(camera::Scene s) { shot_.scene = s; frames_ = 0; }
    void   set_mode(Mode m) { if (m == M_PANO) return; mode_ = m; }
    Mode   mode() const { return mode_; }
    void   set_dirty(bool d) { shot_.dirty_lens = d; }
    camera::Shot& shot() { return shot_; }
    const uint32_t* preview() const { return pv_; }
    int    faces() const { return nfaces_; }
    const camera::Face& face(int i) const { return face_[i]; }
    bool   low_light() const { return low_light_; }
    bool   dirty_warning() const { return dirty_warn_; }
    const char* scene_label() const { return scene_label_; }
    const char* last_capture() const { return last_path_; }
    int    captures() const { return ncaptures_; }
    camera::Isp& isp() { return isp_; }
    bool   auto_focus_on() const { return af_; }
    int    countdown() const { return (timer_end_ && timer_end_ > now_) ? static_cast<int>((timer_end_ - now_ + 999) / 1000) : 0; }
    void   set_timer(int s) { timer_s_ = s; }
    bool   zebras_on() const { return zebras_; }
    int    grid_mode() const { return grid_mode_; }
    static camera::Caps caps() { return camera::virtual_caps(); }

    // Um quadro de previa (AE/AWB/AF no automatico) e as analises.
    bool preview_now() {
        if (!virt_) return false;
        if (!pv_) pv_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * PW * PH));
        if (!pv_) return false;
        shot_.seed = ++seed_;
        shot_.t = static_cast<float>(now_) / 1000.0f;
        if (!camera::expose(shot_, PW, PH, frame_)) return false;
        bool manual = mode_ == M_MANUAL;
        if (!manual) {
            float target = mode_ == M_NIGHT || mode_ == M_ASTRO ? 0.12f : 0.18f;
            low_light_ = camera::auto_expose(frame_.mean, shot_.shutter, shot_.iso, target);
            camera::auto_wb(frame_, isp_.wb);
        } else low_light_ = false;
        if (wb_ > 0) { static constexpr float WB[4][3] = {{1, 1, 1}, {1.0f, 1.0f, 1.05f}, {1.08f, 1.0f, 0.92f}, {0.72f, 1.0f, 1.45f}}; for (int c = 0; c < 3; ++c) isp_.wb[c] = WB[wb_][c]; }
        isp_.denoise = shot_.iso >= 1600;
        camera::process(frame_, isp_, pv_);
        // calcula histograma de luminancia (32 bins)
        for (int i = 0; i < 32; ++i) hist_[i] = 0;
        for (int i = 0; i < PW * PH; i += 4) {
            uint32_t p = pv_[i];
            uint32_t l = (((p >> 16) & 255) * 77 + ((p >> 8) & 255) * 150 + (p & 255) * 29) >> 8;
            ++hist_[l >> 3];
        }
        nfaces_ = camera::detect_faces(pv_, PW, PH, face_, 4);
        dirty_warn_ = camera::dirty_lens(pv_, PW, PH);
        if (af_ && (frames_ % 6) == 0) autofocus();
        if (shot_.iso >= 1600 || shot_.shutter >= 1.0f / 15) kstd::strcpy_safe(scene_label_, "Noite", sizeof(scene_label_));
        else if (nfaces_ && face_[0].w * face_[0].h > 0.015f) kstd::strcpy_safe(scene_label_, "Retrato", sizeof(scene_label_));
        else if (frame_.clipped > 0.012f) kstd::strcpy_safe(scene_label_, "Contraluz / sol", sizeof(scene_label_));
        else kstd::strcpy_safe(scene_label_, "Paisagem", sizeof(scene_label_));
        ++frames_;
        return true;
    }
    // Foco automatico por contraste: mede a nitidez (laplaciano) no ponto de foco para varias distancias.
    void autofocus() {
        static constexpr float D[9] = {0.4f, 0.7f, 1.0f, 1.3f, 2.0f, 3.0f, 5.0f, 10.0f, 30.0f};
        float cu = tap_focus_ ? tap_u_ : (nfaces_ ? face_[0].u : 0.5f);
        float cv = tap_focus_ ? tap_v_ : (nfaces_ ? face_[0].v : 0.5f);
        float hu = (!tap_focus_ && nfaces_) ? face_[0].w * 0.32f : 0.08f;
        float hv = (!tap_focus_ && nfaces_) ? face_[0].h * 0.32f : 0.06f;
        float best = -1, bestd = shot_.focus_m;
        camera::Shot s = shot_;
        camera::Frame f;
        for (float d : D) {
            s.focus_m = d;
            s.seed = 7;
            if (!camera::expose(s, 64, 48, f, cu - hu, cv - hv, cu + hu, cv + hv)) break;
            double e = 0;
            for (int32_t y = 1; y < 47; ++y)
                for (int32_t x = 1; x < 63; ++x) {
                    auto L = [&](int32_t xx, int32_t yy) { const float* p = f.p + (static_cast<size_t>(yy) * 64 + static_cast<size_t>(xx)) * 3; return p[1]; };
                    float l = 4 * L(x, y) - L(x - 1, y) - L(x + 1, y) - L(x, y - 1) - L(x, y + 1);
                    e += l * l;
                }
            if (e > best) { best = static_cast<float>(e); bestd = d; }
        }
        f.release();
        shot_.focus_m = bestd;
    }
    // Disparo (respeita o temporizador).
    void press_shutter() {
        if (!virt_ || mode_ == M_PANO) return;
        if (timer_s_ > 0) { timer_end_ = now_ + static_cast<uint64_t>(timer_s_) * 1000; redraw(); return; }
        capture();
    }
    bool capture() {
        if (!virt_) return false;
        int shots = mode_ == M_BURST ? 5 : 1;
        bool ok = true;
        for (int k = 0; k < shots && ok; ++k) ok = capture_one(static_cast<float>(k) * 0.1f);
        flash_until_ = now_ + 180;
        redraw();
        return ok;
    }

    bool key(const InputEvent& ev) override {
        if (ev.type != InputEvent::Type::KEY || ev.released) return false;
        if (ev.key == Key::CHAR && ev.cp == ' ') { press_shutter(); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'z') { zebras_ = !zebras_; redraw(); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'g') { grid_mode_ = (grid_mode_ + 1) % 3; redraw(); return true; }
        if (ev.key == Key::LEFT && mode_ > 0) { mode_ = static_cast<Mode>(mode_ - 1); redraw(); return true; }
        if (ev.key == Key::RIGHT && mode_ + 1 < M_PANO) { mode_ = static_cast<Mode>(mode_ + 1); redraw(); return true; }
        return false;
    }
    bool animating() const override { return virt_; }
    void tick(uint64_t now_ms) override {
        now_ = now_ms;
        if (timer_end_ && now_ms >= timer_end_) { timer_end_ = 0; capture(); }
        if (virt_ && now_ms - last_pv_ >= 120) { last_pv_ = now_ms; preview_now(); redraw(); }
    }
    void pointer(int32_t, int32_t, uint8_t, bool, bool up) override { if (up) held_ = -1; }
    void click(int32_t ctrl, int32_t mx, int32_t my) override;
    void render(Ui& ui, Rect body, bool focused) override;

private:
    camera::Shot  shot_{};
    camera::Isp   isp_{};
    camera::Frame frame_{};
    camera::Face  face_[4] = {};
    uint32_t*     pv_ = nullptr;
    uint32_t      hist_[32] = {};
    bool     virt_ = false, af_ = true, low_light_ = false, dirty_warn_ = false, zebras_ = false, tap_focus_ = false;
    int      grid_mode_ = 1; // 0=off, 1=tercos, 2=cruz/aurea
    float    tap_u_ = 0.5f, tap_v_ = 0.5f;
    Mode     mode_ = M_AUTO;
    int      nfaces_ = 0, wb_ = 0, timer_s_ = 0, held_ = -1, ncaptures_ = 0, last_node_ = -1;
    uint32_t seed_ = 1, frames_ = 0;
    uint64_t now_ = 0, last_pv_ = 0, timer_end_ = 0, flash_until_ = 0;
    char     scene_label_[32] = "";
    char     last_path_[96] = "";
    int32_t  pct_ = 100;
    Rect     sl_[8] = {};
    Rect     ir_{0, 0, 0, 0};

    void redraw() { if (env_.desk) env_.desk->request_redraw(); }
    void notify(const char* m, Tone t = Tone::NORMAL) { if (env_.desk) env_.desk->notify("Câmera", m, t); }
    bool capture_one(float dt) {
        camera::Shot s = shot_;
        s.t = static_cast<float>(now_) / 1000.0f + dt;
        camera::Frame out;
        camera::Frame tmp;
        bool ok = true;
        auto stack = [&](int n, float step_t) {
            ok = out.alloc(CW, CHH);
            if (!ok) return;
            size_t cnt = static_cast<size_t>(CW) * CHH * 3;
            for (size_t i = 0; i < cnt; ++i) out.p[i] = 0;
            for (int k = 0; k < n && ok; ++k) {
                s.seed = ++seed_;
                s.t += step_t;
                ok = camera::expose(s, CW, CHH, tmp);
                for (size_t i = 0; ok && i < cnt; ++i) out.p[i] += tmp.p[i] / static_cast<float>(n);
            }
        };
        switch (mode_) {
            case M_NIGHT: s.shutter = 1.0f / 15; s.iso = kstd::max_i32(s.iso, 1600); stack(8, 0); break;
            case M_ASTRO: s.scene = camera::Scene::NIGHT; s.shutter = 1.0f; s.iso = 3200; stack(16, 0); break;
            case M_LONG: s.shutter *= 0.25f; stack(16, 0.8f); for (size_t i = 0, c = static_cast<size_t>(CW) * CHH * 3; ok && i < c; ++i) out.p[i] = camera::clampf(out.p[i] * 4.0f, 0, 1); break;
            case M_HDR: {
                camera::Frame f[3];
                const float ev[3] = {0.25f, 1.0f, 4.0f};
                for (int k = 0; k < 3 && ok; ++k) { camera::Shot b = s; b.shutter = s.shutter * ev[k]; b.seed = ++seed_; ok = camera::expose(b, CW, CHH, f[k]); }
                if (ok) camera::merge_hdr(f, ev, 3, out);
                for (auto& x : f) x.release();
                ok = ok && out.p;
                break;
            }
            default: s.seed = ++seed_; ok = camera::expose(s, CW, CHH, out); break;
        }
        uint32_t* px = ok ? static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * CW * CHH)) : nullptr;
        ok = ok && px;
        if (ok) {
            camera::Isp isp = isp_;
            isp.denoise = s.iso >= 1600;
            camera::process(out, isp, px);
            if (mode_ == M_PORTRAIT) portrait(px);
        }
        tmp.release();
        out.release();
        kbuf jpg;
        ok = ok && jpeg::encode(px, CW, CHH, 92, jpg);
        if (px) kfree(px);
        if (ok) ok = save(jpg);
        jpg.release();
        notify(ok ? "Foto salva" : "Falha ao salvar a foto", ok ? Tone::OK : Tone::ERR);
        return ok;
    }
    void portrait(uint32_t* px) {
        img::Image im;
        im.px = px; im.w = CW; im.h = CHH;
        lume::Engine e;
        if (e.set_source(im, CW, CHH) && e.estimate_subject()) {
            lume::Params p;
            p.auto_depth = true; p.blur = 70; p.transition = 45;
            e.render(p, px);
        }
        e.release();
        im.px = nullptr;
    }
    bool save(const kbuf& jpg) {
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, DIR);
        if (dir < 0) return false;
        char name[32];
        for (int n = 1; n < 10000; ++n) {
            kstd::strcpy_safe(name, "IMG_", sizeof(name));
            kstd::cat_u64_pad(name, static_cast<uint64_t>(n), 4, sizeof(name));
            kstd::strcat_safe(name, ".jpg", sizeof(name));
            if (fs.find_child(dir, name) < 0) break;
        }
        int f = fs.create(dir, name, false, "");
        if (f < 0 || fs.write_bin(f, jpg.data, jpg.size, false) != FsError::OK) return false;
        persist_to_boot_volume(fs, env_.info, f);
        kstd::strcpy_safe(last_path_, DIR, sizeof(last_path_));
        kstd::strcat_safe(last_path_, "/", sizeof(last_path_));
        kstd::strcat_safe(last_path_, name, sizeof(last_path_));
        last_node_ = f;
        ++ncaptures_;
        return true;
    }
};

inline void CameraApp::click(int32_t ctrl, int32_t mx, int32_t my) {
    bool repeat = held_ == ctrl;
    held_ = ctrl;
    bool slider = (ctrl == C_ISO || ctrl == C_SPEED || ctrl == C_EV || ctrl == C_FOCUS) || (ctrl >= C_CONTRAST && ctrl <= C_SHARP);
    if (repeat && !slider) return;
    auto sv = [&](int i) { return sl_[i].w > 0 ? static_cast<float>(Ui::slider_value(sl_[i], mx, false, pct_)) / 1000.0f : -1.0f; };
    if (ctrl == C_VIRTUAL) set_virtual(!virt_);
    else if (ctrl >= C_SCENE && ctrl < C_SCENE + 3) set_scene(static_cast<camera::Scene>(ctrl - C_SCENE));
    else if (ctrl == C_DIRTY) shot_.dirty_lens = !shot_.dirty_lens;
    else if (ctrl >= C_MODE && ctrl < C_MODE + static_cast<int32_t>(MODES)) set_mode(static_cast<Mode>(ctrl - C_MODE));
    else if (ctrl == C_SHUTTER) press_shutter();
    else if (ctrl == C_TIMER) timer_s_ = timer_s_ == 0 ? 3 : timer_s_ == 3 ? 10 : 0;
    else if (ctrl == C_GRID) grid_mode_ = (grid_mode_ + 1) % 3;
    else if (ctrl == C_ZEBRA) zebras_ = !zebras_;
    else if (ctrl == C_VF && ir_.w > 0 && ir_.h > 0) {
        tap_u_ = camera::clampf(static_cast<float>(mx - ir_.x) / static_cast<float>(ir_.w), 0.1f, 0.9f);
        tap_v_ = camera::clampf(static_cast<float>(my - ir_.y) / static_cast<float>(ir_.h), 0.1f, 0.9f);
        tap_focus_ = true;
        af_ = true;
        autofocus();
    }
    else if (ctrl == C_ISO) { float v = sv(0); if (v >= 0) shot_.iso = static_cast<int32_t>(100.0 * kmath::pow(2.0, v * 6.0)); }
    else if (ctrl == C_SPEED) { float v = sv(1); if (v >= 0) shot_.shutter = static_cast<float>(kmath::pow(2.0, -13.0 + v * 13.0)); }
    else if (ctrl == C_EV) { float v = sv(2); if (v >= 0) isp_.ev = static_cast<float>(static_cast<int>((v * 6 - 3) * 3 + (v * 6 - 3 >= 0 ? 0.5f : -0.5f))) / 3.0f; }
    else if (ctrl == C_FOCUS_AUTO) { af_ = !af_; if (af_) tap_focus_ = false; }
    else if (ctrl == C_FOCUS) { float v = sv(3); if (v >= 0) { af_ = false; tap_focus_ = false; shot_.focus_m = static_cast<float>(0.3 * kmath::pow(100.0, v)); } }
    else if (ctrl >= C_WB && ctrl < C_WB + 4) wb_ = ctrl - C_WB;
    else if (ctrl == C_CONTRAST) { float v = sv(4); if (v >= 0) isp_.contrast = v - 0.5f; }
    else if (ctrl == C_SAT) { float v = sv(5); if (v >= 0) isp_.saturation = v - 0.5f; }
    else if (ctrl == C_SHARP) { float v = sv(6); if (v >= 0) isp_.sharpness = v; }
    else if (ctrl == C_LAST && last_node_ >= 0 && env_.desk) env_.desk->open_file(last_node_);
    else if (ctrl == C_OPEN_FILES && env_.desk) env_.desk->open_app(WIN_EXPLORER);
    redraw();
}

inline void CameraApp::render(Ui& ui, Rect b, bool focused) {
    (void)focused;
    pct_ = ui.pct;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    for (auto& r : sl_) r = {0, 0, 0, 0};
    ir_ = {0, 0, 0, 0};
    g.fill_rect(b, rgba(12, 12, 14));
    int32_t rw = ui.px(290), bh = ui.px(96);
    Rect vf = {b.x, b.y, b.w - rw, b.h - bh};
    // ---- visor
    if (!virt_ || !pv_) {
        int32_t is = ui.px(56);
        int32_t cy = vf.y + vf.h / 2;
        g.icon(vf.x + (vf.w - is) / 2, cy - ui.px(78), is, gfont::ICON_CAMERA, rgba(160, 160, 172));
        g.text_center({vf.x + ui.px(24), cy - ui.px(12), vf.w - ui.px(48), ui.px(28)}, "Nenhuma câmera ativa", rgba(240, 240, 245), ui.font(Type::subtitle));
        g.text_center({vf.x + ui.px(30), cy + ui.px(18), vf.w - ui.px(60), ui.px(22)}, "Ative a câmera virtual no painel ao lado ou abra suas fotos salvas.", rgba(190, 190, 200), ui.font(Type::body));
        int32_t bw = ui.px(164), bh = ui.px(34);
        ui.button({vf.x + (vf.w - bw) / 2, cy + ui.px(52), bw, bh}, "Abrir Arquivos", Hit::APP, app_ctrl(WIN_CAMERA, C_OPEN_FILES), Ui::Btn::PRIMARY, gfont::ICON_FOLDER);
    } else {
        int32_t w = vf.w - ui.px(24), h = w * PH / PW;
        if (h > vf.h - ui.px(24)) { h = vf.h - ui.px(24); w = h * PW / PH; }
        Rect ir = {vf.x + (vf.w - w) / 2, vf.y + (vf.h - h) / 2, w, h};
        ir_ = ir;
        ui.hot(ir, Hit::APP, app_ctrl(WIN_CAMERA, C_VF));
        g.blit_scaled(ir, pv_, PW, PH, PW);
        // zebras de superexposicao (>= 248)
        if (zebras_) {
            for (int32_t py = 0; py < PH; py += 4) {
                for (int32_t px = 0; px < PW; px += 4) {
                    uint32_t p = pv_[py * PW + px];
                    if (((p >> 16) & 255) >= 248 && ((p >> 8) & 255) >= 248 && (p & 255) >= 248) {
                        int32_t sx = ir.x + px * ir.w / PW, sy = ir.y + py * ir.h / PH;
                        if (((px + py) >> 2) & 1) g.fill_rect(sx, sy, kstd::max_i32(2, ir.w * 4 / PW), kstd::max_i32(2, ir.h * 4 / PH), rgba(255, 60, 60, 170));
                    }
                }
            }
        }
        if (grid_mode_ == 1) {
            for (int k = 1; k < 3; ++k) { g.vline(ir.x + ir.w * k / 3, ir.y, ir.bottom(), rgba(255, 255, 255, 60)); g.hline(ir.x, ir.right(), ir.y + ir.h * k / 3, rgba(255, 255, 255, 60)); }
        } else if (grid_mode_ == 2) {
            int32_t gx1 = ir.x + ir.w * 382 / 1000, gx2 = ir.x + ir.w * 618 / 1000;
            int32_t gy1 = ir.y + ir.h * 382 / 1000, gy2 = ir.y + ir.h * 618 / 1000;
            g.vline(gx1, ir.y, ir.bottom(), rgba(255, 220, 100, 65)); g.vline(gx2, ir.y, ir.bottom(), rgba(255, 220, 100, 65));
            g.hline(ir.x, ir.right(), gy1, rgba(255, 220, 100, 65)); g.hline(ir.x, ir.right(), gy2, rgba(255, 220, 100, 65));
            g.hline(ir.x + ir.w / 2 - ui.px(10), ir.x + ir.w / 2 + ui.px(10), ir.y + ir.h / 2, rgba(255, 255, 255, 130));
            g.vline(ir.x + ir.w / 2, ir.y + ir.h / 2 - ui.px(10), ir.y + ir.h / 2 + ui.px(10), rgba(255, 255, 255, 130));
        }
        for (int i = 0; i < nfaces_; ++i) {
            const camera::Face& f = face_[i];
            Rect fr = {ir.x + static_cast<int32_t>((f.u - f.w / 2) * static_cast<float>(ir.w)), ir.y + static_cast<int32_t>((f.v - f.h / 2) * static_cast<float>(ir.h)),
                       static_cast<int32_t>(f.w * static_cast<float>(ir.w)), static_cast<int32_t>(f.h * static_cast<float>(ir.h))};
            g.stroke_round(fr, ui.px(6), rgba(255, 214, 80), 2.0f);
        }
        if (tap_focus_) {
            int32_t fx = ir.x + static_cast<int32_t>(tap_u_ * static_cast<float>(ir.w));
            int32_t fy = ir.y + static_cast<int32_t>(tap_v_ * static_cast<float>(ir.h));
            g.stroke_round({fx - ui.px(20), fy - ui.px(20), ui.px(40), ui.px(40)}, ui.px(6), rgba(80, 235, 140), 2.0f);
        } else if (!nfaces_) {
            g.stroke_round({ir.x + ir.w / 2 - ui.px(22), ir.y + ir.h / 2 - ui.px(16), ui.px(44), ui.px(32)}, ui.px(4), rgba(255, 255, 255, 160), 1.5f);
        }
        // histograma ao vivo no canto inferior direito
        {
            Rect hr = {ir.right() - ui.px(110), ir.bottom() - ui.px(52), ui.px(100), ui.px(42)};
            g.fill_round(hr, ui.px(6), rgba(0, 0, 0, 145));
            uint32_t mxv = 1;
            for (int i = 0; i < 32; ++i) if (hist_[i] > mxv) mxv = hist_[i];
            int32_t bw = kstd::max_i32(2, (hr.w - ui.px(8)) / 32);
            for (int i = 0; i < 32; ++i) {
                int32_t hh = static_cast<int32_t>(static_cast<uint64_t>(hist_[i]) * static_cast<uint64_t>(hr.h - ui.px(8)) / mxv);
                if (hh > 0) g.fill_rect(hr.x + ui.px(4) + i * bw, hr.bottom() - ui.px(4) - hh, bw, hh, i >= 30 ? rgba(255, 90, 90, 220) : rgba(235, 235, 245, 200));
            }
        }
        Font cap = ui.font(Type::caption);
        auto chip = [&](int32_t x, int32_t y, const char* s, Color bg) { int32_t cw = g.text_width(s, cap) + ui.px(18); Rect r = {x, y, cw, ui.px(22)}; g.fill_round(r, ui.px(11), bg); g.text_center(r, s, rgba(255, 255, 255), cap); return cw; };
        int32_t cx = ir.x + ui.px(10);
        cx += chip(cx, ir.y + ui.px(10), "SIMULAÇÃO", rgba(200, 60, 60, 210)) + ui.px(6);
        cx += chip(cx, ir.y + ui.px(10), camera::scene_name(shot_.scene), rgba(0, 0, 0, 150)) + ui.px(6);
        if (scene_label_[0]) chip(cx, ir.y + ui.px(10), scene_label_, rgba(40, 110, 220, 200));
        int32_t wy = ir.bottom() - ui.px(32);
        if (low_light_) { chip(ir.x + ui.px(10), wy, "Pouca luz: use o modo Noite", rgba(230, 140, 30, 220)); wy -= ui.px(28); }
        if (dirty_warn_) chip(ir.x + ui.px(10), wy, "A lente parece suja: limpe-a", rgba(230, 140, 30, 220));
        char info[96] = "ISO ";
        kstd::cat_u64(info, static_cast<uint64_t>(shot_.iso), sizeof(info));
        kstd::strcat_safe(info, "   ", sizeof(info));
        if (shot_.shutter >= 0.5f) { kstd::cat_u64(info, static_cast<uint64_t>(shot_.shutter + 0.5f), sizeof(info)); kstd::strcat_safe(info, " s", sizeof(info)); }
        else { kstd::strcat_safe(info, "1/", sizeof(info)); kstd::cat_u64(info, static_cast<uint64_t>(1.0f / shot_.shutter + 0.5f), sizeof(info)); }
        kstd::strcat_safe(info, "   f/2.0   foco ", sizeof(info));
        kstd::cat_u64(info, static_cast<uint64_t>(shot_.focus_m * 10 + 0.5f) / 10, sizeof(info));
        kstd::strcat_safe(info, ",", sizeof(info));
        kstd::cat_u64(info, static_cast<uint64_t>(shot_.focus_m * 10 + 0.5f) % 10, sizeof(info));
        kstd::strcat_safe(info, " m", sizeof(info));
        Rect ib = {ir.right() - g.text_width(info, cap) - ui.px(28), ir.y + ui.px(10), g.text_width(info, cap) + ui.px(18), ui.px(22)};
        g.fill_round(ib, ui.px(11), rgba(0, 0, 0, 150));
        g.text_center(ib, info, rgba(255, 255, 255), cap);
        int cd = countdown();
        if (cd > 0) { char c[8] = ""; kstd::cat_u64(c, static_cast<uint64_t>(cd), sizeof(c)); g.text_center(ir, c, rgba(255, 255, 255, 230), ui.font(Font{96, Weight::BOLD, false})); }
        if (now_ < flash_until_) g.fill_rect(ir, rgba(255, 255, 255, 160));
    }
    // ---- barra inferior: modos e disparo
    Rect bar = {b.x, b.bottom() - bh, b.w - rw, bh};
    g.fill_rect(bar, rgba(20, 20, 24));
    static constexpr const char* MN[MODES] = {"Auto", "Manual", "Retrato", "Noite", "HDR", "Longa exp.", "Astro", "Sequência", "Panorâmica"};
    int32_t mw = kstd::min_i32(ui.px(92), (bar.w - ui.px(24)) / MODES);
    int32_t mx0 = bar.x + (bar.w - mw * MODES) / 2;
    for (int i = 0; i < MODES; ++i) {
        Rect r = {mx0 + i * mw, bar.y + ui.px(6), mw - ui.px(4), ui.px(24)};
        bool dis = i == M_PANO;
        bool hv = !dis && ui.hot(r, Hit::APP, app_ctrl(WIN_CAMERA, C_MODE + i));
        if (i == mode_) g.fill_round(r, ui.px(12), rgba(255, 196, 60));
        else if (hv) g.fill_round(r, ui.px(12), rgba(255, 255, 255, 30));
        g.text_center(r, MN[i], i == mode_ ? rgba(30, 20, 0) : dis ? rgba(110, 110, 118) : rgba(235, 235, 240), ui.font(Type::caption));
    }
    Rect sh = {bar.x + bar.w / 2 - ui.px(28), bar.y + ui.px(36), ui.px(56), ui.px(56)};
    bool shv = virt_ && mode_ != M_PANO && ui.hot(sh, Hit::APP, app_ctrl(WIN_CAMERA, C_SHUTTER));
    g.fill_circle(static_cast<float>(sh.x + sh.w / 2), static_cast<float>(sh.y + sh.h / 2), static_cast<float>(sh.w) / 2, virt_ ? rgba(245, 245, 248) : rgba(80, 80, 86));
    g.fill_circle(static_cast<float>(sh.x + sh.w / 2), static_cast<float>(sh.y + sh.h / 2), static_cast<float>(sh.w) / 2 - ui.px(5), shv ? rgba(255, 196, 60) : rgba(220, 220, 226));
    Rect tr = {sh.x - ui.px(162), sh.y + ui.px(12), ui.px(148), ui.px(32)};
    ui.button(tr, timer_s_ == 0 ? "Temporizador: não" : timer_s_ == 3 ? "Temporizador: 3 s" : "Temporizador: 10 s", Hit::APP, app_ctrl(WIN_CAMERA, C_TIMER), Ui::Btn::SECONDARY, gfont::ICON_CLOCK, virt_);
    Rect zr = {tr.x - ui.px(82), sh.y + ui.px(12), ui.px(74), ui.px(32)};
    ui.button(zr, "Zebras", Hit::APP, app_ctrl(WIN_CAMERA, C_ZEBRA), zebras_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
    static constexpr const char* GLBL[3] = {"Sem grade", "Terços", "Áurea"};
    Rect gr = {sh.right() + ui.px(16), sh.y + ui.px(12), ui.px(90), ui.px(32)};
    ui.button(gr, GLBL[grid_mode_ % 3], Hit::APP, app_ctrl(WIN_CAMERA, C_GRID));
    if (last_path_[0]) {
        Rect lr = {gr.right() + ui.px(10), sh.y + ui.px(12), ui.px(112), ui.px(32)};
        ui.button(lr, "Última foto", Hit::APP, app_ctrl(WIN_CAMERA, C_LAST), Ui::Btn::SECONDARY, gfont::ICON_IMAGE);
    }
    // ---- painel de controles
    Rect rp = {b.right() - rw, b.y, rw, b.h};
    g.fill_rect(rp, t.dark ? rgba(26, 26, 30) : rgba(242, 242, 246));
    int32_t x = rp.x + ui.px(14), w = rp.w - ui.px(28), y = rp.y + ui.px(12);
    g.text(x, y, "Fonte", t.text, ui.font(Type::subtitle));
    y += ui.px(24);
    char real[64] = "Câmeras reais: ";
    kstd::cat_u64(real, static_cast<uint64_t>(camera::probe_real_devices()), sizeof(real));
    kstd::strcat_safe(real, " (sem driver UVC/CSI)", sizeof(real));
    g.text(x, y, real, t.text3, ui.font(Type::caption), w);
    y += ui.px(20);
    auto toggle = [&](const char* label, bool on, int32_t ctrl, bool enabled) {
        g.text(x, y + ui.px(4), label, enabled ? t.text : t.text3, ui.font(Type::caption), w - ui.px(56));
        if (enabled) ui.toggle({x + w - ui.px(44), y, ui.px(44), ui.px(22)}, on, Hit::APP, app_ctrl(WIN_CAMERA, ctrl), label);
        y += ui.px(28);
    };
    toggle("Câmera virtual (simulação)", virt_, C_VIRTUAL, true);
    if (virt_) {
        static constexpr const char* SN[3] = {"Dia", "Retrato", "Noite"};
        int32_t cw = (w - ui.px(8)) / 3;
        for (int i = 0; i < 3; ++i) {
            Rect r = {x + i * (cw + ui.px(4)), y, cw, ui.px(24)};
            bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_CAMERA, C_SCENE + i));
            g.fill_round(r, ui.px(6), static_cast<int>(shot_.scene) == i ? t.accent : (hv ? t.hover : t.card));
            g.text_center(r, SN[i], static_cast<int>(shot_.scene) == i ? t.on_accent : t.text, ui.font(Type::caption));
        }
        y += ui.px(30);
        toggle("Simular lente suja", shot_.dirty_lens, C_DIRTY, true);
    }
    y += ui.px(4);
    g.text(x, y, "Controles", t.text, ui.font(Type::subtitle));
    y += ui.px(24);
    bool manual = virt_ && mode_ == M_MANUAL;
    auto slider = [&](const char* label, const char* val, float v01, int32_t ctrl, int idx, bool enabled) {
        g.text(x, y, label, enabled ? t.text : t.text3, ui.font(Type::caption), w - ui.px(70));
        g.text_right(x + w, y, val, enabled ? t.accent : t.text3, ui.font(Type::caption));
        Rect s = {x, y + ui.px(15), w, ui.px(18)};
        if (enabled) { ui.next_label = label; ui.slider(s, static_cast<int32_t>(camera::clampf(v01, 0, 1) * 1000), Hit::APP, app_ctrl(WIN_CAMERA, ctrl)); sl_[idx] = s; }
        else g.fill_round({s.x, s.y + s.h / 2 - 2, s.w, 4}, 2, t.card);
        y += ui.px(38);
    };
    char v[32];
    v[0] = 0; kstd::cat_u64(v, static_cast<uint64_t>(shot_.iso), sizeof(v));
    slider(manual ? "ISO" : "ISO (automático)", v, static_cast<float>(kmath::log(static_cast<double>(shot_.iso) / 100.0) / kmath::log(64.0)), C_ISO, 0, manual);
    v[0] = 0;
    if (shot_.shutter >= 0.5f) { kstd::cat_u64(v, static_cast<uint64_t>(shot_.shutter + 0.5f), sizeof(v)); kstd::strcat_safe(v, " s", sizeof(v)); }
    else { kstd::strcat_safe(v, "1/", sizeof(v)); kstd::cat_u64(v, static_cast<uint64_t>(1.0f / shot_.shutter + 0.5f), sizeof(v)); }
    slider(manual ? "Obturador" : "Obturador (automático)", v, static_cast<float>((kmath::log(static_cast<double>(shot_.shutter)) / kmath::log(2.0) + 13.0) / 13.0), C_SPEED, 1, manual);
    v[0] = 0;
    { int t3 = static_cast<int>(isp_.ev * 3 + (isp_.ev >= 0 ? 0.5f : -0.5f)); if (t3 > 0) kstd::strcat_safe(v, "+", sizeof(v)); if (t3 < 0) { kstd::strcat_safe(v, "−", sizeof(v)); t3 = -t3; } kstd::cat_u64(v, static_cast<uint64_t>(t3 / 3), sizeof(v)); if (t3 % 3) { kstd::strcat_safe(v, t3 % 3 == 1 ? " 1/3" : " 2/3", sizeof(v)); } kstd::strcat_safe(v, " EV", sizeof(v)); }
    slider("Compensação de exposição", v, (isp_.ev + 3) / 6, C_EV, 2, virt_);
    toggle("Foco automático (contraste)", af_, C_FOCUS_AUTO, virt_);
    v[0] = 0; kstd::cat_u64(v, static_cast<uint64_t>(shot_.focus_m * 10 + 0.5f) / 10, sizeof(v)); kstd::strcat_safe(v, " m", sizeof(v));
    slider("Distância de foco", v, static_cast<float>(kmath::log(static_cast<double>(shot_.focus_m) / 0.3) / kmath::log(100.0)), C_FOCUS, 3, virt_);
    static constexpr const char* WN[4] = {"Auto", "Sol", "Nublado", "Tungst."};
    int32_t ww = (w - ui.px(12)) / 4;
    g.text(x, y, "Balanço de branco", virt_ ? t.text : t.text3, ui.font(Type::caption));
    y += ui.px(16);
    for (int i = 0; i < 4; ++i) {
        Rect r = {x + i * (ww + ui.px(4)), y, ww, ui.px(22)};
        bool hv = virt_ && ui.hot(r, Hit::APP, app_ctrl(WIN_CAMERA, C_WB + i));
        g.fill_round(r, ui.px(6), wb_ == i ? t.accent : (hv ? t.hover : t.card));
        g.text_center(r, WN[i], wb_ == i ? t.on_accent : t.text, ui.font(Type::caption));
    }
    y += ui.px(30);
    slider("Contraste", "", isp_.contrast + 0.5f, C_CONTRAST, 4, virt_);
    slider("Saturação", "", isp_.saturation + 0.5f, C_SAT, 5, virt_);
    slider("Nitidez", "", isp_.sharpness, C_SHARP, 6, virt_);
    g.text(x, y, "Indisponível neste sensor", t.text, ui.font(Type::body_bold));
    y += ui.px(20);
    static constexpr const char* NA[6] = {"Abertura: fixa em f/2.0", "Flash: o dispositivo não tem", "Estabilização: sem giroscópio",
                                          "Zoom óptico: lente fixa", "Panorâmica: sem sensor de movimento", "Captura por gestos: não implementada"};
    for (const char* s : NA) { if (y + ui.px(18) > rp.bottom()) break; g.text(x, y, s, t.text3, ui.font(Type::caption), w); y += ui.px(17); }
}

