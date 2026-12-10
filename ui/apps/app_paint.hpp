#pragma once
// Desenho — app de pintura do GiraOS Elite 1.0: pincel e marcador com
// anti-aliasing, borracha, linha, retangulo, elipse e balde (preenchimento),
// paleta de 16 cores, 4 espessuras, desfazer e gravacao em BMP.
#include "../app_base.hpp"
#include "../../kernel/image.hpp"

class PaintApp final : public App {
public:
    static constexpr int32_t CW = 1200, CH = 760;
    enum Tool : int32_t { BRUSH = 0, MARKER, ERASER, LINE, RECT, ELLIPSE, FILL, EYEDROPPER, TOOLS };

    void on_open() override { ensure(); }
    bool ready() const { return canvas_ != nullptr; }
    uint32_t pixel(int32_t x, int32_t y) const { return canvas_ ? canvas_[y * CW + x] : 0; }
    void set_tool(int32_t t) { tool_ = kstd::clamp_i32(t, 0, TOOLS - 1); }
    int32_t tool() const { return tool_; }
    void set_color(uint32_t c) { color_ = c; }
    uint32_t color() const { return color_; }
    bool can_undo() const { return hist_pos_ > 0; }
    bool can_redo() const { return hist_pos_ + 1 < hist_len_; }
    // Desenho programatico (testes): traco de (x0,y0) a (x1,y1) em coordenadas da tela.
    void stroke_canvas(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
        ensure(); begin_stroke(); stamp_line(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1));
        commit_stroke();
        if (env_.desk) env_.desk->request_redraw();
    }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL)) {
            uint32_t c = ev.cp | 0x20;
            if (c == 'z') { if (ev.mods & Mod::SHIFT) redo(); else undo(); return true; }
            if (c == 'y') { redo(); return true; }
            if (c == 's') { save((ev.mods & Mod::SHIFT) != 0); return true; }
            if (c == 'n') { clear(); return true; }
            return false;
        }
        if (ev.key == Key::CHAR) {
            static constexpr char K[TOOLS] = {'b', 'm', 'e', 'l', 'r', 'o', 'f', 'i'};
            for (int i = 0; i < TOOLS; ++i) if ((ev.cp | 0x20) == static_cast<uint32_t>(K[i])) { tool_ = i; return true; }
            if (ev.cp >= '1' && ev.cp <= '4') { size_ = static_cast<int32_t>(ev.cp - '1'); return true; }
        }
        return false;
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl >= 0 && ctrl < TOOLS) tool_ = ctrl;
        else if (ctrl >= 20 && ctrl < 36) color_ = PALETTE[ctrl - 20];
        else if (ctrl >= 40 && ctrl < 44) size_ = ctrl - 40;
        else if (ctrl == 50) undo();
        else if (ctrl == 51) clear();
        else if (ctrl == 52) save(false);
        else if (ctrl == 53) redo();
        else if (ctrl == 54) save(true);
    }

    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override {
        if (!canvas_) return;
        float cx = (mx - view_.x) * static_cast<float>(CW) / static_cast<float>(kstd::max_i32(1, view_.w));
        float cy = (my - view_.y) * static_cast<float>(CH) / static_cast<float>(kstd::max_i32(1, view_.h));
        if (down) {
            if (!view_.contains(mx, my)) return;
            if (tool_ == EYEDROPPER) {
                int32_t px = kstd::clamp_i32(static_cast<int32_t>(cx), 0, CW - 1);
                int32_t py = kstd::clamp_i32(static_cast<int32_t>(cy), 0, CH - 1);
                color_ = canvas_[py * CW + px] | 0xFF000000u;
                tool_ = BRUSH;
                if (env_.desk) env_.desk->request_redraw();
                return;
            }
            drawing_ = true;
            sx_ = lx_ = cx; sy_ = ly_ = cy;
            begin_stroke();
            if (tool_ == FILL) { flood(static_cast<int32_t>(cx), static_cast<int32_t>(cy), color_); commit_stroke(); drawing_ = false; return; }
            if (tool_ <= ERASER) stamp_line(cx, cy, cx, cy);
            return;
        }
        if (!drawing_) return;
        if ((buttons & 1) && !up) {
            if (tool_ <= ERASER) { stamp_line(lx_, ly_, cx, cy); lx_ = cx; ly_ = cy; }
            else { lx_ = cx; ly_ = cy; } // pre-visualizacao da forma
            return;
        }
        // soltou: confirma a forma
        if (tool_ == LINE) stamp_line(sx_, sy_, cx, cy);
        else if (tool_ == RECT) { stamp_line(sx_, sy_, cx, sy_); stamp_line(cx, sy_, cx, cy); stamp_line(cx, cy, sx_, cy); stamp_line(sx_, cy, sx_, sy_); }
        else if (tool_ == ELLIPSE) ellipse(sx_, sy_, cx, cy);
        commit_stroke();
        drawing_ = false;
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        ensure();
        g.fill_rect(b, t.window_alt);
        // barra de ferramentas
        // v4.5 a11y: barra responsiva — se ferramentas + paleta + acoes nao cabem numa linha
        // (janela estreita ou texto em 125-200%), a paleta e as acoes descem para uma 2a linha.
        const int32_t bs = ui.px(34), sw = ui.px(18), row_h = ui.px(52);
        const int32_t need_left = ui.px(10) + TOOLS * (bs + ui.px(2)) + ui.px(16) + 4 * (bs + ui.px(2)) + ui.px(16);
        const int32_t need_pal = ui.px(34) + 8 * (sw + ui.px(4));
        const int32_t need_right = ui.px(88) + ui.px(58) + 3 * (bs + ui.px(4)) + ui.px(10);
        const bool two_rows = need_left + need_pal + need_right + ui.px(8) > b.w;
        Rect tb = {b.x, b.y, b.w, two_rows ? 2 * row_h : row_h};
        g.hline(tb.x, tb.right(), tb.bottom() - 1, t.divider);
        static constexpr uint16_t TI[TOOLS] = {gfont::ICON_EDIT, gfont::ICON_TEXT, gfont::ICON_TRASH, gfont::ICON_MINIMIZE, gfont::ICON_MAXIMIZE, gfont::ICON_CLOCK, gfont::ICON_DOWNLOAD, gfont::ICON_SEARCH};
        int32_t x = tb.x + ui.px(10), by = tb.y + (row_h - bs) / 2;
        for (int i = 0; i < TOOLS; ++i) { ui.icon_button({x, by, bs, bs}, TI[i], Hit::APP, app_ctrl(WIN_PAINT, i), tool_ == i); x += bs + ui.px(2); }
        x += ui.px(8);
        g.vline(x, tb.y + ui.px(10), tb.y + row_h - ui.px(10), t.divider);
        x += ui.px(8);
        for (int i = 0; i < 4; ++i) {
            Rect r = {x, by, bs, bs};
            bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_PAINT, 40 + i));
            if (size_ == i) g.fill_round(r, ui.px(6), t.accent_soft); else if (hv) g.fill_round(r, ui.px(6), t.hover);
            g.fill_circle(r.x + bs * 0.5f, r.y + bs * 0.5f, static_cast<float>(2 + i * 3) * ui.pct / 100.0f, t.text);
            x += bs + ui.px(2);
        }
        int32_t row2 = tb.y;   // topo da linha da paleta/acoes
        if (two_rows) { row2 = tb.y + row_h; x = tb.x + ui.px(10); by = row2 + (row_h - bs) / 2; }
        else {
            x += ui.px(8);
            g.vline(x, tb.y + ui.px(10), tb.y + row_h - ui.px(10), t.divider);
            x += ui.px(8);
        }
        // amostra da cor atual (inclusive quando capturada com conta-gotas)
        Rect cur_sw = {x, by + ui.px(3), ui.px(28), ui.px(28)};
        g.fill_round(cur_sw, ui.px(6), Compositor::unpack(color_));
        g.stroke_round(cur_sw, ui.px(6), t.border_strong, 1.5f);
        x += ui.px(34);
        for (int i = 0; i < 16; ++i) {
            Rect r = {x + (i % 8) * (sw + ui.px(4)), row2 + ui.px(6) + (i / 8) * (sw + ui.px(4)), sw, sw};
            bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_PAINT, 20 + i));
            g.fill_round(r, ui.px(4), Compositor::unpack(PALETTE[i]));
            g.stroke_round(r, ui.px(4), t.border_strong);
            if (color_ == PALETTE[i]) g.stroke_round(r.inset(-ui.px(3)), ui.px(6), t.accent, 2.0f);
            else if (hv) g.stroke_round(r.inset(-ui.px(2)), ui.px(5), t.text2, 1.0f);
        }
        int32_t rx = tb.right() - ui.px(10);
        ui.button({rx - ui.px(84), by, ui.px(84), bs}, "Salvar", Hit::APP, app_ctrl(WIN_PAINT, 52), Ui::Btn::PRIMARY, gfont::ICON_SAVE); rx -= ui.px(88);
        ui.button({rx - ui.px(54), by, ui.px(54), bs}, "PNG", Hit::APP, app_ctrl(WIN_PAINT, 54), Ui::Btn::SECONDARY); rx -= ui.px(58);
        ui.icon_button({rx - bs, by, bs, bs}, gfont::ICON_TRASH, Hit::APP, app_ctrl(WIN_PAINT, 51)); rx -= bs + ui.px(4);
        ui.icon_button({rx - bs, by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_PAINT, 53), false, can_redo() ? t.text : t.text3); rx -= bs + ui.px(2);
        ui.icon_button({rx - bs, by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_PAINT, 50), false, can_undo() ? t.text : t.text3);
        // tela de desenho (ajustada mantendo proporcao)
        Rect area = {b.x + ui.px(16), tb.bottom() + ui.px(16), b.w - ui.px(32), b.bottom() - tb.bottom() - ui.px(32)};
        int32_t vw = area.w, vh = static_cast<int32_t>(static_cast<int64_t>(area.w) * CH / CW);
        if (vh > area.h) { vh = area.h; vw = static_cast<int32_t>(static_cast<int64_t>(area.h) * CW / CH); }
        view_ = {area.x + (area.w - vw) / 2, area.y + (area.h - vh) / 2, vw, vh};
        g.shadow(view_, 0, ui.px(14), 80, ui.px(4));
        if (canvas_) g.blit_scaled(view_, canvas_, CW, CH, CW);
        ui.hot(view_, Hit::WIN_BODY, WIN_PAINT);
        // pre-visualizacao de linha/retangulo/elipse durante o arrasto (recortada a tela)
        if (drawing_ && tool_ >= LINE && tool_ <= ELLIPSE) {
            Rect saved_clip = g.clip();
            g.set_clip(view_.intersect(saved_clip));
            auto sx = [&](float v) { return view_.x + v * view_.w / CW; };
            auto sy = [&](float v) { return view_.y + v * view_.h / CH; };
            Color c = Compositor::unpack(color_);
            float w = width_px() * view_.w / static_cast<float>(CW);
            if (tool_ == LINE) g.line(sx(sx_), sy(sy_), sx(lx_), sy(ly_), w, c);
            else if (tool_ == RECT) {
                g.line(sx(sx_), sy(sy_), sx(lx_), sy(sy_), w, c); g.line(sx(lx_), sy(sy_), sx(lx_), sy(ly_), w, c);
                g.line(sx(lx_), sy(ly_), sx(sx_), sy(ly_), w, c); g.line(sx(sx_), sy(ly_), sx(sx_), sy(sy_), w, c);
            } else {
                float cx = (sx(sx_) + sx(lx_)) * 0.5f, cy = (sy(sy_) + sy(ly_)) * 0.5f;
                float rxx = gfont::fabsf_(sx(lx_) - sx(sx_)) * 0.5f, ryy = gfont::fabsf_(sy(ly_) - sy(sy_)) * 0.5f;
                for (int i = 0; i < 48; ++i) {
                    float s0, c0, s1, c1;
                    gfont::sincos_deg(i * 7.5f, s0, c0); gfont::sincos_deg((i + 1) * 7.5f, s1, c1);
                    g.line(cx + c0 * rxx, cy + s0 * ryy, cx + c1 * rxx, cy + s1 * ryy, w, c);
                }
            }
            g.set_clip(saved_clip);
        }
        if (!canvas_) g.text_center(area, "Memória insuficiente para a tela de desenho", t.red, ui.font(Type::body));
    }

private:
    static constexpr int HIST = 4;
    static constexpr uint32_t PALETTE[16] = {
        0xFF101014u, 0xFF5A5A64u, 0xFFA0A0AAu, 0xFFFFFFFFu, 0xFFFF3B30u, 0xFFFF9500u, 0xFFFFCC00u, 0xFF34C759u,
        0xFF00C7BEu, 0xFF0A84FFu, 0xFF5856D6u, 0xFFAF52DEu, 0xFFFF2D55u, 0xFF8E5A2Cu, 0xFF1C3D5Au, 0xFFFFD1DCu};

    void ensure() {
        if (canvas_) return;
        size_t bytes = static_cast<size_t>(CW) * CH * 4;
        canvas_ = static_cast<uint32_t*>(kmalloc(bytes));
        if (canvas_) {
            for (int32_t i = 0; i < CW * CH; ++i) canvas_[i] = 0xFFFFFFFFu;
            hist_[0] = static_cast<uint32_t*>(kmalloc(bytes));
            if (hist_[0]) { memcpy(hist_[0], canvas_, bytes); hist_len_ = 1; hist_pos_ = 0; }
        }
    }
    void begin_stroke() {
        if (!canvas_) return;
        if (hist_len_ == 0 && hist_[0]) { memcpy(hist_[0], canvas_, static_cast<size_t>(CW) * CH * 4); hist_len_ = 1; hist_pos_ = 0; }
    }
    void commit_stroke() {
        if (!canvas_) return;
        size_t bytes = static_cast<size_t>(CW) * CH * 4;
        int next = hist_pos_ + 1;
        if (next >= HIST) {
            uint32_t* oldest = hist_[0];
            for (int i = 0; i + 1 < HIST; ++i) hist_[i] = hist_[i + 1];
            hist_[HIST - 1] = oldest;
            next = HIST - 1;
        }
        if (!hist_[next]) {
            if (kheap().capacity() - kheap().used() > bytes + (8u << 20)) hist_[next] = static_cast<uint32_t*>(kmalloc(bytes));
            if (!hist_[next]) {
                // memoria apertada: reaproveita o historico mais antigo
                if (hist_pos_ > 0 && hist_[0]) {
                    uint32_t* oldest = hist_[0];
                    for (int i = 0; i < hist_pos_; ++i) hist_[i] = hist_[i + 1];
                    hist_[hist_pos_] = oldest;
                    next = hist_pos_;
                } else return;
            }
        }
        memcpy(hist_[next], canvas_, bytes);
        hist_pos_ = next;
        hist_len_ = next + 1;
    }
    void undo() {
        if (!canvas_ || hist_pos_ <= 0 || !hist_[hist_pos_ - 1]) return;
        --hist_pos_;
        memcpy(canvas_, hist_[hist_pos_], static_cast<size_t>(CW) * CH * 4);
        if (env_.desk) env_.desk->request_redraw();
    }
    void redo() {
        if (!canvas_ || hist_pos_ + 1 >= hist_len_ || !hist_[hist_pos_ + 1]) return;
        ++hist_pos_;
        memcpy(canvas_, hist_[hist_pos_], static_cast<size_t>(CW) * CH * 4);
        if (env_.desk) env_.desk->request_redraw();
    }
    void clear() { begin_stroke(); if (canvas_) for (int32_t i = 0; i < CW * CH; ++i) canvas_[i] = 0xFFFFFFFFu; commit_stroke(); }
    float width_px() const { static constexpr float W[4] = {3, 7, 14, 28}; return W[size_ & 3] * (tool_ == MARKER ? 2.0f : 1.0f) * (tool_ == ERASER ? 1.6f : 1.0f); }

    // Carimbo circular AA ao longo do segmento (pincel, marcador, borracha, formas).
    void stamp_line(float x0, float y0, float x1, float y1) {
        if (!canvas_) return;
        float r = width_px() * 0.5f;
        uint32_t col = tool_ == ERASER ? 0xFFFFFFFFu : color_;
        uint32_t alpha = tool_ == MARKER ? 90 : 255;
        int32_t bx0 = kstd::max_i32(0, gfont::ifloor(kmin(x0, x1) - r - 1)), by0 = kstd::max_i32(0, gfont::ifloor(kmin(y0, y1) - r - 1));
        int32_t bx1 = kstd::min_i32(CW - 1, gfont::ifloor(kmax(x0, x1) + r + 1)), by1 = kstd::min_i32(CH - 1, gfont::ifloor(kmax(y0, y1) + r + 1));
        float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
        for (int32_t y = by0; y <= by1; ++y)
            for (int32_t x = bx0; x <= bx1; ++x) {
                float px = x + 0.5f - x0, py = y + 0.5f - y0;
                float tt = l2 > 0 ? (px * dx + py * dy) / l2 : 0;
                tt = tt < 0 ? 0 : (tt > 1 ? 1 : tt);
                float ex = px - dx * tt, ey = py - dy * tt;
                float cov = r + 0.5f - gfont::fsqrt(ex * ex + ey * ey);
                if (cov <= 0) continue;
                uint32_t a = static_cast<uint32_t>((cov >= 1 ? 1.0f : cov) * alpha);
                uint32_t& d = canvas_[y * CW + x];
                // marcador: so escurece ate a cor (nao acumula alem do alvo no mesmo traco)
                d = pix::blend(d, col, a);
            }
    }
    void ellipse(float x0, float y0, float x1, float y1) {
        float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f, rx = gfont::fabsf_(x1 - x0) * 0.5f, ry = gfont::fabsf_(y1 - y0) * 0.5f;
        for (int i = 0; i < 72; ++i) {
            float s0, c0, s1, c1;
            gfont::sincos_deg(i * 5.0f, s0, c0); gfont::sincos_deg((i + 1) * 5.0f, s1, c1);
            stamp_line(cx + c0 * rx, cy + s0 * ry, cx + c1 * rx, cy + s1 * ry);
        }
    }
    // Preenchimento por varredura de linhas (pilha explicita, sem recursao).
    void flood(int32_t x, int32_t y, uint32_t col) {
        if (!canvas_ || x < 0 || y < 0 || x >= CW || y >= CH) return;
        uint32_t target = canvas_[y * CW + x];
        if (target == col) return;
        struct Seed { int16_t x, y; };
        constexpr int MAXS = 16384;
        auto* st = static_cast<Seed*>(kmalloc(sizeof(Seed) * MAXS));
        if (!st) return;
        int n = 0;
        st[n++] = {static_cast<int16_t>(x), static_cast<int16_t>(y)};
        auto near = [&](uint32_t c) {
            int dr = static_cast<int>((c >> 16) & 255) - static_cast<int>((target >> 16) & 255);
            int dg = static_cast<int>((c >> 8) & 255) - static_cast<int>((target >> 8) & 255);
            int db = static_cast<int>(c & 255) - static_cast<int>(target & 255);
            return dr * dr + dg * dg + db * db < 48 * 48 && c != col;
        };
        while (n) {
            Seed s = st[--n];
            int32_t lx = s.x, rx = s.x, yy = s.y;
            if (!near(canvas_[yy * CW + lx])) continue;
            while (lx > 0 && near(canvas_[yy * CW + lx - 1])) --lx;
            while (rx < CW - 1 && near(canvas_[yy * CW + rx + 1])) ++rx;
            for (int32_t i = lx; i <= rx; ++i) canvas_[yy * CW + i] = col;
            for (int dy = -1; dy <= 1; dy += 2) {
                int32_t ny = yy + dy;
                if (ny < 0 || ny >= CH) continue;
                bool span = false;
                for (int32_t i = lx; i <= rx; ++i) {
                    bool m = near(canvas_[ny * CW + i]);
                    if (m && !span && n < MAXS) { st[n++] = {static_cast<int16_t>(i), static_cast<int16_t>(ny)}; span = true; }
                    else if (!m) span = false;
                }
            }
        }
        kfree(st);
    }
    void save(bool as_png = false) {
        if (!canvas_ || !env_.fs) return;
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Imagens");
        if (dir < 0) return;
        int disk_dir = fs.mkdirs(OmniFS::ROOT, "/disco/imagens");
        kbuf out;
        bool ok_enc = as_png ? img::encode_png(canvas_, CW, CH, out) : img::encode_bmp(canvas_, CW, CH, out);
        if (!ok_enc) { out.release(); return; }
        char name[64];
        for (uint32_t i = 1; i < 1000; ++i) {
            kstd::strcpy_safe(name, "desenho_", sizeof(name)); kstd::cat_u64(name, i, sizeof(name));
            kstd::strcat_safe(name, as_png ? ".png" : ".bmp", sizeof(name));
            if (fs.find_child(dir, name) < 0 && (disk_dir < 0 || fs.find_child(disk_dir, name) < 0)) break;
        }
        int n = fs.create_bin(dir, name, false, out.data, out.size);
        bool persisted = false;
        if (n >= 0) {
            if (disk_dir >= 0) {
                int dn = fs.create_bin(disk_dir, name, false, out.data, out.size);
                if (dn >= 0) persisted = persist_to_boot_volume(fs, env_.info, dn);
            } else {
                persisted = persist_bytes_to_boot_volume(env_.info, "imagens", name, out.data, out.size);
            }
        }
        out.release();
        if (env_.desk) {
            const char* msg = "Falha ao salvar";
            if (n >= 0) {
                if (persisted) msg = as_png ? "PNG salvo em Imagens e /disco/imagens" : "BMP salvo em Imagens e /disco/imagens";
                else msg = as_png ? "PNG salvo em /usuarios/admin/Imagens (em RAM)" : "BMP salvo em /usuarios/admin/Imagens (em RAM)";
            }
            env_.desk->notify("Desenho", msg, n >= 0 ? Tone::OK : Tone::ERR);
        }
    }
    static float kmin(float a, float b) { return a < b ? a : b; }
    static float kmax(float a, float b) { return a > b ? a : b; }

    uint32_t* canvas_ = nullptr;
    uint32_t* hist_[HIST] = {};
    int       hist_len_ = 0, hist_pos_ = 0;
    int32_t   tool_ = BRUSH, size_ = 1;
    uint32_t  color_ = 0xFF0A84FFu;
    bool      drawing_ = false;
    float     sx_ = 0, sy_ = 0, lx_ = 0, ly_ = 0;
    Rect      view_{0, 0, 1, 1};
};

