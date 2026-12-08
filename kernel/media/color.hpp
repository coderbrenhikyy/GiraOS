#pragma once
// GiraOS Elite v2.1 — correcao de cor estilo filme para video (kernel/media/color.hpp).
//
// Namespace vcolor:: — LUT 3D com interpolacao trilinear real, curvas
// monotonicas de Hermite (Fritsch-Carlson), rodas Lift/Gamma/Gain, balanco
// de branco, halation/bloom (aproximacao documentada) e grao de filme
// deterministico.
//
// Relacao com o que ja existe (nao duplicar a toa):
//  * kernel/photo/color_science.hpp ja tem LUT tetraedrica, curvas, grade
//    Dehancer (halation/bloom/grao) e escopos — para FOTOS (Lume) e para o
//    Revela, operando sobre RGBA8888 com kmalloc. Este arquivo e a versao
//    para VIDEO: trabalha por quadro, sem alocar (o chamador fornece os
//    buffers), com presets parametrizados e pipeline documentada quadro a
//    quadro. Onde o algoritmo e o mesmo, o comentario diz a fonte.
//  * kernel/photo/develop.hpp (Lume) tem Lut3 33^3 trilinear; aqui a LUT e
//    17^3 (14739 floats, ~59 KB) — menor porque o video processa muitos
//    quadros por segundo e a LUT vive no projeto, nao por foto.
//
// O que e APROXIMACAO (nao e medicao de filme real, como no Lume/Revela):
//  * os presets ("teal-orange", "bleach", "noir"...) sao conjuntos de
//    parametros ajustados a olho a partir de descricoes publicas do visual;
//    nao reproduzem nenhum filme comercial nem nenhuma LUT vendida.
//  * halation/bloom usam borrao de caixa em 2 passadas sobre os realces
//    (aproxima um perfil gaussiano/exponencial, nao a difusao optica real
//    na camada anti-halation do filme).
//  * grao e ruido pseudoaleatorio deterministico (hash), nao granulacao
//    medida de um estoque de filme.
//
// Todas as cores sao floats 0..1 em sRGB (a menos que dito o contrario).
// Nada aqui aloca memoria: LUTs e curvas vivem em structs do chamador.
#include "../../include/types.hpp"
#include "vmath.hpp"

namespace vcolor {

struct Rgb { float r = 0, g = 0, b = 0; };
inline float clamp01(float v) { return vmath::clampf(v, 0.0f, 1.0f); }
inline float srgb_dec(float c) { return c <= 0.04045f ? c / 12.92f : vmath::powf_((c + 0.055f) / 1.055f, 2.4f); }
inline float srgb_enc(float c) {
    if (c <= 0) return 0;
    return c <= 0.0031308f ? c * 12.92f : 1.055f * vmath::powf_(c, 1.0f / 2.4f) - 0.055f;
}
inline float luma(const Rgb& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

// ------------------------------------------------------------------ LUT 3D (trilinear)
// Interpolacao trilinear nos 8 vertices vizinhos (mesma tecnica do Lut3 do
// Lume). Exata para transformacoes afins por celula; o erro cai com N.
// N=17: 17^3 = 4913 nos x 3 canais.
struct Lut3D {
    static constexpr int N = 17;
    float data[N * N * N * 3] = {};
    bool ready = false;
    void build_identity() {
        for (int b = 0; b < N; ++b)
            for (int g = 0; g < N; ++g)
                for (int r = 0; r < N; ++r) {
                    float* o = at(r, g, b);
                    o[0] = static_cast<float>(r) / (N - 1);
                    o[1] = static_cast<float>(g) / (N - 1);
                    o[2] = static_cast<float>(b) / (N - 1);
                }
        ready = true;
    }
    float* at(int r, int g, int b) { return data + ((static_cast<size_t>(b) * N + static_cast<size_t>(g)) * N + static_cast<size_t>(r)) * 3; }
    const float* at(int r, int g, int b) const { return data + ((static_cast<size_t>(b) * N + static_cast<size_t>(g)) * N + static_cast<size_t>(r)) * 3; }
    // Constroi a LUT avaliando `fn` em cada no. fn e ponteiro de funcao
    // (sem captura) para manter o header freestanding e sem std::function.
    typedef void (*Fn)(const float in[3], float out[3]);
    void build(Fn fn) {
        if (!fn) { build_identity(); return; }
        for (int b = 0; b < N; ++b)
            for (int g = 0; g < N; ++g)
                for (int r = 0; r < N; ++r) {
                    float in[3] = {static_cast<float>(r) / (N - 1), static_cast<float>(g) / (N - 1),
                                   static_cast<float>(b) / (N - 1)};
                    float out[3] = {};
                    fn(in, out);
                    float* o = at(r, g, b);
                    o[0] = clamp01(out[0]); o[1] = clamp01(out[1]); o[2] = clamp01(out[2]);
                }
        ready = true;
    }
    Rgb sample(const Rgb& c) const {
        if (!ready) return c;
        float fr = clamp01(c.r) * (N - 1), fg = clamp01(c.g) * (N - 1), fb = clamp01(c.b) * (N - 1);
        int r0 = static_cast<int>(fr), g0 = static_cast<int>(fg), b0 = static_cast<int>(fb);
        if (r0 > N - 2) r0 = N - 2;
        if (g0 > N - 2) g0 = N - 2;
        if (b0 > N - 2) b0 = N - 2;
        float tr = fr - static_cast<float>(r0), tg = fg - static_cast<float>(g0), tb = fb - static_cast<float>(b0);
        const float* c000 = at(r0, g0, b0);
        const float* c100 = at(r0 + 1, g0, b0);
        const float* c010 = at(r0, g0 + 1, b0);
        const float* c110 = at(r0 + 1, g0 + 1, b0);
        const float* c001 = at(r0, g0, b0 + 1);
        const float* c101 = at(r0 + 1, g0, b0 + 1);
        const float* c011 = at(r0, g0 + 1, b0 + 1);
        const float* c111 = at(r0 + 1, g0 + 1, b0 + 1);
        Rgb o;
        float* oc = &o.r;
        for (int k = 0; k < 3; ++k) {
            float a = vmath::lerpf(c000[k], c100[k], tr);
            float b = vmath::lerpf(c010[k], c110[k], tr);
            float cc = vmath::lerpf(c001[k], c101[k], tr);
            float d = vmath::lerpf(c011[k], c111[k], tr);
            oc[k] = vmath::lerpf(vmath::lerpf(a, b, tg), vmath::lerpf(cc, d, tg), tb);
        }
        return o;
    }
    // Mistura esta LUT com a identidade (amount 0 = identidade, 1 = LUT).
    Rgb sample_mix(const Rgb& c, float amount) const {
        Rgb g = sample(c);
        float a = clamp01(amount);
        return {vmath::lerpf(c.r, g.r, a), vmath::lerpf(c.g, g.g, a), vmath::lerpf(c.b, g.b, a)};
    }
};

// Funcoes de construcao de LUTs de aparencia (parametros ajustados a olho;
// ver o cabecalho). Cada uma e uma funcao pura no -> out.
inline void lut_fn_teal_orange(const float in[3], float out[3]) {
    // Sombras para o teal (verde-azulado), realces para o laranja; curva S
    // suave de contraste. Inspirado no split-toning do Kodak 2383 de
    // color_science.hpp, com outros coeficientes.
    float lr = in[0], lg = in[1], lb = in[2];
    auto s_curve = [](float x) { return vmath::clampf(x * x * (3.0f - 2.0f * x) * 0.55f + x * 0.45f, 0.0f, 1.0f); };
    float r = s_curve(lr), g = s_curve(lg), b = s_curve(lb);
    float lum = luma(Rgb{r, g, b});
    float sh = (1.0f - lum) * (1.0f - lum);
    float hi = lum * lum;
    out[0] = clamp01(r - 0.030f * sh + 0.050f * hi);
    out[1] = clamp01(g + 0.010f * sh + 0.020f * hi);
    out[2] = clamp01(b + 0.045f * sh - 0.060f * hi);
    float ol = luma(Rgb{out[0], out[1], out[2]});
    float sat = 1.10f - 0.20f * hi;
    for (int k = 0; k < 3; ++k) out[k] = clamp01(ol + (out[k] - ol) * sat);
}
inline void lut_fn_bleach(const float in[3], float out[3]) {
    // "Bleach bypass": contraste alto, saturacao baixa, pretos densos.
    // (Aparencia; o processo quimico real de retencao de prata nao e simulado.)
    float l = luma(Rgb{in[0], in[1], in[2]});
    for (int k = 0; k < 3; ++k) {
        float x = in[k];
        x = vmath::clampf((x - 0.5f) * 1.35f + 0.5f, 0.0f, 1.0f);
        out[k] = clamp01(l + (x - l) * 0.55f);
    }
}
inline void lut_fn_noir(const float in[3], float out[3]) {
    // Preto e branco de alto contraste (pesos Rec.709), com leve
    // esmagamento de sombras.
    float l = 0.2126f * in[0] + 0.7152f * in[1] + 0.0722f * in[2];
    float v = clamp01((l - 0.08f) * 1.25f);
    out[0] = out[1] = out[2] = v;
}
inline void lut_fn_warm_film(const float in[3], float out[3]) {
    float l = luma(Rgb{in[0], in[1], in[2]});
    float sh = (1.0f - l) * (1.0f - l), hi = l * l;
    out[0] = clamp01(in[0] + 0.020f * sh + 0.025f * hi);
    out[1] = clamp01(in[1] + 0.005f * sh);
    out[2] = clamp01(in[2] - 0.015f * sh - 0.020f * hi);
}
inline void lut_fn_cool_film(const float in[3], float out[3]) {
    float l = luma(Rgb{in[0], in[1], in[2]});
    float sh = (1.0f - l) * (1.0f - l), hi = l * l;
    out[0] = clamp01(in[0] - 0.020f * sh - 0.015f * hi);
    out[1] = clamp01(in[1] + 0.002f * sh);
    out[2] = clamp01(in[2] + 0.025f * sh + 0.010f * hi);
}

// ------------------------------------------------------------------ curvas (Hermite monotona)
// Mesma matematica de color_science::MonotoneCurve (Fritsch-Carlson 1980):
// interpola pontos de controle sem overshoot e assa uma LUT de 256 entradas.
struct Curve {
    static constexpr int MAX_PTS = 8;
    float px[MAX_PTS] = {0.0f, 1.0f};
    float py[MAX_PTS] = {0.0f, 1.0f};
    int count = 2;
    float lut[256] = {};
    void set_identity() {
        count = 2; px[0] = 0; py[0] = 0; px[1] = 1; py[1] = 1;
        bake();
    }
    bool set_points(const float* xs, const float* ys, int n) {
        if (n < 2 || n > MAX_PTS || !xs || !ys) return false;
        count = n;
        for (int i = 0; i < n; ++i) { px[i] = clamp01(xs[i]); py[i] = clamp01(ys[i]); }
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
                if (px[j] < px[i]) {
                    float tx = px[i]; px[i] = px[j]; px[j] = tx;
                    float ty = py[i]; py[i] = py[j]; py[j] = ty;
                }
        for (int i = 1; i < n; ++i) if (px[i] <= px[i - 1]) return false;
        bake();
        return true;
    }
    void bake() {
        float d[MAX_PTS] = {}, m[MAX_PTS] = {};
        for (int i = 0; i + 1 < count; ++i) {
            float dx = px[i + 1] - px[i];
            d[i] = dx > 1e-6f ? (py[i + 1] - py[i]) / dx : 0.0f;
        }
        m[0] = d[0];
        m[count - 1] = d[count - 2];
        for (int i = 1; i + 1 < count; ++i)
            m[i] = (d[i - 1] * d[i] <= 0.0f) ? 0.0f : 0.5f * (d[i - 1] + d[i]);
        for (int i = 0; i + 1 < count; ++i) {
            if (d[i] == 0.0f) { m[i] = m[i + 1] = 0.0f; continue; }
            float a = m[i] / d[i], b = m[i + 1] / d[i];
            float s2 = a * a + b * b;
            if (s2 > 9.0f) {
                float tau = 3.0f / vmath::sqrtf_(s2);
                m[i] = tau * a * d[i];
                m[i + 1] = tau * b * d[i];
            }
        }
        for (int k = 0; k < 256; ++k) {
            float x = static_cast<float>(k) / 255.0f;
            if (x <= px[0]) { lut[k] = py[0]; continue; }
            if (x >= px[count - 1]) { lut[k] = py[count - 1]; continue; }
            int seg = 0;
            while (seg + 2 < count && x > px[seg + 1]) ++seg;
            float h = px[seg + 1] - px[seg];
            float t = h > 1e-6f ? (x - px[seg]) / h : 0.0f;
            float t2 = t * t, t3 = t2 * t;
            float v = (2 * t3 - 3 * t2 + 1) * py[seg] + (t3 - 2 * t2 + t) * h * m[seg] +
                      (-2 * t3 + 3 * t2) * py[seg + 1] + (t3 - t2) * h * m[seg + 1];
            lut[k] = clamp01(v);
        }
    }
    float eval(float x) const {
        float f = clamp01(x) * 255.0f;
        int i = static_cast<int>(f);
        if (i >= 255) return lut[255];
        return vmath::lerpf(lut[i], lut[i + 1], f - static_cast<float>(i));
    }
};

// ------------------------------------------------------------------ rodas de cor
struct Wheels {
    float lift[3] = {0, 0, 0};    // -1..1, por canal (soma nas sombras)
    float gamma[3] = {0, 0, 0};   // -1..1, deslocamento (expoente 1/(1+g))
    float gain[3] = {0, 0, 0};    // -1..1, por canal (multiplica)
    float lift_m = 0, gamma_m = 0, gain_m = 0;  // mestres (-1..1)
};
// Lift/Gamma/Gain classico (DaVinci Resolve): lift soma ponderado por
// (1-x) — afeta as sombras sem tocar o branco; gain multiplica; gamma
// aplica potencia em torno de 1. Mesma ordem do Revela (process()).
inline Rgb apply_wheels(const Rgb& in, const Wheels& w) {
    Rgb o;
    float* oc = &o.r;
    const float* ic = &in.r;
    for (int c = 0; c < 3; ++c) {
        float x = ic[c];
        x *= (1.0f + w.gain_m) * (1.0f + w.gain[c]);
        float lf = w.lift_m + w.lift[c];
        x = x + lf * (1.0f - x);
        float gm = (1.0f + w.gamma_m) * (1.0f + w.gamma[c]);
        if (gm < 0.1f) gm = 0.1f;
        if (gm > 4.0f) gm = 4.0f;
        x = x > 0 ? vmath::powf_(x, 1.0f / gm) : x;
        oc[c] = clamp01(x);
    }
    return o;
}
// Balanco de branco por temperatura/matiz (mesmos fatores do Revela):
// temp>0 aquece (R sobe, B desce), tint>0 esverdeia (G desce).
// temp/tint em -100..100.
inline Rgb apply_white_balance(const Rgb& in, float temp, float tint) {
    float t = vmath::clampf(temp, -100.0f, 100.0f) / 100.0f;
    float ti = vmath::clampf(tint, -100.0f, 100.0f) / 100.0f;
    return {clamp01(in.r * (1.0f + 0.30f * t)), clamp01(in.g * (1.0f - 0.22f * ti)),
            clamp01(in.b * (1.0f - 0.30f * t))};
}

// ------------------------------------------------------------------ grao de filme
// Ruido deterministico: soma de 2 uniformes (distribuicao triangular, que
// aproxima uma gaussiana) por pixel, com envelope nos meios-tons
// (4*L*(1-L), pico em L=0.5 — como em color_science::apply_film_grade_rgba).
// Mesma (x, y, quadro, semente) -> mesmo grao, sempre. O grao muda por
// quadro (frame), como no filme real; congele `frame` para grao estatico.
inline float grain_value(int32_t x, int32_t y, int32_t frame, uint32_t seed) {
    float n1 = vmath::noise_at(x, y, frame, seed);
    float n2 = vmath::noise_at(x + 101, y + 57, frame, seed ^ 0x9E3779B9u);
    return 0.5f * (n1 + n2);
}
inline Rgb apply_grain(const Rgb& in, int32_t x, int32_t y, int32_t frame, uint32_t seed, float amount) {
    if (amount <= 0.001f) return in;
    float lum = luma(in);
    float env = 4.0f * lum * (1.0f - lum);
    float n = grain_value(x, y, frame, seed) * (0.09f * amount * env);
    return {clamp01(in.r + n * 1.05f), clamp01(in.g + n * 0.95f), clamp01(in.b + n * 1.10f)};
}

// ------------------------------------------------------------------ halation / bloom (aproximacao)
// Borrao de caixa separavel em 2 passadas sobre um plano float (o mesmo
// box_blur de develop.hpp). Usado para espalhar os realces. E uma
// aproximacao: o halation real e difusao na camada anti-halation do filme
// (perfil exponencial, so no vermelho/laranja); aqui o perfil e o de um
// borrao de caixa duplo e a cor do halo e parametrizada.
inline void box_blur_plane(float* p, int32_t w, int32_t h, int32_t r, float* tmp) {
    if (r <= 0 || w <= 0 || h <= 0 || !p || !tmp) return;
    float inv = 1.0f / static_cast<float>(2 * r + 1);
    for (int32_t y = 0; y < h; ++y) {
        float* row = p + static_cast<size_t>(y) * static_cast<size_t>(w);
        float s = 0;
        for (int32_t k = -r; k <= r; ++k) {
            int32_t xx = k < 0 ? 0 : (k >= w ? w - 1 : k);
            s += row[xx];
        }
        for (int32_t x = 0; x < w; ++x) {
            tmp[x] = s * inv;
            int32_t add = x + r + 1 < w ? x + r + 1 : w - 1;
            int32_t rem = x - r > 0 ? x - r : 0;
            s += row[add] - row[rem];
        }
        for (int32_t x = 0; x < w; ++x) row[x] = tmp[x];
    }
    for (int32_t x = 0; x < w; ++x) {
        float s = 0;
        for (int32_t k = -r; k <= r; ++k) {
            int32_t yy = k < 0 ? 0 : (k >= h ? h - 1 : k);
            s += p[static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        }
        for (int32_t y = 0; y < h; ++y) {
            tmp[y] = s * inv;
            int32_t add = y + r + 1 < h ? y + r + 1 : h - 1;
            int32_t rem = y - r > 0 ? y - r : 0;
            s += p[static_cast<size_t>(add) * static_cast<size_t>(w) + static_cast<size_t>(x)] -
                 p[static_cast<size_t>(rem) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        }
        for (int32_t y = 0; y < h; ++y) p[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = tmp[y];
    }
}
// Aplica bloom+halation num quadro RGBA8888 (0xAARRGGBB) in-place.
// `scratch` precisa de 3*w*h floats (mascara, borrao, linha temporaria);
// devolve false se o scratch for pequeno demais. threshold: luminancia
// acima da qual o pixel "brilha"; strength 0..1; halation 0..1 (parte do
// brilho que vai para o halo vermelho-laranja em vez do branco neutro).
inline bool apply_bloom(uint32_t* rgba, int32_t w, int32_t h, float threshold, float strength,
                        float halation, float* scratch, size_t scratch_floats) {
    if (!rgba || w <= 0 || h <= 0 || strength <= 0.001f) return true;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    if (!scratch || scratch_floats < n * 3) return false;
    float* hi = scratch;
    float* blur = scratch + n;
    float* tmp = scratch + 2 * n;
    for (size_t i = 0; i < n; ++i) {
        uint32_t px = rgba[i];
        float r = static_cast<float>(px & 0xFFu) / 255.0f;
        float g = static_cast<float>((px >> 8) & 0xFFu) / 255.0f;
        float b = static_cast<float>((px >> 16) & 0xFFu) / 255.0f;
        float l = luma(Rgb{r, g, b});
        hi[i] = l > threshold ? (l - threshold) / (1.0f - threshold) : 0.0f;
    }
    int32_t rad = (w < h ? w : h) / 48;
    if (rad < 2) rad = 2;
    if (rad > 12) rad = 12;
    for (size_t i = 0; i < n; ++i) blur[i] = hi[i];
    box_blur_plane(blur, w, h, rad, tmp);
    box_blur_plane(blur, w, h, rad, tmp);
    float hal = vmath::clampf(halation, 0.0f, 1.0f);
    float str = vmath::clampf(strength, 0.0f, 1.0f);
    for (size_t i = 0; i < n; ++i) {
        float glow = blur[i] * str;
        if (glow <= 0.0005f) continue;
        uint32_t px = rgba[i];
        float r = static_cast<float>(px & 0xFFu) / 255.0f;
        float g = static_cast<float>((px >> 8) & 0xFFu) / 255.0f;
        float b = static_cast<float>((px >> 16) & 0xFFu) / 255.0f;
        float add_r = glow * (0.65f * hal + 0.35f * (1.0f - hal));
        float add_g = glow * (0.18f * hal + 0.35f * (1.0f - hal));
        float add_b = glow * (0.03f * hal + 0.35f * (1.0f - hal));
        // Screen blend: 1 - (1-a)(1-b).
        r = 1.0f - (1.0f - r) * (1.0f - clamp01(add_r));
        g = 1.0f - (1.0f - g) * (1.0f - clamp01(add_g));
        b = 1.0f - (1.0f - b) * (1.0f - clamp01(add_b));
        rgba[i] = (px & 0xFF000000u) | static_cast<uint32_t>(clamp01(r) * 255.0f + 0.5f) |
                  (static_cast<uint32_t>(clamp01(g) * 255.0f + 0.5f) << 8) |
                  (static_cast<uint32_t>(clamp01(b) * 255.0f + 0.5f) << 16);
    }
    return true;
}

// ------------------------------------------------------------------ presets (parametros, nao "IA")
struct GradeParams {
    float exposure_ev = 0;    // -5..5
    float temp = 0, tint = 0; // -100..100
    float contrast = 1.0f;    // multiplicador em torno do pivo
    float pivot = 0.435f;
    float saturation = 1.0f;
    Wheels wheels;
    Curve curve;              // curva mestra (identidade por padrao)
    const Lut3D* lut = nullptr;
    float lut_amount = 0;     // 0..1
    float grain = 0;          // 0..1
    uint32_t grain_seed = 1;
    float bloom = 0, halation = 0;
    GradeParams() { curve.set_identity(); }
};
inline GradeParams preset_teal_orange() {
    GradeParams p;
    p.contrast = 1.08f; p.saturation = 1.10f;
    return p;  // a LUT teal-orange e aplicada pelo chamador (lut_amount 0.8)
}
inline GradeParams preset_bleach() {
    GradeParams p;
    p.contrast = 1.15f; p.saturation = 0.70f;
    return p;
}
inline GradeParams preset_noir() {
    GradeParams p;
    p.contrast = 1.25f; p.saturation = 0.0f;
    return p;
}
inline GradeParams preset_warm_film() {
    GradeParams p;
    p.temp = 12; p.saturation = 1.05f; p.grain = 0.25f; p.halation = 0.3f; p.bloom = 0.15f;
    return p;
}
inline GradeParams preset_cool_film() {
    GradeParams p;
    p.temp = -12; p.saturation = 1.0f; p.grain = 0.2f;
    return p;
}
// Pipeline completa de um pixel (ordem documentada, igual a do Revela):
// exposicao (linear) -> balanco de branco -> rodas -> contraste/pivo ->
// saturacao -> curva mestra -> LUT -> grao. O bloom/halation e por quadro
// (apply_bloom), nao por pixel, e fica fora daqui.
inline Rgb apply_grade(const Rgb& in, const GradeParams& p, int32_t x, int32_t y, int32_t frame) {
    float ev = vmath::powf_(2.0f, p.exposure_ev);
    Rgb lin{srgb_dec(in.r) * ev, srgb_dec(in.g) * ev, srgb_dec(in.b) * ev};
    Rgb srgb{srgb_enc(clamp01(lin.r)), srgb_enc(clamp01(lin.g)), srgb_enc(clamp01(lin.b))};
    Rgb v = apply_white_balance(srgb, p.temp, p.tint);
    v = apply_wheels(v, p.wheels);
    float* vc = &v.r;
    for (int c = 0; c < 3; ++c) vc[c] = clamp01((vc[c] - p.pivot) * p.contrast + p.pivot);
    float l = luma(v);
    for (int c = 0; c < 3; ++c) vc[c] = clamp01(l + (vc[c] - l) * p.saturation);
    for (int c = 0; c < 3; ++c) vc[c] = p.curve.eval(vc[c]);
    if (p.lut && p.lut_amount > 0.001f) v = p.lut->sample_mix(v, p.lut_amount);
    v = apply_grain(v, x, y, frame, p.grain_seed, p.grain);
    return v;
}

// ------------------------------------------------------------------ escopos (medicao, nao "analise por IA")
struct FrameStats {
    uint32_t hist_luma[256] = {};
    uint32_t clipped_hi = 0;  // pixels com algum canal >= 254
    uint32_t clipped_lo = 0;  // pixels com todos os canais <= 1
    float avg_luma = 0;
};
// Histograma de luminancia + contagem de estouro, sobre RGBA8888.
inline FrameStats frame_stats(const uint32_t* rgba, int32_t w, int32_t h) {
    FrameStats s;
    if (!rgba || w <= 0 || h <= 0) return s;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    double sum = 0;
    for (size_t i = 0; i < n; ++i) {
        uint32_t px = rgba[i];
        uint32_t r = px & 0xFFu, g = (px >> 8) & 0xFFu, b = (px >> 16) & 0xFFu;
        float l = 0.2126f * static_cast<float>(r) + 0.7152f * static_cast<float>(g) + 0.0722f * static_cast<float>(b);
        int bin = static_cast<int>(l + 0.5f);
        if (bin < 0) bin = 0;
        if (bin > 255) bin = 255;
        s.hist_luma[bin]++;
        if (r >= 254 || g >= 254 || b >= 254) ++s.clipped_hi;
        if (r <= 1 && g <= 1 && b <= 1) ++s.clipped_lo;
        sum += l;
    }
    s.avg_luma = static_cast<float>(sum / static_cast<double>(n));
    return s;
}

} // namespace vcolor
