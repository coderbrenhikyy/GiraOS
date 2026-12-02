#pragma once
// Imagens — visualizador do GiraOS Elite 1.0: PNG/BMP/PPM/QOI, ajuste a
// janela ou 100%, zoom, navegacao pela pasta (setas) e fundo xadrez para
// transparencia.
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
        if (!img::decode(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), im, &err)) {
            kstd::strcpy_safe(error_, err ? err : "falha ao decodificar", sizeof(error_));
            image_.release();
            node_ = node;
            return true; // mostra o erro na janela
        }
        image_.release();
        image_ = im;
        node_ = node;
        error_[0] = 0;
        fit_ = true;
        zoom_ = 100;
        return true;
    }
    const img::Image& image() const { return image_; }
    int node() const { return node_; }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::RIGHT || (ev.key == Key::CHAR && ev.cp == ' ')) { step(+1); return true; }
        if (ev.key == Key::LEFT || ev.key == Key::BACKSPACE) { step(-1); return true; }
        if (ev.key == Key::CHAR) {
            if (ev.cp == '+' || ev.cp == '=') { zoom(+1); return true; }
            if (ev.cp == '-') { zoom(-1); return true; }
            if (ev.cp == '0' || (ev.cp | 0x20) == 'f') { fit_ = !fit_; zoom_ = 100; return true; }
        }
        return false;
    }
    void wheel(int32_t d) override { zoom(d > 0 ? 1 : -1); }
    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1) step(-1);
        else if (ctrl == 2) step(+1);
        else if (ctrl == 3) zoom(-1);
        else if (ctrl == 4) zoom(+1);
        else if (ctrl == 5) { fit_ = !fit_; zoom_ = 100; }
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(b, t.dark ? rgba(18, 18, 22) : rgba(236, 236, 240));
        Rect bar = {b.x, b.bottom() - ui.px(48), b.w, ui.px(48)};
        Rect view = {b.x, b.y, b.w, bar.y - b.y};
        if (image_.px) {
            int32_t w = image_.w, h = image_.h;
            int32_t dw = w, dh = h;
            if (fit_) {
                int32_t mw = view.w - ui.px(32), mh = view.h - ui.px(32);
                if (w > mw || h > mh) {
                    if (static_cast<int64_t>(w) * mh > static_cast<int64_t>(h) * mw) { dw = mw; dh = static_cast<int32_t>(static_cast<int64_t>(h) * mw / w); }
                    else { dh = mh; dw = static_cast<int32_t>(static_cast<int64_t>(w) * mh / h); }
                }
            } else { dw = w * zoom_ / 100; dh = h * zoom_ / 100; }
            Rect dst = {view.x + (view.w - dw) / 2, view.y + (view.h - dh) / 2, kstd::max_i32(1, dw), kstd::max_i32(1, dh)};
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
        } else {
            int32_t is = ui.px(72);
            g.icon(view.x + (view.w - is) / 2, view.y + view.h / 2 - is, is, gfont::ICON_IMAGE, t.text3);
            g.text_center({view.x, view.y + view.h / 2 + ui.px(10), view.w, ui.px(24)}, error_[0] ? error_ : "Abra uma imagem pelo app Arquivos (PNG, JPEG, BMP, PPM, QOI)", error_[0] ? t.red : t.text2, ui.font(Type::body));
        }
        // barra inferior
        g.fill_rect(bar, t.window_alt);
        g.hline(bar.x, bar.right(), bar.y, t.divider);
        int32_t bs = ui.px(32), by = bar.y + (bar.h - bs) / 2;
        int32_t cx = bar.x + bar.w / 2;
        ui.icon_button({cx - ui.px(110), by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_IMAGES, 1));
        ui.icon_button({cx - ui.px(70), by, bs, bs}, gfont::ICON_MINIMIZE, Hit::APP, app_ctrl(WIN_IMAGES, 3));
        ui.icon_button({cx - ui.px(16), by, bs, bs}, gfont::ICON_FULLSCREEN, Hit::APP, app_ctrl(WIN_IMAGES, 5), fit_);
        ui.icon_button({cx + ui.px(38), by, bs, bs}, gfont::ICON_PLUS, Hit::APP, app_ctrl(WIN_IMAGES, 4));
        ui.icon_button({cx + ui.px(78), by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_IMAGES, 2));
        if (node_ >= 0 && env_.fs->is_valid(node_)) {
            char info[128];
            kstd::strcpy_safe(info, env_.fs->node(node_).name, sizeof(info));
            g.text(bar.x + ui.px(14), bar.y + ui.px(8), info, t.text, ui.font(Type::body_med), cx - ui.px(140) - bar.x);
            info[0] = 0;
            if (image_.px) {
                kstd::cat_u64(info, static_cast<uint64_t>(image_.w), sizeof(info)); kstd::strcat_safe(info, "×", sizeof(info));
                kstd::cat_u64(info, static_cast<uint64_t>(image_.h), sizeof(info)); kstd::strcat_safe(info, " · ", sizeof(info));
                kstd::strcat_safe(info, image_.format, sizeof(info));
            }
            g.text(bar.x + ui.px(14), bar.y + ui.px(27), info, t.text3, ui.font(Type::caption), cx - ui.px(140) - bar.x);
            char z[16] = "";
            if (fit_) kstd::strcpy_safe(z, "Ajustar", sizeof(z)); else { kstd::cat_u64(z, static_cast<uint64_t>(zoom_), sizeof(z)); kstd::strcat_safe(z, "%", sizeof(z)); }
            g.text_right(bar.right() - ui.px(14), g.vcenter(bar, ui.font(Type::body)), z, t.text2, ui.font(Type::body));
        }
    }

private:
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
        int pos = -1;
        for (size_t i = 0; i < kids.size; ++i) if (kids[i] == node_) pos = static_cast<int>(i);
        for (size_t k = 1; k < kids.size; ++k) {
            int i = static_cast<int>((pos + static_cast<int>(kids.size) + d * static_cast<int>(k)) % static_cast<int>(kids.size));
            if (can_open(fs, kids[i])) { open_node(kids[i]); break; }
        }
        kids.release();
    }

    img::Image image_{};
    int     node_ = -1;
    bool    fit_ = true;
    int32_t zoom_ = 100;
    char    error_[96]{};
};
