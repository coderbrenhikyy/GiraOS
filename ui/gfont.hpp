#pragma once
// Motor de fonte vetorial do GiraOS Elite 1.0 (GiraSans / GiraMono / icones).
//
//  * Glifos descritos por tracos (font_data.hpp) sao convertidos para pixels
//    no tamanho pedido e rasterizados por campo de distancia: cobertura exata
//    das bordas (anti-aliasing), uniao natural de tracos e juncoes redondas.
//  * Hinting vertical: linha de base, altura-x, altura das maiusculas e
//    descendentes caem no centro (ou na borda, para tracos de largura par) de
//    uma linha de pixels; hastes verticais sao alinhadas horizontalmente.
//  * 4 pesos, qualquer tamanho, variante monoespacada e acentos compostos.
//  * Cache de bitmaps de cobertura (8 bits) em arena propria.
//  * Fontes de contorno (Inter / JetBrains Mono / Source Serif 4, ui/ofont.hpp)
//    sao o padrao da interface; a GiraSans autoral continua disponivel em
//    Ajustes e cobre os simbolos que as fontes de contorno nao tem.
#include "font_data.hpp"
#include "icon_data.hpp"
#include "ofont.hpp"

namespace gfont {

enum class Weight : uint8_t { REGULAR = 0, MEDIUM = 1, SEMIBOLD = 2, BOLD = 3, LIGHT = 4 };

enum class Family : uint8_t { UI = 0, SERIF = 1 };

struct Font {
    uint16_t size = 14;              // corpo em pixels (1 em)
    Weight   weight = Weight::REGULAR;
    bool     mono = false;
    Family   family = Family::UI;
    bool     tnum = false;           // algarismos de largura fixa (relogios, contadores)
};

struct Metrics {
    int32_t ascent;    // do topo da linha ate a linha de base
    int32_t descent;
    int32_t line;      // altura da linha
    int32_t cap;       // altura das maiusculas em pixels
    int32_t xh;        // altura-x
};

struct Glyph {
    int16_t  left, top;   // deslocamento do bitmap: x a partir da caneta, linhas acima da base
    uint16_t w, h;
    int16_t  adv;
    uint32_t off;         // posicao na arena
};

inline float fsqrt(float x) { return x > 0 ? __builtin_sqrtf(x) : 0.0f; }
inline float fabsf_(float x) { return x < 0 ? -x : x; }
inline int32_t iround(float x) { return static_cast<int32_t>(x >= 0 ? x + 0.5f : x - 0.5f); }
inline int32_t ifloor(float x) { int32_t i = static_cast<int32_t>(x); return (static_cast<float>(i) > x) ? i - 1 : i; }

// seno/cosseno em float (graus), suficientes para achatar arcos.
inline void sincos_deg(float deg, float& s, float& c) {
    constexpr float PI = 3.14159265358979f;
    float r = deg * (PI / 180.0f);
    while (r > PI) r -= 2 * PI;
    while (r < -PI) r += 2 * PI;
    auto sin_core = [](float x) {
        float x2 = x * x;
        return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
    };
    s = sin_core(r);
    float rc = r + PI / 2;
    if (rc > PI) rc -= 2 * PI;
    c = sin_core(rc);
}

// ------------------------------------------------------------------ forma em pixels
struct Shape {
    static constexpr int MAX_SEG = 640, MAX_DISC = 24, MAX_POLY = 6, MAX_PV = 96;
    struct Seg { float ax, ay, dx, dy, inv; };
    struct Disc { float cx, cy, r; };
    struct Poly { int first, n; };
    Seg   seg[MAX_SEG];
    Disc  disc[MAX_DISC];
    Poly  poly[MAX_POLY];
    float pv[MAX_PV * 2];
    int   nseg = 0, ndisc = 0, npoly = 0, npv = 0;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;

    void grow(float x, float y, float pad) {
        if (x - pad < minx) minx = x - pad;
        if (y - pad < miny) miny = y - pad;
        if (x + pad > maxx) maxx = x + pad;
        if (y + pad > maxy) maxy = y + pad;
    }
    void line(float ax, float ay, float bx, float by) {
        if (nseg >= MAX_SEG) return;
        Seg& s = seg[nseg++];
        s.ax = ax; s.ay = ay; s.dx = bx - ax; s.dy = by - ay;
        float l2 = s.dx * s.dx + s.dy * s.dy;
        s.inv = l2 > 1e-6f ? 1.0f / l2 : 0.0f;
    }
};

// Transformacao unidades -> pixels (y para baixo, origem = centro do pixel da base).
struct Xform {
    float k = 0.014f;      // pixels por unidade
    float sx = 1.0f;       // compressao horizontal (mono)
    float ox = 0, oy = 0;  // origem em pixels
    float ay[5] = {-200, 0, 500, 700, 740};
    float py[5] = {0, 0, 0, 0, 0};
    bool  hint = true;

    void setup(float size, bool hinting) {
        k = size / 1000.0f;
        hint = hinting;
        for (int i = 0; i < 5; ++i) {
            float v = ay[i] * k;
            py[i] = hinting ? static_cast<float>(iround(v)) : v;
        }
        if (py[4] < py[3]) py[4] = py[3];
    }
    float map_y(float yu) const {
        if (!hint) return oy - yu * k;
        float p;
        if (yu <= ay[0]) p = py[0] + (yu - ay[0]) * k;
        else if (yu >= ay[4]) p = py[4] + (yu - ay[4]) * k;
        else {
            int i = 0;
            while (i < 3 && yu > ay[i + 1]) ++i;
            float t = (yu - ay[i]) / (ay[i + 1] - ay[i]);
            p = py[i] + (py[i + 1] - py[i]) * t;
        }
        return oy - p;
    }
    float map_x(float xu) const { return ox + xu * k * sx; }
};

// ------------------------------------------------------------------ interprete da linguagem de tracos
class PathParser {
public:
    PathParser(const char* s) : p_(s) {}
    bool cmd(char& c) {
        skip();
        if (!*p_) return false;
        c = *p_++;
        return true;
    }
    float num() {
        skip();
        bool neg = false;
        if (*p_ == '-') { neg = true; ++p_; }
        float v = 0;
        while (*p_ >= '0' && *p_ <= '9') v = v * 10 + static_cast<float>(*p_++ - '0');
        return neg ? -v : v;
    }
private:
    void skip() { while (*p_ == ' ') ++p_; }
    const char* p_;
};

inline void add_path(Shape& sh, const char* path, const Xform& xf, float dxu, float dyu, float hw, float disc_scale) {
    PathParser pp(path);
    char c;
    float cx = 0, cy = 0; // posicao atual (unidades)
    auto P = [&](float xu, float yu, float& px, float& py) { px = xf.map_x(xu + dxu); py = xf.map_y(yu + dyu); };
    auto seg_u = [&](float x0, float y0, float x1, float y1) {
        float ax, ay, bx, by;
        P(x0, y0, ax, ay); P(x1, y1, bx, by);
        sh.line(ax, ay, bx, by);
        sh.grow(ax, ay, hw); sh.grow(bx, by, hw);
    };
    auto steps_for = [&](float len_units) {
        int n = iround(len_units * xf.k / 2.0f);
        return n < 4 ? 4 : (n > 40 ? 40 : n);
    };
    while (pp.cmd(c)) {
        if (c == 'M') { cx = pp.num(); cy = pp.num(); }
        else if (c == 'L') { float x = pp.num(), y = pp.num(); seg_u(cx, cy, x, y); cx = x; cy = y; }
        else if (c == 'Q') {
            float qx = pp.num(), qy = pp.num(), x = pp.num(), y = pp.num();
            int n = steps_for(fabsf_(qx - cx) + fabsf_(qy - cy) + fabsf_(x - qx) + fabsf_(y - qy));
            float lx = cx, ly = cy;
            for (int i = 1; i <= n; ++i) {
                float t = static_cast<float>(i) / static_cast<float>(n), u = 1 - t;
                float nx = u * u * cx + 2 * u * t * qx + t * t * x, ny = u * u * cy + 2 * u * t * qy + t * t * y;
                seg_u(lx, ly, nx, ny); lx = nx; ly = ny;
            }
            cx = x; cy = y;
        } else if (c == 'C') {
            float x1 = pp.num(), y1 = pp.num(), x2 = pp.num(), y2 = pp.num(), x = pp.num(), y = pp.num();
            int n = steps_for(fabsf_(x1 - cx) + fabsf_(y1 - cy) + fabsf_(x2 - x1) + fabsf_(y2 - y1) + fabsf_(x - x2) + fabsf_(y - y2));
            float lx = cx, ly = cy;
            for (int i = 1; i <= n; ++i) {
                float t = static_cast<float>(i) / static_cast<float>(n), u = 1 - t;
                float nx = u * u * u * cx + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x;
                float ny = u * u * u * cy + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y;
                seg_u(lx, ly, nx, ny); lx = nx; ly = ny;
            }
            cx = x; cy = y;
        } else if (c == 'A' || c == 'O') {
            float ecx = pp.num(), ecy = pp.num(), rx = pp.num(), ry = pp.num();
            float a0 = 0, a1 = 360;
            if (c == 'A') { a0 = pp.num(); a1 = pp.num(); }
            float span = a1 - a0;
            int n = steps_for((rx > ry ? rx : ry) * 3.1416f * fabsf_(span) / 180.0f);
            if (n < 8) n = 8;
            float s, co;
            sincos_deg(a0, s, co);
            float lx = ecx + rx * co, ly = ecy + ry * s;
            for (int i = 1; i <= n; ++i) {
                sincos_deg(a0 + span * static_cast<float>(i) / static_cast<float>(n), s, co);
                float nx = ecx + rx * co, ny = ecy + ry * s;
                seg_u(lx, ly, nx, ny); lx = nx; ly = ny;
            }
            cx = lx; cy = ly;
        } else if (c == 'D') {
            float x = pp.num(), y = pp.num(), r = pp.num();
            if (sh.ndisc < Shape::MAX_DISC) {
                float px, py;
                P(x, y, px, py);
                float rp = r * xf.k * disc_scale;
                if (rp < 0.9f) rp = 0.9f;
                sh.disc[sh.ndisc++] = {px, py, rp};
                sh.grow(px, py, rp + 1);
            }
        } else if (c == 'P') {
            int n = static_cast<int>(pp.num());
            if (sh.npoly < Shape::MAX_POLY && sh.npv + n <= Shape::MAX_PV) {
                sh.poly[sh.npoly++] = {sh.npv, n};
                for (int i = 0; i < n; ++i) {
                    float x = pp.num(), y = pp.num(), px, py;
                    P(x, y, px, py);
                    sh.pv[(sh.npv + i) * 2] = px;
                    sh.pv[(sh.npv + i) * 2 + 1] = py;
                    sh.grow(px, py, 1);
                }
                sh.npv += n;
            } else {
                for (int i = 0; i < n * 2; ++i) (void)pp.num();
            }
        } else {
            // comando desconhecido: ignora (defensivo)
        }
    }
}

inline float coverage(const Shape& sh, float x, float y, float hw) {
    float best = 0;
    // tracos: distancia ao segmento mais proximo
    float dmin2 = 1e18f;
    for (int i = 0; i < sh.nseg; ++i) {
        const Shape::Seg& s = sh.seg[i];
        float px = x - s.ax, py = y - s.ay;
        float t = (px * s.dx + py * s.dy) * s.inv;
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        float ex = px - s.dx * t, ey = py - s.dy * t;
        float d2 = ex * ex + ey * ey;
        if (d2 < dmin2) dmin2 = d2;
    }
    if (sh.nseg) {
        float c = hw + 0.5f - fsqrt(dmin2);
        if (c > best) best = c;
    }
    for (int i = 0; i < sh.ndisc; ++i) {
        const Shape::Disc& d = sh.disc[i];
        float ex = x - d.cx, ey = y - d.cy;
        float c = d.r + 0.5f - fsqrt(ex * ex + ey * ey);
        if (c > best) best = c;
    }
    for (int p = 0; p < sh.npoly; ++p) {
        const float* v = sh.pv + sh.poly[p].first * 2;
        int n = sh.poly[p].n;
        bool inside = false;
        float ed = 1e18f;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            float xi = v[i * 2], yi = v[i * 2 + 1], xj = v[j * 2], yj = v[j * 2 + 1];
            if (((yi > y) != (yj > y)) && (x < (xj - xi) * (y - yi) / (yj - yi) + xi)) inside = !inside;
            float dx = xj - xi, dy = yj - yi;
            float l2 = dx * dx + dy * dy;
            float t = l2 > 0 ? ((x - xi) * dx + (y - yi) * dy) / l2 : 0;
            t = t < 0 ? 0 : (t > 1 ? 1 : t);
            float ex = x - xi - dx * t, ey = y - yi - dy * t;
            float d2 = ex * ex + ey * ey;
            if (d2 < ed) ed = d2;
        }
        float d = fsqrt(ed);
        float c = inside ? 0.5f + d : 0.5f - d;
        if (c > best) best = c;
    }
    return best > 1 ? 1 : best;
}

// ------------------------------------------------------------------ motor com cache
class Engine {
public:
    static constexpr uint32_t SLOTS = 16384;
    static constexpr int32_t  SCRATCH = 520;   // maior glifo de contorno: 520 x 520 px

    void init(uint8_t* arena, size_t bytes) {
        arena_ = arena;
        cap_ = bytes;
        clear();
        build_index();
        // Curva de contraste: reforca levemente as bordas (texto mais nitido).
        for (int i = 0; i < 256; ++i) {
            float c = static_cast<float>(i) / 255.0f;
            float v = 1.0f - (1.0f - c) * (1.0f - c) * 0.35f - (1.0f - c) * 0.65f;
            v = c * 0.55f + v * 0.45f;
            int o = iround(v * 255.0f);
            lut_[i] = static_cast<uint8_t>(o < 0 ? 0 : (o > 255 ? 255 : o));
        }
        lut_[0] = 0;
        // Contornos: cobertura por area exata; leve reforco das meias-tintas.
        for (int i = 0; i < 256; ++i) {
            float c = static_cast<float>(i) / 255.0f;
            float v = c + 0.28f * c * (1.0f - c);
            lut_o_[i] = static_cast<uint8_t>(iround(v * 255.0f));
        }
    }
    // Fontes de contorno na interface (true = Inter/JetBrains Mono; false = GiraSans/GiraMono).
    void set_outline(bool ui, bool mono) {
        if (ui == outline_ui_ && mono == outline_mono_) return;
        outline_ui_ = ui; outline_mono_ = mono;
        clear();
    }
    bool outline_ui() const { return outline_ui_; }

    // Face de contorno usada para a fonte f (nullptr = motor de tracos GiraSans).
    const faces::OFace* face_for(const Font& f) const {
        using namespace faces;
        bool heavy = f.weight == Weight::BOLD || f.weight == Weight::SEMIBOLD;
        if (f.mono) return outline_mono_ ? &FACES[heavy ? MONO_700 : MONO_400] : nullptr;
        if (f.family == Family::SERIF) return &FACES[heavy ? SERIF_700 : SERIF_400];
        if (!outline_ui_) return nullptr;
        switch (f.weight) {
            case Weight::LIGHT:    return &FACES[SANS_300];
            case Weight::MEDIUM:   return &FACES[SANS_500];
            case Weight::SEMIBOLD: return &FACES[SANS_600];
            case Weight::BOLD:     return &FACES[SANS_700];
            default:               return &FACES[SANS_400];
        }
    }
    // Glifo de contorno (aplica algarismos tabulares); nullptr = usar GiraSans.
    const faces::OGlyph* oglyph(const faces::OFace* face, uint32_t& cp, const Font& f) const {
        if (!face) return nullptr;
        if (f.tnum && cp >= '0' && cp <= '9') {
            if (const faces::OGlyph* t = outline::find_glyph(*face, faces::TNUM_BASE + (cp - '0'))) { cp = faces::TNUM_BASE + (cp - '0'); return t; }
        }
        if (cp == 0xA0) cp = ' ';
        return outline::find_glyph(*face, cp);
    }

    // Avanco em 1/64 de pixel (posicionamento subpixel) e kerning do par (a, b).
    int32_t advance_q(uint32_t cp, const Font& f) {
        if (f.mono) return mono_adv(f) * 64;   // grade de celulas inteiras (terminal, IDE)
        const faces::OFace* face = face_for(f);
        if (const faces::OGlyph* g = oglyph(face, cp, f)) {
            int32_t a = iround(static_cast<float>(g->adv) * f.size * 64.0f / face->upem);
            return a < 64 ? 64 : a;
        }
        return stroke_advance(cp, f) * 64;
    }
    int32_t kern_q(uint32_t a, uint32_t b, const Font& f) const {
        if (f.mono) return 0;
        const faces::OFace* face = face_for(f);
        if (!face || !outline::find_glyph(*face, a) || !outline::find_glyph(*face, b)) return 0;
        int32_t u = outline::kern_units(*face, a, b);
        return u ? iround(static_cast<float>(u) * f.size * 64.0f / face->upem) : 0;
    }
    bool ready() const { return arena_ != nullptr; }
    void clear() { used_ = 0; count_ = 0; for (auto& k : keys_) k = 0; }
    uint32_t cached() const { return count_; }
    size_t   arena_used() const { return used_; }

    static float stroke_units(Weight w) {
        switch (w) {
            case Weight::MEDIUM:   return 88;
            case Weight::SEMIBOLD: return 102;
            case Weight::BOLD:     return 120;
            case Weight::LIGHT:    return 50;
            default:               return 74;
        }
    }
    static float min_px(Weight w) {
        switch (w) {
            case Weight::MEDIUM:   return 1.12f;
            case Weight::SEMIBOLD: return 1.3f;
            case Weight::BOLD:     return 1.55f;
            case Weight::LIGHT:    return 0.95f;
            default:               return 1.0f;
        }
    }

    Metrics metrics(const Font& f) const {
        Metrics m;
        float s = f.size;
        if (const faces::OFace* face = face_for(f)) {
            outline::Scale sc = outline::scale_for(*face, s);
            m.ascent = iround(face->asc * sc.k);
            m.descent = iround(face->desc * sc.k);
            m.line = m.ascent + m.descent + iround(face->gap * sc.k);
            m.cap = iround(face->cap * sc.ky);
            m.xh = iround(face->xh * sc.ky);
            return m;
        }
        m.ascent = iround(s * 0.97f);
        m.descent = iround(s * 0.30f);
        m.line = m.ascent + m.descent;
        m.cap = iround(s * 0.70f);
        m.xh = iround(s * 0.50f);
        return m;
    }

    int32_t advance(uint32_t cp, const Font& f) {
        if (face_for(f)) { int32_t a = (advance_q(cp, f) + 32) >> 6; return a < 1 ? 1 : a; }
        return stroke_advance(cp, f);
    }
    int32_t stroke_advance(uint32_t cp, const Font& f) {
        if (f.mono) return mono_adv(f);
        const GlyphDef* g = find(cp, false);
        uint16_t adv = g ? g->adv : 600;
        if (!g) { const ComposeDef* c = composed(cp); if (c) { const GlyphDef* b = find(c->base, false); adv = b ? b->adv : 600; } }
        int32_t a = iround((adv + tracking(f.size)) * f.size / 1000.0f);
        return a < 1 ? 1 : a;
    }
    // Espacamento extra em corpos pequenos (legibilidade, como o "tracking" otico).
    static float tracking(uint16_t size) { return size <= 11 ? 45.0f : (size <= 14 ? 28.0f : (size <= 18 ? 12.0f : 0.0f)); }
    static int32_t mono_adv(const Font& f) { int32_t a = iround(600.0f * f.size / 1000.0f); return a < 1 ? 1 : a; }

    const uint8_t* pixels(const Glyph& g) const { return arena_ + g.off; }

    // Glifo rasterizado (do cache ou gerado agora). nullptr se nao couber.
    // phase = deslocamento horizontal em quartos de pixel (0..3), so para contornos.
    const Glyph* get(uint32_t cp, const Font& f, uint32_t phase = 0) {
        if (!arena_) return nullptr;
        const faces::OFace* face = cp < 0xF0000u ? face_for(f) : nullptr;
        const faces::OGlyph* og = oglyph(face, cp, f);
        if (!og) phase = 0;
        uint64_t key = make_key(cp, f) | (static_cast<uint64_t>(phase & 3u) << 42) | (og ? (1ULL << 44) : 0) |
                       (static_cast<uint64_t>(static_cast<uint8_t>(f.family) & 3u) << 40);
        uint32_t h = hash(key) & (SLOTS - 1);
        for (uint32_t probe = 0; probe < SLOTS; ++probe) {
            uint32_t i = (h + probe) & (SLOTS - 1);
            if (keys_[i] == key) return &vals_[i];
            if (keys_[i] == 0) {
                if (count_ * 4 >= SLOTS * 3) { clear(); return get(cp, f, phase); }
                if (og ? !raster_outline(*face, *og, f, phase, vals_[i]) : !raster(cp, f, vals_[i])) return nullptr;
                keys_[i] = key;
                ++count_;
                return &vals_[i];
            }
        }
        return nullptr;
    }

    // Icone (icon_data.hpp) no quadrado size x size, sem hinting de texto.
    const Glyph* icon(uint16_t id, uint16_t size, Weight w) {
        Font f{size, w, false};
        return get(0xF0000u + id, f);
    }

private:
    bool raster_outline(const faces::OFace& face, const faces::OGlyph& g, const Font& f, uint32_t phase, Glyph& out) {
        static constinit float scratch[(SCRATCH + 2) * SCRATCH]{};
        outline::Scale sc = outline::scale_for(face, f.size);
        int32_t adv = iround(static_cast<float>(g.adv) * sc.k);
        if (g.x1 <= g.x0 || g.y1 <= g.y0) { out = {0, 0, 0, 0, static_cast<int16_t>(adv), 0}; return true; }
        float sub = static_cast<float>(phase & 3u) * 0.25f;
        int32_t x0 = ifloor(g.x0 * sc.k + sub) - 1;
        int32_t x1 = ifloor(g.x1 * sc.k + sub) + 2;
        int32_t top = ifloor(g.y1 * sc.ky) + 2;
        int32_t bot = ifloor(g.y0 * sc.ky) - 1;
        int32_t w = x1 - x0, h = top - bot;
        if (w <= 0 || h <= 0 || w > SCRATCH || h > SCRATCH) return false;
        size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h);
        if (used_ + bytes > cap_) {
            if (bytes > cap_) return false;
            clear();
        }
        outline::Raster r;
        r.begin(scratch, w, h);
        outline::draw_glyph(r, face, g, sc, sub - static_cast<float>(x0), static_cast<float>(top));
        uint8_t* dst = arena_ + used_;
        r.resolve(dst, lut_o_);
        out.left = static_cast<int16_t>(x0);
        out.top = static_cast<int16_t>(top);
        out.w = static_cast<uint16_t>(w);
        out.h = static_cast<uint16_t>(h);
        out.adv = static_cast<int16_t>(adv);
        out.off = static_cast<uint32_t>(used_);
        used_ += (bytes + 3) & ~static_cast<size_t>(3);
        return true;
    }

    static uint64_t make_key(uint32_t cp, const Font& f) {
        // cp (21 bits) | tamanho (10) | peso (3) | mono (1); bit 63 garante chave != 0
        return (static_cast<uint64_t>(cp & 0x1FFFFFu) << 16) | (static_cast<uint64_t>(f.size & 0x3FFu) << 4) |
               (static_cast<uint64_t>(static_cast<uint8_t>(f.weight) & 7u) << 1) | (f.mono ? 1u : 0u) | (1ULL << 63);
    }
    static uint32_t hash(uint64_t k64) {
        uint32_t k = static_cast<uint32_t>(k64 ^ (k64 >> 29));
        k ^= k >> 16; k *= 0x7feb352dU; k ^= k >> 15; k *= 0x846ca68bU; k ^= k >> 16; return k;
    }

    void build_index() {
        for (auto& v : ascii_) v = -1;
        constexpr int N = static_cast<int>(sizeof(GLYPHS) / sizeof(GLYPHS[0]));
        for (int i = 0; i < N; ++i) if (GLYPHS[i].cp < 0x180) ascii_[GLYPHS[i].cp] = static_cast<int16_t>(i);
    }

    const GlyphDef* find(uint32_t cp, bool mono) const {
        if (mono) {
            for (const GlyphDef& g : MONO_OVERRIDES) if (g.cp == cp) return &g;
            if (cp == 0x0131) return &DOTLESS_I_MONO;
        }
        if (cp == 0x0131) return &DOTLESS_I;
        if (cp < 0x180) { int16_t i = ascii_[cp]; return i >= 0 ? &GLYPHS[i] : nullptr; }
        for (const GlyphDef& g : GLYPHS) if (g.cp == cp) return &g;
        return nullptr;
    }
    static const ComposeDef* composed(uint32_t cp) {
        for (const ComposeDef& c : COMPOSED) if (c.cp == cp) return &c;
        return nullptr;
    }

    bool raster(uint32_t cp, const Font& f, Glyph& out) {
        static constinit Shape sh{};
        sh = Shape{};
        bool is_icon = cp >= 0xF0000u;
        float size = f.size;
        float su = stroke_units(f.weight);
        Xform xf;
        float adv_units;
        float hw;
        if (is_icon) {
            const IconDef* ic = find_icon(static_cast<uint16_t>(cp - 0xF0000u));
            if (!ic) return false;
            xf.setup(size, false);
            // icones: grade de 1000 unidades, traco proprio (mais grosso que o texto)
            float wpx = (ic->stroke ? ic->stroke : 80) * xf.k * (f.weight == Weight::BOLD ? 1.35f : (f.weight == Weight::SEMIBOLD ? 1.18f : (f.weight == Weight::LIGHT ? 0.8f : 1.0f)));
            if (wpx < 1.0f) wpx = 1.0f;
            hw = wpx * 0.5f;
            xf.ox = 0; xf.oy = size; // y=0 das unidades vira o fundo do quadrado
            add_path(sh, ic->path, xf, 0, 0, hw, 1.0f);
            adv_units = 1000;
        } else {
            const GlyphDef* g = find(cp, f.mono);
            const ComposeDef* comp = nullptr;
            const GlyphDef* base = g;
            if (!g) {
                comp = composed(cp);
                if (comp) base = find(comp->base, f.mono);
                if (!base) base = find(0xFFFD, false);
            }
            if (!base) return false;
            xf.setup(size, true);
            float wpx = su * xf.k;
            float mn = min_px(f.weight);
            if (wpx < mn) wpx = mn;
            // Tracos de largura ~par alinham nas bordas dos pixels; impares, no centro.
            int wr = iround(wpx);
            float phase = (wr % 2 == 0) ? 0.0f : 0.5f;
            hw = wpx * 0.5f;
            adv_units = f.mono ? 600 : base->adv;
            float ax_u = base->anchor ? base->anchor : base->adv * 0.5f;
            if (f.mono && base->adv > 600) { xf.sx = 600.0f / base->adv * 0.94f; }
            float off_u = f.mono ? (600.0f - base->adv * xf.sx) * 0.5f : 0.0f;
            xf.ox = off_u * xf.k;
            xf.oy = phase;
            add_path(sh, base->path, xf, 0, 0, hw, su / 74.0f);
            if (comp) {
                bool upper = comp->base >= 'A' && comp->base <= 'Z';
                float ay = comp->accent == AC_CEDILLA ? 0.0f : (upper ? 790.0f : 590.0f);
                add_path(sh, ACCENT_PATHS[comp->accent], xf, ax_u, ay, hw, su / 74.0f);
            }
            // Alinha a haste vertical mais a esquerda no grid de pixels.
            float stem_x = 1e9f;
            for (int i = 0; i < sh.nseg; ++i) {
                const Shape::Seg& s = sh.seg[i];
                if (fabsf_(s.dx) < 0.35f && fabsf_(s.dy) > 2.5f && s.ax < stem_x) stem_x = s.ax;
            }
            if (stem_x < 1e8f) {
                float target = static_cast<float>(ifloor(stem_x - phase + 0.5f)) + phase;
                float dx = target - stem_x;
                for (int i = 0; i < sh.nseg; ++i) sh.seg[i].ax += dx;
                for (int i = 0; i < sh.ndisc; ++i) sh.disc[i].cx += dx;
                for (int i = 0; i < sh.npv; ++i) sh.pv[i * 2] += dx;
                sh.minx += dx; sh.maxx += dx;
            }
        }
        if (sh.nseg == 0 && sh.ndisc == 0 && sh.npoly == 0) {
            out = {0, 0, 0, 0, static_cast<int16_t>(f.mono ? mono_adv(f) : iround(adv_units * xf.k)), 0};
            return true;
        }
        int32_t x0 = ifloor(sh.minx - 1), y0 = ifloor(sh.miny - 1);
        int32_t x1 = ifloor(sh.maxx + 2), y1 = ifloor(sh.maxy + 2);
        int32_t w = x1 - x0, h = y1 - y0;
        if (w <= 0 || h <= 0 || w > 1024 || h > 1024) return false;
        size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h);
        if (used_ + bytes > cap_) {
            if (bytes > cap_) return false;
            clear(); // arena cheia: recomeca (os ponteiros antigos sao recalculados sob demanda)
        }
        uint8_t* dst = arena_ + used_;
        for (int32_t yy = 0; yy < h; ++yy)
            for (int32_t xx = 0; xx < w; ++xx) {
                float c = coverage(sh, static_cast<float>(x0 + xx) + 0.5f, static_cast<float>(y0 + yy) + 0.5f, hw);
                int v = iround(c * 255.0f);
                dst[yy * w + xx] = lut_[v < 0 ? 0 : (v > 255 ? 255 : v)];
            }
        out.left = static_cast<int16_t>(x0);
        out.top = static_cast<int16_t>(-y0);
        out.w = static_cast<uint16_t>(w);
        out.h = static_cast<uint16_t>(h);
        out.adv = static_cast<int16_t>(is_icon ? f.size : (f.mono ? mono_adv(f) : (iround((adv_units + tracking(f.size)) * xf.k) < 1 ? 1 : iround((adv_units + tracking(f.size)) * xf.k))));
        out.off = static_cast<uint32_t>(used_);
        used_ += (bytes + 3) & ~static_cast<size_t>(3);
        return true;
    }

    uint8_t* arena_ = nullptr;
    size_t   cap_ = 0, used_ = 0;
    uint32_t count_ = 0;
    uint64_t keys_[SLOTS]{};
    Glyph    vals_[SLOTS]{};
    int16_t  ascii_[0x180]{};
    uint8_t  lut_[256]{};
    uint8_t  lut_o_[256]{};
    bool     outline_ui_ = true, outline_mono_ = true;
};

inline Engine& engine() {
    static constinit Engine e{};
    return e;
}

} // namespace gfont

