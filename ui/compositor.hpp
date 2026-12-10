#pragma once
#include "../include/boot_info.hpp"
#include "../kernel/mm.hpp"
#include "../arch/intel_hd5500.hpp"  // [GPU-HD5500] driver nativo (present/cursor por hardware)
#include "theme.hpp"
#include "pixel_ops.hpp"
#include "display_fx.hpp"

// Compositor 2D do GiraOS Elite 1.0 ("GiraGlass")
//  * backbuffer em formato interno fixo 0xFFRRGGBB; present() converte para
//    RGBX/BGRX e copia so o trecho alterado de cada linha (shadow da VRAM);
//  * primitivas com anti-aliasing por campo de distancia: retangulos com
//    cantos arredondados (raios por canto), contornos, circulos, linhas,
//    poligonos; sombras suaves analiticas;
//  * materiais: Acrylic (desfoque real do que esta atras, subamostrado 4x) e
//    Mica (papel de parede pre-desfocado, custo de uma mistura por pixel);
//  * texto vetorial GiraSans/GiraMono (gfont.hpp) e icones vetoriais;
//  * papeis de parede procedurais com dithering; cursor AA pre-renderizado.

struct Rect {
    int32_t x, y, w, h;
    bool contains(int32_t px, int32_t py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    bool empty() const { return w <= 0 || h <= 0; }
    int32_t right() const { return x + w; }
    int32_t bottom() const { return y + h; }
    int32_t cx() const { return x + w / 2; }
    int32_t cy() const { return y + h / 2; }
    Rect inset(int32_t d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
    Rect inset(int32_t dx, int32_t dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
    Rect offset(int32_t dx, int32_t dy) const { return {x + dx, y + dy, w, h}; }
    Rect intersect(const Rect& o) const {
        int32_t x0 = kstd::max_i32(x, o.x), y0 = kstd::max_i32(y, o.y);
        int32_t x1 = kstd::min_i32(right(), o.right()), y1 = kstd::min_i32(bottom(), o.bottom());
        return {x0, y0, kstd::max_i32(0, x1 - x0), kstd::max_i32(0, y1 - y0)};
    }
    Rect unite(const Rect& o) const {
        if (empty()) return o;
        if (o.empty()) return *this;
        int32_t x0 = kstd::min_i32(x, o.x), y0 = kstd::min_i32(y, o.y);
        return {x0, y0, kstd::max_i32(right(), o.right()) - x0, kstd::max_i32(bottom(), o.bottom()) - y0};
    }
};

namespace corner {
constexpr uint8_t TL = 1, TR = 2, BR = 4, BL = 8, ALL = 15, TOP = TL | TR, BOTTOM = BL | BR, LEFT = TL | BL, RIGHT = TR | BR;
}

enum class CursorKind : uint8_t { ARROW = 0, HAND, IBEAM, MOVE, RESIZE, COUNT };

class Compositor {
public:
    static constexpr int32_t CUR_MAX = 64;
    static constexpr int32_t CUR_W = CUR_MAX, CUR_H = CUR_MAX;

    void init(const FramebufferInfo& fb, MemoryManager& mm) {
        fb_ = fb;
        if (fb_.width == 0 || fb_.height == 0) { fb_.width = 1280; fb_.height = 720; fb_.base_addr = 0; }
        if (fb_.pixels_per_scanline < fb_.width) fb_.pixels_per_scanline = fb_.width;
        phys_ = fb_;
        mm_ = &mm;
        rot_ = 0;
        scale_ = (fb_.width >= 2560 && fb_.height >= 1440) ? 2 : 1;
        size_t px = static_cast<size_t>(fb_.width) * fb_.height;
        back_ = static_cast<uint32_t*>(mm.alloc(px * 4, 64, true));
        if (back_) {
            shadow_ = static_cast<uint32_t*>(mm.alloc(px * 4, 64, false));
            wall_   = static_cast<uint32_t*>(mm.alloc(px * 4, 64, false));
            mica_   = static_cast<uint32_t*>(mm.alloc(px * 4, 64, false));
            if (shadow_) memset(shadow_, 0xFE, px * 4); // forca a 1a copia completa
            target_ = back_;
            stride_ = fb_.width;
        } else {
            // Sem RAM para double buffering: desenha direto na VRAM.
            target_ = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(fb_.base_addr));
            stride_ = fb_.pixels_per_scanline;
        }
        // Rascunho do Acrylic (1/4 da resolucao, 2 planos) e da fonte.
        sw_ = static_cast<int32_t>(fb_.width / 4 + 16);
        sh_ = static_cast<int32_t>(fb_.height / 4 + 16);
        small_a_ = static_cast<uint32_t*>(mm.alloc(static_cast<size_t>(sw_) * sh_ * 4, 64, false));
        small_b_ = static_cast<uint32_t*>(mm.alloc(static_cast<size_t>(sw_) * sh_ * 4, 64, false));
        size_t font_bytes = px >= 3840u * 2000u ? (12u << 20) : (6u << 20);
        if (auto* fa = static_cast<uint8_t*>(mm.alloc(font_bytes, 64, false))) gfont::engine().init(fa, font_bytes);
        reset_clip();
        build_cursors();
    }

    uint32_t width() const  { return fb_.width; }
    uint32_t height() const { return fb_.height; }
    int32_t  scale() const  { return scale_; }
    bool     ok() const     { return target_ != nullptr; }
    bool     double_buffered() const { return back_ != nullptr; }
    bool     has_shadow() const { return shadow_ != nullptr; }
    uint32_t last_present_rows() const { return present_rows_; }
    const FramebufferInfo& fb() const { return fb_; }

    // ---------- rotacao da tela (v1.3) ----------
    // Desenho sempre em coordenadas logicas (width() x height(), ja giradas);
    // present() leva cada pixel logico (x, y) ao fisico:
    //   90:  (Lf - 1 - y, x)   180: (Lf - 1 - x, Af - 1 - y)   270: (y, Af - 1 - x)
    // (Lf x Af = framebuffer fisico). Exige backbuffer + shadow; com GOP.Blt
    // usa um quadro extra no formato fisico. A entrada (mouse/toque) e girada
    // em Desktop::handle_mouse.
    int  rotation() const { return rot_; }
    bool can_rotate() const { return back_ && shadow_; }
    uint32_t phys_width() const { return phys_.width; }
    uint32_t phys_height() const { return phys_.height; }
    bool set_rotation(int r) {
        r &= 3;
        if (r == rot_) return true;
        if (!can_rotate()) return false;
        // [GPU-HD5500] O cursor de hardware usa coordenadas fisicas: com a
        // tela girada ele ficaria no lugar errado. Volta ao cursor de
        // software (desenhado no backbuffer e girado junto) enquanto girado.
        // O buffer do cursor e MANTIDO (disable nao o perde); ao voltar a
        // rotacao 0 o cursor HW e reabilitado com o mesmo buffer (G-04).
        if (hw_cursor_active()) disable_hw_cursor();
        if (r && fb_.base_addr == 0 && !physbuf_) {
            physbuf_ = static_cast<uint32_t*>(mm_->alloc(static_cast<size_t>(phys_.width) * phys_.height * 4, 64, false));
            if (!physbuf_) return false;
        }
        rot_ = r;
        fb_.width = (r & 1) ? phys_.height : phys_.width;
        fb_.height = (r & 1) ? phys_.width : phys_.height;
        fb_.pixels_per_scanline = fb_.width;
        stride_ = fb_.width;
        target_ = back_;
        sw_ = static_cast<int32_t>(fb_.width / 4 + 16);      // mesmo produto: os rascunhos servem
        sh_ = static_cast<int32_t>(fb_.height / 4 + 16);
        mica_ready_ = false;
        cur_saved_ = false;
        reset_clip();
        invalidate_shadow();
        if (r == 0 && gpu_attached_ && cursor_buf_ != nullptr) enable_hw_cursor(); // reabilita sem realocar
        return true;
    }
    uint32_t* backbuffer() { return back_; }

    // ---------- recorte ----------
    void set_clip(Rect r) { clip_ = r.intersect(screen()); }
    void reset_clip() { clip_ = screen(); }
    Rect clip() const { return clip_; }
    Rect screen() const { return {0, 0, static_cast<int32_t>(fb_.width), static_cast<int32_t>(fb_.height)}; }

    // ---------- cor ----------
    static uint32_t pack(Color c) { return 0xFF000000u | (static_cast<uint32_t>(c.r) << 16) | (static_cast<uint32_t>(c.g) << 8) | c.b; }
    static Color unpack(uint32_t px) { return {static_cast<uint8_t>(px >> 16), static_cast<uint8_t>(px >> 8), static_cast<uint8_t>(px), 255}; }

    // ---------- retangulos ----------
    void fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, Color c) {
        if (!target_ || w <= 0 || h <= 0 || c.a == 0) return;
        Rect r = Rect{x, y, w, h}.intersect(clip_);
        if (r.empty()) return;
        uint32_t px = pack(c);
        // [GPU-HD5500] Sem backbuffer o alvo E a VRAM: o preenchimento opaco
        // vai pelo driver (blt_fill — loop da CPU no framebuffer, NAO o motor
        // BLT; ver intel_hd5500.hpp). Com backbuffer, o fill fica na RAM e so
        // o present() leva a tela — blt_fill aqui escreveria no lugar errado.
        // G-08: exige o driver pronto — se ele for desligado depois do attach,
        // o fill volta ao caminho de CPU.
        if (c.a == 255 && !back_ && gpu_attached_ && gpu_ && gpu_->ready()) {
            gpu_->blt_fill(static_cast<uint32_t>(r.x), static_cast<uint32_t>(r.y),
                           static_cast<uint32_t>(r.w), static_cast<uint32_t>(r.h), px);
            return;
        }
        for (int32_t py = r.y; py < r.bottom(); ++py) {
            uint32_t* row = target_ + static_cast<size_t>(py) * stride_ + r.x;
            if (c.a == 255) pix::fill(row, px, static_cast<size_t>(r.w));
            else pix::blend_span(row, px, c.a, static_cast<size_t>(r.w));
        }
    }
    void fill_rect(Rect r, Color c) { fill_rect(r.x, r.y, r.w, r.h, c); }
    void hline(int32_t x0, int32_t x1, int32_t y, Color c) { if (x1 > x0) fill_rect(x0, y, x1 - x0, 1, c); }
    void vline(int32_t x, int32_t y0, int32_t y1, Color c) { if (y1 > y0) fill_rect(x, y0, 1, y1 - y0, c); }

    void vgradient(Rect r, Color top, Color bottom) {
        if (!target_ || r.w <= 0 || r.h <= 0) return;
        Rect vis = r.intersect(clip_);
        if (vis.empty()) return;
        int32_t denom = kstd::max_i32(1, r.h - 1);
        for (int32_t py = vis.y; py < vis.bottom(); ++py) {
            uint32_t t = static_cast<uint32_t>(((py - r.y) * 255) / denom);
            Color c = mix(top, bottom, t);
            if (c.a == 0) continue;
            uint32_t* row = target_ + static_cast<size_t>(py) * stride_ + vis.x;
            uint32_t px = pack(c);
            if (c.a == 255) pix::fill(row, px, static_cast<size_t>(vis.w));
            else pix::blend_span(row, px, c.a, static_cast<size_t>(vis.w));
        }
    }
    void hgradient(Rect r, Color left, Color right) {
        if (!target_ || r.w <= 0 || r.h <= 0 || (left.a == 0 && right.a == 0)) return;
        Rect vis = r.intersect(clip_);
        if (vis.empty()) return;
        int32_t denom = kstd::max_i32(1, r.w - 1);
        if (left.a == 255 && right.a == 255) {
            uint32_t strip[256];
            for (int32_t ox = vis.x; ox < vis.right(); ox += 256) {
                int32_t cw = kstd::min_i32(256, vis.right() - ox);
                for (int32_t k = 0; k < cw; ++k) {
                    uint32_t t = static_cast<uint32_t>(((ox + k - r.x) * 255) / denom);
                    strip[k] = pack(mix(left, right, t));
                }
                for (int32_t py = vis.y; py < vis.bottom(); ++py)
                    memcpy(target_ + static_cast<size_t>(py) * stride_ + ox, strip, static_cast<size_t>(cw) * 4);
            }
            return;
        }
        Color cols[256];
        for (int32_t ox = vis.x; ox < vis.right(); ox += 256) {
            int32_t cw = kstd::min_i32(256, vis.right() - ox);
            for (int32_t k = 0; k < cw; ++k) {
                uint32_t t = static_cast<uint32_t>(((ox + k - r.x) * 255) / denom);
                cols[k] = mix(left, right, t);
            }
            for (int32_t py = vis.y; py < vis.bottom(); ++py) {
                uint32_t* row = target_ + static_cast<size_t>(py) * stride_ + ox;
                for (int32_t k = 0; k < cw; ++k) {
                    if (cols[k].a == 255) row[k] = pack(cols[k]);
                    else if (cols[k].a) row[k] = pix::blend(row[k], pack(cols[k]), cols[k].a);
                }
            }
        }
    }

    // Retangulo arredondado com anti-aliasing (raio por canto via mascara).
    void fill_round(Rect r, int32_t radius, Color c, uint8_t corners = corner::ALL) {
        round_impl(r, radius, corners, c, c, false, 0);
    }
    void fill_round_vgradient(Rect r, int32_t radius, Color top, Color bottom, uint8_t corners = corner::ALL) {
        round_impl(r, radius, corners, top, bottom, true, 0);
    }
    // Contorno com espessura (dentro do retangulo).
    void stroke_round(Rect r, int32_t radius, Color c, float width = 1.0f, uint8_t corners = corner::ALL) {
        round_impl(r, radius, corners, c, c, false, width);
    }
    void panel(Rect r, int32_t radius, Color fill, Color border) {
        fill_round(r, radius, fill);
        stroke_round(r, radius, border);
    }

    // Sombra suave ao redor de r (desenhada so fora de r: a janela cobre o resto).
    void shadow(Rect r, int32_t radius, int32_t blur = 0, uint8_t alpha = 0, int32_t dy = 0) {
        if (blur <= 0) blur = 14 * scale_;
        if (alpha == 0) alpha = 90;
        if (!target_) return;
        Rect s = {r.x - blur, r.y - blur + dy, r.w + 2 * blur, r.h + 2 * blur};
        Rect vis = s.intersect(clip_);
        if (vis.empty()) return;
        int32_t rad_i = kstd::min_i32(radius, kstd::min_i32(r.w, r.h) / 2);
        float hw = r.w * 0.5f, hh = r.h * 0.5f;
        float cxf = r.x + hw, cyf = r.y + hh + static_cast<float>(dy);
        float rad = static_cast<float>(rad_i);
        float blur_f = static_cast<float>(blur);
        float inv_blur = 1.0f / blur_f;
        int32_t mid_x0 = kstd::max_i32(vis.x, r.x + rad_i);
        int32_t mid_x1 = kstd::min_i32(vis.right(), r.right() - rad_i);
        auto eval_a = [&](float d) -> uint32_t {
            if (d >= blur_f) return 0;
            float t = d <= 0.0f ? 0.0f : d * inv_blur;
            float f = 1.0f - t;
            f = f * f * (d <= 0.0f ? 1.0f : (1.0f - 0.3f * t));
            return static_cast<uint32_t>(f * alpha);
        };
        for (int32_t y = vis.y; y < vis.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            bool row_inside = y >= r.y + radius && y < r.bottom() - radius;
            float dyf = y + 0.5f - cyf;
            float ay = gfont::fabsf_(dyf);
            bool flat_v = (ay <= hh - rad);
            if (!row_inside && mid_x1 > mid_x0 && !flat_v) {
                // Topo ou base da sombra: o miolo horizontal tem distancia constante -> blend_span vetorial.
                for (int32_t x = vis.x; x < mid_x0; ++x) {
                    uint32_t a = eval_a(rr_sdf(x + 0.5f - cxf, dyf, hw, hh, rad));
                    if (a) row[x] = pix::blend(row[x], 0xFF000000u, a);
                }
                uint32_t ma = eval_a(ay - hh);
                if (ma) pix::blend_span(row + mid_x0, 0xFF000000u, ma, static_cast<size_t>(mid_x1 - mid_x0));
                for (int32_t x = mid_x1; x < vis.right(); ++x) {
                    uint32_t a = eval_a(rr_sdf(x + 0.5f - cxf, dyf, hw, hh, rad));
                    if (a) row[x] = pix::blend(row[x], 0xFF000000u, a);
                }
                continue;
            }
            for (int32_t x = vis.x; x < vis.right(); ++x) {
                if (row_inside && x >= r.x && x < r.right()) { x = r.right() - 1; continue; } // miolo coberto pela janela
                float d = flat_v ? (gfont::fabsf_(x + 0.5f - cxf) - hw) : rr_sdf(x + 0.5f - cxf, dyf, hw, hh, rad);
                uint32_t a = eval_a(d);
                if (a) row[x] = pix::blend(row[x], 0xFF000000u, a);
            }
        }
    }

    // ---------- circulos, linhas, poligonos ----------
    void fill_circle(float cx, float cy, float r, Color c) {
        if (!target_ || r <= 0) return;
        Rect b = Rect{gfont::ifloor(cx - r - 1), gfont::ifloor(cy - r - 1), gfont::iround(2 * r + 3), gfont::iround(2 * r + 3)}.intersect(clip_);
        uint32_t px = pack(c);
        for (int32_t y = b.y; y < b.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            float dy = y + 0.5f - cy;
            for (int32_t x = b.x; x < b.right(); ++x) {
                float dx = x + 0.5f - cx;
                float cov = r + 0.5f - gfont::fsqrt(dx * dx + dy * dy);
                if (cov <= 0) continue;
                uint32_t a = cov >= 1 ? c.a : static_cast<uint32_t>(cov * c.a);
                row[x] = a >= 255 ? px : pix::blend(row[x], px, a);
            }
        }
    }
    void stroke_circle(float cx, float cy, float r, float w, Color c) {
        if (!target_ || r <= 0) return;
        float ro = r + w * 0.5f;
        Rect b = Rect{gfont::ifloor(cx - ro - 1), gfont::ifloor(cy - ro - 1), gfont::iround(2 * ro + 3), gfont::iround(2 * ro + 3)}.intersect(clip_);
        uint32_t px = pack(c);
        for (int32_t y = b.y; y < b.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            float dy = y + 0.5f - cy;
            for (int32_t x = b.x; x < b.right(); ++x) {
                float dx = x + 0.5f - cx;
                float d = gfont::fabsf_(gfont::fsqrt(dx * dx + dy * dy) - r);
                float cov = w * 0.5f + 0.5f - d;
                if (cov <= 0) continue;
                uint32_t a = cov >= 1 ? c.a : static_cast<uint32_t>(cov * c.a);
                row[x] = a >= 255 ? px : pix::blend(row[x], px, a);
            }
        }
    }
    // Arco (graus, sentido horario a partir das 12h) — anel de progresso.
    void arc(float cx, float cy, float r, float w, float start_deg, float sweep_deg, Color c) {
        if (!target_ || r <= 0 || sweep_deg <= 0) return;
        float ro = r + w;
        Rect b = Rect{gfont::ifloor(cx - ro - 1), gfont::ifloor(cy - ro - 1), gfont::iround(2 * ro + 3), gfont::iround(2 * ro + 3)}.intersect(clip_);
        uint32_t px = pack(c);
        float s0 = start_deg, s1 = start_deg + sweep_deg;
        for (int32_t y = b.y; y < b.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            float dy = y + 0.5f - cy;
            for (int32_t x = b.x; x < b.right(); ++x) {
                float dx = x + 0.5f - cx;
                float d = gfont::fabsf_(gfont::fsqrt(dx * dx + dy * dy) - r);
                float cov = w * 0.5f + 0.5f - d;
                if (cov <= 0) continue;
                float ang = atan2_deg(dx, -dy); // 0 = 12h, horario
                if (ang < 0) ang += 360;
                if (!(ang >= s0 && ang <= s1) && !(ang + 360 >= s0 && ang + 360 <= s1)) continue;
                uint32_t a = cov >= 1 ? c.a : static_cast<uint32_t>(cov * c.a);
                row[x] = a >= 255 ? px : pix::blend(row[x], px, a);
            }
        }
    }
    void line(float x0, float y0, float x1, float y1, float w, Color c) {
        if (!target_) return;
        float hw = w * 0.5f;
        Rect b = Rect{gfont::ifloor(kmin(x0, x1) - hw - 1), gfont::ifloor(kmin(y0, y1) - hw - 1),
                      gfont::iround(gfont::fabsf_(x1 - x0) + w + 3), gfont::iround(gfont::fabsf_(y1 - y0) + w + 3)}.intersect(clip_);
        float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
        float inv = l2 > 1e-6f ? 1.0f / l2 : 0;
        uint32_t px = pack(c);
        for (int32_t y = b.y; y < b.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            for (int32_t x = b.x; x < b.right(); ++x) {
                float pxf = x + 0.5f - x0, pyf = y + 0.5f - y0;
                float t = (pxf * dx + pyf * dy) * inv;
                t = t < 0 ? 0 : (t > 1 ? 1 : t);
                float ex = pxf - dx * t, ey = pyf - dy * t;
                float cov = hw + 0.5f - gfont::fsqrt(ex * ex + ey * ey);
                if (cov <= 0) continue;
                uint32_t a = cov >= 1 ? c.a : static_cast<uint32_t>(cov * c.a);
                row[x] = a >= 255 ? px : pix::blend(row[x], px, a);
            }
        }
    }
    // Poligono cheio com bordas AA (pontos x,y intercalados; ate 64 vertices).
    void fill_poly(const float* xy, int n, Color c) {
        if (!target_ || n < 3 || n > 64) return;
        float mnx = xy[0], mxx = xy[0], mny = xy[1], mxy = xy[1];
        for (int i = 1; i < n; ++i) {
            mnx = kmin(mnx, xy[i * 2]); mxx = kmax(mxx, xy[i * 2]);
            mny = kmin(mny, xy[i * 2 + 1]); mxy = kmax(mxy, xy[i * 2 + 1]);
        }
        Rect b = Rect{gfont::ifloor(mnx - 1), gfont::ifloor(mny - 1), gfont::iround(mxx - mnx + 3), gfont::iround(mxy - mny + 3)}.intersect(clip_);
        uint32_t px = pack(c);
        for (int32_t y = b.y; y < b.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            float fy = y + 0.5f;
            for (int32_t x = b.x; x < b.right(); ++x) {
                float fx = x + 0.5f;
                bool inside = false;
                float ed = 1e18f;
                for (int i = 0, j = n - 1; i < n; j = i++) {
                    float xi = xy[i * 2], yi = xy[i * 2 + 1], xj = xy[j * 2], yj = xy[j * 2 + 1];
                    if (((yi > fy) != (yj > fy)) && (fx < (xj - xi) * (fy - yi) / (yj - yi) + xi)) inside = !inside;
                    float ddx = xj - xi, ddy = yj - yi, l2 = ddx * ddx + ddy * ddy;
                    float t = l2 > 0 ? ((fx - xi) * ddx + (fy - yi) * ddy) / l2 : 0;
                    t = t < 0 ? 0 : (t > 1 ? 1 : t);
                    float ex = fx - xi - ddx * t, ey = fy - yi - ddy * t;
                    ed = kmin(ed, ex * ex + ey * ey);
                }
                float d = gfont::fsqrt(ed);
                float cov = inside ? 0.5f + d : 0.5f - d;
                if (cov <= 0) continue;
                uint32_t a = cov >= 1 ? c.a : static_cast<uint32_t>(cov * c.a);
                row[x] = a >= 255 ? px : pix::blend(row[x], px, a);
            }
        }
    }

    // ---------- materiais ----------
    // Acrylic: desfoca o que JA esta desenhado sob r e aplica a tinta.
    void acrylic(Rect r, int32_t radius, Color tint, uint8_t corners = corner::ALL) {
        if (!target_ || !small_a_ || !small_b_) { fill_round(r, radius, with_alpha(tint, 240), corners); return; }
        Rect vis = r.intersect(clip_);
        if (vis.empty()) return;
        // 1. reduz 4x (media 4x4) com margem para o desfoque
        constexpr int32_t F = 4, M = 3;
        int32_t gx0 = vis.x / F - M, gy0 = vis.y / F - M;
        int32_t gw = (vis.right() + F - 1) / F + M - gx0, gh = (vis.bottom() + F - 1) / F + M - gy0;
        if (gw > sw_ || gh > sh_) { fill_round(r, radius, with_alpha(tint, 240), corners); return; }
        int32_t W = static_cast<int32_t>(fb_.width), H = static_cast<int32_t>(fb_.height);
        for (int32_t j = 0; j < gh; ++j) {
            int32_t sy = kstd::clamp_i32((gy0 + j) * F, 0, H - F);
            for (int32_t i = 0; i < gw; ++i) {
                int32_t sx = kstd::clamp_i32((gx0 + i) * F, 0, W - F);
                uint32_t rr = 0, gg = 0, bb = 0;
                for (int32_t yy = 0; yy < F; yy += 2) {
                    const uint32_t* s = target_ + static_cast<size_t>(sy + yy) * stride_ + sx;
                    for (int32_t xx = 0; xx < F; xx += 2) { uint32_t p = s[xx]; rr += (p >> 16) & 0xFF; gg += (p >> 8) & 0xFF; bb += p & 0xFF; }
                }
                small_a_[j * gw + i] = ((rr >> 2) << 16) | ((gg >> 2) << 8) | (bb >> 2);
            }
        }
        // 2. desfoque em caixa (raio 2) duas vezes ~ gaussiano
        box_blur(small_a_, small_b_, gw, gh, 2);
        box_blur(small_a_, small_b_, gw, gh, 2);
        // 3. amplia (bilinear) + tinta + saturacao leve, mascarado pelo retangulo arredondado
        float hw = r.w * 0.5f, hh = r.h * 0.5f, cxf = r.x + hw, cyf = r.y + hh;
        float rad = static_cast<float>(kstd::min_i32(radius, kstd::min_i32(r.w, r.h) / 2));
        uint32_t tp = pack(tint);
        uint32_t ta = tint.a;
        for (int32_t y = vis.y; y < vis.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            int32_t fyq = ((y - gy0 * F) * 256 - 128 * (F - 1)) / F;
            int32_t j0 = kstd::clamp_i32(fyq >> 8, 0, gh - 2), fy = kstd::clamp_i32(fyq - j0 * 256, 0, 255);
            bool edge_row = y < r.y + radius || y >= r.bottom() - radius;
            if (!edge_row || radius == 0) {
                for (int32_t x = vis.x; x < vis.right(); ++x) {
                    int32_t fxq = ((x - gx0 * F) * 256 - 128 * (F - 1)) / F;
                    int32_t i0 = kstd::clamp_i32(fxq >> 8, 0, gw - 2), fx = kstd::clamp_i32(fxq - i0 * 256, 0, 255);
                    uint32_t p = bilinear(small_a_, gw, i0, j0, static_cast<uint32_t>(fx), static_cast<uint32_t>(fy));
                    row[x] = pix::blend(p, tp, ta);
                }
                continue;
            }
            for (int32_t x = vis.x; x < vis.right(); ++x) {
                uint32_t cov = 256;
                if ((x < r.x + radius || x >= r.right() - radius) && has_corner(corners, x, y, r)) {
                    float d = rr_sdf(x + 0.5f - cxf, y + 0.5f - cyf, hw, hh, rad);
                    float cf = 0.5f - d;
                    if (cf <= 0) continue;
                    if (cf < 1) cov = static_cast<uint32_t>(cf * 256);
                }
                int32_t fxq = ((x - gx0 * F) * 256 - 128 * (F - 1)) / F;
                int32_t i0 = kstd::clamp_i32(fxq >> 8, 0, gw - 2), fx = kstd::clamp_i32(fxq - i0 * 256, 0, 255);
                uint32_t p = bilinear(small_a_, gw, i0, j0, static_cast<uint32_t>(fx), static_cast<uint32_t>(fy));
                uint32_t out = pix::blend(p, tp, ta);
                row[x] = cov >= 256 ? out : pix::blend(row[x], out, cov > 255 ? 255 : cov);
            }
        }
    }

    // Mica: papel de parede pre-desfocado na mesma posicao + tinta.
    void mica(Rect r, int32_t radius, Color tint, uint8_t corners = corner::ALL) {
        if (!target_ || !mica_ || !mica_ready_) { fill_round(r, radius, with_alpha(tint, 255), corners); return; }
        Rect vis = r.intersect(clip_);
        if (vis.empty()) return;
        float hw = r.w * 0.5f, hh = r.h * 0.5f, cxf = r.x + hw, cyf = r.y + hh;
        float rad = static_cast<float>(kstd::min_i32(radius, kstd::min_i32(r.w, r.h) / 2));
        uint32_t tp = pack(tint), ta = tint.a;
        for (int32_t y = vis.y; y < vis.bottom(); ++y) {
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            const uint32_t* src = mica_ + static_cast<size_t>(y) * fb_.width;
            bool edge_row = y < r.y + radius || y >= r.bottom() - radius;
            int32_t x = vis.x;
            if (!edge_row) { // linha sem cantos: rapida
                pix::blend_over(row + x, src + x, tp, ta, static_cast<size_t>(vis.w));
                continue;
            }
            for (; x < vis.right(); ++x) {
                uint32_t out = pix::blend(src[x], tp, ta);
                if ((x < r.x + radius || x >= r.right() - radius) && has_corner(corners, x, y, r)) {
                    float d = rr_sdf(x + 0.5f - cxf, y + 0.5f - cyf, hw, hh, rad);
                    float cf = 0.5f - d;
                    if (cf <= 0) continue;
                    if (cf < 1) { row[x] = pix::blend(row[x], out, static_cast<uint32_t>(cf * 255)); continue; }
                }
                row[x] = out;
            }
        }
    }

    // ---------- texto ----------
    gfont::Metrics metrics(const Font& f) const { return gfont::engine().metrics(f); }
    int32_t line_height(const Font& f) const { return metrics(f).line; }
    int32_t mono_advance(const Font& f) const { return gfont::Engine::mono_adv(f); }

    // Larguras em 1/64 px: avancos de contorno + kerning, arredondados no fim.
    int32_t text_width(const char* str, const Font& f, int32_t max_cps = -1) const {
        if (!str) return 0;
        int32_t w = 0;
        uint32_t prev = 0;
        const char* p = str;
        auto& e = gfont::engine();
        while (*p && max_cps != 0) {
            uint32_t cp = kstd::utf8_next(p);
            if (cp == '\n') break;
            if (prev) w += e.kern_q(prev, cp, f);
            w += e.advance_q(cp, f);
            prev = cp;
            if (max_cps > 0) --max_cps;
        }
        return (w + 32) >> 6;
    }

    // Uma linha; y = topo da caixa da linha. Com max_w > 0 corta com "…". Retorna x final.
    // v4.5 a11y: auditoria — textos encurtados com "…" (zerado pelo chamador antes do quadro)
    uint32_t ellipsized = 0;
    char last_ellipsized[48] = "";
    // v4.5 a11y: observador de texto desenhado (o Ui usa para dar nome a controles
    // sem rotulo proprio a partir do texto visivel dentro deles, como faz um leitor de tela)
    void (*text_sink)(void* ctx, int32_t x, int32_t y, int32_t h, const char* s) = nullptr;
    void* text_sink_ctx = nullptr;
    int32_t text(int32_t x, int32_t y, const char* str, Color c, const Font& f, int32_t max_w = 0) {
        if (!str || !target_) return x;
        gfont::Metrics m = metrics(f);
        int32_t base = y + m.ascent;
        bool y_vis = (y + m.line + m.descent > clip_.y) && (y - m.descent < clip_.bottom()) && c.a > 0;
        auto& e = gfont::engine();
        bool clip_dots = max_w > 0 && text_width(str, f) > max_w;
        if (clip_dots && y_vis) { ++ellipsized; kstd::strcpy_safe(last_ellipsized, str, sizeof(last_ellipsized)); }
        if (text_sink && y_vis && *str) text_sink(text_sink_ctx, x, y, m.line, str);
        int32_t ell = clip_dots ? e.advance_q(0x2026, f) : 0;
        int32_t limit = clip_dots ? (x + max_w) * 64 - ell : 0x7FFFFFFF;
        int32_t pen = x * 64;
        int32_t clip_r_q = (clip_.right() + 2) * 64;
        uint32_t prev = 0;
        const char* p = str;
        while (*p) {
            uint32_t cp = kstd::utf8_next(p);
            if (cp == '\n') break;
            if (prev) pen += e.kern_q(prev, cp, f);
            int32_t adv = e.advance_q(cp, f);
            if (clip_dots && pen + adv > limit) {
                if (y_vis && pen < clip_r_q) draw_glyph_q(pen, base, 0x2026, c, f);
                return (pen + ell + 32) >> 6;
            }
            if (y_vis && cp != ' ' && pen < clip_r_q) draw_glyph_q(pen, base, cp, c, f);
            pen += adv;
            prev = cp;
        }
        return (pen + 32) >> 6;
    }
    void text_center(Rect r, const char* str, Color c, const Font& f) {
        int32_t w = kstd::min_i32(text_width(str, f), r.w);
        text(r.x + (r.w - w) / 2, vcenter(r, f), str, c, f, r.w);
    }
    void text_left_center(Rect r, const char* str, Color c, const Font& f) { text(r.x, vcenter(r, f), str, c, f, r.w); }
    int32_t text_right(int32_t right_x, int32_t y, const char* str, Color c, const Font& f) {
        return text(right_x - text_width(str, f), y, str, c, f);
    }
    // y do topo da linha para centralizar opticamente (altura das maiusculas) em r.
    int32_t vcenter(Rect r, const Font& f) const {
        gfont::Metrics m = metrics(f);
        return r.y + (r.h - m.cap) / 2 - (m.ascent - m.cap);
    }

    // v4.5: so mede — quantas linhas text_wrapped() usaria em largura w (mesma regra de quebra).
    int32_t wrap_count(int32_t w, const char* str, const Font& f) const {
        if (!str) return 0;
        auto& e = gfont::engine();
        int32_t limit = w * 64, line = 0;
        const char* p = str;
        while (*p) {
            const char* start = p; const char* q = p; const char* last_space = nullptr;
            int32_t acc = 0; uint32_t prev = 0;
            while (*q && *q != '\n') {
                const char* nq = q;
                uint32_t cp = kstd::utf8_next(nq);
                int32_t a = e.advance_q(cp, f) + (prev ? e.kern_q(prev, cp, f) : 0);
                if (acc + a > limit && q > start) break;
                if (cp == ' ') last_space = q;
                acc += a; prev = cp; q = nq;
            }
            const char* end = q;
            if (*q && *q != '\n' && last_space && last_space > start) end = last_space;
            ++line;
            p = end;
            if (*p == '\n' || *p == ' ') ++p;
        }
        return line;
    }
    // Quebra por palavra (medida real); skip_lines permite rolagem. Retorna total de linhas.
    int32_t text_wrapped(Rect r, const char* str, Color c, const Font& f, int32_t skip_lines = 0, int32_t lh = 0) {
        if (!str) return 0;
        if (lh <= 0) lh = line_height(f);
        auto& e = gfont::engine();
        int32_t limit = r.w * 64;
        int32_t line = 0;
        const char* p = str;
        while (*p) {
            const char* start = p;
            const char* q = p;
            const char* last_space = nullptr;
            int32_t w = 0;
            uint32_t prev = 0;
            while (*q && *q != '\n') {
                const char* nq = q;
                uint32_t cp = kstd::utf8_next(nq);
                int32_t a = e.advance_q(cp, f) + (prev ? e.kern_q(prev, cp, f) : 0);
                if (w + a > limit && q > start) break;
                if (cp == ' ') last_space = q;
                w += a;
                prev = cp;
                q = nq;
            }
            const char* end = q;
            if (*q && *q != '\n' && last_space && last_space > start) end = last_space;
            int32_t y = r.y + (line - skip_lines) * lh;
            if (line >= skip_lines && y < r.bottom() && y + lh > r.y) {
                int32_t base = y + metrics(f).ascent;
                int32_t pen = r.x * 64;
                uint32_t pv = 0;
                const char* t = start;
                while (t < end) {
                    uint32_t cp = kstd::utf8_next(t);
                    if (pv) pen += e.kern_q(pv, cp, f);
                    if (cp != ' ') draw_glyph_q(pen, base, cp, c, f);
                    pen += e.advance_q(cp, f);
                    pv = cp;
                }
            }
            ++line;
            p = end;
            if (*p == '\n' || *p == ' ') ++p;
        }
        return line;
    }

    void draw_glyph(int32_t pen_x, int32_t baseline, uint32_t cp, Color c, const Font& f) {
        draw_glyph_q(pen_x * 64, baseline, cp, c, f);
    }
    // Caneta em 1/64 px: escolhe a variante subpixel (1/4 px) do glifo.
    void draw_glyph_q(int32_t pen_q, int32_t baseline, uint32_t cp, Color c, const Font& f) {
        int32_t q = pen_q + 8;                       // arredonda para o quarto mais proximo
        int32_t ix = q >> 6;                         // deslocamento aritmetico = piso
        uint32_t phase = static_cast<uint32_t>((q & 63) >> 4);
        const gfont::Glyph* g = gfont::engine().get(cp, f, phase);
        if (!g || g->w == 0) return;
        blit_mask(ix + g->left, baseline - g->top, *g, c);
    }

    // Icone vetorial no quadrado (x, y, size).
    void icon(int32_t x, int32_t y, int32_t size, uint16_t id, Color c, Weight w = Weight::REGULAR) {
        if (size <= 0 || size > 512) return;
        const gfont::Glyph* g = gfont::engine().icon(id, static_cast<uint16_t>(size), w);
        if (!g || g->w == 0) return;
        blit_mask(x + g->left, y + size - g->top - static_cast<int32_t>(size), *g, c);
    }
    void icon_center(Rect r, int32_t size, uint16_t id, Color c, Weight w = Weight::REGULAR) {
        icon(r.x + (r.w - size) / 2, r.y + (r.h - size) / 2, size, id, c, w);
    }

    // ---------- legado (v0.4): s = fator de escala, caixa de 8*s px ----------
    static Font legacy_font(int32_t s) { return Font{static_cast<uint16_t>(12 * s), Weight::REGULAR, true}; }
    int32_t char_w(int32_t s) const { return mono_advance(legacy_font(s)); }
    int32_t line_h(int32_t s) const { return 15 * s; }
    int32_t text_width(const char* str, int32_t s) const { return text_width(str, legacy_font(s)); }
    int32_t text(int32_t x, int32_t y, const char* str, Color c, int32_t s, int32_t max_w = 0) {
        Font f = legacy_font(s);
        return text(x, y + 8 * s - metrics(f).ascent, str, c, f, max_w);
    }
    void text_center(Rect r, const char* str, Color c, int32_t s) { text_center(r, str, c, legacy_font(s)); }
    void text_right(int32_t right_x, int32_t y, const char* str, Color c, int32_t s) { text(right_x - text_width(str, s), y, str, c, s); }
    int32_t text_wrapped(Rect r, const char* str, Color c, int32_t s, int32_t skip_lines = 0, int32_t lh = 0) {
        return text_wrapped(r, str, c, legacy_font(s), skip_lines, lh > 0 ? lh : line_h(s));
    }

    // ---------- imagens ----------
    void blit(int32_t x, int32_t y, const uint32_t* src, int32_t w, int32_t h, int32_t stride) {
        Rect vis = Rect{x, y, w, h}.intersect(clip_);
        if (vis.empty() || !target_) return;
        for (int32_t yy = vis.y; yy < vis.bottom(); ++yy)
            memcpy(target_ + static_cast<size_t>(yy) * stride_ + vis.x, src + static_cast<size_t>(yy - y) * stride + (vis.x - x), static_cast<size_t>(vis.w) * 4);
    }
    // Escala bilinear de uma imagem 0xAARRGGBB para dst (alfa respeitado).
    void blit_scaled(Rect dst, const uint32_t* src, int32_t sw, int32_t sh, int32_t stride, bool use_alpha = false) {
        Rect vis = dst.intersect(clip_);
        if (vis.empty() || !target_ || sw <= 0 || sh <= 0 || dst.w <= 0 || dst.h <= 0) return;
        const int64_t step_x = (static_cast<int64_t>(sw) << 16) / dst.w;
        const int64_t x_start = ((static_cast<int64_t>(vis.x - dst.x) * 2 + 1) * (static_cast<int64_t>(sw) << 15)) / dst.w - 32768;
        const int32_t max_i0 = kstd::max_i32(0, sw - 2);
        const int32_t max_j0 = kstd::max_i32(0, sh - 2);
        const bool nx = sw > 1, ny = sh > 1;
        for (int32_t y = vis.y; y < vis.bottom(); ++y) {
            int32_t fyq = static_cast<int32_t>((static_cast<int64_t>(y - dst.y) * 2 + 1) * sh * 128 / dst.h) - 128;
            int32_t j0 = kstd::clamp_i32(fyq >> 8, 0, max_j0), fy = ny ? kstd::clamp_i32(fyq - j0 * 256, 0, 255) : 0;
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            int64_t fx16 = x_start;
            for (int32_t x = vis.x; x < vis.right(); ++x, fx16 += step_x) {
                int32_t fxq = static_cast<int32_t>(fx16 >> 8);
                int32_t i0 = kstd::clamp_i32(fxq >> 8, 0, max_i0);
                uint32_t fx = nx ? static_cast<uint32_t>(kstd::clamp_i32(fxq - i0 * 256, 0, 255)) : 0u;
                uint32_t p = bilinear_argb(src, stride, i0, j0, nx, ny, fx, static_cast<uint32_t>(fy));
                uint32_t a = use_alpha ? (p >> 24) : 255;
                if (a >= 255) row[x] = p | 0xFF000000u;
                else if (a) row[x] = pix::blend(row[x], p, a);
            }
        }
    }

    // ---------- papel de parede ----------
    void build_wallpaper(uint8_t index, Color accent, bool dark);
    void build_wallpaper(Color accent) { build_wallpaper(0, accent, true); } // legado

    void blit_wallpaper() {
        if (!target_) return;
        if (wall_ && target_ == back_) {
            memcpy(back_, wall_, static_cast<size_t>(fb_.width) * fb_.height * 4);
        } else {
            Rect saved = clip_;
            reset_clip();
            vgradient(screen(), rgba(14, 16, 26), rgba(26, 30, 48));
            clip_ = saved;
        }
    }
    // Copia uma faixa do papel de parede (redesenho parcial).
    void blit_wallpaper_rect(Rect r) {
        if (!wall_ || target_ != back_) return;
        Rect v = r.intersect(screen());
        for (int32_t y = v.y; y < v.bottom(); ++y)
            memcpy(back_ + static_cast<size_t>(y) * fb_.width + v.x, wall_ + static_cast<size_t>(y) * fb_.width + v.x, static_cast<size_t>(v.w) * 4);
    }
    const uint32_t* wallpaper_pixels() const { return wall_; }

    // ---------- cursor com save-under ----------
    // [GPU-HD5500] Quando o cursor por hardware esta ativo, draw_cursor() NAO
    // toca no backbuffer: move o cursor de hardware e pronto. O esconder do
    // cursor (Goose) vira hide_cursor() -> CURCNTR desabilitado. Sem driver, o
    // caminho de software (save-under) continua exatamente como antes.
    // G-05: tipo invalido (>= COUNT, ex. cast de inteiro hostil) cai para
    // ARROW em vez de indexar cursors_[] fora dos limites. draw_cursor() e
    // enable_hw_cursor_with_buffer() indexam por cur_kind_ sem checar.
    void set_cursor_kind(CursorKind k) {
        // CursorKind e uint8_t: negativo e impossivel; so >= COUNT e invalido.
        cur_kind_ = (static_cast<unsigned>(k) >= static_cast<unsigned>(CursorKind::COUNT))
                        ? CursorKind::ARROW : k;
    }
    void draw_cursor(int32_t mx, int32_t my) {
        if (hw_cursor_active()) {
            if (hw_cursor_kind_ != cur_kind_ || !hw_cursor_visible_) {
                const CursorImg& ci = cursors_[static_cast<int>(cur_kind_)];
                // G-15: desliga o cursor ANTES de reescrever os 16 KiB do buffer
                // fisico — senao o display engine escaneia metade do cursor antigo
                // e metade do novo por um quadro. Reabilita logo depois.
                if (hw_cursor_visible_) gpu_->set_hw_cursor(cursor_phys_, false);
                if (!gpu_->upload_hw_cursor(ci.px, cursor_buf_)) return;
                if (!gpu_->set_hw_cursor(cursor_phys_, true)) return;
                hw_cursor_kind_ = cur_kind_;
                hw_cursor_visible_ = true;
            }
            gpu_->move_hw_cursor(mx - cursors_[static_cast<int>(cur_kind_)].hx,
                                 my - cursors_[static_cast<int>(cur_kind_)].hy);
            return;
        }
        if (!back_) return;
        const CursorImg& ci = cursors_[static_cast<int>(cur_kind_)];
        int32_t ox = mx - ci.hx, oy = my - ci.hy;
        cur_saved_ = true;
        cur_x_ = ox; cur_y_ = oy; cur_w_ = ci.w; cur_h_ = ci.h;
        for (int32_t y = 0; y < ci.h; ++y)
            for (int32_t x = 0; x < ci.w; ++x) {
                int32_t px = ox + x, py = oy + y;
                if (!in_screen(px, py)) continue;
                uint32_t& dst = back_[static_cast<size_t>(py) * stride_ + px];
                under_[y * CUR_MAX + x] = dst;
                uint32_t s = ci.px[y * CUR_MAX + x];
                uint32_t a = s >> 24;
                if (a) dst = a >= 255 ? s : pix::blend(dst, s, a);
            }
    }
    void restore_under_cursor() {
        if (hw_cursor_active()) return; // cursor de hardware: nada salvo no backbuffer
        if (!back_ || !cur_saved_) return;
        for (int32_t y = 0; y < cur_h_; ++y)
            for (int32_t x = 0; x < cur_w_; ++x) {
                int32_t px = cur_x_ + x, py = cur_y_ + y;
                if (in_screen(px, py)) back_[static_cast<size_t>(py) * stride_ + px] = under_[y * CUR_MAX + x];
            }
        cur_saved_ = false;
    }
    int32_t cursor_extent() const { return CUR_MAX; }

    // ---------- driver nativo Intel HD 5500 (frente GPU-HD5500) ----------
    // Liga o compositor ao BroadwellGpu ja inicializado pelo boot. So ativa
    // quando o framebuffer do driver E o do compositor (mesma base, mesmas
    // dimensoes, mesmo stride): qualquer divergencia mantem o caminho
    // GOP/SIMD de sempre. Devolve false sem tocar em nada quando inativo.
    bool attach_gpu_driver(intel_gpu::BroadwellGpu* gpu) {
        gpu_ = nullptr;
        gpu_attached_ = false;
        if (!gpu || !gpu->ready() || !gpu->mode_verified()) return false;
        if (gpu->fb_phys() != static_cast<uint32_t>(fb_.base_addr & 0xFFFFFFFFULL)) return false;
        if (fb_.base_addr > 0xFFFFFFFFULL) return false;
        if (gpu->mode().width != fb_.width || gpu->mode().height != fb_.height) return false;
        // Comparacao em 64 bits (pixels_per_scanline * 4 em 32 bits estouraria
        // com valor hostil) e o framebuffer tem que caber no modo do driver.
        if (static_cast<uint64_t>(fb_.pixels_per_scanline) * 4u != gpu->mode().stride_bytes) return false;
        if (static_cast<uint64_t>(fb_.size_bytes) < static_cast<uint64_t>(gpu->mode().height) * gpu->mode().stride_bytes) return false;
        gpu_ = gpu;
        gpu_attached_ = true;
        return true;
    }
    bool gpu_attached() const { return gpu_attached_; }
    uint64_t present_via_driver_rows() const { return driver_upload_rows_; }

    // Aloca o buffer fisico 64x64 ARGB do cursor de hardware (16 KiB alinhado
    // a 4 KiB) no heap — que no GiraOS e identidade fisica (virtual == fisico;
    // ver arch/x86_64/kernel_x86.cpp, build_page_tables: o kernel mapeia por
    // identidade ate g_map_top) — envia os pixels do cursor atual e habilita o
    // CURCNTR. Se a alocacao ficar acima de 4 GiB (CURBASE e 32 bits), o
    // buffer e DEVOLVIDO ao heap (mark/release_to — G-04/P2-4) e o cursor de
    // hardware fica desligado com o de software ativo (sem erro). Chamar de
    // novo com o buffer ja alocado REUTILIZA o buffer (sem nova alocacao).
    bool enable_hw_cursor() {
        if (!gpu_attached_ || !mm_) return false;
        if (cursor_buf_ != nullptr) {
            // Buffer ja existe (ex.: volta da rotacao): reabilita sem alocar.
            const CursorImg& ci = cursors_[static_cast<int>(cur_kind_)];
            if (!gpu_->upload_hw_cursor(ci.px, cursor_buf_)) return false;
            if (!gpu_->set_hw_cursor(cursor_phys_, true)) return false;
            hw_cursor_on_ = true;
            hw_cursor_kind_ = cur_kind_;
            hw_cursor_visible_ = true;
            return true;
        }
        const size_t m = mm_->mark();
        uint32_t* buf = static_cast<uint32_t*>(mm_->alloc(64u * 64u * 4u, 4096, false));
        if (!buf) return false;
        const uint64_t phys = reinterpret_cast<uint64_t>(buf);
        if (phys > 0xFFFFFFFFULL) { mm_->release_to(m); return false; } // CURBASE_A e 32 bits
        return enable_hw_cursor_with_buffer(buf, static_cast<uint32_t>(phys));
    }
    // Variante testavel: `buf` e o buffer gravavel e `phys` o endereco
    // programado no CURBASE. Em producao buf == phys (identidade); em host
    // divergem (malloc acima de 4 GiB) e o teste passa um phys ficticio.
    // Recusa sobrescrever um buffer ja alocado (G-04: sem vazar o anterior).
    bool enable_hw_cursor_with_buffer(uint32_t* buf, uint32_t phys) {
        if (!gpu_attached_ || !buf) return false;
        if (cursor_buf_ != nullptr && cursor_buf_ != buf) return false;
        const CursorImg& ci = cursors_[static_cast<int>(cur_kind_)];
        if (!gpu_->upload_hw_cursor(ci.px, buf)) return false;
        if (!gpu_->set_hw_cursor(phys, true)) return false;
        cursor_buf_ = buf;
        cursor_phys_ = phys;
        hw_cursor_on_ = true;
        hw_cursor_kind_ = cur_kind_;
        hw_cursor_visible_ = true;
        return true;
    }
    // Ativo = anexado + buffer alocado + habilitado no hardware + driver pronto.
    // (G-08: se o driver for desligado depois do attach, o cursor HW cai para
    // o de software junto com o present.)
    bool hw_cursor_active() const { return gpu_attached_ && gpu_ && gpu_->ready() && cursor_buf_ != nullptr && hw_cursor_on_; }
    bool hw_cursor_visible() const { return hw_cursor_active() && hw_cursor_visible_; }
    // Esconde o cursor de hardware (Goose some quando o mouse para). No
    // caminho de software e no-op: la o cursor so existe no backbuffer.
    // G-07: so marca como escondido quando o CURCNTR le de volta 0 — se a
    // escrita for ignorada, o cursor continua visivel e o estado diz isso.
    void hide_cursor() {
        if (!hw_cursor_active() || !hw_cursor_visible_) return;
        if (gpu_->set_hw_cursor(cursor_phys_, false)) hw_cursor_visible_ = false;
    }
    // Desliga o cursor HW mas MANTEM o buffer alocado (G-04): a rotacao chama
    // isto e o retorno a rotacao 0 reabilita com o MESMO buffer, sem nova
    // alocacao no heap bump (que nao tem free). cursor_phys_ tambem e mantido
    // (nao fica obsoleto). So zera o estado "ligado/visivel".
    void disable_hw_cursor() {
        if (hw_cursor_active()) gpu_->set_hw_cursor(cursor_phys_, false);
        hw_cursor_on_ = false;
        hw_cursor_visible_ = false;
    }

    // ---------- apresentacao ----------
    // Copia para a VRAM somente o intervalo alterado de cada linha em [y0, y1).
    // P2-5: o caminho de apresentacao usa blt_upload (RAM->fb) quando o driver
    // esta ligado — NAO blt_copy (fb->fb), que nao tem chamador em producao.
    // FX/zoom (present_fx) NAO desviam do driver: o quadro processado vai para
    // post_ e o upload para a tela passa pelo mesmo present_raw (blt_upload).
    // Quem desvia do driver e a ROTACAO: present_rotated escreve pixel a pixel
    // direto na VRAM (o cursor HW tambem desliga ao girar — ver set_rotation).
    void present(int32_t y0 = 0, int32_t y1 = 0x7FFFFFFF) {
        present_rows_ = 0;
        driver_upload_rows_ = 0;
        if (!back_) return;
        if (fx_full_) { y0 = 0; y1 = 0x7FFFFFFF; fx_full_ = false; }
        if (fx_.color_active() || zoom_.active()) { present_fx(y0, y1); return; }
        present_raw(y0, y1);
    }

    // ---------- pos-processamento de exibicao (v1.11) ----------
    // Luz noturna, filtros de cor e lupa so na copia para a tela (ver display_fx.hpp).
    void set_display_fx(uint8_t night, uint8_t filter) {
        if (fx_.configure(night, filter)) { invalidate_shadow(); fx_full_ = true; }
    }
    // Lupa: q8 = 256 desliga; (cx, cy) e o ponto sob o ponteiro, que fica fixo na tela.
    void set_zoom(int32_t q8, int32_t cx, int32_t cy) {
        if (q8 < 256) q8 = 256;
        if (q8 > 1024) q8 = 1024;
        if (q8 != zoom_.q8) { invalidate_shadow(); fx_full_ = true; }
        zoom_.q8 = q8; zoom_cx_ = cx; zoom_cy_ = cy;
        if (zoom_.active()) fx_full_ = true;
    }
    int32_t zoom_q8() const { return zoom_.q8; }
    void set_zoom_smooth(bool on) { if (on != zoom_smooth_) { zoom_smooth_ = on; if (zoom_.active()) { invalidate_shadow(); fx_full_ = true; } } }
    bool zoom_smooth() const { return zoom_smooth_; }
    bool fx_pending() const { return fx_full_; }   // efeito mudou e a tela ainda nao foi refeita
    const dfx::Processor& display_fx() const { return fx_; }
    bool fx_buffer_ok() const { return post_ != nullptr; }
    // Pixel como aparece na tela depois do pos-processamento (testes).
    uint32_t shown_pixel(int32_t x, int32_t y) const {
        if (!back_ || !in_screen(x, y)) return 0;
        if ((fx_.color_active() || zoom_.active()) && post_) return post_[static_cast<size_t>(y) * fb_.width + x];
        return back_[static_cast<size_t>(y) * stride_ + x];
    }
    // Monta o quadro processado em post_ e apresenta a partir dele (o backbuffer nao muda).
    void present_fx(int32_t y0, int32_t y1) {
        const uint32_t w = fb_.width, h = fb_.height;
        size_t px = static_cast<size_t>(w) * h;
        if (!post_ || post_px_ != px) {
            post_ = mm_ ? static_cast<uint32_t*>(mm_->alloc(px * 4, 64, false)) : nullptr;
            post_px_ = post_ ? px : 0;
            invalidate_shadow();
            y0 = 0; y1 = 0x7FFFFFFF;
        }
        if (!post_) { present_raw(y0, y1); return; }   // sem RAM: mostra sem efeito (nunca tela preta)
        if (zoom_.active()) {
            y0 = 0; y1 = static_cast<int32_t>(h);
            int32_t ox = dfx::Zoom::origin(zoom_cx_, static_cast<int32_t>(w), zoom_.q8);
            int32_t oy = dfx::Zoom::origin(zoom_cy_, static_cast<int32_t>(h), zoom_.q8);
            uint32_t step = static_cast<uint32_t>((256u << 16) / static_cast<uint32_t>(zoom_.q8));   // Q16
            bool col = fx_.color_active();
            for (uint32_t y = 0; y < h; ++y) {
                uint64_t syq = (static_cast<uint64_t>(oy) << 16) + y * static_cast<uint64_t>(step);
                uint32_t sy = static_cast<uint32_t>(syq >> 16);
                if (sy >= h) sy = h - 1;
                uint32_t sy1 = sy + 1 < h ? sy + 1 : sy;
                uint32_t fy = static_cast<uint32_t>((syq >> 8) & 255);
                const uint32_t* srow = back_ + static_cast<size_t>(sy) * w;
                const uint32_t* srow1 = back_ + static_cast<size_t>(sy1) * w;
                uint32_t* drow = post_ + static_cast<size_t>(y) * w;
                for (uint32_t x = 0; x < w; ++x) {
                    uint64_t sxq = (static_cast<uint64_t>(ox) << 16) + x * static_cast<uint64_t>(step);
                    uint32_t sx = static_cast<uint32_t>(sxq >> 16);
                    if (sx >= w) sx = w - 1;
                    uint32_t v;
                    if (zoom_smooth_) {   // v1.12: bilinear (sem "escadinha" em 3x e 4x)
                        uint32_t sx1 = sx + 1 < w ? sx + 1 : sx;
                        uint32_t fx = static_cast<uint32_t>((sxq >> 8) & 255);
                        v = dfx::bilinear(srow[sx], srow[sx1], srow1[sx], srow1[sx1], fx, fy);
                    } else v = srow[sx];
                    drow[x] = col ? fx_.apply(v) : v;
                }
            }
        } else {
            int32_t a = kstd::max_i32(0, y0), b = kstd::min_i32(static_cast<int32_t>(h), y1);
            for (int32_t y = a; y < b; ++y) fx_.apply_row(back_ + static_cast<size_t>(y) * w, post_ + static_cast<size_t>(y) * w, w);
        }
        uint32_t* keep = back_;
        back_ = post_;
        present_raw(y0, y1);
        back_ = keep;
    }

    void present_raw(int32_t y0, int32_t y1) {
        if (fb_.base_addr == 0) { if (blt_) present_blt(y0, y1); return; }
        if (rot_) { present_rotated(y0, y1); return; }
        y0 = kstd::max_i32(0, y0);
        y1 = kstd::min_i32(static_cast<int32_t>(fb_.height), y1);
        auto* vram = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(fb_.base_addr));
        const uint32_t w = fb_.width;
        bool swap = fb_.pixel_order == PixelOrder::RGBX;
        for (int32_t y = y0; y < y1; ++y) {
            uint32_t* src = back_ + static_cast<size_t>(y) * w;
            uint32_t* dst = vram + static_cast<size_t>(y) * fb_.pixels_per_scanline;
            if (!shadow_) {
                // [GPU-HD5500] Com o driver ligado e sem troca R/B (modo nativo
                // e BGRX), o trecho vai pelo driver (blt_upload — CPU, contado
                // em upload_ops_). Com troca R/B ou sem driver, vram_copy.
                // G-08: o attach e REVALIDADO a cada present (gpu_->ready()):
                // se o driver for desligado depois do attach, o present cai
                // para vram_copy em vez de contar linhas sem escrever um pixel.
                if (gpu_attached_ && gpu_ && gpu_->ready() && !swap) {
                    gpu_->blt_upload(src, w, 0, static_cast<uint32_t>(y), w, 1);
                    ++driver_upload_rows_;
                } else pix::vram_copy(dst, src, w, swap);
                ++present_rows_; continue;
            }
            uint32_t* shd = shadow_ + static_cast<size_t>(y) * w;
            size_t first = pix::first_diff(src, shd, w);
            if (first >= w) continue;
            size_t last = pix::last_diff(src, shd, first, w);
            if (gpu_attached_ && gpu_ && gpu_->ready() && !swap) {
                gpu_->blt_upload(src + first, w, static_cast<uint32_t>(first),
                                 static_cast<uint32_t>(y),
                                 static_cast<uint32_t>(last - first), 1);
                ++driver_upload_rows_;
            } else pix::vram_copy(dst + first, src + first, last - first, swap);
            memcpy(shd + first, src + first, (last - first) * 4);
            ++present_rows_;
        }
    }

    // Video sem framebuffer linear (GOP so com Blt, ex.: virtio-gpu): a tela
    // so recebe pixels por uma funcao de copia de retangulos.
    using BltFn = bool (*)(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
    void set_blt(BltFn f) { blt_ = f; invalidate_shadow(); }
    bool uses_blt() const { return blt_ != nullptr && fb_.base_addr == 0; }
    uint32_t last_present_blits() const { return present_blits_; }

    // Invalida o shadow (ex.: apos escrever direto na VRAM).
    void invalidate_shadow() {
        if (shadow_) memset(shadow_, 0xFE, static_cast<size_t>(fb_.width) * fb_.height * 4);
    }

    // Leitura de pixel no formato do framebuffer (testes/capturas).
    uint32_t pixel(int32_t x, int32_t y) const {
        if (!back_ || !in_screen(x, y)) return 0;
        uint32_t p = back_[static_cast<size_t>(y) * stride_ + x];
        return fb_.pixel_order == PixelOrder::RGBX ? pix::swap_rb(p) : p;
    }
    uint32_t pixel_raw(int32_t x, int32_t y) const { return (back_ && in_screen(x, y)) ? back_[static_cast<size_t>(y) * stride_ + x] : 0; }

private:
    struct CursorImg { int32_t w, h, hx, hy; uint32_t px[CUR_MAX * CUR_MAX]; };

    static float kmin(float a, float b) { return a < b ? a : b; }
    static float kmax(float a, float b) { return a > b ? a : b; }

    static float atan2_deg(float y, float x) {
        // aproximacao com erro < 0.2 grau
        float ax = gfont::fabsf_(x), ay = gfont::fabsf_(y);
        float mx = ax > ay ? ax : ay, mn = ax > ay ? ay : ax;
        if (mx < 1e-9f) return 0;
        float a = mn / mx, s = a * a;
        float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
        if (ay > ax) r = 1.57079637f - r;
        if (x < 0) r = 3.14159274f - r;
        if (y < 0) r = -r;
        return r * 57.2957795f;
    }

    // Distancia com sinal a um retangulo arredondado centrado na origem.
    static float rr_sdf(float px, float py, float hw, float hh, float r) {
        float qx = gfont::fabsf_(px) - (hw - r), qy = gfont::fabsf_(py) - (hh - r);
        float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
        float inside = qx > qy ? qx : qy;
        if (inside > 0) inside = 0;
        return gfont::fsqrt(ox * ox + oy * oy) + inside - r;
    }

    static bool has_corner(uint8_t corners, int32_t x, int32_t y, const Rect& r) {
        bool left = x < r.x + r.w / 2, top = y < r.y + r.h / 2;
        uint8_t m = top ? (left ? corner::TL : corner::TR) : (left ? corner::BL : corner::BR);
        return (corners & m) != 0;
    }

    void round_impl(Rect r, int32_t radius, uint8_t corners, Color c0, Color c1, bool grad, float stroke) {
        if (!target_ || r.empty() || (c0.a == 0 && c1.a == 0)) return;
        radius = kstd::clamp_i32(radius, 0, kstd::min_i32(r.w, r.h) / 2);
        Rect vis = r.intersect(clip_);
        if (vis.empty()) return;
        float hw = r.w * 0.5f, hh = r.h * 0.5f, cxf = r.x + hw, cyf = r.y + hh;
        float rad = static_cast<float>(radius);
        int32_t band = stroke > 0 ? static_cast<int32_t>(stroke + 1.5f) : 0;
        for (int32_t y = vis.y; y < vis.bottom(); ++y) {
            Color c = grad ? mix(c0, c1, static_cast<uint32_t>(((y - r.y) * 255) / kstd::max_i32(1, r.h - 1))) : c0;
            if (c.a == 0) continue;
            uint32_t px = pack(c);
            uint32_t* row = target_ + static_cast<size_t>(y) * stride_;
            bool edge_row = y < r.y + radius || y >= r.bottom() - radius;
            if (stroke > 0) {
                bool tb = y < r.y + band || y >= r.bottom() - band;
                if (tb) {
                    for (int32_t x = vis.x; x < vis.right(); ++x) stroke_px(row, x, y, r, corners, cxf, cyf, hw, hh, rad, stroke, px, c.a);
                } else {
                    int32_t side = edge_row ? (radius + band) : band;
                    int32_t lx1 = kstd::min_i32(vis.right(), r.x + side), rx0 = kstd::max_i32(vis.x, r.right() - side);
                    for (int32_t x = vis.x; x < lx1; ++x) stroke_px(row, x, y, r, corners, cxf, cyf, hw, hh, rad, stroke, px, c.a);
                    for (int32_t x = kstd::max_i32(rx0, lx1); x < vis.right(); ++x) stroke_px(row, x, y, r, corners, cxf, cyf, hw, hh, rad, stroke, px, c.a);
                }
                continue;
            }
            if (!edge_row || radius == 0) {
                if (c.a == 255) pix::fill(row + vis.x, px, static_cast<size_t>(vis.w));
                else pix::blend_span(row + vis.x, px, c.a, static_cast<size_t>(vis.w));
                continue;
            }
            int32_t lx1 = kstd::min_i32(vis.right(), r.x + radius), rx0 = kstd::max_i32(vis.x, r.right() - radius);
            for (int32_t x = vis.x; x < lx1; ++x) edge_px(row, x, y, r, corners, cxf, cyf, hw, hh, rad, px, c.a);
            int32_t mid0 = kstd::max_i32(vis.x, lx1), mid1 = kstd::min_i32(vis.right(), rx0);
            if (mid1 > mid0) {
                if (c.a == 255) pix::fill(row + mid0, px, static_cast<size_t>(mid1 - mid0));
                else pix::blend_span(row + mid0, px, c.a, static_cast<size_t>(mid1 - mid0));
            }
            for (int32_t x = kstd::max_i32(rx0, mid0); x < vis.right(); ++x) edge_px(row, x, y, r, corners, cxf, cyf, hw, hh, rad, px, c.a);
        }
    }

    void edge_px(uint32_t* row, int32_t x, int32_t y, const Rect& r, uint8_t corners, float cxf, float cyf, float hw, float hh, float rad, uint32_t px, uint32_t a) const {
        float d = has_corner(corners, x, y, r) ? rr_sdf(x + 0.5f - cxf, y + 0.5f - cyf, hw, hh, rad) : rr_sdf(x + 0.5f - cxf, y + 0.5f - cyf, hw, hh, 0);
        float cov = 0.5f - d;
        if (cov <= 0) return;
        uint32_t aa = cov >= 1 ? a : static_cast<uint32_t>(cov * a);
        row[x] = aa >= 255 ? px : pix::blend(row[x], px, aa);
    }
    void stroke_px(uint32_t* row, int32_t x, int32_t y, const Rect& r, uint8_t corners, float cxf, float cyf, float hw, float hh, float rad, float w, uint32_t px, uint32_t a) const {
        float d = has_corner(corners, x, y, r) ? rr_sdf(x + 0.5f - cxf, y + 0.5f - cyf, hw, hh, rad) : rr_sdf(x + 0.5f - cxf, y + 0.5f - cyf, hw, hh, 0);
        float m = d + w * 0.5f; // centro do traco a w/2 para dentro
        float cov = w * 0.5f + 0.5f - gfont::fabsf_(m);
        if (cov <= 0) return;
        uint32_t aa = cov >= 1 ? a : static_cast<uint32_t>(cov * a);
        row[x] = aa >= 255 ? px : pix::blend(row[x], px, aa);
    }

    void blit_mask(int32_t x, int32_t y, const gfont::Glyph& g, Color c) {
        Rect vis = Rect{x, y, g.w, g.h}.intersect(clip_);
        if (vis.empty() || !target_) return;
        const uint8_t* m = gfont::engine().pixels(g);
        uint32_t px = pack(c);
        for (int32_t yy = vis.y; yy < vis.bottom(); ++yy) {
            const uint8_t* mr = m + static_cast<size_t>(yy - y) * g.w + (vis.x - x);
            uint32_t* row = target_ + static_cast<size_t>(yy) * stride_ + vis.x;
            pix::blend_mask(row, mr, px, c.a, static_cast<size_t>(vis.w));
        }
    }

    static void box_blur(uint32_t* a, uint32_t* tmp, int32_t w, int32_t h, int32_t rad) {
        if (w <= 0 || h <= 0) return;
        const uint32_t div = static_cast<uint32_t>(rad * 2 + 1);
        const uint32_t inv = (65536u + div / 2) / div;
        for (int32_t y = 0; y < h; ++y) { // horizontal a -> tmp
            const uint32_t* s = a + static_cast<size_t>(y) * w;
            uint32_t* d = tmp + static_cast<size_t>(y) * w;
            int32_t sr = 0, sg = 0, sb = 0;
            for (int32_t i = -rad; i <= rad; ++i) {
                uint32_t p = s[kstd::clamp_i32(i, 0, w - 1)];
                sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
            }
            for (int32_t x = 0; x < w; ++x) {
                d[x] = (((static_cast<uint32_t>(sr) * inv) >> 16) << 16) |
                       (((static_cast<uint32_t>(sg) * inv) >> 16) << 8)  |
                        ((static_cast<uint32_t>(sb) * inv) >> 16);
                uint32_t po = s[kstd::clamp_i32(x - rad, 0, w - 1)];
                uint32_t pn = s[kstd::clamp_i32(x + rad + 1, 0, w - 1)];
                sr += static_cast<int32_t>((pn >> 16) & 255) - static_cast<int32_t>((po >> 16) & 255);
                sg += static_cast<int32_t>((pn >> 8) & 255) - static_cast<int32_t>((po >> 8) & 255);
                sb += static_cast<int32_t>(pn & 255) - static_cast<int32_t>(po & 255);
            }
        }
        if (w <= 512) {
            // Passo vertical por linhas (cache-friendly): le tmp e escreve a sequencialmente.
            int32_t sr[512], sg[512], sb[512];
            for (int32_t x = 0; x < w; ++x) sr[x] = sg[x] = sb[x] = 0;
            for (int32_t i = -rad; i <= rad; ++i) {
                const uint32_t* row = tmp + static_cast<size_t>(kstd::clamp_i32(i, 0, h - 1)) * w;
                for (int32_t x = 0; x < w; ++x) {
                    uint32_t p = row[x];
                    sr[x] += (p >> 16) & 255; sg[x] += (p >> 8) & 255; sb[x] += p & 255;
                }
            }
            for (int32_t y = 0; y < h; ++y) {
                uint32_t* dst = a + static_cast<size_t>(y) * w;
                const uint32_t* ro = tmp + static_cast<size_t>(kstd::clamp_i32(y - rad, 0, h - 1)) * w;
                const uint32_t* rn = tmp + static_cast<size_t>(kstd::clamp_i32(y + rad + 1, 0, h - 1)) * w;
                for (int32_t x = 0; x < w; ++x) {
                    dst[x] = (((static_cast<uint32_t>(sr[x]) * inv) >> 16) << 16) |
                             (((static_cast<uint32_t>(sg[x]) * inv) >> 16) << 8)  |
                              ((static_cast<uint32_t>(sb[x]) * inv) >> 16);
                    uint32_t po = ro[x], pn = rn[x];
                    sr[x] += static_cast<int32_t>((pn >> 16) & 255) - static_cast<int32_t>((po >> 16) & 255);
                    sg[x] += static_cast<int32_t>((pn >> 8) & 255) - static_cast<int32_t>((po >> 8) & 255);
                    sb[x] += static_cast<int32_t>(pn & 255) - static_cast<int32_t>(po & 255);
                }
            }
            return;
        }
        for (int32_t x = 0; x < w; ++x) { // fallback para larguras > 512
            int32_t sr = 0, sg = 0, sb = 0;
            for (int32_t i = -rad; i <= rad; ++i) {
                uint32_t p = tmp[static_cast<size_t>(kstd::clamp_i32(i, 0, h - 1)) * w + x];
                sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
            }
            for (int32_t y = 0; y < h; ++y) {
                a[static_cast<size_t>(y) * w + x] = (((static_cast<uint32_t>(sr) * inv) >> 16) << 16) |
                                                    (((static_cast<uint32_t>(sg) * inv) >> 16) << 8)  |
                                                     ((static_cast<uint32_t>(sb) * inv) >> 16);
                uint32_t po = tmp[static_cast<size_t>(kstd::clamp_i32(y - rad, 0, h - 1)) * w + x];
                uint32_t pn = tmp[static_cast<size_t>(kstd::clamp_i32(y + rad + 1, 0, h - 1)) * w + x];
                sr += static_cast<int32_t>((pn >> 16) & 255) - static_cast<int32_t>((po >> 16) & 255);
                sg += static_cast<int32_t>((pn >> 8) & 255) - static_cast<int32_t>((po >> 8) & 255);
                sb += static_cast<int32_t>(pn & 255) - static_cast<int32_t>(po & 255);
            }
        }
    }

    static uint32_t bilinear(const uint32_t* s, int32_t w, int32_t i, int32_t j, uint32_t fx, uint32_t fy) {
        uint32_t p00 = s[j * w + i], p10 = s[j * w + i + 1], p01 = s[(j + 1) * w + i], p11 = s[(j + 1) * w + i + 1];
        uint32_t top = pix::lerp(p00, p10, fx), bot = pix::lerp(p01, p11, fx);
        return pix::lerp(top, bot, fy) | 0xFF000000u;
    }
    static uint32_t bilinear_argb(const uint32_t* s, int32_t stride, int32_t i, int32_t j, bool nx, bool ny, uint32_t fx, uint32_t fy) {
        uint32_t p00 = s[j * stride + i];
        uint32_t p10 = nx ? s[j * stride + i + 1] : p00;
        uint32_t p01 = ny ? s[(j + 1) * stride + i] : p00;
        uint32_t p11 = (nx && ny) ? s[(j + 1) * stride + i + 1] : p01;
        return pix::lerp4(pix::lerp4(p00, p10, fx), pix::lerp4(p01, p11, fx), fy);
    }

    bool in_screen(int32_t x, int32_t y) const {
        return x >= 0 && y >= 0 && x < static_cast<int32_t>(fb_.width) && y < static_cast<int32_t>(fb_.height);
    }

    void build_cursors();

    // Agrupa as linhas alteradas em faixas (uniao dos intervalos em x) e
    // copia cada faixa com uma chamada: cada Blt do virtio-gpu custa dois
    // comandos ao host (transferencia + flush), entao poucas faixas grandes
    // saem mais baratas que uma chamada por linha. Ate 8 linhas iguais entre
    // duas alteradas continuam na mesma faixa; uma faixa tem no maximo 128.
    // Pixel logico (x, y) -> posicao fisica.
    void to_phys(int32_t x, int32_t y, int32_t& px, int32_t& py) const {
        const int32_t pw = static_cast<int32_t>(phys_.width), ph = static_cast<int32_t>(phys_.height);
        switch (rot_) {
            case 1: px = pw - 1 - y; py = x; break;
            case 2: px = pw - 1 - x; py = ph - 1 - y; break;
            case 3: px = y; py = ph - 1 - x; break;
            default: px = x; py = y; break;
        }
    }
    // Tela girada com framebuffer linear: cada trecho alterado de uma linha
    // logica vira uma coluna (90/270) ou uma linha invertida (180) na VRAM,
    // sempre com escritas alinhadas de 32 bits (memoria Device no ARM).
    void present_rotated(int32_t y0, int32_t y1) {
        y0 = kstd::max_i32(0, y0);
        y1 = kstd::min_i32(static_cast<int32_t>(fb_.height), y1);
        auto* vram = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(phys_.base_addr));
        const uint32_t w = fb_.width, pitch = phys_.pixels_per_scanline;
        const bool swap = phys_.pixel_order == PixelOrder::RGBX;
        for (int32_t y = y0; y < y1; ++y) {
            uint32_t* src = back_ + static_cast<size_t>(y) * w;
            uint32_t* shd = shadow_ + static_cast<size_t>(y) * w;
            size_t first = pix::first_diff(src, shd, w);
            if (first >= w) continue;
            size_t last = pix::last_diff(src, shd, first, w);
            for (size_t x = first; x < last; ++x) {
                int32_t px, py;
                to_phys(static_cast<int32_t>(x), y, px, py);
                uint32_t v = src[x];
                vram[static_cast<size_t>(py) * pitch + static_cast<size_t>(px)] = swap ? pix::swap_rb(v) : v;
            }
            memcpy(shd + first, src + first, (last - first) * 4);
            ++present_rows_;
        }
    }

    void present_blt(int32_t y0, int32_t y1) {
        present_blits_ = 0;
        y0 = kstd::max_i32(0, y0);
        y1 = kstd::min_i32(static_cast<int32_t>(fb_.height), y1);
        const uint32_t w = fb_.width;
        int32_t by0 = -1, by1 = 0, gap = 0;
        size_t bx0 = w, bx1 = 0;
        auto flush = [&] {
            if (by0 >= 0 && bx1 > bx0 && rot_ && physbuf_) {
                // Faixa logica [bx0,bx1) x [by0,by1) -> retangulo fisico no quadro extra.
                int32_t ax, ay, bx, byy;
                to_phys(static_cast<int32_t>(bx0), by0, ax, ay);
                to_phys(static_cast<int32_t>(bx1) - 1, by1 - 1, bx, byy);
                int32_t X0 = kstd::min_i32(ax, bx), X1 = kstd::max_i32(ax, bx) + 1;
                int32_t Y0 = kstd::min_i32(ay, byy), Y1 = kstd::max_i32(ay, byy) + 1;
                const uint32_t pw = phys_.width;
                for (int32_t yy = by0; yy < by1; ++yy)
                    for (size_t xx = bx0; xx < bx1; ++xx) {
                        int32_t px, py;
                        to_phys(static_cast<int32_t>(xx), yy, px, py);
                        physbuf_[static_cast<size_t>(py) * pw + static_cast<size_t>(px)] = back_[static_cast<size_t>(yy) * w + xx];
                    }
                blt_(physbuf_, pw, static_cast<uint32_t>(X0), static_cast<uint32_t>(Y0),
                     static_cast<uint32_t>(X1 - X0), static_cast<uint32_t>(Y1 - Y0));
                ++present_blits_;
            } else if (by0 >= 0 && bx1 > bx0) {
                blt_(back_, w, static_cast<uint32_t>(bx0), static_cast<uint32_t>(by0),
                     static_cast<uint32_t>(bx1 - bx0), static_cast<uint32_t>(by1 - by0));
                ++present_blits_;
            }
            by0 = -1; bx0 = w; bx1 = 0; gap = 0;
        };
        for (int32_t y = y0; y < y1; ++y) {
            uint32_t* src = back_ + static_cast<size_t>(y) * w;
            size_t first = 0, last = w;
            if (shadow_) {
                uint32_t* shd = shadow_ + static_cast<size_t>(y) * w;
                first = pix::first_diff(src, shd, w);
                if (first >= w) { if (by0 >= 0 && ++gap > 8) flush(); continue; }
                last = pix::last_diff(src, shd, first, w);
                memcpy(shd + first, src + first, (last - first) * 4);
            }
            ++present_rows_;
            if (by0 < 0) by0 = y;
            gap = 0;
            by1 = y + 1;
            if (first < bx0) bx0 = first;
            if (last > bx1) bx1 = last;
            if (by1 - by0 >= 128) flush();
        }
        flush();
    }

    FramebufferInfo fb_{};
    FramebufferInfo phys_{};          // framebuffer fisico (fb_ e o logico, girado)
    MemoryManager*  mm_ = nullptr;
    uint32_t* physbuf_ = nullptr;     // quadro fisico para GOP.Blt com rotacao
    int       rot_ = 0;
    uint32_t* back_   = nullptr;
    uint32_t* shadow_ = nullptr;
    uint32_t* wall_   = nullptr;
    uint32_t* mica_   = nullptr;
    bool      mica_ready_ = false;
    uint32_t* small_a_ = nullptr;
    uint32_t* small_b_ = nullptr;
    int32_t   sw_ = 0, sh_ = 0;
    uint32_t* target_ = nullptr;
    uint32_t  stride_ = 0;
    int32_t   scale_  = 1;
    Rect      clip_{0, 0, 0, 0};
    uint32_t  present_rows_ = 0;
    uint32_t  present_blits_ = 0;
    uint64_t  driver_upload_rows_ = 0; // linhas levadas a tela pelo driver (blt_upload)
    BltFn     blt_ = nullptr;
    // [GPU-HD5500] Driver nativo ligado (nullptr = caminho GOP/SIMD de sempre).
    intel_gpu::BroadwellGpu* gpu_ = nullptr;
    bool      gpu_attached_ = false;
    uint32_t* cursor_buf_ = nullptr;   // buffer fisico 64x64 ARGB do cursor HW
    uint32_t  cursor_phys_ = 0;        // endereco programado no CURBASE_A
    bool      hw_cursor_on_ = false;   // CURCNTR habilitado no momento (G-04: o buffer sobrevive ao disable)
    bool      hw_cursor_visible_ = false;
    CursorKind hw_cursor_kind_ = CursorKind::ARROW;
    bool      cur_saved_ = false;
    int32_t   cur_x_ = 0, cur_y_ = 0, cur_w_ = 0, cur_h_ = 0;
    CursorKind cur_kind_ = CursorKind::ARROW;
    uint32_t  under_[CUR_MAX * CUR_MAX]{};
    CursorImg cursors_[static_cast<int>(CursorKind::COUNT)]{};
    dfx::Processor fx_{};
    dfx::Zoom  zoom_{};
    int32_t   zoom_cx_ = 0, zoom_cy_ = 0;
    uint32_t* post_ = nullptr;
    size_t    post_px_ = 0;
    bool      fx_full_ = false;
    bool      zoom_smooth_ = true;
};

#include "wallpaper.hpp"

