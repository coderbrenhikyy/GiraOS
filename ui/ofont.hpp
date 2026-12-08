#pragma once
// Rasterizador de contornos do GiraOS (fontes Inter, JetBrains Mono e Source
// Serif 4, convertidas por tools/gen_fonts.py para ui/font_faces.hpp).
//
//  * Contornos quadraticos no estilo TrueType (pontos dentro/fora da curva).
//  * Cobertura por AREA EXATA com acumulacao de area assinada: cada segmento
//    deposita a area que cobre em cada pixel; uma soma acumulada por linha da
//    a cobertura final (anti-aliasing correto, sem amostragem multipla).
//  * "Hinting leve": a altura-x cai num numero inteiro de pixels nos corpos
//    pequenos (texto nitido sem distorcer o desenho), linha de base inteira.
//  * Posicionamento subpixel horizontal em 1/4 de pixel e kerning por pares.
#if __has_include("font_faces.hpp")
#include "font_faces.hpp"
#else
#include "../include/types.hpp"
namespace gfont::faces {
struct OGlyph { uint16_t cp; uint16_t adv; int16_t x0, y0, x1, y1; uint32_t off; };
struct OKern  { uint32_t pair; int16_t v; };
struct OFace  {
    const char* family; uint16_t weight; uint16_t upem;
    int16_t asc, desc, gap, cap, xh;
    const OGlyph* glyphs; uint32_t nglyphs;
    const int16_t* out; uint32_t nout;
    const OKern* kern; uint32_t nkern;
};
constexpr uint32_t TNUM_BASE = 0xE000u;
enum FaceId : uint8_t {
    SANS_300 = 0, SANS_400 = 1, SANS_500 = 2, SANS_600 = 3, SANS_700 = 4,
    MONO_400 = 5, MONO_700 = 6, SERIF_400 = 7, SERIF_700 = 8, FACE_COUNT = 9
};
inline constexpr OFace FACES[FACE_COUNT] = {
    {"GiraSans", 300, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraSans", 400, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraSans", 500, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraSans", 600, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraSans", 700, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraMono", 400, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraMono", 700, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraSerif", 400, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
    {"GiraSerif", 700, 1000, 800, -200, 0, 700, 500, nullptr, 0, nullptr, 0, nullptr, 0},
};
} // namespace gfont::faces
#endif

namespace gfont::outline {

using faces::OFace;
using faces::OGlyph;

inline const OGlyph* find_glyph(const OFace& f, uint32_t cp) {
    if (cp > 0xFFFF) return nullptr;
    uint32_t lo = 0, hi = f.nglyphs;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint16_t c = f.glyphs[mid].cp;
        if (c == cp) return &f.glyphs[mid];
        if (c < cp) lo = mid + 1; else hi = mid;
    }
    return nullptr;
}

// Ajuste de kerning (unidades da fonte) para o par (a, b); 0 se nao houver.
inline int32_t kern_units(const OFace& f, uint32_t a, uint32_t b) {
    if (!f.nkern || a > 0xFFFF || b > 0xFFFF) return 0;
    uint32_t key = (a << 16) | b;
    uint32_t lo = 0, hi = f.nkern;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint32_t k = f.kern[mid].pair;
        if (k == key) return f.kern[mid].v;
        if (k < key) lo = mid + 1; else hi = mid;
    }
    return 0;
}

// Escalas usadas para desenhar um corpo: horizontal (k) e vertical (ky, com a
// altura-x arredondada para pixels inteiros ate 26 px).
struct Scale { float k, ky; };
inline Scale scale_for(const OFace& f, float size) {
    Scale s{size / static_cast<float>(f.upem), 0};
    s.ky = s.k;
    if (size <= 26.0f && f.xh > 0) {
        float xh = f.xh * s.k;
        float target = static_cast<float>(static_cast<int32_t>(xh + 0.5f));
        if (target >= 3.0f) {
            float r = target / xh;
            if (r > 0.92f && r < 1.08f) s.ky = s.k * r;
        }
    }
    return s;
}

// Acumulador de area assinada (w colunas uteis + 2 de guarda por linha).
class Raster {
public:
    void begin(float* buf, int32_t w, int32_t h) {
        a_ = buf; w_ = w; h_ = h; stride_ = w + 2;
        for (int32_t i = 0; i < stride_ * h_; ++i) a_[i] = 0.0f;
    }
    void line(float x0, float y0, float x1, float y1) {
        if (y0 == y1) return;
        float dir = 1.0f;
        if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1.0f; }
        float dxdy = (x1 - x0) / (y1 - y0);
        float x = x0;
        if (y0 < 0.0f) { x -= y0 * dxdy; y0 = 0.0f; }
        int32_t ystart = static_cast<int32_t>(y0);
        int32_t yend = static_cast<int32_t>(y1);
        if (static_cast<float>(yend) < y1) ++yend;
        if (yend > h_) yend = h_;
        for (int32_t y = ystart; y < yend; ++y) {
            float* row = a_ + y * stride_;
            float ytop = static_cast<float>(y) > y0 ? static_cast<float>(y) : y0;
            float ybot = static_cast<float>(y + 1) < y1 ? static_cast<float>(y + 1) : y1;
            float dy = ybot - ytop;
            float xnext = x + dxdy * dy;
            float d = dy * dir;
            float xa = x < xnext ? x : xnext, xb = x < xnext ? xnext : x;
            if (xa < 0.0f) xa = 0.0f;
            if (xb < 0.0f) xb = 0.0f;
            float fl = floorf_(xa);
            int32_t x0i = static_cast<int32_t>(fl);
            float cb = ceilf_(xb);
            int32_t x1i = static_cast<int32_t>(cb);
            if (x0i > w_) x0i = w_;
            if (x1i > w_ + 1) x1i = w_ + 1;
            if (x1i <= x0i + 1) {
                float xm = 0.5f * (x + xnext) - fl;
                row[x0i] += d - d * xm;
                row[x0i + 1] += d * xm;
            } else {
                float s = 1.0f / (xb - xa);
                float x0f = xa - fl;
                float a0 = 0.5f * s * (1.0f - x0f) * (1.0f - x0f);
                float x1f = xb - cb + 1.0f;
                float am = 0.5f * s * x1f * x1f;
                row[x0i] += d * a0;
                if (x1i == x0i + 2) {
                    row[x0i + 1] += d * (1.0f - a0 - am);
                } else {
                    float a1 = s * (1.5f - x0f);
                    row[x0i + 1] += d * (a1 - a0);
                    for (int32_t xi = x0i + 2; xi < x1i - 1; ++xi) row[xi] += d * s;
                    float a2 = a1 + static_cast<float>(x1i - x0i - 3) * s;
                    row[x1i - 1] += d * (1.0f - a2 - am);
                }
                row[x1i] += d * am;
            }
            x = xnext;
        }
    }
    void quad(float x0, float y0, float cx, float cy, float x1, float y1) {
        float ddx = x0 - 2.0f * cx + x1, ddy = y0 - 2.0f * cy + y1;
        float dev = ddx * ddx + ddy * ddy;
        if (dev < 0.333f) { line(x0, y0, x1, y1); return; }
        // numero de segmentos ~ raiz quarta da curvatura (erro < 1/10 px)
        float t = 3.0f * dev;
        float r = t;
        for (int i = 0; i < 6; ++i) r = 0.5f * (r + t / r);   // sqrt
        float r2 = r;
        for (int i = 0; i < 6; ++i) r2 = 0.5f * (r2 + r / r2); // sqrt(sqrt)
        int32_t n = 1 + static_cast<int32_t>(r2);
        if (n > 32) n = 32;
        float px = x0, py = y0;
        for (int32_t i = 1; i <= n; ++i) {
            float tt = static_cast<float>(i) / static_cast<float>(n);
            float mt = 1.0f - tt;
            float qx = mt * mt * x0 + 2.0f * mt * tt * cx + tt * tt * x1;
            float qy = mt * mt * y0 + 2.0f * mt * tt * cy + tt * tt * y1;
            line(px, py, qx, qy);
            px = qx; py = qy;
        }
    }
    // Converte a area acumulada em cobertura 8 bits (com a curva de contraste).
    void resolve(uint8_t* dst, const uint8_t* lut) const {
        for (int32_t y = 0; y < h_; ++y) {
            const float* row = a_ + y * stride_;
            float acc = 0.0f;
            for (int32_t x = 0; x < w_; ++x) {
                acc += row[x];
                float c = acc < 0 ? -acc : acc;
                if (c > 1.0f) c = 1.0f;
                dst[y * w_ + x] = lut[static_cast<int32_t>(c * 255.0f + 0.5f)];
            }
        }
    }
private:
    static float floorf_(float v) { int32_t i = static_cast<int32_t>(v); return static_cast<float>(i) > v ? static_cast<float>(i - 1) : static_cast<float>(i); }
    static float ceilf_(float v) { int32_t i = static_cast<int32_t>(v); return static_cast<float>(i) < v ? static_cast<float>(i + 1) : static_cast<float>(i); }
    float* a_ = nullptr;
    int32_t w_ = 0, h_ = 0, stride_ = 0;
};

// Percorre os contornos de um glifo ja transformados para pixels
// (origem no canto superior esquerdo do bitmap) e alimenta o rasterizador.
inline void draw_glyph(Raster& r, const OFace& f, const OGlyph& g, Scale s, float ox, float base_y) {
    const int16_t* p = f.out + g.off;
    int32_t ncont = *p++;
    for (int32_t c = 0; c < ncont; ++c) {
        int32_t n = *p++;
        const int16_t* pts = p;
        p += n * 2;
        if (n < 2) continue;
        auto px = [&](int32_t i) { return ox + static_cast<float>(pts[i * 2] >> 1) * s.k; };
        auto py = [&](int32_t i) { return base_y - static_cast<float>(pts[i * 2 + 1]) * s.ky; };
        auto on = [&](int32_t i) { return (pts[i * 2] & 1) != 0; };
        // ponto inicial: o primeiro ponto na curva (ou o meio entre dois de controle)
        int32_t first = -1;
        for (int32_t i = 0; i < n; ++i) if (on(i)) { first = i; break; }
        float sx, sy;
        if (first >= 0) { sx = px(first); sy = py(first); }
        else { first = 0; sx = (px(0) + px(1)) * 0.5f; sy = (py(0) + py(1)) * 0.5f; }
        float cx = sx, cy = sy;
        bool have_ctrl = false;
        float qx = 0, qy = 0;
        for (int32_t k = 1; k <= n; ++k) {
            int32_t i = (first + k) % n;
            float x = px(i), y = py(i);
            if (on(i)) {
                if (have_ctrl) r.quad(cx, cy, qx, qy, x, y); else r.line(cx, cy, x, y);
                cx = x; cy = y; have_ctrl = false;
            } else {
                if (have_ctrl) {
                    float mx = (qx + x) * 0.5f, my = (qy + y) * 0.5f;
                    r.quad(cx, cy, qx, qy, mx, my);
                    cx = mx; cy = my;
                }
                qx = x; qy = y; have_ctrl = true;
            }
        }
        if (have_ctrl) r.quad(cx, cy, qx, qy, sx, sy);
        else if (cx != sx || cy != sy) r.line(cx, cy, sx, sy);
    }
}

} // namespace gfont::outline

