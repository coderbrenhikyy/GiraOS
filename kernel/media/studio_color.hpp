#pragma once
// GiraOS Elite v2.3 — Motor de Cor de Estudio (Fase 1.3):
//   - Rodas de Cor 3-Way (Lift / Gamma / Gain) com pivot suave
//   - Scopes em tempo real: Waveform Luma, RGB Parade e Vectorscope (Cb/Cr)
//   - Importacao e exportacao de LUTs 3D (.cube, ate 17x17x17, interpolacao trilinear)
//   - Halation e Bloom optico estilo pelicula (Dehancer/Resolve)
//   - Serializacao e carga de projetos .fotoedit
// Freestanding C++20: zero alocacao dinamica obrigatoria nos kernels, zero libc.
#include "../../include/types.hpp"

namespace studio_color {

struct Wheel3 {
    float r = 0.0f;  // -1.0 .. +1.0
    float g = 0.0f;
    float b = 0.0f;
    float y = 0.0f;  // mestre (luminancia da faixa)
};

struct Grade3Way {
    Wheel3 lift{};    // sombras
    Wheel3 gamma{};   // meios-tons
    Wheel3 gain{};    // altas luzes
    float  saturation = 1.0f;   // 0.0 .. 2.0
    float  contrast   = 1.0f;   // 0.5 .. 2.0
    float  halation   = 0.0f;   // 0.0 .. 1.0 (halo vermelho-alaranjado em altas luzes)
    float  bloom      = 0.0f;   // 0.0 .. 1.0 (difusao optica suave)
    float  grain      = 0.0f;   // 0.0 .. 1.0 (grao organico 35mm)
    float  lut_mix    = 0.0f;   // 0.0 .. 1.0 (mistura da LUT 3D)
};

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline uint8_t f2u8(float v) {
    float c = clamp01(v) * 255.0f + 0.5f;
    return static_cast<uint8_t>(c > 255.0f ? 255 : (c < 0.0f ? 0 : static_cast<int>(c)));
}

// Aplica Rodas de Cor 3-Way (Lift / Gamma / Gain) + Contraste + Saturacao em um pixel RGB [0..1].
inline void apply_grade_pixel(const Grade3Way& gr, float& r, float& g, float& b) {
    // 1. Lift (sombras) + Gain (altas luzes)
    float lr = gr.lift.r + gr.lift.y, lg = gr.lift.g + gr.lift.y, lb = gr.lift.b + gr.lift.y;
    float hr = 1.0f + gr.gain.r + gr.gain.y;
    float hg = 1.0f + gr.gain.g + gr.gain.y;
    float hb = 1.0f + gr.gain.b + gr.gain.y;
    r = clamp01(r * hr + lr * (1.0f - r));
    g = clamp01(g * hg + lg * (1.0f - g));
    b = clamp01(b * hb + lb * (1.0f - b));

    // 2. Gamma (meios-tons via curva quadratica rapida sem pow caro)
    float mr = gr.gamma.r + gr.gamma.y;
    float mg = gr.gamma.g + gr.gamma.y;
    float mb = gr.gamma.b + gr.gamma.y;
    r = clamp01(r + mr * 4.0f * r * (1.0f - r) * 0.35f);
    g = clamp01(g + mg * 4.0f * g * (1.0f - g) * 0.35f);
    b = clamp01(b + mb * 4.0f * b * (1.0f - b) * 0.35f);

    // 3. Contraste em torno de 0.5
    if (gr.contrast != 1.0f) {
        r = clamp01((r - 0.5f) * gr.contrast + 0.5f);
        g = clamp01((g - 0.5f) * gr.contrast + 0.5f);
        b = clamp01((b - 0.5f) * gr.contrast + 0.5f);
    }
    // 4. Saturacao (Rec.709 luma)
    if (gr.saturation != 1.0f) {
        float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        r = clamp01(luma + (r - luma) * gr.saturation);
        g = clamp01(luma + (g - luma) * gr.saturation);
        b = clamp01(luma + (b - luma) * gr.saturation);
    }
}

// ---- LUT 3D (.cube) ate 17x17x17 (4913 entradas) com interpolacao trilinear ----
struct Lut3D {
    static constexpr int MAX_DIM = 17;
    static constexpr int MAX_ENTRIES = MAX_DIM * MAX_DIM * MAX_DIM;
    int   dim = 0;           // 2..17 (0 = vazia)
    char  title[64] = "";
    float r[MAX_ENTRIES]{};
    float g[MAX_ENTRIES]{};
    float b[MAX_ENTRIES]{};

    bool valid() const { return dim >= 2 && dim <= MAX_DIM; }

    void make_identity(int d = 9, const char* name = "GiraOS Identidade") {
        if (d < 2) d = 2;
        if (d > MAX_DIM) d = MAX_DIM;
        dim = d;
        kstd::strcpy_safe(title, name ? name : "Identidade", sizeof(title));
        float inv = 1.0f / static_cast<float>(d - 1);
        int idx = 0;
        for (int bi = 0; bi < d; ++bi)
            for (int gi = 0; gi < d; ++gi)
                for (int ri = 0; ri < d; ++ri, ++idx) {
                    r[idx] = ri * inv;
                    g[idx] = gi * inv;
                    b[idx] = bi * inv;
                }
    }

    // Amostragem trilinear em [0..1]^3 (formato padrao .cube: R varia mais rapido).
    void sample(float ir, float ig, float ib, float& or_, float& og, float& ob) const {
        if (!valid()) { or_ = ir; og = ig; ob = ib; return; }
        float s = static_cast<float>(dim - 1);
        float fx = clamp01(ir) * s, fy = clamp01(ig) * s, fz = clamp01(ib) * s;
        int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy), z0 = static_cast<int>(fz);
        int x1 = (x0 + 1 < dim) ? x0 + 1 : x0;
        int y1 = (y0 + 1 < dim) ? y0 + 1 : y0;
        int z1 = (z0 + 1 < dim) ? z0 + 1 : z0;
        float tx = fx - x0, ty = fy - y0, tz = fz - z0;
        auto at = [&](int x, int y, int z) -> int { return (z * dim + y) * dim + x; };
        auto tri = [&](const float* ch) -> float {
            float c00 = ch[at(x0, y0, z0)] * (1.0f - tx) + ch[at(x1, y0, z0)] * tx;
            float c10 = ch[at(x0, y1, z0)] * (1.0f - tx) + ch[at(x1, y1, z0)] * tx;
            float c01 = ch[at(x0, y0, z1)] * (1.0f - tx) + ch[at(x1, y0, z1)] * tx;
            float c11 = ch[at(x0, y1, z1)] * (1.0f - tx) + ch[at(x1, y1, z1)] * tx;
            float c0 = c00 * (1.0f - ty) + c10 * ty;
            float c1 = c01 * (1.0f - ty) + c11 * ty;
            return clamp01(c0 * (1.0f - tz) + c1 * tz);
        };
        or_ = tri(r); og = tri(g); ob = tri(b);
    }
};

// Parser simples de float decimal freestanding (sem strtof).
inline bool parse_float_token(const char*& p, float& out) {
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p || *p == '\n' || *p == '\r') return false;
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    else if (*p == '+') { ++p; }
    bool any = false;
    double val = 0.0;
    while (*p >= '0' && *p <= '9') { val = val * 10.0 + (*p - '0'); ++p; any = true; }
    if (*p == '.') {
        ++p;
        double scale = 0.1;
        while (*p >= '0' && *p <= '9') { val += (*p - '0') * scale; scale *= 0.1; ++p; any = true; }
    }
    if (!any) return false;
    out = static_cast<float>(neg ? -val : val);
    return true;
}

inline void cat_float3(char* dst, float v, size_t cap) {
    if (v < 0.0f) { kstd::strcat_safe(dst, "-", cap); v = -v; }
    uint32_t scaled = static_cast<uint32_t>(v * 1000.0f + 0.5f);
    kstd::cat_u64(dst, scaled / 1000u, cap);
    kstd::strcat_safe(dst, ".", cap);
    uint32_t frac = scaled % 1000u;
    if (frac < 100u) kstd::strcat_safe(dst, "0", cap);
    if (frac < 10u) kstd::strcat_safe(dst, "0", cap);
    kstd::cat_u64(dst, frac, cap);
}

// Importa arquivo .cube (Adobe/Resolve 3D LUT).
inline bool parse_cube(const char* text, size_t len, Lut3D& out) {
    out.dim = 0;
    out.title[0] = '\0';
    if (!text || len == 0) return false;
    int expected = 0, got = 0;
    size_t pos = 0;
    while (pos < len) {
        size_t nl = pos;
        while (nl < len && text[nl] != '\n' && text[nl] != '\r') ++nl;
        char line[160]{};
        size_t lsz = (nl - pos < sizeof(line) - 1) ? (nl - pos) : (sizeof(line) - 1);
        memcpy(line, text + pos, lsz);
        line[lsz] = '\0';
        pos = nl;
        while (pos < len && (text[pos] == '\n' || text[pos] == '\r')) ++pos;

        const char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#') continue;
        if (memcmp(p, "TITLE", 5) == 0) {
            p += 5;
            while (*p == ' ' || *p == '\t' || *p == '"') ++p;
            size_t o = 0;
            while (*p && *p != '"' && o + 1 < sizeof(out.title)) out.title[o++] = *p++;
            out.title[o] = '\0';
            continue;
        }
        if (memcmp(p, "LUT_3D_SIZE", 11) == 0) {
            p += 11;
            float fd = 0;
            if (!parse_float_token(p, fd)) return false;
            int d = static_cast<int>(fd + 0.5f);
            if (d < 2 || d > Lut3D::MAX_DIM) return false;
            out.dim = d;
            expected = d * d * d;
            continue;
        }
        if (memcmp(p, "DOMAIN_", 7) == 0) continue;
        if (expected > 0 && got < expected) {
            float vr = 0, vg = 0, vb = 0;
            if (parse_float_token(p, vr) && parse_float_token(p, vg) && parse_float_token(p, vb)) {
                out.r[got] = clamp01(vr);
                out.g[got] = clamp01(vg);
                out.b[got] = clamp01(vb);
                ++got;
            }
        }
    }
    if (expected == 0 || got != expected) { out.dim = 0; return false; }
    return true;
}

// Exporta Lut3D para texto padrao .cube.
inline size_t export_cube(const Lut3D& lut, char* out, size_t cap) {
    if (!out || cap < 64 || !lut.valid()) return 0;
    out[0] = '\0';
    kstd::strcat_safe(out, "TITLE \"", cap);
    kstd::strcat_safe(out, lut.title[0] ? lut.title : "GiraOS 3D LUT", cap);
    kstd::strcat_safe(out, "\"\nLUT_3D_SIZE ", cap);
    kstd::cat_u64(out, static_cast<uint64_t>(lut.dim), cap);
    kstd::strcat_safe(out, "\nDOMAIN_MIN 0.000 0.000 0.000\nDOMAIN_MAX 1.000 1.000 1.000\n", cap);
    int total = lut.dim * lut.dim * lut.dim;
    for (int i = 0; i < total; ++i) {
        cat_float3(out, lut.r[i], cap); kstd::strcat_safe(out, " ", cap);
        cat_float3(out, lut.g[i], cap); kstd::strcat_safe(out, " ", cap);
        cat_float3(out, lut.b[i], cap); kstd::strcat_safe(out, "\n", cap);
    }
    return kstd::strlen(out);
}

// ---- Halation & Bloom optico em buffer ARGB (in-place com linha auxiliar) ----
inline void apply_halation_bloom(uint32_t* px, int w, int h, float halation, float bloom) {
    if (!px || w <= 2 || h <= 2 || (halation <= 0.001f && bloom <= 0.001f)) return;
    // Passagem horizontal + vertical leve sobre altas luzes (> 0.72) para halo vermelho-laranja (halation)
    // e difusao neutra (bloom), preservando performance em tempo real.
    const float hal = clamp01(halation);
    const float blm = clamp01(bloom);
    const int rad = 2;
    for (int y = rad; y < h - rad; ++y) {
        for (int x = rad; x < w - rad; ++x) {
            float hr = 0.0f, hg = 0.0f, hb = 0.0f;
            for (int dy = -rad; dy <= rad; dy += rad) {
                for (int dx = -rad; dx <= rad; dx += rad) {
                    uint32_t c = px[(y + dy) * w + (x + dx)];
                    float cr = ((c >> 16) & 0xFF) / 255.0f;
                    float cg = ((c >> 8) & 0xFF) / 255.0f;
                    float cb = (c & 0xFF) / 255.0f;
                    float lum = 0.2126f * cr + 0.7152f * cg + 0.0722f * cb;
                    if (lum > 0.70f) {
                        float exc = (lum - 0.70f) / 0.30f;
                        hr += exc * (cr * blm + hal * 1.15f);
                        hg += exc * (cg * blm + hal * 0.32f);
                        hb += exc * (cb * blm + hal * 0.06f);
                    }
                }
            }
            if (hr > 0.0f || hg > 0.0f || hb > 0.0f) {
                uint32_t& dst = px[y * w + x];
                float dr = ((dst >> 16) & 0xFF) / 255.0f + hr * 0.055f;
                float dg = ((dst >> 8) & 0xFF) / 255.0f + hg * 0.055f;
                float db = (dst & 0xFF) / 255.0f + hb * 0.055f;
                dst = 0xFF000000u | (static_cast<uint32_t>(f2u8(dr)) << 16)
                                  | (static_cast<uint32_t>(f2u8(dg)) << 8)
                                  | static_cast<uint32_t>(f2u8(db));
            }
        }
    }
}

// ---- Scopes em tempo real: Waveform Luma (64x32), RGB Parade (64x32 x3), Vectorscope (48x48) ----
struct LiveScopes {
    static constexpr int W = 64, H = 32, VS = 48;
    uint8_t waveform[H][W]{};       // densidade luma 0..255
    uint8_t parade_r[H][W]{};
    uint8_t parade_g[H][W]{};
    uint8_t parade_b[H][W]{};
    uint8_t vectorscope[VS][VS]{};  // plano Cb (x) x Cr (y)
    float   avg_luma = 0.0f;
    float   peak_luma = 0.0f;

    void clear() {
        memset(waveform, 0, sizeof(waveform));
        memset(parade_r, 0, sizeof(parade_r));
        memset(parade_g, 0, sizeof(parade_g));
        memset(parade_b, 0, sizeof(parade_b));
        memset(vectorscope, 0, sizeof(vectorscope));
        avg_luma = 0.0f;
        peak_luma = 0.0f;
    }

    void compute(const uint32_t* px, int img_w, int img_h) {
        clear();
        if (!px || img_w <= 0 || img_h <= 0) return;
        int sx = img_w > 128 ? img_w / 128 : 1;
        int sy = img_h > 64 ? img_h / 64 : 1;
        double sum_y = 0.0;
        uint32_t cnt = 0;
        auto bump = [](uint8_t& cell) { if (cell <= 235) cell = static_cast<uint8_t>(cell + 20); else cell = 255; };
        for (int y = 0; y < img_h; y += sy) {
            for (int x = 0; x < img_w; x += sx) {
                uint32_t c = px[y * img_w + x];
                float r = ((c >> 16) & 0xFF) / 255.0f;
                float g = ((c >> 8) & 0xFF) / 255.0f;
                float b = (c & 0xFF) / 255.0f;
                float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                sum_y += luma;
                if (luma > peak_luma) peak_luma = luma;
                ++cnt;

                int col = (x * W) / img_w;
                if (col >= W) col = W - 1;
                auto row = [](float v) -> int {
                    int r_ = H - 1 - static_cast<int>(clamp01(v) * (H - 1) + 0.5f);
                    return r_ < 0 ? 0 : (r_ >= H ? H - 1 : r_);
                };
                bump(waveform[row(luma)][col]);
                bump(parade_r[row(r)][col]);
                bump(parade_g[row(g)][col]);
                bump(parade_b[row(b)][col]);

                // Cb/Cr normalizados em [-0.5, +0.5]
                float cb = -0.1146f * r - 0.3854f * g + 0.5000f * b;
                float cr =  0.5000f * r - 0.4542f * g - 0.0458f * b;
                int vx = static_cast<int>((cb + 0.5f) * (VS - 1) + 0.5f);
                int vy = VS - 1 - static_cast<int>((cr + 0.5f) * (VS - 1) + 0.5f);
                if (vx >= 0 && vx < VS && vy >= 0 && vy < VS) bump(vectorscope[vy][vx]);
            }
        }
        avg_luma = cnt ? static_cast<float>(sum_y / cnt) : 0.0f;
    }
};

// ---- Serializacao e carga de projetos .fotoedit ----
struct FotoEditDoc {
    char      source_path[192]{};
    float     exposure = 0.0f;
    float     contrast = 1.0f;
    float     saturation = 1.0f;
    float     temperature = 0.0f;
    float     halation = 0.0f;
    float     bloom = 0.0f;
    float     grain = 0.0f;
    Grade3Way grade{};
};

inline size_t serialize_fotoedit(const FotoEditDoc& d, char* out, size_t cap) {
    if (!out || cap < 64) return 0;
    out[0] = '\0';
    kstd::strcat_safe(out, "FOTOEDIT v1\nSRC ", cap);
    kstd::strcat_safe(out, d.source_path, cap);
    kstd::strcat_safe(out, "\nEXP ", cap); cat_float3(out, d.exposure, cap);
    kstd::strcat_safe(out, "\nCON ", cap); cat_float3(out, d.contrast, cap);
    kstd::strcat_safe(out, "\nSAT ", cap); cat_float3(out, d.saturation, cap);
    kstd::strcat_safe(out, "\nTMP ", cap); cat_float3(out, d.temperature, cap);
    kstd::strcat_safe(out, "\nHAL ", cap); cat_float3(out, d.halation, cap);
    kstd::strcat_safe(out, "\nBLM ", cap); cat_float3(out, d.bloom, cap);
    kstd::strcat_safe(out, "\nGRN ", cap); cat_float3(out, d.grain, cap);
    kstd::strcat_safe(out, "\n", cap);
    return kstd::strlen(out);
}

inline bool parse_fotoedit(const char* txt, size_t len, FotoEditDoc& d) {
    d = FotoEditDoc{};
    if (!txt || len < 11 || memcmp(txt, "FOTOEDIT v1", 11) != 0) return false;
    size_t pos = 0;
    while (pos < len) {
        size_t nl = pos;
        while (nl < len && txt[nl] != '\n' && txt[nl] != '\r') ++nl;
        char line[224]{};
        size_t lsz = (nl - pos < sizeof(line) - 1) ? (nl - pos) : (sizeof(line) - 1);
        memcpy(line, txt + pos, lsz);
        line[lsz] = '\0';
        pos = nl;
        while (pos < len && (txt[pos] == '\n' || txt[pos] == '\r')) ++pos;
        const char* p = line;
        if (memcmp(p, "SRC ", 4) == 0) kstd::strcpy_safe(d.source_path, p + 4, sizeof(d.source_path));
        else if (memcmp(p, "EXP ", 4) == 0) { p += 4; parse_float_token(p, d.exposure); }
        else if (memcmp(p, "CON ", 4) == 0) { p += 4; parse_float_token(p, d.contrast); }
        else if (memcmp(p, "SAT ", 4) == 0) { p += 4; parse_float_token(p, d.saturation); }
        else if (memcmp(p, "TMP ", 4) == 0) { p += 4; parse_float_token(p, d.temperature); }
        else if (memcmp(p, "HAL ", 4) == 0) { p += 4; parse_float_token(p, d.halation); }
        else if (memcmp(p, "BLM ", 4) == 0) { p += 4; parse_float_token(p, d.bloom); }
        else if (memcmp(p, "GRN ", 4) == 0) { p += 4; parse_float_token(p, d.grain); }
    }
    return true;
}

}  // namespace studio_color
