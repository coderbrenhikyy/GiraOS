#pragma once
// Imagens — visualizador do GiraOS Elite 1.0: PNG/JPEG/GIF/BMP/PPM/QOI, ajuste a
// janela ou 100%, zoom, navegacao pela pasta (setas) e fundo xadrez para
// transparencia. GIF animado toca com o atraso de cada quadro e respeita a contagem
// de repeticoes do arquivo (como os navegadores); P ou o botao pausam/retomam.
#include "../app_base.hpp"
#include "../../kernel/image.hpp"

class ImagesApp final : public App {
public:
    bool can_open(OmniFS& fs, int node) const {
        if (!fs.is_valid(node) || fs.node(node).is_dir) return false;
        const OmniNode& n = fs.node(node);
        return img::is_image_name(n.name) && img::sniff(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes));
    }

    bool open_node(int node) override {
        OmniFS& fs = *env_.fs;
        if (!fs.is_valid(node)) return false;
        const OmniNode& n = fs.node(node);
        const char* err = nullptr;
        img::Image im;
        stop_gif();
        if (open_animation(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes))) {
            node_ = node;
            error_[0] = 0;
            fit_ = true;
            zoom_ = 100;
            pan_x_ = pan_y_ = 0;
            return true;
        }
        if (!img::decode(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), im, &err)) {
            kstd::strcpy_safe(error_, err ? err : "falha ao decodificar", sizeof(error_));
            image_.release();
            node_ = node;
            return true;
        }
        image_.release();
        image_ = im;
        node_ = node;
        error_[0] = 0;
        fit_ = true;
        zoom_ = 100;
        pan_x_ = pan_y_ = 0;
        return true;
    }
    const img::Image& image() const { return image_; }
    int node() const { return node_; }
    bool animated() const { return gif_ != nullptr; }
    bool playing() const { return gif_ && playing_; }
    int frame_index() const { return gif_ ? gif_->frame_index() : 0; }
    int frame_count() const { return gif_ ? gif_->frame_count() : 1; }
    bool info_open() const { return info_open_; }
    void toggle_play() {
        if (!gif_) return;
        if (!playing_ && finished_) { plays_ = 0; finished_ = false; }
        playing_ = !playing_;
        next_ms_ = 0;
    }

    void rotate_cw() {
        if (!image_.px || gif_) return;
        int32_t nw = image_.h, nh = image_.w;
        uint32_t* dst = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(nw) * static_cast<size_t>(nh) * 4));
        if (!dst) return;
        for (int32_t y = 0; y < image_.h; ++y)
            for (int32_t x = 0; x < image_.w; ++x)
                dst[static_cast<size_t>(x) * static_cast<size_t>(nw) + static_cast<size_t>(nw - 1 - y)] =
                    image_.px[static_cast<size_t>(y) * static_cast<size_t>(image_.w) + static_cast<size_t>(x)];
        kfree(image_.px);
        image_.px = dst;
        image_.w = nw;
        image_.h = nh;
        pan_x_ = pan_y_ = 0;
    }
    void flip_h() {
        if (!image_.px || gif_) return;
        for (int32_t y = 0; y < image_.h; ++y) {
            uint32_t* row = image_.px + static_cast<size_t>(y) * static_cast<size_t>(image_.w);
            for (int32_t x = 0; x < image_.w / 2; ++x) { uint32_t tmp = row[x]; row[x] = row[image_.w - 1 - x]; row[image_.w - 1 - x] = tmp; }
        }
    }
    void flip_v() {
        if (!image_.px || gif_) return;
        for (int32_t y = 0; y < image_.h / 2; ++y) {
            uint32_t* r0 = image_.px + static_cast<size_t>(y) * static_cast<size_t>(image_.w);
            uint32_t* r1 = image_.px + static_cast<size_t>(image_.h - 1 - y) * static_cast<size_t>(image_.w);
            for (int32_t x = 0; x < image_.w; ++x) { uint32_t tmp = r0[x]; r0[x] = r1[x]; r1[x] = tmp; }
        }
    }

    void tick(uint64_t now_ms) override {
        if (!gif_ || !playing_) return;
        if (!next_ms_) { next_ms_ = now_ms + static_cast<uint64_t>(gif_->delay_ms()); return; }
        if (now_ms < next_ms_) return;
        if (gif_->frame_index() + 1 >= gif_->frame_count()) {
            ++plays_;
            int loops = gif_->loops();
            if (loops < 0 ? plays_ >= 1 : (loops > 0 && plays_ > loops)) { playing_ = false; finished_ = true; next_ms_ = 0; frame_dirty_ = true; return; }
        }
        const char* err = nullptr;
        if (!gif_->next(&err)) { playing_ = false; return; }
        memcpy(image_.px, gif_->pixels(), static_cast<size_t>(image_.w) * static_cast<size_t>(image_.h) * 4);
        frame_dirty_ = true;
        uint64_t d = static_cast<uint64_t>(gif_->delay_ms());
        next_ms_ = now_ms - next_ms_ > 250 ? now_ms + d : next_ms_ + d;
    }
    bool animating() const override { return frame_dirty_; }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::RIGHT || (ev.key == Key::CHAR && ev.cp == ' ')) { step(+1); return true; }
        if (ev.key == Key::LEFT || ev.key == Key::BACKSPACE) { step(-1); return true; }
        if (ev.key == Key::CHAR) {
            uint32_t c = ev.cp | 0x20;
            if (c == 'p' && gif_) { toggle_play(); return true; }
            if (c == 'r') { rotate_cw(); return true; }
            if (c == 'h') { flip_h(); return true; }
            if (c == 'v') { flip_v(); return true; }
            if (c == 'i') { info_open_ = !info_open_; return true; }
            if (ev.cp == '+' || ev.cp == '=') { zoom(+1); return true; }
            if (ev.cp == '-') { zoom(-1); return true; }
            if (ev.cp == '0' || c == 'f') { fit_ = !fit_; zoom_ = 100; pan_x_ = pan_y_ = 0; return true; }
        }
        return false;
    }
    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override {
        if (down && view_r_.contains(mx, my) && !fit_) { pan_drag_ = true; drag_x_ = mx; drag_y_ = my; return; }
        if (pan_drag_ && (buttons & 1) && !up) {
            pan_x_ += mx - drag_x_;
            pan_y_ += my - drag_y_;
            drag_x_ = mx; drag_y_ = my;
            return;
        }
        if (up || !(buttons & 1)) pan_drag_ = false;
    }
    void wheel(int32_t d) override { zoom(d > 0 ? 1 : -1); }
    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1) step(-1);
        else if (ctrl == 2) step(+1);
        else if (ctrl == 3) zoom(-1);
        else if (ctrl == 4) zoom(+1);
        else if (ctrl == 5) { fit_ = !fit_; zoom_ = 100; pan_x_ = pan_y_ = 0; }
        else if (ctrl == 6) toggle_play();
        else if (ctrl == 7) rotate_cw();
        else if (ctrl == 8) info_open_ = !info_open_;
        else if (ctrl == 9 && env_.desk) env_.desk->open_app(WIN_EXPLORER);
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        frame_dirty_ = false;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(b, t.dark ? rgba(18, 18, 22) : rgba(236, 236, 240));
        Rect bar = {b.x, b.bottom() - ui.px(48), b.w, ui.px(48)};
        int32_t iw = (info_open_ && image_.px && b.w >= ui.px(520)) ? ui.px(220) : 0;
        Rect view = {b.x, b.y, b.w - iw, bar.y - b.y};
        view_r_ = view;
        if (image_.px) {
            int32_t w = image_.w, h = image_.h;
            int32_t dw = w, dh = h;
            if (fit_) {
                int32_t mw = view.w - ui.px(32), mh = view.h - ui.px(32);
                if (w > mw || h > mh) {
                    if (static_cast<int64_t>(w) * mh > static_cast<int64_t>(h) * mw) { dw = mw; dh = static_cast<int32_t>(static_cast<int64_t>(h) * mw / w); }
                    else { dh = mh; dw = static_cast<int32_t>(static_cast<int64_t>(w) * mh / h); }
                }
                pan_x_ = pan_y_ = 0;
            } else { dw = w * zoom_ / 100; dh = h * zoom_ / 100; }
            Rect dst = {view.x + (view.w - dw) / 2 + pan_x_, view.y + (view.h - dh) / 2 + pan_y_, kstd::max_i32(1, dw), kstd::max_i32(1, dh)};
            Rect saved = g.clip();
            g.set_clip(view.intersect(saved));
            if (image_.has_alpha) {
                int32_t cs = ui.px(10);
                Rect v = dst.intersect(view);
                for (int32_t y = v.y; y < v.bottom(); y += cs)
                    for (int32_t x = v.x; x < v.right(); x += cs)
                        g.fill_rect(x, y, kstd::min_i32(cs, v.right() - x), kstd::min_i32(cs, v.bottom() - y), (((x - v.x) / cs + (y - v.y) / cs) & 1) ? rgba(200, 200, 204) : rgba(240, 240, 244));
            }
            g.shadow(dst, 0, ui.px(16), 80, ui.px(4));
            g.blit_scaled(dst, image_.px, w, h, w, image_.has_alpha);
            g.set_clip(saved);
            if (iw) render_info_drawer(ui, {view.right(), b.y, iw, view.h});
        } else {
            int32_t is = ui.px(56);
            int32_t cy = view.y + view.h / 2;
            g.icon(view.x + (view.w - is) / 2, cy - ui.px(76), is, gfont::ICON_IMAGE, t.text3);
            g.text_center({view.x + ui.px(24), cy - ui.px(10), view.w - ui.px(48), ui.px(26)},
                          error_[0] ? "Não foi possível abrir a imagem" : "Nenhuma imagem aberta",
                          error_[0] ? t.red : t.text, ui.font(Type::subtitle));
            g.text_center({view.x + ui.px(24), cy + ui.px(18), view.w - ui.px(48), ui.px(22)},
                          error_[0] ? error_ : "Escolha um arquivo PNG, JPEG, GIF, BMP, PPM ou QOI.",
                          t.text2, ui.font(Type::body));
            int32_t bw = ui.px(164), bh = ui.px(34);
            ui.button({view.x + (view.w - bw) / 2, cy + ui.px(50), bw, bh}, "Abrir Arquivos", Hit::APP, app_ctrl(WIN_IMAGES, 9), Ui::Btn::PRIMARY, gfont::ICON_FOLDER);
        }
        // barra inferior
        g.fill_rect(bar, t.window_alt);
        g.hline(bar.x, bar.right(), bar.y, t.divider);
        int32_t bs = ui.px(32), by = bar.y + (bar.h - bs) / 2;
        int32_t cx = bar.x + bar.w / 2;
        ui.icon_button({cx - ui.px(146), by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_IMAGES, 1));
        ui.icon_button({cx - ui.px(106), by, bs, bs}, gfont::ICON_MINIMIZE, Hit::APP, app_ctrl(WIN_IMAGES, 3));
        ui.icon_button({cx - ui.px(66), by, bs, bs}, gfont::ICON_FULLSCREEN, Hit::APP, app_ctrl(WIN_IMAGES, 5), fit_);
        ui.icon_button({cx - ui.px(26), by, bs, bs}, gfont::ICON_PLUS, Hit::APP, app_ctrl(WIN_IMAGES, 4));
        ui.icon_button({cx + ui.px(14), by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_IMAGES, 2));
        ui.icon_button({cx + ui.px(56), by, bs, bs}, gfont::ICON_REFRESH, Hit::APP, app_ctrl(WIN_IMAGES, 7));
        ui.icon_button({cx + ui.px(94), by, bs, bs}, gfont::ICON_INFO, Hit::APP, app_ctrl(WIN_IMAGES, 8), info_open_);
        if (gif_) ui.icon_button({cx + ui.px(134), by, bs, bs}, playing_ ? gfont::ICON_PAUSE : gfont::ICON_PLAY, Hit::APP, app_ctrl(WIN_IMAGES, 6), playing_);
        if (node_ >= 0 && env_.fs->is_valid(node_)) {
            char info[128];
            kstd::strcpy_safe(info, env_.fs->node(node_).name, sizeof(info));
            g.text(bar.x + ui.px(14), bar.y + ui.px(8), info, t.text, ui.font(Type::body_med), cx - ui.px(160) - bar.x);
            info[0] = 0;
            if (image_.px) {
                kstd::cat_u64(info, static_cast<uint64_t>(image_.w), sizeof(info)); kstd::strcat_safe(info, "×", sizeof(info));
                kstd::cat_u64(info, static_cast<uint64_t>(image_.h), sizeof(info)); kstd::strcat_safe(info, " · ", sizeof(info));
                kstd::strcat_safe(info, image_.format, sizeof(info));
                if (gif_) {
                    kstd::strcat_safe(info, " · quadro ", sizeof(info));
                    kstd::cat_u64(info, static_cast<uint64_t>(gif_->frame_index() + 1), sizeof(info)); kstd::strcat_safe(info, "/", sizeof(info));
                    kstd::cat_u64(info, static_cast<uint64_t>(gif_->frame_count()), sizeof(info));
                }
            }
            g.text(bar.x + ui.px(14), bar.y + ui.px(27), info, t.text3, ui.font(Type::caption), cx - ui.px(160) - bar.x);
            char z[16] = "";
            if (fit_) kstd::strcpy_safe(z, "Ajustar", sizeof(z)); else { kstd::cat_u64(z, static_cast<uint64_t>(zoom_), sizeof(z)); kstd::strcat_safe(z, "%", sizeof(z)); }
            g.text_right(bar.right() - ui.px(14), g.vcenter(bar, ui.font(Type::body)), z, t.text2, ui.font(Type::body));
        }
    }

private:
    void render_info_drawer(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(r, t.window_alt);
        g.vline(r.x, r.y, r.bottom(), t.divider);
        int32_t x = r.x + ui.px(12), w = r.w - ui.px(24), y = r.y + ui.px(14);
        g.text(x, y, "Informações", t.text, ui.font(Type::body_bold));
        y += ui.px(26);
        auto row = [&](const char* k, const char* v) {
            g.text(x, y, k, t.text3, ui.font(Type::caption));
            g.text_right(x + w, y, v, t.text, ui.font(Type::caption));
            y += ui.px(20);
        };
        char tmp[48];
        tmp[0] = 0; kstd::cat_u64(tmp, static_cast<uint64_t>(image_.w), sizeof(tmp)); kstd::strcat_safe(tmp, " × ", sizeof(tmp)); kstd::cat_u64(tmp, static_cast<uint64_t>(image_.h), sizeof(tmp));
        row("Dimensões", tmp);
        row("Formato", image_.format);
        row("Canal alfa", image_.has_alpha ? "Sim (RGBA)" : "Opaco (RGB)");
        if (node_ >= 0 && env_.fs->is_valid(node_)) {
            tmp[0] = 0; kstd::cat_u64(tmp, (env_.fs->node(node_).size_bytes + 1023) / 1024, sizeof(tmp)); kstd::strcat_safe(tmp, " KiB", sizeof(tmp));
            row("Tamanho", tmp);
        }
        y += ui.px(8);
        g.text(x, y, "Histograma RGB", t.text2, ui.font(Type::caption));
        y += ui.px(18);
        uint32_t hr[32]{}, hg[32]{}, hb[32]{};
        size_t total = static_cast<size_t>(image_.w) * static_cast<size_t>(image_.h);
        size_t step_px = total > 40000 ? total / 40000 : 1;
        for (size_t i = 0; i < total; i += step_px) {
            uint32_t p = image_.px[i];
            ++hr[((p >> 16) & 255) >> 3];
            ++hg[((p >> 8) & 255) >> 3];
            ++hb[(p & 255) >> 3];
        }
        uint32_t mxv = 1;
        for (int i = 0; i < 32; ++i) { if (hr[i] > mxv) mxv = hr[i]; if (hg[i] > mxv) mxv = hg[i]; if (hb[i] > mxv) mxv = hb[i]; }
        Rect box = {x, y, w, ui.px(74)};
        g.fill_round(box, ui.px(6), t.dark ? rgba(14, 14, 18) : rgba(226, 226, 232));
        int32_t bw = kstd::max_i32(2, (box.w - ui.px(8)) / 32);
        for (int i = 0; i < 32; ++i) {
            int32_t bx = box.x + ui.px(4) + i * bw;
            int32_t rh = static_cast<int32_t>(static_cast<uint64_t>(hr[i]) * static_cast<uint64_t>(box.h - ui.px(8)) / mxv);
            int32_t gh = static_cast<int32_t>(static_cast<uint64_t>(hg[i]) * static_cast<uint64_t>(box.h - ui.px(8)) / mxv);
            int32_t bh = static_cast<int32_t>(static_cast<uint64_t>(hb[i]) * static_cast<uint64_t>(box.h - ui.px(8)) / mxv);
            if (rh) g.fill_rect(bx, box.bottom() - ui.px(4) - rh, bw, rh, rgba(240, 80, 80, 120));
            if (gh) g.fill_rect(bx, box.bottom() - ui.px(4) - gh, bw, gh, rgba(80, 220, 110, 120));
            if (bh) g.fill_rect(bx, box.bottom() - ui.px(4) - bh, bw, bh, rgba(90, 150, 255, 120));
        }
        y = box.bottom() + ui.px(12);
        g.text(x, y, "R girar · H/V espelhar", t.text3, ui.font(Type::caption));
        g.text(x, y + ui.px(16), "Arraste p/ mover no zoom", t.text3, ui.font(Type::caption));
    }

    void zoom(int d) {
        if (fit_) { fit_ = false; zoom_ = 100; }
        static constexpr int32_t Z[] = {10, 25, 50, 75, 100, 150, 200, 300, 400, 800};
        int i = 4;
        for (int k = 0; k < 10; ++k) if (Z[k] == zoom_) i = k;
        i = kstd::clamp_i32(i + d, 0, 9);
        zoom_ = Z[i];
    }
    void step(int d) {
        OmniFS& fs = *env_.fs;
        if (!fs.is_valid(node_)) return;
        kvec<int> kids;
        fs.children_of(fs.node(node_).parent_idx, kids);
        int n = static_cast<int>(kids.size);
        if (n <= 1) { kids.release(); return; }
        int pos = -1;
        for (int i = 0; i < n; ++i) if (kids[static_cast<size_t>(i)] == node_) { pos = i; break; }
        if (pos < 0) pos = 0;
        for (int k = 1; k < n; ++k) {
            int i = ((pos + d * k) % n + n) % n;
            if (can_open(fs, kids[static_cast<size_t>(i)])) { open_node(kids[static_cast<size_t>(i)]); break; }
        }
        kids.release();
    }

    bool open_animation(const uint8_t* d, size_t n) {
        if (!img::is_gif(d, n)) return false;
        void* m = kmalloc(sizeof(img::GifPlayer));
        if (!m) return false;
        gif_ = new (m) img::GifPlayer();
        img::Image im;
        if (!gif_->open(d, n, nullptr, true) || gif_->frame_count() < 2 || !img::alloc(im, gif_->width(), gif_->height(), nullptr)) { stop_gif(); return false; }
        memcpy(im.px, gif_->pixels(), static_cast<size_t>(im.w) * static_cast<size_t>(im.h) * 4);
        im.format = "GIF animado";
        im.has_alpha = gif_->transparent();
        image_.release();
        image_ = im;
        playing_ = true;
        finished_ = false;
        plays_ = 0;
        next_ms_ = 0;
        return true;
    }
    void stop_gif() {
        if (!gif_) return;
        gif_->release();
        kfree(gif_);
        gif_ = nullptr;
        playing_ = false;
    }

    img::Image image_{};
    img::GifPlayer* gif_ = nullptr;
    uint64_t next_ms_ = 0;
    int     plays_ = 0;
    bool    playing_ = false, finished_ = false, frame_dirty_ = false;
    int     node_ = -1;
    bool    fit_ = true, info_open_ = false, pan_drag_ = false;
    int32_t zoom_ = 100, pan_x_ = 0, pan_y_ = 0, drag_x_ = 0, drag_y_ = 0;
    Rect    view_r_{0, 0, 0, 0};
    char    error_[96]{};
};

