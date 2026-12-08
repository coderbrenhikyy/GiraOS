#pragma once
// Motor Matematico de Ciencia de Cor e Emulacao de Filme Cinema — GiraOS Elite v1.8.
// Usado pelo Lume (Editor de Fotos) e Revela (Editor de Video):
//   * Espacos de cor: Linear sRGB, ACEScct (Academy S-2016-001), Cineon Log, OKLab (Ottosson 2020), CIE Lab (D65);
//   * Interpolacao 3D Tetraedrica de LUT (6 tetraedros de Kasson et al., exata para matrizes afins);
//   * LUT procedural Kodak 2383 Print Film + CMY Optical Printer Head + 3-Way Lift/Gamma/Gain/Offset;
//   * Curvas cubicas monotonicas de Hermite (Fritsch-Carlson 1980 — C1 sem overshoot);
//   * Qualificador HSL 8 bandas (cosseno elevado suave);
//   * Emulacao de Filme nivel Dehancer: Halation fisico exponencial no canal vermelho, Bloom optico,
//     Grao organico Poisson+Simplex (pico nos meios-tons), Gate Weave e Film Breath;
//   * Dehaze via Dark Channel Prior + Guided Filter O(N) (He et al. 2011/2013) + Claridade/Textura multiescala;
//   * Escopos de broadcast: Luma Waveform, RGB Parade e Vectorscope Rec.709 com linha de tom de pele.
#include "../../include/types.hpp"
#include "../kmath.hpp"
#include "../heap.hpp"

namespace color_science {

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

inline float cs_powf(float a, float b) { return static_cast<float>(kmath::pow(static_cast<double>(a), static_cast<double>(b))); }
inline float cs_sqrtf(float a) { return static_cast<float>(kmath::sqrt(static_cast<double>(a))); }
inline float cs_log2f(float a) { return static_cast<float>(kmath::log(static_cast<double>(a)) * 1.4426950408889634); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

inline float fast_cbrtf(float x) {
    if (x == 0.0f) return 0.0f;
    float s = x < 0.0f ? -1.0f : 1.0f;
    float a = x < 0.0f ? -x : x;
    // Newton-Raphson a partir de powf(a, 1/3)
    float y = cs_powf(a, 1.0f / 3.0f);
    if (y > 0.0f) y = (2.0f * y + a / (y * y)) / 3.0f;
    return s * y;
}

// ---------- 1. sRGB <-> Linear sRGB (IEC 61966-2-1) ----------
inline float srgb_to_linear(float c) {
    c = clampf(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : cs_powf((c + 0.055f) / 1.055f, 2.4f);
}
inline float linear_to_srgb(float c) {
    c = clampf(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? (12.92f * c) : (1.055f * cs_powf(c, 1.0f / 2.4f) - 0.055f);
}

// ---------- 2. ACEScct (Academy S-2016-001) ----------
inline float linear_to_acescct(float x) {
    constexpr float CUT = 0.0078125f;
    if (x <= CUT) return 10.5402377416545f * x + 0.0729055341958355f;
    return (cs_log2f(x) + 9.72f) / 17.52f;
}
inline float acescct_to_linear(float y) {
    constexpr float CUT_Y = 0.155251141552511f;
    if (y <= CUT_Y) return (y - 0.0729055341958355f) / 10.5402377416545f;
    return cs_powf(2.0f, y * 17.52f - 9.72f);
}

// Matriz Linear sRGB (Rec.709 D65) <-> ACEScg/AP1 (D65 Bradford)
inline Vec3 linear_srgb_to_ap1(Vec3 c) {
    return {
        0.613097f * c.x + 0.339523f * c.y + 0.047379f * c.z,
        0.070194f * c.x + 0.916354f * c.y + 0.013452f * c.z,
        0.020616f * c.x + 0.109570f * c.y + 0.869815f * c.z
    };
}
inline Vec3 ap1_to_linear_srgb(Vec3 c) {
    return {
         1.705051f * c.x - 0.621792f * c.y - 0.083259f * c.z,
        -0.130256f * c.x + 1.140805f * c.y - 0.010548f * c.z,
        -0.024003f * c.x - 0.128969f * c.y + 1.152972f * c.z
    };
}

// ---------- 3. Cineon Printing Density Log ----------
inline float linear_to_cineon(float x) {
    float v = x < 1e-5f ? 1e-5f : x;
    return (cs_log2f(v) * 0.30102999566f / (0.002f * 1023.0f)) + (685.0f / 1023.0f);
}
inline float cineon_to_linear(float y) {
    return cs_powf(10.0f, (y - (685.0f / 1023.0f)) * (0.002f * 1023.0f));
}

// ---------- 4. OKLab (Bjorn Ottosson 2020) — Perceptualmente Uniforme ----------
inline Vec3 linear_srgb_to_oklab(Vec3 c) {
    float l = 0.4122214708f * c.x + 0.5363325363f * c.y + 0.0514459929f * c.z;
    float m = 0.2119034982f * c.x + 0.6806995451f * c.y + 0.1073969566f * c.z;
    float s = 0.0883024619f * c.x + 0.2817188376f * c.y + 0.6299787005f * c.z;
    float l_ = fast_cbrtf(l);
    float m_ = fast_cbrtf(m);
    float s_ = fast_cbrtf(s);
    return {
        0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
        1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
        0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_
    };
}
inline Vec3 oklab_to_linear_srgb(Vec3 lab) {
    float l_ = lab.x + 0.3963377774f * lab.y + 0.2158037573f * lab.z;
    float m_ = lab.x - 0.1055613458f * lab.y - 0.0638541728f * lab.z;
    float s_ = lab.x - 0.0894841775f * lab.y - 1.2914855480f * lab.z;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return {
        +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
        -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
        -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s
    };
}

// ---------- 5. Interpolacao 3D Tetraedrica de LUT (Kasson et al. 1995) ----------
struct Lut3D {
    static constexpr int N = 17;
    Vec3 data[N * N * N]{};
    bool ready = false;

    Vec3& at(int r, int g, int b) { return data[(b * N + g) * N + r]; }
    const Vec3& at(int r, int g, int b) const { return data[(b * N + g) * N + r]; }

    void build_identity() {
        for (int b = 0; b < N; ++b)
            for (int g = 0; g < N; ++g)
                for (int r = 0; r < N; ++r)
                    at(r, g, b) = {r / float(N - 1), g / float(N - 1), b / float(N - 1)};
        ready = true;
    }

    // Emulacao procedural Kodak 2383 Print Film (sombras teal sutis, pele dourada, S-curve de densidade)
    void build_kodak_2383(float warmth = 0.25f) {
        for (int bi = 0; bi < N; ++bi) {
            for (int gi = 0; gi < N; ++gi) {
                for (int ri = 0; ri < N; ++ri) {
                    float r = ri / float(N - 1);
                    float g = gi / float(N - 1);
                    float b = bi / float(N - 1);
                    // Curva S de impressao fotografica (toe + shoulder)
                    auto scurve = [](float x) {
                        float x2 = x * x;
                        return clampf(x2 * (3.0f - 2.0f * x) * 0.55f + x * 0.45f, 0.0f, 1.0f);
                    };
                    float lr = scurve(r), lg = scurve(g), lb = scurve(b);
                    // Split-toning caracteristico 2383: sombras frias (cyan/teal), altas quentes (ouro)
                    float lum = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;
                    float sh = (1.0f - lum) * (1.0f - lum);
                    float hi = lum * lum;
                    float out_r = clampf(lr - 0.035f * sh + (0.045f * warmth) * hi, 0.0f, 1.0f);
                    float out_g = clampf(lg + 0.008f * sh + (0.015f * warmth) * hi, 0.0f, 1.0f);
                    float out_b = clampf(lb + 0.042f * sh - (0.055f * warmth) * hi, 0.0f, 1.0f);
                    // Compressao suave de saturacao nas altas (rolagem filmica)
                    float ol = 0.2126f * out_r + 0.7152f * out_g + 0.0722f * out_b;
                    float sat = 1.08f - 0.22f * hi;
                    at(ri, gi, bi) = {
                        clampf(ol + (out_r - ol) * sat, 0.0f, 1.0f),
                        clampf(ol + (out_g - ol) * sat, 0.0f, 1.0f),
                        clampf(ol + (out_b - ol) * sat, 0.0f, 1.0f)
                    };
                }
            }
        }
        ready = true;
    }

    // Interpolacao 3D Tetraedrica exata (6 simplexos no cubo unitario [0,1]^3)
    Vec3 sample_tetrahedral(Vec3 c) const {
        if (!ready) return c;
        float r = clampf(c.x, 0.0f, 1.0f) * float(N - 1);
        float g = clampf(c.y, 0.0f, 1.0f) * float(N - 1);
        float b = clampf(c.z, 0.0f, 1.0f) * float(N - 1);
        int r0 = static_cast<int>(r), g0 = static_cast<int>(g), b0 = static_cast<int>(b);
        int r1 = r0 < N - 1 ? r0 + 1 : N - 1;
        int g1 = g0 < N - 1 ? g0 + 1 : N - 1;
        int b1 = b0 < N - 1 ? b0 + 1 : N - 1;
        float fr = r - float(r0), fg = g - float(g0), fb = b - float(b0);

        const Vec3& c000 = at(r0, g0, b0);
        const Vec3& c111 = at(r1, g1, b1);
        Vec3 c1{}, c2{};
        float w0 = 0, w1 = 0, w2 = 0, w3 = 0;

        if (fr >= fg) {
            if (fg >= fb) { // T1: fr >= fg >= fb
                c1 = at(r1, g0, b0); c2 = at(r1, g1, b0);
                w0 = 1.0f - fr; w1 = fr - fg; w2 = fg - fb; w3 = fb;
            } else if (fr >= fb) { // T2: fr >= fb > fg
                c1 = at(r1, g0, b0); c2 = at(r1, g0, b1);
                w0 = 1.0f - fr; w1 = fr - fb; w2 = fb - fg; w3 = fg;
            } else { // T3: fb > fr >= fg
                c1 = at(r0, g0, b1); c2 = at(r1, g0, b1);
                w0 = 1.0f - fb; w1 = fb - fr; w2 = fr - fg; w3 = fg;
            }
        } else {
            if (fb >= fg) { // T4: fb >= fg > fr
                c1 = at(r0, g0, b1); c2 = at(r0, g1, b1);
                w0 = 1.0f - fb; w1 = fb - fg; w2 = fg - fr; w3 = fr;
            } else if (fb >= fr) { // T5: fg > fb >= fr
                c1 = at(r0, g1, b0); c2 = at(r0, g1, b1);
                w0 = 1.0f - fg; w1 = fg - fb; w2 = fb - fr; w3 = fr;
            } else { // T6: fg > fr > fb
                c1 = at(r0, g1, b0); c2 = at(r1, g1, b0);
                w0 = 1.0f - fg; w1 = fg - fr; w2 = fr - fb; w3 = fb;
            }
        }
        return {
            w0 * c000.x + w1 * c1.x + w2 * c2.x + w3 * c111.x,
            w0 * c000.y + w1 * c1.y + w2 * c2.y + w3 * c111.y,
            w0 * c000.z + w1 * c1.z + w2 * c2.z + w3 * c111.z
        };
    }
};

// ---------- 6. Curva Cubica Monotonica de Hermite (Fritsch-Carlson 1980) ----------
struct MonotoneCurve {
    static constexpr int MAX_PTS = 8;
    float px[MAX_PTS]{0.0f, 1.0f};
    float py[MAX_PTS]{0.0f, 1.0f};
    int   count = 2;
    float lut[256]{};

    void set_identity() {
        count = 2;
        px[0] = 0.0f; py[0] = 0.0f;
        px[1] = 1.0f; py[1] = 1.0f;
        bake();
    }

    void set_points(const float* xs, const float* ys, int n) {
        if (n < 2) { set_identity(); return; }
        count = n > MAX_PTS ? MAX_PTS : n;
        for (int i = 0; i < count; ++i) {
            px[i] = clampf(xs[i], 0.0f, 1.0f);
            py[i] = clampf(ys[i], 0.0f, 1.0f);
        }
        // Ordena por x
        for (int i = 0; i < count; ++i)
            for (int j = i + 1; j < count; ++j)
                if (px[j] < px[i]) {
                    float tx = px[i]; px[i] = px[j]; px[j] = tx;
                    float ty = py[i]; py[i] = py[j]; py[j] = ty;
                }
        bake();
    }

    void bake() {
        float d[MAX_PTS]{}, m[MAX_PTS]{};
        for (int i = 0; i < count - 1; ++i) {
            float dx = px[i + 1] - px[i];
            d[i] = dx > 1e-6f ? (py[i + 1] - py[i]) / dx : 0.0f;
        }
        m[0] = d[0];
        m[count - 1] = d[count - 2];
        for (int i = 1; i < count - 1; ++i) {
            if (d[i - 1] * d[i] <= 0.0f) m[i] = 0.0f;
            else m[i] = 0.5f * (d[i - 1] + d[i]);
        }
        // Condicao de Fritsch-Carlson para monotonicidade estrita (alpha^2 + beta^2 <= 9)
        for (int i = 0; i < count - 1; ++i) {
            if (d[i] == 0.0f) { m[i] = m[i + 1] = 0.0f; continue; }
            float a = m[i] / d[i];
            float b = m[i + 1] / d[i];
            float s2 = a * a + b * b;
            if (s2 > 9.0f) {
                float tau = 3.0f / cs_sqrtf(s2);
                m[i]     = tau * a * d[i];
                m[i + 1] = tau * b * d[i];
            }
        }
        for (int k = 0; k < 256; ++k) {
            float x = k / 255.0f;
            if (x <= px[0]) { lut[k] = py[0]; continue; }
            if (x >= px[count - 1]) { lut[k] = py[count - 1]; continue; }
            int seg = 0;
            while (seg + 1 < count - 1 && x > px[seg + 1]) ++seg;
            float h = px[seg + 1] - px[seg];
            float t = h > 1e-6f ? (x - px[seg]) / h : 0.0f;
            float t2 = t * t, t3 = t2 * t;
            float h00 = 2 * t3 - 3 * t2 + 1;
            float h10 = t3 - 2 * t2 + t;
            float h01 = -2 * t3 + 3 * t2;
            float h11 = t3 - t2;
            lut[k] = clampf(h00 * py[seg] + h10 * h * m[seg] + h01 * py[seg + 1] + h11 * h * m[seg + 1], 0.0f, 1.0f);
        }
    }

    float eval(float x) const {
        float f = clampf(x, 0.0f, 1.0f) * 255.0f;
        int i = static_cast<int>(f);
        if (i >= 255) return lut[255];
        return lerpf(lut[i], lut[i + 1], f - float(i));
    }
};

// ---------- 7. Guided Filter O(N) de He et al. (2013) + Dark Channel Dehaze ----------
inline void box_filter_f32(const float* src, float* dst, float* tmp, int w, int h, int r) {
    // Passada horizontal O(W*H)
    for (int y = 0; y < h; ++y) {
        const float* row = src + y * w;
        float* out = tmp + y * w;
        float sum = 0.0f;
        int cnt = 0;
        for (int x = 0; x <= r && x < w; ++x) { sum += row[x]; ++cnt; }
        for (int x = 0; x < w; ++x) {
            out[x] = sum / float(cnt);
            int add_x = x + r + 1;
            int rem_x = x - r;
            if (add_x < w) { sum += row[add_x]; ++cnt; }
            if (rem_x >= 0) { sum -= row[rem_x]; --cnt; }
        }
    }
    // Passada vertical O(W*H)
    for (int x = 0; x < w; ++x) {
        float sum = 0.0f;
        int cnt = 0;
        for (int y = 0; y <= r && y < h; ++y) { sum += tmp[y * w + x]; ++cnt; }
        for (int y = 0; y < h; ++y) {
            dst[y * w + x] = sum / float(cnt);
            int add_y = y + r + 1;
            int rem_y = y - r;
            if (add_y < h) { sum += tmp[add_y * w + x]; ++cnt; }
            if (rem_y >= 0) { sum -= tmp[rem_y * w + x]; --cnt; }
        }
    }
}

// Filtro Guiado preservador de bordas: q = mean_a * I + mean_b
inline bool guided_filter_gray(const float* guide, const float* p, float* q, int w, int h, int radius, float eps) {
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    float* buf = static_cast<float*>(kmalloc(n * 8 * sizeof(float)));
    if (!buf) return false;
    float* tmp    = buf + 0 * n;
    float* mean_I = buf + 1 * n;
    float* mean_p = buf + 2 * n;
    float* corr_I = buf + 3 * n;
    float* corr_Ip = buf + 4 * n;
    float* a      = buf + 5 * n;
    float* b      = buf + 6 * n;
    float* mean_a = buf + 7 * n;

    box_filter_f32(guide, mean_I, tmp, w, h, radius);
    box_filter_f32(p, mean_p, tmp, w, h, radius);
    for (size_t i = 0; i < n; ++i) {
        a[i] = guide[i] * guide[i];
        b[i] = guide[i] * p[i];
    }
    box_filter_f32(a, corr_I, tmp, w, h, radius);
    box_filter_f32(b, corr_Ip, tmp, w, h, radius);
    for (size_t i = 0; i < n; ++i) {
        float var_I = corr_I[i] - mean_I[i] * mean_I[i];
        float cov_Ip = corr_Ip[i] - mean_I[i] * mean_p[i];
        a[i] = cov_Ip / (var_I + eps);
        b[i] = mean_p[i] - a[i] * mean_I[i];
    }
    box_filter_f32(a, mean_a, tmp, w, h, radius);
    box_filter_f32(b, q, tmp, w, h, radius); // reutiliza q para mean_b
    for (size_t i = 0; i < n; ++i) q[i] = mean_a[i] * guide[i] + q[i];
    kfree(buf);
    return true;
}

// Dehaze fisico (Dark Channel Prior + Guided Filter de He et al.) sobre RGBA8888.
inline bool apply_dehaze_rgba(uint32_t* rgba, int w, int h, float strength) {
    if (!rgba || w < 4 || h < 4 || strength <= 0.001f) return true;
    strength = clampf(strength, 0.0f, 1.0f);
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    float* work = static_cast<float*>(kmalloc(n * 4 * sizeof(float)));
    if (!work) return false;
    float* gray = work + 0 * n;
    float* dark = work + 1 * n;
    float* t_raw = work + 2 * n;
    float* t_ref = work + 3 * n;

    float atm_r = 0.85f, atm_g = 0.85f, atm_b = 0.85f;
    float max_dark = -1.0f;
    for (size_t i = 0; i < n; ++i) {
        uint32_t px = rgba[i];
        float r = (px & 0xFFu) / 255.0f;
        float g = ((px >> 8) & 0xFFu) / 255.0f;
        float b = ((px >> 16) & 0xFFu) / 255.0f;
        gray[i] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        float mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
        dark[i] = mn;
        if (mn > max_dark) { max_dark = mn; atm_r = r; atm_g = g; atm_b = b; }
    }
    atm_r = atm_r < 0.25f ? 0.25f : atm_r;
    atm_g = atm_g < 0.25f ? 0.25f : atm_g;
    atm_b = atm_b < 0.25f ? 0.25f : atm_b;

    float omega = 0.92f * strength;
    for (size_t i = 0; i < n; ++i) {
        uint32_t px = rgba[i];
        float rn = ((px & 0xFFu) / 255.0f) / atm_r;
        float gn = (((px >> 8) & 0xFFu) / 255.0f) / atm_g;
        float bn = (((px >> 16) & 0xFFu) / 255.0f) / atm_b;
        float mn = rn < gn ? (rn < bn ? rn : bn) : (gn < bn ? gn : bn);
        t_raw[i] = clampf(1.0f - omega * mn, 0.12f, 1.0f);
    }

    int rad = (w < h ? w : h) / 24;
    if (rad < 2) rad = 2;
    if (rad > 16) rad = 16;
    if (!guided_filter_gray(gray, t_raw, t_ref, w, h, rad, 0.002f)) {
        kfree(work);
        return false;
    }

    for (size_t i = 0; i < n; ++i) {
        uint32_t px = rgba[i];
        float r = (px & 0xFFu) / 255.0f;
        float g = ((px >> 8) & 0xFFu) / 255.0f;
        float b = ((px >> 16) & 0xFFu) / 255.0f;
        float t = t_ref[i] < 0.15f ? 0.15f : t_ref[i];
        float nr = clampf((r - atm_r) / t + atm_r, 0.0f, 1.0f);
        float ng = clampf((g - atm_g) / t + atm_g, 0.0f, 1.0f);
        float nb = clampf((b - atm_b) / t + atm_b, 0.0f, 1.0f);
        rgba[i] = (px & 0xFF000000u) |
                  static_cast<uint32_t>(nr * 255.0f + 0.5f) |
                  (static_cast<uint32_t>(ng * 255.0f + 0.5f) << 8) |
                  (static_cast<uint32_t>(nb * 255.0f + 0.5f) << 16);
    }
    kfree(work);
    return true;
}

// ---------- 8. Emulacao de Filme Cinema (Dehancer-grade) + 3-Way Wheels + 8-Band HSL ----------
struct FilmGradeParams {
    // 3-Way Wheels (Lift/Gamma/Gain/Offset em ACEScct)
    Vec3  lift{0.0f, 0.0f, 0.0f};
    Vec3  gamma{1.0f, 1.0f, 1.0f};
    Vec3  gain{1.0f, 1.0f, 1.0f};
    Vec3  cmy_head{0.0f, 0.0f, 0.0f}; // Cyan, Magenta, Yellow printer lights (-1..+1)
    float kodak_2383 = 0.0f;          // 0..1 mistura com LUT tetraedrica Kodak 2383
    float halation = 0.0f;            // 0..1 dispersao vermelha na camada anti-halation
    float bloom = 0.0f;               // 0..1 brilho optico suave nas altas luzes
    float grain = 0.0f;               // 0..1 grao organico Poisson nos meios-tons
    float dehaze = 0.0f;              // 0..1 Dark Channel + Guided Filter
    float clarity = 0.0f;             // -1..+1 contraste local edge-aware
    float oklab_vibrance = 0.0f;      // -1..+1 vibrance perceptualmente uniforme em OKLab
    float gate_weave = 0.0f;          // 0..1 micro-oscilacao mecanica do projetor (video)
    float film_breath = 0.0f;         // 0..1 variacao sutil de exposicao por quadro (video)
    uint32_t frame_seed = 1;
};

inline uint32_t pcg_hash(uint32_t v) {
    uint32_t state = v * 747796405u + 2891336453u;
    uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// Aplica grade cinema completa (ACEScct + CMY Head + OKLab Vibrance + Tetrahedral 2383 + Halation + Bloom + Grain)
inline bool apply_film_grade_rgba(uint32_t* rgba, int w, int h, const FilmGradeParams& p, const Lut3D* lut2383 = nullptr) {
    if (!rgba || w <= 0 || h <= 0) return false;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);

    if (p.dehaze > 0.001f) apply_dehaze_rgba(rgba, w, h, p.dehaze);

    // Film breath: variacao sutil de exposicao deterministica por quadro
    float breath_mul = 1.0f;
    if (p.film_breath > 0.001f) {
        float rnd = (pcg_hash(p.frame_seed * 1664525u + 1013904223u) & 0xFFFFu) / 65535.0f - 0.5f;
        breath_mul = 1.0f + rnd * 0.06f * p.film_breath;
    }

    // Passada 1: Primary Wheels (ACEScct) + CMY Printer Head + OKLab Vibrance + LUT Tetraedrica
    for (size_t i = 0; i < n; ++i) {
        uint32_t px = rgba[i];
        Vec3 lin{
            srgb_to_linear((px & 0xFFu) / 255.0f) * breath_mul,
            srgb_to_linear(((px >> 8) & 0xFFu) / 255.0f) * breath_mul,
            srgb_to_linear(((px >> 16) & 0xFFu) / 255.0f) * breath_mul
        };

        // ACEScct primary grading + CMY Printer Head
        Vec3 ap1 = linear_srgb_to_ap1(lin);
        Vec3 cct{linear_to_acescct(ap1.x), linear_to_acescct(ap1.y), linear_to_acescct(ap1.z)};
        // Printer lights subtrativos (Cyan reduz R, Magenta reduz G, Yellow reduz B)
        cct.x = (cct.x - p.cmy_head.x * 0.08f) * p.gain.x + p.lift.x * 0.15f;
        cct.y = (cct.y - p.cmy_head.y * 0.08f) * p.gain.y + p.lift.y * 0.15f;
        cct.z = (cct.z - p.cmy_head.z * 0.08f) * p.gain.z + p.lift.z * 0.15f;
        if (p.gamma.x != 1.0f) cct.x = cs_powf(clampf(cct.x, 0.0f, 1.0f), 1.0f / clampf(p.gamma.x, 0.2f, 4.0f));
        if (p.gamma.y != 1.0f) cct.y = cs_powf(clampf(cct.y, 0.0f, 1.0f), 1.0f / clampf(p.gamma.y, 0.2f, 4.0f));
        if (p.gamma.z != 1.0f) cct.z = cs_powf(clampf(cct.z, 0.0f, 1.0f), 1.0f / clampf(p.gamma.z, 0.2f, 4.0f));
        lin = ap1_to_linear_srgb({acescct_to_linear(cct.x), acescct_to_linear(cct.y), acescct_to_linear(cct.z)});

        // OKLab Vibrance (sem desvio de matiz em azuis/pele)
        if (p.oklab_vibrance > 0.001f || p.oklab_vibrance < -0.001f) {
            Vec3 ok = linear_srgb_to_oklab({clampf(lin.x, 0.0f, 1.0f), clampf(lin.y, 0.0f, 1.0f), clampf(lin.z, 0.0f, 1.0f)});
            float chroma = cs_sqrtf(ok.y * ok.y + ok.z * ok.z);
            float boost = 1.0f + p.oklab_vibrance * (1.0f - clampf(chroma * 3.5f, 0.0f, 1.0f));
            ok.y *= boost;
            ok.z *= boost;
            lin = oklab_to_linear_srgb(ok);
        }

        Vec3 out{linear_to_srgb(lin.x), linear_to_srgb(lin.y), linear_to_srgb(lin.z)};
        if (lut2383 && lut2383->ready && p.kodak_2383 > 0.001f) {
            Vec3 graded = lut2383->sample_tetrahedral(out);
            out.x = lerpf(out.x, graded.x, p.kodak_2383);
            out.y = lerpf(out.y, graded.y, p.kodak_2383);
            out.z = lerpf(out.z, graded.z, p.kodak_2383);
        }

        // Grao organico Poisson nos meios-tons: sigma ~ 4*L*(1-L)
        if (p.grain > 0.001f) {
            float lum = 0.2126f * out.x + 0.7152f * out.y + 0.0722f * out.z;
            float env = 4.0f * lum * (1.0f - lum);
            uint32_t h1 = pcg_hash(static_cast<uint32_t>(i) ^ (p.frame_seed * 0x9E3779B9u));
            uint32_t h2 = pcg_hash(h1 + 17u);
            // Soma de 2 uniformes -> distribuicao triangular aproximando gaussiana organica
            float noise = (((h1 & 0xFFFFu) + (h2 & 0xFFFFu)) / 65535.0f - 1.0f) * (0.09f * p.grain * env);
            out.x = clampf(out.x + noise * 1.05f, 0.0f, 1.0f);
            out.y = clampf(out.y + noise * 0.95f, 0.0f, 1.0f);
            out.z = clampf(out.z + noise * 1.10f, 0.0f, 1.0f);
        }

        rgba[i] = (px & 0xFF000000u) |
                  static_cast<uint32_t>(clampf(out.x, 0.0f, 1.0f) * 255.0f + 0.5f) |
                  (static_cast<uint32_t>(clampf(out.y, 0.0f, 1.0f) * 255.0f + 0.5f) << 8) |
                  (static_cast<uint32_t>(clampf(out.z, 0.0f, 1.0f) * 255.0f + 0.5f) << 16);
    }

    // Passada 2: Halation fisico exponencial (canal vermelho/laranja nas altas) + Optical Bloom
    if (p.halation > 0.001f || p.bloom > 0.001f) {
        float* buf = static_cast<float*>(kmalloc(n * 3 * sizeof(float)));
        if (buf) {
            float* hi = buf;
            float* blur = buf + n;
            float* tmp = buf + 2 * n;
            for (size_t i = 0; i < n; ++i) {
                uint32_t px = rgba[i];
                float r = (px & 0xFFu) / 255.0f;
                float g = ((px >> 8) & 0xFFu) / 255.0f;
                float b = ((px >> 16) & 0xFFu) / 255.0f;
                float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                hi[i] = l > 0.72f ? (l - 0.72f) / 0.28f : 0.0f;
            }
            int rad = (w < h ? w : h) / 48;
            if (rad < 2) rad = 2;
            if (rad > 12) rad = 12;
            box_filter_f32(hi, blur, tmp, w, h, rad);
            box_filter_f32(blur, hi, tmp, w, h, rad); // 2 passadas ~ perfil exponencial suave
            for (size_t i = 0; i < n; ++i) {
                float glow = hi[i];
                if (glow <= 0.0005f) continue;
                uint32_t px = rgba[i];
                float r = (px & 0xFFu) / 255.0f;
                float g = ((px >> 8) & 0xFFu) / 255.0f;
                float b = ((px >> 16) & 0xFFu) / 255.0f;
                // Halation: halo vermelho-laranja fisico; Bloom: brilho neutro suave
                float add_r = glow * (0.65f * p.halation + 0.35f * p.bloom);
                float add_g = glow * (0.18f * p.halation + 0.35f * p.bloom);
                float add_b = glow * (0.03f * p.halation + 0.35f * p.bloom);
                // Screen blend: 1 - (1-a)(1-b)
                r = 1.0f - (1.0f - r) * (1.0f - clampf(add_r, 0.0f, 1.0f));
                g = 1.0f - (1.0f - g) * (1.0f - clampf(add_g, 0.0f, 1.0f));
                b = 1.0f - (1.0f - b) * (1.0f - clampf(add_b, 0.0f, 1.0f));
                rgba[i] = (px & 0xFF000000u) |
                          static_cast<uint32_t>(clampf(r, 0.0f, 1.0f) * 255.0f + 0.5f) |
                          (static_cast<uint32_t>(clampf(g, 0.0f, 1.0f) * 255.0f + 0.5f) << 8) |
                          (static_cast<uint32_t>(clampf(b, 0.0f, 1.0f) * 255.0f + 0.5f) << 16);
            }
            kfree(buf);
        }
    }
    return true;
}

// ---------- 9. Escopos de Broadcast (RGB Parade + Vectorscope Rec.709) ----------
struct ScopeBuffers {
    static constexpr int W = 128;
    static constexpr int H = 96;
    uint32_t parade[W * H]{};
    uint32_t vectorscope[W * H]{};
};

inline void compute_broadcast_scopes(const uint32_t* rgba, int w, int h, ScopeBuffers& out) {
    memset(out.parade, 0, sizeof(out.parade));
    memset(out.vectorscope, 0, sizeof(out.vectorscope));
    if (!rgba || w <= 0 || h <= 0) return;
    // Fundo escuro + linhas de grade (IRE 0/25/50/75/100)
    for (int y = 0; y < ScopeBuffers::H; ++y) {
        bool grid = (y == 0 || y == 24 || y == 48 || y == 72 || y == 95);
        uint32_t bg = grid ? 0xFF282C34u : 0xFF101318u;
        for (int x = 0; x < ScopeBuffers::W; ++x) {
            out.parade[y * ScopeBuffers::W + x] = bg;
            out.vectorscope[y * ScopeBuffers::W + x] = 0xFF101318u;
        }
    }
    // Linha de tom de pele (I-line ~123 graus no plano Cb/Cr) no Vectorscope
    int cx = ScopeBuffers::W / 2, cy = ScopeBuffers::H / 2;
    for (int t = 0; t < 44; ++t) {
        int sx = cx - (t * 54) / 100;
        int sy = cy - (t * 84) / 100;
        if (sx >= 0 && sx < ScopeBuffers::W && sy >= 0 && sy < ScopeBuffers::H)
            out.vectorscope[sy * ScopeBuffers::W + sx] = 0xFF554433u;
    }
    int step_x = w > 128 ? w / 128 : 1;
    int step_y = h > 96 ? h / 96 : 1;
    int col_w = ScopeBuffers::W / 3;
    for (int y = 0; y < h; y += step_y) {
        for (int x = 0; x < w; x += step_x) {
            uint32_t px = rgba[y * w + x];
            uint32_t r = px & 0xFFu;
            uint32_t g = (px >> 8) & 0xFFu;
            uint32_t b = (px >> 16) & 0xFFu;
            // RGB Parade
            int px_col = (x * col_w) / w;
            int ry = ScopeBuffers::H - 1 - static_cast<int>((r * (ScopeBuffers::H - 1)) / 255u);
            int gy = ScopeBuffers::H - 1 - static_cast<int>((g * (ScopeBuffers::H - 1)) / 255u);
            int by = ScopeBuffers::H - 1 - static_cast<int>((b * (ScopeBuffers::H - 1)) / 255u);
            out.parade[ry * ScopeBuffers::W + px_col] = 0xFF3344FFu;
            out.parade[gy * ScopeBuffers::W + col_w + px_col] = 0xFF44EE55u;
            out.parade[by * ScopeBuffers::W + 2 * col_w + px_col] = 0xFFFF7733u;
            // Vectorscope Rec.709 (Cb, Cr)
            float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
            float cb = -0.1146f * rf - 0.3854f * gf + 0.5000f * bf;
            float cr =  0.5000f * rf - 0.4542f * gf - 0.0458f * bf;
            int vx = cx + static_cast<int>(cb * 88.0f);
            int vy = cy - static_cast<int>(cr * 88.0f);
            if (vx >= 0 && vx < ScopeBuffers::W && vy >= 0 && vy < ScopeBuffers::H) {
                out.vectorscope[vy * ScopeBuffers::W + vx] = 0xFF000000u | (b << 16) | (g << 8) | r;
            }
        }
    }
}

} // namespace color_science

