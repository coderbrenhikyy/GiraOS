#pragma once
#include "color_science.hpp"
// Lume — motor de revelacao de fotografias (nao destrutivo).
//
// A foto original nunca e alterada: a edicao e um conjunto de parametros
// (Params) guardado num arquivo ao lado da foto (".lume"). O motor refaz a
// imagem a partir do original a cada mudanca:
//
//   1. geometria: distorcao e aberracao cromatica do perfil de lente simulado
//      + correcao manual de lente + recorte de zoom (distancia focal);
//   2. reducao de ruido (luminancia: filtro bilateral; cor: borrao da croma);
//   3. balanco de branco e exposicao (linear), mascaras de exposicao/temperatura;
//   4. optica: desfoque de profundidade de campo com piramide gaussiana,
//      bokeh nos realces com o formato da lente (disco, olho de gato, bolha
//      de sabao) e redemoinho tangencial (Helios, Petzval);
//   5. carater da lente: brilho difuso, veu, vinheta, tonalidade;
//   6. tom: pontos branco/preto, realces, sombras, contraste e curva de pontos
//      (Hermite monotona) -> espaco de exibicao sRGB;
//   7. cor: vibracao (protege tons de pele) e saturacao, mascaras locais;
//   8. pelicula: LUT 3D 33^3 do modelo do filme + halacao;
//   9. nitidez (mascara de nitidez na luminancia);
//  10. vinheta de efeito e granulacao.
//
// HONESTIDADE: os perfis de lente e de filme sao APROXIMACOES VISUAIS ajustadas
// a olho a partir de caracteristicas publicamente descritas (redemoinho do
// Helios-44, curvatura de campo da Petzval, distorcao das grande-angulares,
// paleta de cada filme). Nao sao medicoes de lentes ou de filmes reais e nao
// reproduzem a fisica exata. Uma foto 2D nao tem profundidade real: o mapa de
// profundidade automatico e uma estimativa heuristica (nitidez local, tons de
// pele e posicao no quadro), sem rede neural.
#include "../image.hpp"
#include "../kmath.hpp"
#include "../parallel.hpp"

namespace lume {

// ------------------------------------------------------------------ utilidades
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float sqrtf_(float x) { return x > 0 ? __builtin_sqrtf(x) : 0.0f; }
inline float powf_(float b, float e) { return b <= 0 ? 0.0f : static_cast<float>(kmath::pow(static_cast<double>(b), static_cast<double>(e))); }
inline float expf_(float x) { return static_cast<float>(kmath::exp(static_cast<double>(x))); }
inline float sinf_(float x) { return static_cast<float>(kmath::sin(static_cast<double>(x))); }
inline float smooth(float a, float b, float x) { float t = clampf((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
inline int32_t floori(float x) { int32_t i = static_cast<int32_t>(x); return (x < 0 && static_cast<float>(i) != x) ? i - 1 : i; }
// 2^x e log2(x) rapidos (erro < 1e-6).
// [SEGURANCA-v2.2 2026-12-06] P-05 (precisao): a versao anterior usava um
// polinomio de 3a/4a ordem com erro de ate 0,307 em log2 (medido no harness
// desta frente). Unificada com kernel/media/ed_math.hpp (serie atanh p/
// ln(m) + Taylor de e^z ate z^8/8!), a implementacao de referencia do
// projeto; vmath, ed_math e develop agora usam o mesmo algoritmo.
inline float fast_exp2(float x) {
    x = clampf(x, -60, 60);
    int32_t i = floori(x);
    float f = x - static_cast<float>(i);
    float z = f * 0.6931471805599453f;
    float r = 1.0f + z * (1.0f + z * (0.5f + z * (1.0f / 6 + z * (1.0f / 24 + z * (1.0f / 120 + z * (1.0f / 720 + z * (1.0f / 5040 + z * (1.0f / 40320))))))));
    uint32_t bits;
    __builtin_memcpy(&bits, &r, 4);
    bits += static_cast<uint32_t>(i) << 23;
    __builtin_memcpy(&r, &bits, 4);
    return r;
}
inline float fast_log2(float x) {
    if (x <= 1e-20f) return -66.0f;
    uint32_t bits;
    __builtin_memcpy(&bits, &x, 4);
    int32_t e = static_cast<int32_t>((bits >> 23) & 255) - 127;
    bits = (bits & 0x007FFFFFu) | 0x3F800000u;
    float m;
    __builtin_memcpy(&m, &bits, 4);  // m em [1,2)
    float y = (m - 1.0f) / (m + 1.0f);
    float y2 = y * y;
    float s = y * (1.0f + y2 * (1.0f / 3 + y2 * (1.0f / 5 + y2 * (1.0f / 7 + y2 * (1.0f / 9)))));
    return static_cast<float>(e) + 2.8853900817779268f * s;  // 2/ln(2)
}
inline float srgb_dec(float c) { return c <= 0.04045f ? c / 12.92f : powf_((c + 0.055f) / 1.055f, 2.4f); }
inline float srgb_enc(float c) { if (c <= 0) return 0; return c <= 0.0031308f ? c * 12.92f : 1.055f * powf_(c, 1.0f / 2.4f) - 0.055f; }
// [SEGURANCA-v2.2 2026-12-06] P-02: a guarda 'static bool ready' de
// srgb_table() era uma race (mesmo padrao de A-06 em kernel/audio/mp3.hpp).
// Spinlock atomico (__atomic_*): a construcao acontece sob o lock e 'ready'
// so e lido/escrito sob o lock.
inline void srgb_table_lock_acquire(uint32_t& lk) {
    while (__atomic_exchange_n(&lk, 1u, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lk, __ATOMIC_RELAXED)) { }
    }
}
inline void srgb_table_lock_release(uint32_t& lk) { __atomic_store_n(&lk, 0u, __ATOMIC_RELEASE); }
inline const float* srgb_table() {
    static float t[256];
    static uint32_t lk = 0;
    static bool ready = false;
    srgb_table_lock_acquire(lk);
    if (!ready) { for (int i = 0; i < 256; ++i) t[i] = srgb_dec(static_cast<float>(i) / 255.0f); ready = true; }
    srgb_table_lock_release(lk);
    return t;
}
inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return x; }
inline float noise_at(int32_t x, int32_t y, uint32_t seed) {
    uint32_t h = hash32(static_cast<uint32_t>(x) * 0x9E3779B1u ^ hash32(static_cast<uint32_t>(y) + seed));
    return static_cast<float>(h & 0xFFFF) / 32767.5f - 1.0f;
}

// ------------------------------------------------------------------ imagem de trabalho
struct FImage {
    int32_t w = 0, h = 0;
    float*  p = nullptr;   // RGB intercalado
    bool alloc(int32_t W, int32_t H) {
        if (p && w == W && h == H) return true;
        release();
        if (W <= 0 || H <= 0) return false;
        p = static_cast<float*>(kmalloc(sizeof(float) * 3 * static_cast<size_t>(W) * static_cast<size_t>(H)));
        if (!p) return false;
        w = W; h = H;
        return true;
    }
    void release() { if (p) kfree(p); p = nullptr; w = h = 0; }
    float* at(int32_t x, int32_t y) { return p + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3; }
    const float* at(int32_t x, int32_t y) const { return p + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3; }
    size_t count() const { return static_cast<size_t>(w) * static_cast<size_t>(h); }
    // amostra bilinear de um canal (coordenadas em pixels; fora da imagem = borda)
    float sample(float x, float y, int c) const {
        x = clampf(x, 0, static_cast<float>(w - 1)); y = clampf(y, 0, static_cast<float>(h - 1));
        int32_t x0 = static_cast<int32_t>(x), y0 = static_cast<int32_t>(y);
        int32_t x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
        float tx = x - static_cast<float>(x0), ty = y - static_cast<float>(y0);
        float a = at(x0, y0)[c], b = at(x1, y0)[c], cc = at(x0, y1)[c], d = at(x1, y1)[c];
        return lerpf(lerpf(a, b, tx), lerpf(cc, d, tx), ty);
    }
    void sample3(float x, float y, float o[3]) const {
        x = clampf(x, 0, static_cast<float>(w - 1)); y = clampf(y, 0, static_cast<float>(h - 1));
        int32_t x0 = static_cast<int32_t>(x), y0 = static_cast<int32_t>(y);
        int32_t x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
        float tx = x - static_cast<float>(x0), ty = y - static_cast<float>(y0);
        const float *a = at(x0, y0), *b = at(x1, y0), *c = at(x0, y1), *d = at(x1, y1);
        for (int k = 0; k < 3; ++k) o[k] = lerpf(lerpf(a[k], b[k], tx), lerpf(c[k], d[k], tx), ty);
    }
};

// Reducao por media de area: sRGB 8 bits -> linear float, no tamanho W x H.
inline bool downscale_linear(const img::Image& src, int32_t W, int32_t H, FImage& out) {
    if (!src.px || src.w <= 0 || src.h <= 0 || !out.alloc(W, H)) return false;
    const float* dec = srgb_table();
    for (int32_t y = 0; y < H; ++y) {
        int32_t sy0 = static_cast<int32_t>(static_cast<int64_t>(y) * src.h / H);
        int32_t sy1 = static_cast<int32_t>(static_cast<int64_t>(y + 1) * src.h / H);
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int32_t x = 0; x < W; ++x) {
            int32_t sx0 = static_cast<int32_t>(static_cast<int64_t>(x) * src.w / W);
            int32_t sx1 = static_cast<int32_t>(static_cast<int64_t>(x + 1) * src.w / W);
            if (sx1 <= sx0) sx1 = sx0 + 1;
            float r = 0, g = 0, b = 0;
            int n = 0;
            for (int32_t yy = sy0; yy < sy1 && yy < src.h; ++yy)
                for (int32_t xx = sx0; xx < sx1 && xx < src.w; ++xx) {
                    uint32_t p = src.px[static_cast<size_t>(yy) * static_cast<size_t>(src.w) + static_cast<size_t>(xx)];
                    r += dec[(p >> 16) & 255]; g += dec[(p >> 8) & 255]; b += dec[p & 255]; ++n;
                }
            float* o = out.at(x, y);
            float inv = n ? 1.0f / static_cast<float>(n) : 0;
            o[0] = r * inv; o[1] = g * inv; o[2] = b * inv;
        }
    }
    return true;
}

// Borrao de caixa separavel em um plano float (raio em pixels), com somas corridas.
inline void box_blur_plane(float* p, int32_t w, int32_t h, int32_t r, float* tmp) {
    if (r <= 0 || w <= 0 || h <= 0) return;
    float inv = 1.0f / static_cast<float>(2 * r + 1);
    for (int32_t y = 0; y < h; ++y) {
        float* row = p + static_cast<size_t>(y) * static_cast<size_t>(w);
        float s = 0;
        for (int32_t k = -r; k <= r; ++k) s += row[kstd::clamp_i32(k, 0, w - 1)];
        for (int32_t x = 0; x < w; ++x) {
            tmp[x] = s * inv;
            s += row[kstd::min_i32(x + r + 1, w - 1)] - row[kstd::max_i32(x - r, 0)];
        }
        for (int32_t x = 0; x < w; ++x) row[x] = tmp[x];
    }
    for (int32_t x = 0; x < w; ++x) {
        float s = 0;
        for (int32_t k = -r; k <= r; ++k) s += p[static_cast<size_t>(kstd::clamp_i32(k, 0, h - 1)) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        for (int32_t y = 0; y < h; ++y) {
            tmp[y] = s * inv;
            s += p[static_cast<size_t>(kstd::min_i32(y + r + 1, h - 1)) * static_cast<size_t>(w) + static_cast<size_t>(x)]
               - p[static_cast<size_t>(kstd::max_i32(y - r, 0)) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        }
        for (int32_t y = 0; y < h; ++y) p[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = tmp[y];
    }
}

// ------------------------------------------------------------------ perfis de lente (simulacao)
struct LensProfile {
    const char* name;
    const char* desc;
    float focal_lo, focal_hi;   // mm (iguais = lente fixa)
    float k1, k1_tele;          // distorcao radial (>0 barril, <0 almofada); k1_tele = ponta tele do zoom
    float fisheye;              // termo de 4a ordem (olho de peixe)
    float vignette, swirl, field, cat_eye, ca, bloom, flare, warm, bubble, dof, soft;
};

constexpr int LENSES = 8;
inline const LensProfile& lens_profile(int i) {
    static constexpr LensProfile L[LENSES] = {
        {"Helios-44-2 58 mm f/2", "Soviética (câmeras Zenit): bokeh em redemoinho, olho de gato nas bordas, contraste baixo e brilho nos realces",
         58, 58, 0.02f, 0.02f, 0.0f, 0.35f, 0.70f, 0.25f, 0.65f, 0.0040f, 0.30f, 0.06f, 0.15f, 0.25f, 1.00f, 0.15f},
        {"Jupiter-9 85 mm f/2", "Soviética de retrato: desfoque cremoso, brilho difuso (glow) e cores quentes",
         85, 85, 0.01f, 0.01f, 0.0f, 0.30f, 0.15f, 0.15f, 0.45f, 0.0030f, 0.45f, 0.08f, 0.20f, 0.10f, 1.35f, 0.20f},
        {"Petzval 58 mm f/1.9", "Centro nítido, bordas suaves (curvatura de campo) e redemoinho forte no fundo",
         58, 58, 0.00f, 0.00f, 0.0f, 0.50f, 1.00f, 0.80f, 0.80f, 0.0050f, 0.35f, 0.07f, 0.10f, 0.45f, 1.10f, 0.10f},
        {"Petzval 85 mm f/2.2", "Redemoinho com fundo mais desfocado e enquadramento mais fechado",
         85, 85, 0.00f, 0.00f, 0.0f, 0.40f, 0.90f, 0.65f, 0.70f, 0.0045f, 0.30f, 0.06f, 0.10f, 0.40f, 1.45f, 0.10f},
        {"Optex 4 mm (olho de peixe)", "Grande-angular extrema: distorção em barril, vinheta forte e quase tudo em foco",
         4, 4, 0.55f, 0.55f, 0.35f, 0.60f, 0.00f, 0.20f, 0.00f, 0.0080f, 0.15f, 0.05f, 0.05f, 0.00f, 0.10f, 0.20f},
        {"Optex 8 mm grande-angular", "Barril forte e campo amplo, com pouca profundidade de campo rasa",
         8, 8, 0.30f, 0.30f, 0.12f, 0.40f, 0.00f, 0.10f, 0.00f, 0.0050f, 0.10f, 0.04f, 0.05f, 0.00f, 0.20f, 0.15f},
        {"ARRI/Zeiss Ultra Prime 10 mm T1.9", "Cinema, retilínea: distorção baixa, aberração mínima, bokeh redondo e limpo",
         10, 10, 0.04f, 0.04f, 0.0f, 0.25f, 0.00f, 0.00f, 0.25f, 0.0005f, 0.03f, 0.01f, 0.00f, 0.05f, 0.35f, 0.00f},
        {"ARRI/Zeiss Master Zoom 16,5–110 mm T2.6", "Zoom de cinema: barril em 16,5 mm, leve almofada em 110 mm; o desfoque cresce com a focal",
         16.5f, 110, 0.06f, -0.02f, 0.0f, 0.15f, 0.00f, 0.00f, 0.30f, 0.0010f, 0.03f, 0.01f, 0.00f, 0.05f, 0.35f, 0.00f},
    };
    return L[(i >= 0 && i < LENSES) ? i : 0];
}

// ------------------------------------------------------------------ filmes (inspirados em Kodak)
// Parametros de APARENCIA ajustados a olho a partir de descricoes publicas de
// cada filme (contraste, paleta, granulacao). Nao derivam de curvas
// caracteristicas medidas. Kodak, Portra, Ektar, Ektachrome, Kodachrome,
// Vision3, Tri-X, T-Max, Gold, UltraMax e ColorPlus sao marcas da Eastman
// Kodak Company; o GiraOS nao tem relacao com a empresa.
struct FilmStock {
    const char* name;
    const char* kind;
    const char* desc;
    uint8_t type;          // 0 negativo cor, 1 positivo (cromo), 2 preto e branco
    float contrast, toe, shoulder, black, white, sat;
    float bias[3];         // deslocamento por camada (stops): equilibrio de cor
    float layer[3];        // contraste por camada (cruzamento sombras/realces)
    float hue[6];          // desvio de matiz por setor (graus): R, Y, G, C, B, M
    float hsat[6];         // saturacao por setor
    float skin;            // tons de pele: + aquece/suaviza, - avermelha
    float shadow[3], highlight[3];
    float grain, grain_size, halation;
    float bw[3];           // sensibilidade espectral (P&B)
};

constexpr int FILMS = 14;
inline const FilmStock& film_stock(int i) {
    static constexpr FilmStock F[FILMS] = {
        {"Portra 160", "Negativo colorido", "Contraste baixo, tons de pele naturais, grão muito fino", 0,
         0.88f, 0.60f, 0.80f, 0.030f, 0.970f, 0.88f, {0.02f, 0.0f, -0.03f}, {1.0f, 1.0f, 0.97f}, {2, 3, 6, -2, -4, 0}, {0.95f, 0.90f, 0.80f, 0.90f, 0.90f, 0.85f},
         0.6f, {0.000f, 0.004f, 0.008f}, {0.010f, 0.005f, -0.006f}, 0.12f, 0.8f, 0.0f, {0, 0, 0}},
        {"Portra 400", "Negativo colorido", "Pele quente e suave, latitude ampla, verdes contidos", 0,
         0.94f, 0.55f, 0.85f, 0.035f, 0.965f, 0.92f, {0.03f, 0.0f, -0.04f}, {1.0f, 1.0f, 0.96f}, {2, 4, 7, -3, -6, 0}, {0.98f, 0.92f, 0.82f, 0.92f, 0.92f, 0.88f},
         0.7f, {0.004f, 0.004f, 0.006f}, {0.012f, 0.006f, -0.008f}, 0.22f, 1.0f, 0.0f, {0, 0, 0}},
        {"Portra 800", "Negativo colorido", "Mais grão e contraste, sombras quentes, para pouca luz", 0,
         1.00f, 0.50f, 0.75f, 0.040f, 0.960f, 0.95f, {0.04f, 0.01f, -0.03f}, {1.0f, 0.98f, 0.95f}, {2, 3, 6, -2, -5, 0}, {1.0f, 0.95f, 0.85f, 0.92f, 0.95f, 0.90f},
         0.6f, {0.010f, 0.004f, -0.002f}, {0.010f, 0.006f, -0.006f}, 0.40f, 1.25f, 0.0f, {0, 0, 0}},
        {"Ektar 100", "Negativo colorido", "Saturação muito alta, azuis profundos, grão finíssimo", 0,
         1.15f, 0.35f, 0.60f, 0.020f, 0.980f, 1.30f, {0.01f, 0.0f, 0.02f}, {1.02f, 1.0f, 1.04f}, {-3, 0, 2, 0, -2, 0}, {1.15f, 1.05f, 1.05f, 1.10f, 1.20f, 1.05f},
         -0.2f, {-0.004f, 0.000f, 0.006f}, {0.004f, 0.002f, -0.002f}, 0.07f, 0.7f, 0.0f, {0, 0, 0}},
        {"Gold 200", "Negativo colorido (consumo)", "Quente e amarelado, nostálgico, saturação média", 0,
         1.00f, 0.50f, 0.70f, 0.035f, 0.960f, 1.08f, {0.05f, 0.03f, -0.06f}, {1.0f, 1.0f, 0.95f}, {3, 4, 8, -2, -4, 2}, {1.05f, 1.15f, 0.92f, 0.95f, 0.95f, 0.95f},
         0.4f, {0.012f, 0.006f, -0.006f}, {0.016f, 0.010f, -0.012f}, 0.30f, 1.1f, 0.0f, {0, 0, 0}},
        {"UltraMax 400", "Negativo colorido (consumo)", "Quente, contraste médio-alto, vermelhos fortes, grão visível", 0,
         1.05f, 0.45f, 0.70f, 0.035f, 0.960f, 1.12f, {0.04f, 0.02f, -0.04f}, {1.02f, 1.0f, 0.96f}, {2, 3, 6, -2, -4, 2}, {1.12f, 1.08f, 0.95f, 0.95f, 1.0f, 1.0f},
         0.3f, {0.008f, 0.004f, -0.002f}, {0.012f, 0.006f, -0.008f}, 0.38f, 1.2f, 0.0f, {0, 0, 0}},
        {"ColorPlus 200", "Negativo colorido (consumo)", "Tons quentes e suaves, realces macios", 0,
         0.98f, 0.55f, 0.85f, 0.040f, 0.955f, 1.00f, {0.06f, 0.02f, -0.05f}, {1.0f, 0.98f, 0.95f}, {3, 4, 6, -2, -3, 2}, {1.0f, 1.08f, 0.90f, 0.92f, 0.92f, 0.95f},
         0.4f, {0.010f, 0.006f, -0.004f}, {0.016f, 0.008f, -0.010f}, 0.34f, 1.15f, 0.0f, {0, 0, 0}},
        {"Ektachrome E100", "Positivo (cromo)", "Contraste alto, azuis limpos, neutro a frio, pretos densos", 1,
         1.35f, 0.25f, 0.35f, 0.010f, 0.990f, 1.20f, {-0.01f, 0.0f, 0.03f}, {1.0f, 1.0f, 1.02f}, {0, 0, 0, -3, -4, 0}, {1.08f, 1.02f, 1.08f, 1.15f, 1.25f, 1.05f},
         0.0f, {-0.004f, 0.000f, 0.008f}, {0.000f, 0.002f, 0.004f}, 0.10f, 0.7f, 0.0f, {0, 0, 0}},
        {"Kodachrome 64", "Positivo (cromo, descontinuado)", "Contraste alto, vermelhos densos, amarelos quentes, sombras profundas", 1,
         1.45f, 0.20f, 0.30f, 0.000f, 0.985f, 1.18f, {0.02f, 0.0f, -0.01f}, {1.03f, 1.0f, 0.98f}, {-4, 3, 4, 0, -3, -2}, {1.22f, 1.12f, 1.0f, 1.0f, 1.12f, 1.0f},
         -0.1f, {0.010f, 0.000f, -0.010f}, {0.006f, 0.004f, -0.004f}, 0.12f, 0.8f, 0.0f, {0, 0, 0}},
        {"Vision3 250D", "Negativo de cinema (cópia)", "Latitude enorme, cores naturais, realces suaves, halação leve", 0,
         0.85f, 0.60f, 0.90f, 0.040f, 0.960f, 0.92f, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1, 2, 3, -1, -2, 0}, {0.95f, 0.95f, 0.90f, 0.95f, 0.95f, 0.92f},
         0.3f, {-0.004f, 0.004f, 0.006f}, {0.008f, 0.004f, -0.004f}, 0.20f, 1.0f, 0.20f, {0, 0, 0}},
        {"Vision3 500T", "Negativo de cinema (tungstênio)", "Sombras azuladas, halação vermelha nos realces, grão marcante", 0,
         0.90f, 0.55f, 0.85f, 0.045f, 0.955f, 0.90f, {-0.03f, 0.0f, 0.05f}, {1.0f, 1.0f, 1.02f}, {2, 3, 4, -4, -6, 0}, {1.0f, 0.95f, 0.85f, 1.0f, 0.95f, 0.92f},
         0.3f, {-0.010f, 0.004f, 0.016f}, {0.014f, 0.006f, -0.006f}, 0.45f, 1.3f, 0.55f, {0, 0, 0}},
        {"Tri-X 400", "Preto e branco", "Contraste alto, grão marcante, sensibilidade pancromática", 2,
         1.20f, 0.40f, 0.60f, 0.020f, 0.975f, 0.0f, {0, 0, 0}, {1, 1, 1}, {0, 0, 0, 0, 0, 0}, {1, 1, 1, 1, 1, 1},
         0.0f, {0, 0, 0}, {0, 0, 0}, 0.55f, 1.4f, 0.0f, {0.30f, 0.55f, 0.15f}},
        {"T-Max 100", "Preto e branco", "Grão fino, tons longos e suaves, muita nitidez", 2,
         1.05f, 0.50f, 0.75f, 0.015f, 0.980f, 0.0f, {0, 0, 0}, {1, 1, 1}, {0, 0, 0, 0, 0, 0}, {1, 1, 1, 1, 1, 1},
         0.0f, {0, 0, 0}, {0, 0, 0}, 0.15f, 0.7f, 0.0f, {0.26f, 0.62f, 0.12f}},
        {"T-Max P3200", "Preto e branco", "Muito sensível: grão grosso e contraste alto", 2,
         1.15f, 0.35f, 0.50f, 0.030f, 0.965f, 0.0f, {0, 0, 0}, {1, 1, 1}, {0, 0, 0, 0, 0, 0}, {1, 1, 1, 1, 1, 1},
         0.0f, {0, 0, 0}, {0, 0, 0}, 0.85f, 1.8f, 0.0f, {0.30f, 0.58f, 0.12f}},
    };
    return F[(i >= 0 && i < FILMS) ? i : 0];
}

// ------------------------------------------------------------------ parametros (a edicao)
enum class MaskKind : uint8_t { RADIAL = 0, LINEAR = 1, SUBJECT = 2 };
constexpr int MAX_MASKS = 4;
constexpr int MAX_CURVE = 8;

struct Mask {
    bool     on = false;
    MaskKind kind = MaskKind::RADIAL;
    bool     invert = false;
    float    x0 = 0.5f, y0 = 0.5f;   // radial: centro | linear: efeito total
    float    x1 = 0.75f, y1 = 0.75f; // radial: borda (raios) | linear: efeito zero
    float    feather = 50;           // 0..100
    float    exposure = 0;           // EV -2..2
    float    contrast = 0, saturation = 0, temp = 0;   // -100..100
};

struct Params {
    // basico
    float exposure = 0;                              // EV -5..5
    float contrast = 0, highlights = 0, shadows = 0, whites = 0, blacks = 0;   // -100..100
    float temp = 0, tint = 0, vibrance = 0, saturation = 0;                     // -100..100
    // curva de pontos (x crescente, 0..1)
    int32_t ncurve = 2;
    float   cx[MAX_CURVE] = {0, 1, 0, 0, 0, 0, 0, 0};
    float   cy[MAX_CURVE] = {0, 1, 0, 0, 0, 0, 0, 0};
    // detalhe
    float sharpen = 0, sharpen_radius = 1.0f, nr_luma = 0, nr_color = 0;
    // correcao de lente (manual)
    float fix_distortion = 0, fix_ca = 0, fix_vignette = 0;
    // efeitos
    float vignette = 0, vignette_mid = 50, vignette_feather = 50;
    float grain = 0, grain_size = 25, grain_rough = 50;
    // optica
    int32_t lens_a = -1, lens_b = -1;
    float lens_mix = 0, lens_amount = 100, swirl = 100, focal = 16.5f;
    float blur = 0, focus_x = 0.5f, focus_y = 0.5f, focus_size = 30, transition = 50;
    bool  auto_depth = false;
    // pelicula
    int32_t film = -1;
    float film_amount = 100, film_contrast = 0, film_sat = 0, film_warmth = 0, film_grain = 100, film_halation = 100;
    // mascaras
    Mask mask[MAX_MASKS];

    bool curve_identity() const { return ncurve == 2 && cx[0] == 0 && cy[0] == 0 && cx[1] == 1 && cy[1] == 1; }
};

// Curva monotona (Fritsch-Carlson) avaliada em x (0..1).
inline float curve_eval(const Params& p, float x) {
    int n = p.ncurve;
    if (n < 2) return x;
    if (x <= p.cx[0]) return p.cy[0];
    if (x >= p.cx[n - 1]) return p.cy[n - 1];
    float d[MAX_CURVE], m[MAX_CURVE];
    for (int i = 0; i + 1 < n; ++i) { float dx = p.cx[i + 1] - p.cx[i]; d[i] = dx > 1e-6f ? (p.cy[i + 1] - p.cy[i]) / dx : 0; }
    m[0] = d[0]; m[n - 1] = d[n - 2];
    for (int i = 1; i + 1 < n; ++i) m[i] = (d[i - 1] * d[i] <= 0) ? 0 : (d[i - 1] + d[i]) * 0.5f;
    for (int i = 0; i + 1 < n; ++i) {
        if (d[i] == 0) { m[i] = 0; m[i + 1] = 0; continue; }
        float a = m[i] / d[i], b = m[i + 1] / d[i], s = a * a + b * b;
        if (s > 9) { float t = 3.0f / sqrtf_(s); m[i] = t * a * d[i]; m[i + 1] = t * b * d[i]; }
    }
    int k = 0;
    while (k + 2 < n && x > p.cx[k + 1]) ++k;
    float h = p.cx[k + 1] - p.cx[k];
    if (h <= 1e-6f) return p.cy[k];
    float t = (x - p.cx[k]) / h, t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * p.cy[k] + (t3 - 2 * t2 + t) * h * m[k] + (-2 * t3 + 3 * t2) * p.cy[k + 1] + (t3 - t2) * h * m[k + 1];
}

// Insere um ponto na curva (mantem x crescente). Retorna o indice ou -1.
inline int curve_insert(Params& p, float x, float y) {
    if (p.ncurve >= MAX_CURVE || x <= 0.01f || x >= 0.99f) return -1;
    int i = 0;
    while (i < p.ncurve && p.cx[i] < x) ++i;
    if ((i > 0 && x - p.cx[i - 1] < 0.02f) || (i < p.ncurve && p.cx[i] - x < 0.02f)) return -1;
    for (int k = p.ncurve; k > i; --k) { p.cx[k] = p.cx[k - 1]; p.cy[k] = p.cy[k - 1]; }
    p.cx[i] = x; p.cy[i] = clampf(y, 0, 1);
    ++p.ncurve;
    return i;
}
inline void curve_move(Params& p, int i, float x, float y) {
    if (i < 0 || i >= p.ncurve) return;
    if (i == 0) x = 0;
    else if (i == p.ncurve - 1) x = 1;
    else x = clampf(x, p.cx[i - 1] + 0.02f, p.cx[i + 1] - 0.02f);
    p.cx[i] = x; p.cy[i] = clampf(y, 0, 1);
}
inline void curve_remove(Params& p, int i) {
    if (i <= 0 || i >= p.ncurve - 1) return;
    for (int k = i; k + 1 < p.ncurve; ++k) { p.cx[k] = p.cx[k + 1]; p.cy[k] = p.cy[k + 1]; }
    --p.ncurve;
}

// ------------------------------------------------------------------ texto (arquivo .lume / predefinicoes)
inline void fmt_float(char* o, size_t n, float v) {
    if (n < 2) { if (n) o[0] = 0; return; }
    char t[32];
    size_t k = 0;
    if (v < 0) { t[k++] = '-'; v = -v; }
    if (v > 1e7f) v = 1e7f;
    uint64_t scaled = static_cast<uint64_t>(v * 10000.0f + 0.5f);
    uint64_t ip = scaled / 10000, fp = scaled % 10000;
    char d[24];
    kstd::u64_to_str(ip, d);
    for (size_t i = 0; d[i] && k < 20; ++i) t[k++] = d[i];
    if (fp) {
        t[k++] = '.';
        char f[5] = {static_cast<char>('0' + fp / 1000), static_cast<char>('0' + (fp / 100) % 10), static_cast<char>('0' + (fp / 10) % 10), static_cast<char>('0' + fp % 10), 0};
        int last = 3;
        while (last > 0 && f[last] == '0') --last;
        for (int i = 0; i <= last; ++i) t[k++] = f[i];
    }
    t[k] = 0;
    kstd::strcpy_safe(o, t, n);
}
// Numero decimal simples (sinal, digitos, ponto, expoente). false se invalido.
inline bool parse_float(const char*& s, float& out) {
    while (*s == ' ' || *s == '\t') ++s;
    const char* p = s;
    bool neg = false;
    if (*p == '-' || *p == '+') { neg = *p == '-'; ++p; }
    double v = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') { if (digits < 18) v = v * 10 + (*p - '0'); ++digits; ++p; }
    if (*p == '.') {
        ++p;
        double sc = 0.1;
        while (*p >= '0' && *p <= '9') { v += (*p - '0') * sc; sc *= 0.1; ++digits; ++p; }
    }
    if (!digits || digits > 40) return false;
    if (*p == 'e' || *p == 'E') {
        ++p;
        bool en = false;
        if (*p == '-' || *p == '+') { en = *p == '-'; ++p; }
        int e = 0, ed = 0;
        while (*p >= '0' && *p <= '9') { if (e < 100) e = e * 10 + (*p - '0'); ++ed; ++p; }
        if (!ed) return false;
        for (int i = 0; i < e && i < 40; ++i) v = en ? v / 10 : v * 10;
    }
    if (v > 1e9) return false;
    out = static_cast<float>(neg ? -v : v);
    s = p;
    return true;
}

struct FieldDef { const char* key; float Params::* f; float lo, hi; bool look; };
inline const FieldDef* field_defs(int& n) {
    static constexpr FieldDef F[] = {
        {"exposicao", &Params::exposure, -5, 5, true}, {"contraste", &Params::contrast, -100, 100, true},
        {"realces", &Params::highlights, -100, 100, true}, {"sombras", &Params::shadows, -100, 100, true},
        {"brancos", &Params::whites, -100, 100, true}, {"pretos", &Params::blacks, -100, 100, true},
        {"temperatura", &Params::temp, -100, 100, true}, {"matiz", &Params::tint, -100, 100, true},
        {"vibracao", &Params::vibrance, -100, 100, true}, {"saturacao", &Params::saturation, -100, 100, true},
        {"nitidez", &Params::sharpen, 0, 150, true}, {"nitidez_raio", &Params::sharpen_radius, 0.5f, 3, true},
        {"ruido_luminancia", &Params::nr_luma, 0, 100, true}, {"ruido_cor", &Params::nr_color, 0, 100, true},
        {"lente_distorcao", &Params::fix_distortion, -100, 100, false}, {"lente_aberracao", &Params::fix_ca, -100, 100, false},
        {"lente_vinheta", &Params::fix_vignette, 0, 100, false},
        {"vinheta", &Params::vignette, -100, 100, true}, {"vinheta_meio", &Params::vignette_mid, 0, 100, true},
        {"vinheta_suavidade", &Params::vignette_feather, 0, 100, true},
        {"grao", &Params::grain, 0, 100, true}, {"grao_tamanho", &Params::grain_size, 0, 100, true}, {"grao_aspereza", &Params::grain_rough, 0, 100, true},
        {"perfil_mistura", &Params::lens_mix, 0, 1, true}, {"perfil_intensidade", &Params::lens_amount, 0, 100, true},
        {"redemoinho", &Params::swirl, 0, 200, true}, {"focal", &Params::focal, 4, 110, true},
        {"desfoque", &Params::blur, 0, 100, true}, {"foco_x", &Params::focus_x, 0, 1, false}, {"foco_y", &Params::focus_y, 0, 1, false},
        {"foco_tamanho", &Params::focus_size, 0, 100, false}, {"transicao", &Params::transition, 0, 100, true},
        {"filme_intensidade", &Params::film_amount, 0, 100, true}, {"filme_contraste", &Params::film_contrast, -50, 50, true},
        {"filme_saturacao", &Params::film_sat, -50, 50, true}, {"filme_calor", &Params::film_warmth, -50, 50, true},
        {"filme_grao", &Params::film_grain, 0, 200, true}, {"filme_halacao", &Params::film_halation, 0, 200, true},
    };
    n = static_cast<int>(sizeof(F) / sizeof(F[0]));
    return F;
}

// Serializa (look_only: so o "visual", para predefinicoes).
inline void serialize(const Params& p, kbuf& out, bool look_only, const char* name = nullptr) {
    out.clear();
    out.append(look_only ? "lume-predefinicao 1\n" : "lume 1\n");
    if (name) { out.append("nome "); out.append(name); out.push('\n'); }
    int nf = 0;
    const FieldDef* F = field_defs(nf);
    Params def;
    char v[32];
    for (int i = 0; i < nf; ++i) {
        if (look_only && !F[i].look) continue;
        if (p.*(F[i].f) == def.*(F[i].f) && !look_only) continue;
        out.append(F[i].key); out.push(' ');
        fmt_float(v, sizeof(v), p.*(F[i].f)); out.append(v); out.push('\n');
    }
    auto put_int = [&](const char* k, int32_t x) { out.append(k); out.push(' '); out.append_i64(x); out.push('\n'); };
    put_int("perfil_a", p.lens_a);
    put_int("perfil_b", p.lens_b);
    put_int("filme", p.film);
    if (!look_only) put_int("profundidade_auto", p.auto_depth ? 1 : 0);
    if (!p.curve_identity()) {
        out.append("curva");
        for (int i = 0; i < p.ncurve; ++i) {
            out.push(' '); fmt_float(v, sizeof(v), p.cx[i]); out.append(v);
            out.push(':'); fmt_float(v, sizeof(v), p.cy[i]); out.append(v);
        }
        out.push('\n');
    }
    if (look_only) return;
    for (int m = 0; m < MAX_MASKS; ++m) {
        const Mask& k = p.mask[m];
        if (!k.on) continue;
        out.append("mascara ");
        out.append(k.kind == MaskKind::RADIAL ? "radial" : k.kind == MaskKind::LINEAR ? "linear" : "assunto");
        const float vals[10] = {k.invert ? 1.0f : 0.0f, k.x0, k.y0, k.x1, k.y1, k.feather, k.exposure, k.contrast, k.saturation, k.temp};
        for (float f : vals) { out.push(' '); fmt_float(v, sizeof(v), f); out.append(v); }
        out.push('\n');
    }
}

// Le parametros de texto. Linhas desconhecidas ou invalidas sao ignoradas e
// cada valor e limitado a faixa do campo. Retorna false se o cabecalho nao for
// de um arquivo do Lume. look_only: so altera os campos de "visual".
inline bool parse(const char* text, size_t len, Params& p, bool look_only, char* name = nullptr, size_t name_cap = 0) {
    if (!text || len < 6) return false;
    bool preset = len >= 17 && kstd::starts_with(text, "lume-predefinicao");
    if (!preset && !kstd::starts_with(text, "lume ")) return false;
    int nf = 0;
    const FieldDef* F = field_defs(nf);
    int nmask = 0;
    bool curve_seen = false;
    size_t i = 0;
    char line[512];
    while (i < len) {
        size_t k = 0;
        while (i < len && text[i] != '\n') { if (k + 1 < sizeof(line)) line[k++] = text[i]; ++i; }
        ++i;
        line[k] = 0;
        if (k && line[k - 1] == '\r') line[--k] = 0;
        char key[32];
        size_t kk = 0;
        const char* s = line;
        while (*s && *s != ' ' && kk + 1 < sizeof(key)) key[kk++] = *s++;
        key[kk] = 0;
        if (!kk) continue;
        if (kstd::streq(key, "nome")) {
            if (name && name_cap) { while (*s == ' ') ++s; kstd::strcpy_safe(name, s, name_cap); }
            continue;
        }
        bool done = false;
        for (int f = 0; f < nf && !done; ++f) {
            if (!kstd::streq(key, F[f].key)) continue;
            done = true;
            if (look_only && !F[f].look) break;
            float v;
            if (parse_float(s, v)) p.*(F[f].f) = clampf(v, F[f].lo, F[f].hi);
        }
        if (done) continue;
        float v;
        if (kstd::streq(key, "perfil_a") && parse_float(s, v)) p.lens_a = (v >= 0 && v < LENSES) ? static_cast<int32_t>(v) : -1;
        else if (kstd::streq(key, "perfil_b") && parse_float(s, v)) p.lens_b = (v >= 0 && v < LENSES) ? static_cast<int32_t>(v) : -1;
        else if (kstd::streq(key, "filme") && parse_float(s, v)) p.film = (v >= 0 && v < FILMS) ? static_cast<int32_t>(v) : -1;
        else if (kstd::streq(key, "profundidade_auto") && !look_only && parse_float(s, v)) p.auto_depth = v != 0;
        else if (kstd::streq(key, "curva") && !curve_seen) {
            curve_seen = true;
            Params c;
            c.ncurve = 0;
            float last = -1;
            bool ok = true;
            while (*s && ok) {
                float x, y;
                if (!parse_float(s, x)) break;
                if (*s != ':') { ok = false; break; }
                ++s;
                if (!parse_float(s, y)) { ok = false; break; }
                if (c.ncurve >= MAX_CURVE || x <= last || x < 0 || x > 1) { ok = false; break; }
                c.cx[c.ncurve] = x; c.cy[c.ncurve] = clampf(y, 0, 1); ++c.ncurve;
                last = x;
            }
            if (ok && c.ncurve >= 2 && c.cx[0] == 0 && c.cx[c.ncurve - 1] == 1) {
                p.ncurve = c.ncurve;
                for (int q = 0; q < MAX_CURVE; ++q) { p.cx[q] = c.cx[q]; p.cy[q] = c.cy[q]; }
            }
        } else if (kstd::streq(key, "mascara") && !look_only && nmask < MAX_MASKS) {
            while (*s == ' ') ++s;
            Mask m;
            if (kstd::starts_with(s, "radial")) { m.kind = MaskKind::RADIAL; s += 6; }
            else if (kstd::starts_with(s, "linear")) { m.kind = MaskKind::LINEAR; s += 6; }
            else if (kstd::starts_with(s, "assunto")) { m.kind = MaskKind::SUBJECT; s += 7; }
            else continue;
            float vals[10];
            int nv = 0;
            while (nv < 10 && parse_float(s, vals[nv])) ++nv;
            if (nv != 10) continue;
            m.on = true;
            m.invert = vals[0] != 0;
            m.x0 = clampf(vals[1], -1, 2); m.y0 = clampf(vals[2], -1, 2); m.x1 = clampf(vals[3], -1, 2); m.y1 = clampf(vals[4], -1, 2);
            m.feather = clampf(vals[5], 0, 100); m.exposure = clampf(vals[6], -2, 2);
            m.contrast = clampf(vals[7], -100, 100); m.saturation = clampf(vals[8], -100, 100); m.temp = clampf(vals[9], -100, 100);
            p.mask[nmask++] = m;
        }
    }
    if (!look_only) for (int m = nmask; m < MAX_MASKS; ++m) p.mask[m].on = false;
    if (preset && !curve_seen) { Params def; p.ncurve = 2; for (int q = 0; q < MAX_CURVE; ++q) { p.cx[q] = def.cx[q]; p.cy[q] = def.cy[q]; } }
    return true;
}

// ------------------------------------------------------------------ LUT 3D (pelicula)
class Lut3 {
public:
    static constexpr int N = 33;
    float* data = nullptr;
    void release() { if (data) kfree(data); data = nullptr; }
    template <class F> bool build(F fn) {
        if (!data) data = static_cast<float*>(kmalloc(sizeof(float) * N * N * N * 3));
        if (!data) return false;
        float* d = data;
        par::rows(N, [&](int32_t b0, int32_t b1) {
            for (int b = b0; b < b1; ++b)
                for (int g = 0; g < N; ++g)
                    for (int r = 0; r < N; ++r) {
                        float in[3] = {static_cast<float>(r) / (N - 1), static_cast<float>(g) / (N - 1), static_cast<float>(b) / (N - 1)}, out[3];
                        fn(in, out);
                        float* o = d + ((static_cast<size_t>(b) * N + static_cast<size_t>(g)) * N + static_cast<size_t>(r)) * 3;
                        o[0] = out[0]; o[1] = out[1]; o[2] = out[2];
                    }
        }, 8);
        return true;
    }
    void apply(float* c) const {
        float fr = clampf(c[0], 0, 1) * (N - 1), fg = clampf(c[1], 0, 1) * (N - 1), fb = clampf(c[2], 0, 1) * (N - 1);
        int r0 = static_cast<int>(fr), g0 = static_cast<int>(fg), b0 = static_cast<int>(fb);
        if (r0 > N - 2) r0 = N - 2;
        if (g0 > N - 2) g0 = N - 2;
        if (b0 > N - 2) b0 = N - 2;
        float tr = fr - static_cast<float>(r0), tg = fg - static_cast<float>(g0), tb = fb - static_cast<float>(b0);
        auto at = [&](int r, int g, int b) { return data + ((static_cast<size_t>(b) * N + static_cast<size_t>(g)) * N + static_cast<size_t>(r)) * 3; };
        const float *c000 = at(r0, g0, b0), *c100 = at(r0 + 1, g0, b0), *c010 = at(r0, g0 + 1, b0), *c110 = at(r0 + 1, g0 + 1, b0);
        const float *c001 = at(r0, g0, b0 + 1), *c101 = at(r0 + 1, g0, b0 + 1), *c011 = at(r0, g0 + 1, b0 + 1), *c111 = at(r0 + 1, g0 + 1, b0 + 1);
        for (int k = 0; k < 3; ++k) {
            float a = lerpf(c000[k], c100[k], tr), b = lerpf(c010[k], c110[k], tr);
            float cc = lerpf(c001[k], c101[k], tr), d = lerpf(c011[k], c111[k], tr);
            c[k] = lerpf(lerpf(a, b, tg), lerpf(cc, d, tg), tb);
        }
    }
};

// Modelo do filme (aparencia): entrada e saida em sRGB 0..1.
struct FilmAdjust { float amount, contrast, sat, warmth; };
inline void film_eval(const FilmStock& s, const FilmAdjust& a, const float in[3], float out[3]) {
    float E[3];
    for (int c = 0; c < 3; ++c) E[c] = srgb_dec(clampf(in[c], 0, 1));
    E[0] *= 1.0f + 0.10f * a.warmth; E[2] *= 1.0f - 0.10f * a.warmth;
    if (s.type == 2) { float l = s.bw[0] * E[0] + s.bw[1] * E[1] + s.bw[2] * E[2]; E[0] = E[1] = E[2] = l; }
    float contrast = s.contrast * (1.0f + a.contrast);
    const float ymid = 0.46f;
    float y[3];
    for (int c = 0; c < 3; ++c) {
        float x = fast_log2(E[c] > 1e-5f ? E[c] : 1e-5f) - (-2.4739f) + s.bias[c];   // stops em relacao ao cinza 18%
        float k = contrast * s.layer[c];
        float t;
        if (x < 0) {
            float q = x * 0.324f * k, pexp = 1.2f + 2.0f * (1.0f - s.toe);
            float aq = q < 0 ? -q : q;
            t = ymid * (1.0f + q / powf_(1.0f + powf_(aq, pexp), 1.0f / pexp));
        } else {
            float q = x * 0.276f * k, pexp = 1.2f + 2.0f * (1.0f - s.shoulder);
            t = ymid + (1.0f - ymid) * (q / powf_(1.0f + powf_(q, pexp), 1.0f / pexp));
        }
        y[c] = s.black + (s.white - s.black) * t;
    }
    if (s.type != 2) {
        // setores de matiz (HSV) com desvio e saturacao por setor
        float mx = y[0] > y[1] ? (y[0] > y[2] ? y[0] : y[2]) : (y[1] > y[2] ? y[1] : y[2]);
        float mn = y[0] < y[1] ? (y[0] < y[2] ? y[0] : y[2]) : (y[1] < y[2] ? y[1] : y[2]);
        float d = mx - mn;
        if (d > 1e-5f && mx > 1e-5f) {
            float h;
            if (mx == y[0]) h = 60.0f * ((y[1] - y[2]) / d);
            else if (mx == y[1]) h = 60.0f * ((y[2] - y[0]) / d + 2.0f);
            else h = 60.0f * ((y[0] - y[1]) / d + 4.0f);
            if (h < 0) h += 360.0f;
            float sat = d / mx, v = mx;
            float fs = h / 60.0f;
            int i0 = static_cast<int>(fs) % 6, i1 = (i0 + 1) % 6;
            float tt = fs - static_cast<float>(static_cast<int>(fs));
            float dh = lerpf(s.hue[i0], s.hue[i1], tt), ds = lerpf(s.hsat[i0], s.hsat[i1], tt);
            // tons de pele (matiz 10..50): aquece e suaviza (ou avermelha, se negativo)
            float skin = smooth(5, 20, h) * (1.0f - smooth(40, 55, h)) * smooth(0.15f, 0.3f, sat) * (1.0f - smooth(0.6f, 0.85f, sat));
            dh += s.skin * 4.0f * skin;
            ds *= 1.0f - 0.12f * s.skin * skin;
            h += dh;
            if (h < 0) h += 360.0f;
            if (h >= 360.0f) h -= 360.0f;
            sat = clampf(sat * ds * s.sat * (1.0f + a.sat), 0, 1);
            float hh = h / 60.0f;
            int hi = static_cast<int>(hh) % 6;
            float f = hh - static_cast<float>(static_cast<int>(hh));
            float p = v * (1 - sat), q = v * (1 - sat * f), t = v * (1 - sat * (1 - f));
            switch (hi) {
                case 0: y[0] = v; y[1] = t; y[2] = p; break;
                case 1: y[0] = q; y[1] = v; y[2] = p; break;
                case 2: y[0] = p; y[1] = v; y[2] = t; break;
                case 3: y[0] = p; y[1] = q; y[2] = v; break;
                case 4: y[0] = t; y[1] = p; y[2] = v; break;
                default: y[0] = v; y[1] = p; y[2] = q; break;
            }
        }
        float L = 0.2126f * y[0] + 0.7152f * y[1] + 0.0722f * y[2];
        for (int c = 0; c < 3; ++c) y[c] += s.shadow[c] * (1 - L) * (1 - L) * 2.0f + s.highlight[c] * L * L * 2.0f;
    }
    for (int c = 0; c < 3; ++c) out[c] = clampf(lerpf(in[c], clampf(y[c], 0, 1), a.amount), 0, 1);
}

// ------------------------------------------------------------------ lente efetiva (mistura de perfis)
struct LensEff {
    bool  active = false;
    float k1 = 0, k2 = 0, ca = 0, zoom = 1, vignette = 0, swirl = 0, field = 0, cat_eye = 0, bloom = 0, flare = 0, warm = 0, bubble = 0, dof = 1, soft = 0;
};
inline LensEff lens_effective(const Params& p) {
    LensEff e;
    if (p.lens_a < 0 && p.lens_b < 0) return e;
    int a = p.lens_a >= 0 ? p.lens_a : p.lens_b;
    int b = p.lens_b >= 0 ? p.lens_b : a;
    float t = (p.lens_a >= 0 && p.lens_b >= 0) ? clampf(p.lens_mix, 0, 1) : 0.0f;
    const LensProfile& A = lens_profile(a);
    const LensProfile& B = lens_profile(b);
    float am = clampf(p.lens_amount, 0, 100) / 100.0f;
    auto k1_of = [&](const LensProfile& L) {
        if (L.focal_hi <= L.focal_lo) return L.k1;
        float z = clampf((p.focal - L.focal_lo) / (L.focal_hi - L.focal_lo), 0, 1);
        return lerpf(L.k1, L.k1_tele, z);
    };
    auto dof_of = [&](const LensProfile& L) {
        if (L.focal_hi <= L.focal_lo) return L.dof;
        float f = clampf(p.focal, L.focal_lo, L.focal_hi);
        return L.dof * (f / L.focal_lo) * 0.6f + L.dof * 0.4f;   // mais desfoque na tele
    };
    auto zoom_of = [&](const LensProfile& L) {
        if (L.focal_hi <= L.focal_lo) return 1.0f;
        return clampf(clampf(p.focal, L.focal_lo, L.focal_hi) / L.focal_lo, 1.0f, 3.0f);   // recorte central (zoom digital)
    };
    e.active = true;
    e.k1 = lerpf(k1_of(A), k1_of(B), t) * am;
    e.k2 = lerpf(A.fisheye, B.fisheye, t) * am;
    e.ca = lerpf(A.ca, B.ca, t) * am;
    e.zoom = lerpf(zoom_of(A), zoom_of(B), t);
    e.vignette = lerpf(A.vignette, B.vignette, t) * am;
    e.swirl = lerpf(A.swirl, B.swirl, t) * am * clampf(p.swirl, 0, 200) / 100.0f;
    e.field = lerpf(A.field, B.field, t) * am;
    e.cat_eye = lerpf(A.cat_eye, B.cat_eye, t) * am;
    e.bloom = lerpf(A.bloom, B.bloom, t) * am;
    e.flare = lerpf(A.flare, B.flare, t) * am;
    e.warm = lerpf(A.warm, B.warm, t) * am;
    e.bubble = lerpf(A.bubble, B.bubble, t) * am;
    e.dof = lerpf(dof_of(A), dof_of(B), t);
    e.soft = lerpf(A.soft, B.soft, t) * am;
    return e;
}

// ------------------------------------------------------------------ motor
struct Histogram { uint32_t r[256], g[256], b[256], l[256]; uint32_t peak; };

class Engine {
public:
    static constexpr int LEVELS = 9;
    static constexpr int TONE_N = 4096;

    void release() {
        base_.release(); work_.release(); tmp_.release();
        for (auto& l : pyr_) l.release();
        for (auto& l : wpyr_) l.release();
        if (tone_) kfree(tone_);
        tone_ = nullptr;
        if (depth_) kfree(depth_);
        depth_ = nullptr;
        if (planeA_) kfree(planeA_);
        if (planeB_) kfree(planeB_);
        if (line_) kfree(line_);
        planeA_ = planeB_ = line_ = nullptr;
        film_.release();
        film_key_valid_ = tone_key_valid_ = false;
    }
    int32_t width() const { return base_.w; }
    int32_t height() const { return base_.h; }
    const FImage& base() const { return base_; }

    // Copia de trabalho (linear) do original no tamanho W x H.
    bool set_source(const img::Image& src, int32_t W, int32_t H) {
        if (!downscale_linear(src, W, H, base_)) return false;
        return work_.alloc(W, H) && tmp_.alloc(W, H);
    }

    // ---- mapa de assunto/profundidade (estimativa heuristica) ----
    bool has_depth() const { return depth_ != nullptr; }
    int32_t depth_w() const { return dw_; }
    int32_t depth_h() const { return dh_; }
    float subject_x() const { return sx_; }
    float subject_y() const { return sy_; }
    void copy_depth_from(const Engine& o) {
        if (!o.depth_) return;
        if (depth_) kfree(depth_);
        depth_ = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(o.dw_) * static_cast<size_t>(o.dh_)));
        if (!depth_) return;
        dw_ = o.dw_; dh_ = o.dh_; sx_ = o.sx_; sy_ = o.sy_;
        for (size_t i = 0; i < static_cast<size_t>(dw_) * static_cast<size_t>(dh_); ++i) depth_[i] = o.depth_[i];
    }
    // Probabilidade de "assunto" em (u, v) normalizados (0..1).
    float subject_at(float u, float v) const {
        if (!depth_) return 0.5f;
        float x = clampf(u * static_cast<float>(dw_) - 0.5f, 0, static_cast<float>(dw_ - 1));
        float y = clampf(v * static_cast<float>(dh_) - 0.5f, 0, static_cast<float>(dh_ - 1));
        int32_t x0 = static_cast<int32_t>(x), y0 = static_cast<int32_t>(y);
        int32_t x1 = x0 + 1 < dw_ ? x0 + 1 : x0, y1 = y0 + 1 < dh_ ? y0 + 1 : y0;
        float tx = x - static_cast<float>(x0), ty = y - static_cast<float>(y0);
        auto d = [&](int32_t xx, int32_t yy) { return depth_[static_cast<size_t>(yy) * static_cast<size_t>(dw_) + static_cast<size_t>(xx)]; };
        return lerpf(lerpf(d(x0, y0), d(x1, y0), tx), lerpf(d(x0, y1), d(x1, y1), tx), ty);
    }
    bool estimate_subject();

    // ---- revelacao ----
    bool render(const Params& p, uint32_t* out, Histogram* hist = nullptr);
    // Imagem sem edicao (para o "antes").
    void render_before(uint32_t* out) const {
        for (size_t i = 0, n = base_.count(); i < n; ++i) {
            const float* c = base_.p + i * 3;
            uint32_t o = 0xFF000000u;
            for (int k = 0; k < 3; ++k) o |= static_cast<uint32_t>(clampf(srgb_enc(c[k]), 0, 1) * 255.0f + 0.5f) << (16 - 8 * k);
            out[i] = o;
        }
    }
    // Peso da mascara m (ou do desfoque, m = -1) por pixel, para sobrepor na visualizacao.
    float mask_weight(const Params& p, int m, float u, float v) const;
    float defocus_at(const Params& p, float u, float v) const;

private:
    FImage  base_, work_, tmp_;
    FImage  pyr_[LEVELS];
    FImage  wpyr_[LEVELS];   // pesos do desfoque (canal 0): o assunto nitido quase nao entra no fundo
    float*  tone_ = nullptr;
    float*  depth_ = nullptr;
    int32_t dw_ = 0, dh_ = 0;
    float   sx_ = 0.5f, sy_ = 0.5f;
    float*  planeA_ = nullptr;
    float*  planeB_ = nullptr;
    float*  line_ = nullptr;
    size_t  plane_n_ = 0, line_n_ = 0;
    Lut3    film_;
    bool    film_key_valid_ = false, tone_key_valid_ = false;
    float   film_key_[5] = {};
    float   tone_key_[6 + 2 * MAX_CURVE + 1] = {};

    bool planes(size_t n, size_t line) {
        if (n < work_.count()) n = work_.count();
        if (line < static_cast<size_t>(kstd::max_i32(work_.w, work_.h))) line = static_cast<size_t>(kstd::max_i32(work_.w, work_.h));
        if (planeA_ && plane_n_ >= n && line_ && line_n_ >= line) return true;
        if (planeA_) kfree(planeA_);
        if (planeB_) kfree(planeB_);
        if (line_) kfree(line_);
        planeA_ = static_cast<float*>(kmalloc(sizeof(float) * n));
        planeB_ = static_cast<float*>(kmalloc(sizeof(float) * n));
        line_ = static_cast<float*>(kmalloc(sizeof(float) * line));
        plane_n_ = n; line_n_ = line;
        return planeA_ && planeB_ && line_;
    }
    void geometry(const Params& p, const LensEff& L);
    void denoise(const Params& p);
    void expose(const Params& p);
    void optics(const Params& p, const LensEff& L);
    bool build_pyramid(FImage* lv, const FImage& base, int levels);
    void lens_character(const LensEff& L);
    bool tone(const Params& p);
    void color(const Params& p);
    void film(const Params& p, float& grain_extra, float& grain_size);
    void sharpen(const Params& p, const LensEff& L);
    void post(const Params& p, float grain_extra, float film_grain_size, bool mono);
    float unit() const { return static_cast<float>(kstd::max_i32(base_.w, base_.h)) / 1000.0f; }
};

// ---------------------------------------------------------------- mascaras e foco
inline float Engine::mask_weight(const Params& p, int mi, float u, float v) const {
    if (mi < 0) return defocus_at(p, u, v);
    const Mask& m = p.mask[mi];
    if (!m.on) return 0;
    float W = static_cast<float>(base_.w > 0 ? base_.w : 1), H = static_cast<float>(base_.h > 0 ? base_.h : 1);
    float w = 0;
    if (m.kind == MaskKind::RADIAL) {
        float rx = (m.x1 - m.x0) * W, ry = (m.y1 - m.y0) * H;
        rx = rx < 0 ? -rx : rx; ry = ry < 0 ? -ry : ry;
        if (rx < 1) rx = 1;
        if (ry < 1) ry = 1;
        float dx = (u - m.x0) * W / rx, dy = (v - m.y0) * H / ry;
        float d = sqrtf_(dx * dx + dy * dy);
        float f = clampf(m.feather, 0, 100) / 100.0f;
        w = d <= 1.0f - f ? 1.0f : 1.0f - smooth(1.0f - f - 1e-4f, 1.0f, d);
    } else if (m.kind == MaskKind::LINEAR) {
        float ax = (m.x1 - m.x0) * W, ay = (m.y1 - m.y0) * H;
        float l2 = ax * ax + ay * ay;
        if (l2 < 1) return 0;
        float t = ((u - m.x0) * W * ax + (v - m.y0) * H * ay) / l2;
        w = 1.0f - smooth(0.0f, 1.0f, t);
    } else {
        w = smooth(0.35f, 0.65f, subject_at(u, v));
    }
    return m.invert ? 1.0f - w : w;
}

inline float Engine::defocus_at(const Params& p, float u, float v) const {
    float tw = 0.02f + clampf(p.transition, 0, 100) / 100.0f * 0.45f;
    if (p.auto_depth && depth_) {
        float s = subject_at(u, v);
        return 1.0f - smooth(0.5f - tw * 0.6f, 0.5f + tw * 0.6f, s);
    }
    float W = static_cast<float>(base_.w), H = static_cast<float>(base_.h);
    float diag = sqrtf_(W * W + H * H);
    float dx = (u - p.focus_x) * W, dy = (v - p.focus_y) * H;
    float d = sqrtf_(dx * dx + dy * dy) / (diag > 1 ? diag : 1);
    float rs = clampf(p.focus_size, 0, 100) / 100.0f * 0.5f;
    return smooth(rs, rs + tw, d);
}

// ---------------------------------------------------------------- estimativa de assunto
inline bool Engine::estimate_subject() {
    if (!base_.p) return false;
    int32_t W = base_.w, H = base_.h;
    int32_t dw = W >= H ? 192 : kstd::max_i32(16, 192 * W / H);
    int32_t dh = W >= H ? kstd::max_i32(16, 192 * H / W) : 192;
    size_t n = static_cast<size_t>(dw) * static_cast<size_t>(dh);
    float* Y = static_cast<float*>(kmalloc(sizeof(float) * n));
    float* S = static_cast<float*>(kmalloc(sizeof(float) * n));
    float* K = static_cast<float*>(kmalloc(sizeof(float) * n));
    float* tmp = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(kstd::max_i32(dw, dh))));
    if (!Y || !S || !K || !tmp) { if (Y) kfree(Y); if (S) kfree(S); if (K) kfree(K); if (tmp) kfree(tmp); return false; }
    // reducao por area: luminancia perceptual (raiz) e pele (YCbCr classico)
    float skin_cover = 0;
    for (int32_t y = 0; y < dh; ++y)
        for (int32_t x = 0; x < dw; ++x) {
            int32_t x0 = x * W / dw, x1 = kstd::max_i32(x0 + 1, (x + 1) * W / dw);
            int32_t y0 = y * H / dh, y1 = kstd::max_i32(y0 + 1, (y + 1) * H / dh);
            float c[3] = {0, 0, 0};
            int cnt = 0;
            for (int32_t yy = y0; yy < y1 && yy < H; ++yy)
                for (int32_t xx = x0; xx < x1 && xx < W; ++xx) { const float* q = base_.at(xx, yy); c[0] += q[0]; c[1] += q[1]; c[2] += q[2]; ++cnt; }
            float inv = cnt ? 1.0f / static_cast<float>(cnt) : 0;
            float R = srgb_enc(c[0] * inv) * 255.0f, G = srgb_enc(c[1] * inv) * 255.0f, B = srgb_enc(c[2] * inv) * 255.0f;
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x);
            Y[i] = sqrtf_(0.2126f * c[0] * inv + 0.7152f * c[1] * inv + 0.0722f * c[2] * inv);
            float yy8 = 0.299f * R + 0.587f * G + 0.114f * B;
            float cb = 128.0f - 0.168736f * R - 0.331264f * G + 0.5f * B;
            float cr = 128.0f + 0.5f * R - 0.418688f * G - 0.081312f * B;
            K[i] = (cb >= 77 && cb <= 127 && cr >= 133 && cr <= 173 && yy8 > 40) ? 1.0f : 0.0f;
            skin_cover += K[i];
        }
    skin_cover /= static_cast<float>(n);
    // nitidez local: |laplaciano| suavizado
    for (int32_t y = 0; y < dh; ++y)
        for (int32_t x = 0; x < dw; ++x) {
            auto at = [&](int32_t xx, int32_t yy) { return Y[static_cast<size_t>(kstd::clamp_i32(yy, 0, dh - 1)) * static_cast<size_t>(dw) + static_cast<size_t>(kstd::clamp_i32(xx, 0, dw - 1))]; };
            float l = 4 * at(x, y) - at(x - 1, y) - at(x + 1, y) - at(x, y - 1) - at(x, y + 1);
            S[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)] = l < 0 ? -l : l;
        }
    box_blur_plane(S, dw, dh, 3, tmp);
    box_blur_plane(S, dw, dh, 3, tmp);
    box_blur_plane(K, dw, dh, 2, tmp);
    // normaliza pela faixa alta (percentil ~95)
    float mx = 0;
    for (size_t i = 0; i < n; ++i) if (S[i] > mx) mx = S[i];
    uint32_t hist[256] = {};
    if (mx > 0) for (size_t i = 0; i < n; ++i) ++hist[kstd::min_i32(255, static_cast<int32_t>(S[i] / mx * 255.0f))];
    uint32_t acc = 0;
    int p95 = 255;
    for (int b = 0; b < 256; ++b) { acc += hist[b]; if (acc >= n * 95 / 100) { p95 = b; break; } }
    float norm = mx > 0 ? (static_cast<float>(p95 + 1) / 255.0f) * mx : 1.0f;
    // pele so ajuda quando ocupa pouco do quadro (ceu de por do sol tambem "parece pele")
    float skin_w = 0.45f * (1.0f - clampf((skin_cover - 0.20f) / 0.30f, 0, 1));
    float mean = 0, var = 0;
    for (int32_t y = 0; y < dh; ++y)
        for (int32_t x = 0; x < dw; ++x) {
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x);
            float dx = (static_cast<float>(x) + 0.5f) / static_cast<float>(dw) - 0.5f, dy = (static_cast<float>(y) + 0.5f) / static_cast<float>(dh) - 0.5f;
            float center = 1.0f - smooth(0.0f, 0.62f, sqrtf_(dx * dx + dy * dy));
            float s = clampf(S[i] / norm, 0, 1);
            S[i] = clampf(0.62f * s + skin_w * K[i] + 0.30f * center - 0.22f, 0, 1);
            mean += S[i];
        }
    mean /= static_cast<float>(n);
    for (size_t i = 0; i < n; ++i) var += (S[i] - mean) * (S[i] - mean);
    var /= static_cast<float>(n);
    box_blur_plane(S, dw, dh, 4, tmp);
    box_blur_plane(S, dw, dh, 4, tmp);
    // foto sem variacao (tudo em foco ou tudo liso): fica so a posicao (centro)
    bool flat = var < 0.004f;
    float sx = 0, sy = 0, sw = 0;
    for (int32_t y = 0; y < dh; ++y)
        for (int32_t x = 0; x < dw; ++x) {
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x);
            float dx = (static_cast<float>(x) + 0.5f) / static_cast<float>(dw) - 0.5f, dy = (static_cast<float>(y) + 0.5f) / static_cast<float>(dh) - 0.5f;
            float v = flat ? 1.0f - smooth(0.05f, 0.45f, sqrtf_(dx * dx + dy * dy)) : smooth(0.18f, 0.62f, S[i]);
            S[i] = v;
            float w = v * v;
            sx += w * (static_cast<float>(x) + 0.5f); sy += w * (static_cast<float>(y) + 0.5f); sw += w;
        }
    if (depth_) kfree(depth_);
    depth_ = S;
    dw_ = dw; dh_ = dh;
    sx_ = sw > 0 ? sx / sw / static_cast<float>(dw) : 0.5f;
    sy_ = sw > 0 ? sy / sw / static_cast<float>(dh) : 0.5f;
    kfree(Y); kfree(K); kfree(tmp);
    return true;
}

// ---------------------------------------------------------------- 1. geometria
inline void Engine::geometry(const Params& p, const LensEff& L) {
    const int32_t W = base_.w, H = base_.h;
    float k1 = L.k1 - clampf(p.fix_distortion, -100, 100) / 100.0f * 0.25f;
    float k2 = L.k2;
    float ca = L.ca - clampf(p.fix_ca, -100, 100) / 100.0f * 0.006f;
    float zoom = L.zoom;
    if (k1 == 0 && k2 == 0 && ca == 0 && zoom == 1) {
        for (size_t i = 0, n = base_.count() * 3; i < n; ++i) work_.p[i] = base_.p[i];
        return;
    }
    float cx = (static_cast<float>(W) - 1) * 0.5f, cy = (static_cast<float>(H) - 1) * 0.5f;
    float hd = sqrtf_(cx * cx + cy * cy);
    if (hd < 1) hd = 1;
    auto scale = [&](float r2) { return 1.0f + k1 * r2 + k2 * r2 * r2; };
    // ajuste para o contorno continuar dentro da foto (sem bordas vazias)
    float fit = 0;
    for (int i = 0; i <= 16; ++i) {
        float t = static_cast<float>(i) / 16.0f;
        const float pts[4][2] = {{t * 2 - 1, -1}, {t * 2 - 1, 1}, {-1, t * 2 - 1}, {1, t * 2 - 1}};
        for (const auto& q : pts) {
            float dx = q[0] * cx, dy = q[1] * cy;
            float r2 = (dx * dx + dy * dy) / (hd * hd);
            float s = scale(r2);
            float m1 = s * (1.0f + (ca > 0 ? ca : -ca) * r2);
            float fx = cx > 0 ? (dx * m1 < 0 ? -dx * m1 : dx * m1) / cx : 0, fy = cy > 0 ? (dy * m1 < 0 ? -dy * m1 : dy * m1) / cy : 0;
            if (fx > fit) fit = fx;
            if (fy > fit) fit = fy;
        }
    }
    if (fit < 0.05f) fit = 1;
    float norm = 1.0f / (fit * zoom);
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float dx = static_cast<float>(x) - cx, dy = static_cast<float>(y) - cy;
            float r2 = (dx * dx + dy * dy) / (hd * hd);
            float s = scale(r2) * norm;
            float* o = work_.at(x, y);
            if (ca == 0) {
                base_.sample3(cx + dx * s, cy + dy * s, o);
            } else {
                float sr = s * (1.0f + ca * r2), sb = s * (1.0f - ca * r2);
                o[0] = base_.sample(cx + dx * sr, cy + dy * sr, 0);
                o[1] = base_.sample(cx + dx * s, cy + dy * s, 1);
                o[2] = base_.sample(cx + dx * sb, cy + dy * sb, 2);
            }
        }
    });
}

// ---------------------------------------------------------------- 2. ruido
inline void Engine::denoise(const Params& p) {
    const int32_t W = work_.w, H = work_.h;
    size_t n = work_.count();
    if (!planes(n, static_cast<size_t>(kstd::max_i32(W, H)))) return;
    float* Y = planeA_;
    float* O = planeB_;
    for (size_t i = 0; i < n; ++i) { const float* c = work_.p + i * 3; Y[i] = sqrtf_(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]); }
    if (p.nr_luma > 0) {
        float sr = 0.008f + clampf(p.nr_luma, 0, 100) / 100.0f * 0.06f;
        float wr[65];
        for (int i = 0; i <= 64; ++i) { float d = static_cast<float>(i) / 16.0f; wr[i] = expf_(-0.5f * d * d); }
        static constexpr float WS[3] = {1.0f, 0.8007f, 0.4111f};   // gaussiana espacial (sigma ~1.5) para |d| = 0, 1, 2
        par::rows(H, [&](int32_t ya, int32_t yb) {
        for (int32_t y = ya; y < yb; ++y)
            for (int32_t x = 0; x < W; ++x) {
                float c = Y[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)];
                float sum = 0, wsum = 0;
                for (int32_t dy = -2; dy <= 2; ++dy) {
                    int32_t yy = kstd::clamp_i32(y + dy, 0, H - 1);
                    for (int32_t dx = -2; dx <= 2; ++dx) {
                        int32_t xx = kstd::clamp_i32(x + dx, 0, W - 1);
                        float v = Y[static_cast<size_t>(yy) * static_cast<size_t>(W) + static_cast<size_t>(xx)];
                        float d = (v - c) / sr;
                        if (d < 0) d = -d;
                        int di = static_cast<int>(d * 16.0f);
                        if (di > 64) continue;
                        float w = WS[dx < 0 ? -dx : dx] * WS[dy < 0 ? -dy : dy] * wr[di];
                        sum += v * w; wsum += w;
                    }
                }
                O[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = wsum > 0 ? sum / wsum : c;
            }
        });
        for (size_t i = 0; i < n; ++i) {
            float* c = work_.p + i * 3;
            float y0 = Y[i] * Y[i], y1 = O[i] * O[i];
            if (y0 > 1e-6f) { float k = y1 / y0; c[0] *= k; c[1] *= k; c[2] *= k; }
            else { c[0] += y1 - y0; c[1] += y1 - y0; c[2] += y1 - y0; }
        }
    }
    if (p.nr_color > 0) {
        int32_t r = 1 + static_cast<int32_t>(clampf(p.nr_color, 0, 100) / 100.0f * 5.0f * (unit() > 0.6f ? unit() : 0.6f));
        float* cr = planeA_;
        float* cb = planeB_;
        for (size_t i = 0; i < n; ++i) { const float* c = work_.p + i * 3; float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; cr[i] = c[0] - l; cb[i] = c[2] - l; }
        box_blur_plane(cr, W, H, r, line_);
        box_blur_plane(cr, W, H, r, line_);
        box_blur_plane(cb, W, H, r, line_);
        box_blur_plane(cb, W, H, r, line_);
        float k = clampf(p.nr_color, 0, 100) / 100.0f;
        for (size_t i = 0; i < n; ++i) {
            float* c = work_.p + i * 3;
            float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            float R = lerpf(c[0] - l, cr[i], k) + l, B = lerpf(c[2] - l, cb[i], k) + l;
            float G = (l - 0.2126f * R - 0.0722f * B) / 0.7152f;
            c[0] = R; c[1] = G; c[2] = B;
        }
    }
}

// ---------------------------------------------------------------- 3. exposicao e balanco de branco
inline void Engine::expose(const Params& p) {
    const int32_t W = work_.w, H = work_.h;
    float t = clampf(p.temp, -100, 100) / 100.0f, ti = clampf(p.tint, -100, 100) / 100.0f;
    float m[3] = {1.0f + 0.30f * t, 1.0f - 0.20f * ti, 1.0f - 0.30f * t};
    float nrm = 0.2126f * m[0] + 0.7152f * m[1] + 0.0722f * m[2];
    float ev = fast_exp2(clampf(p.exposure, -5, 5));
    for (int c = 0; c < 3; ++c) m[c] = m[c] / nrm * ev;
    bool local = false;
    for (const Mask& k : p.mask) if (k.on && (k.exposure != 0 || k.temp != 0)) local = true;
    float fixv = clampf(p.fix_vignette, 0, 100) / 100.0f * 0.8f;
    float hcx = static_cast<float>(W) * 0.5f, hcy = static_cast<float>(H) * 0.5f, hd2 = hcx * hcx + hcy * hcy;
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float* c = work_.at(x, y);
            float g[3] = {m[0], m[1], m[2]};
            if (fixv > 0) {
                float dx = static_cast<float>(x) - hcx, dy = static_cast<float>(y) - hcy;
                float f = 1.0f + fixv * (dx * dx + dy * dy) / hd2;
                g[0] *= f; g[1] *= f; g[2] *= f;
            }
            if (local) {
                float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(W), v = (static_cast<float>(y) + 0.5f) / static_cast<float>(H);
                float e = 0, tt = 0;
                for (int k = 0; k < MAX_MASKS; ++k) {
                    const Mask& mk = p.mask[k];
                    if (!mk.on || (mk.exposure == 0 && mk.temp == 0)) continue;
                    float w = mask_weight(p, k, u, v);
                    e += w * mk.exposure; tt += w * mk.temp / 100.0f;
                }
                float f = fast_exp2(e);
                g[0] *= f * (1.0f + 0.30f * tt); g[1] *= f; g[2] *= f * (1.0f - 0.30f * tt);
            }
            c[0] *= g[0]; c[1] *= g[1]; c[2] *= g[2];
        }
    });
}

// ---------------------------------------------------------------- 4. optica
inline bool Engine::build_pyramid(FImage* lv, const FImage& base, int levels) {
    // nivel 0 = base; cada nivel: filtro [1 3 3 1]/8 separavel e metade do tamanho
    for (int l = 1; l < levels; ++l) {
        const FImage& s = l == 1 ? base : lv[l - 1];
        int32_t w = kstd::max_i32(1, (s.w + 1) / 2), h = kstd::max_i32(1, (s.h + 1) / 2);
        if (!lv[l].alloc(w, h)) return false;
        FImage& dst = lv[l];
        par::rows(h, [&](int32_t ya, int32_t yb) {
        for (int32_t y = ya; y < yb; ++y)
            for (int32_t x = 0; x < w; ++x) {
                float acc[3] = {0, 0, 0}, ws = 0;
                for (int32_t dy = -1; dy <= 2; ++dy)
                    for (int32_t dx = -1; dx <= 2; ++dx) {
                        static constexpr float K[4] = {1, 3, 3, 1};
                        int32_t sx = kstd::clamp_i32(2 * x + dx, 0, s.w - 1), sy = kstd::clamp_i32(2 * y + dy, 0, s.h - 1);
                        float w8 = K[dx + 1] * K[dy + 1];
                        const float* q = s.at(sx, sy);
                        acc[0] += q[0] * w8; acc[1] += q[1] * w8; acc[2] += q[2] * w8; ws += w8;
                    }
                float* o = dst.at(x, y);
                o[0] = acc[0] / ws; o[1] = acc[1] / ws; o[2] = acc[2] / ws;
            }
        });
    }
    return true;
}

inline void Engine::optics(const Params& p, const LensEff& L) {
    const int32_t W = work_.w, H = work_.h;
    float diag = sqrtf_(static_cast<float>(W) * W + static_cast<float>(H) * H);
    float blur_px = clampf(p.blur, 0, 100) / 100.0f * 0.035f * diag * L.dof;
    float field_px = L.field * 0.012f * diag;
    float max_r = 0.06f * diag;
    if (blur_px < 0.3f && field_px < 0.3f) return;
    int levels = 2;
    while (levels < LEVELS && (1 << (levels - 1)) < static_cast<int>(max_r / 2) + 1) ++levels;
    size_t n = work_.count();
    if (!planes(n, static_cast<size_t>(kstd::max_i32(W, H)))) return;
    float* R = planeA_;
    float cx = static_cast<float>(W) * 0.5f, cy = static_cast<float>(H) * 0.5f;
    float hd = sqrtf_(cx * cx + cy * cy);
    // raio do desfoque por pixel
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(W), v = (static_cast<float>(y) + 0.5f) / static_cast<float>(H);
            float dx = static_cast<float>(x) - cx, dy = static_cast<float>(y) - cy;
            float rn2 = (dx * dx + dy * dy) / (hd * hd);
            float r = blur_px * defocus_at(p, u, v) + field_px * rn2;
            R[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = r < max_r ? r : max_r;
        }
    });
    // Convolucao normalizada: cada pixel entra no desfoque com peso = quanto ele esta fora de foco.
    // Assim o assunto nitido nao "vaza" para o fundo desfocado em volta dele (sem aureola).
    FImage& sharp = pyr_[0];                                   // copia nitida (bokeh e pixels em foco)
    if (!sharp.alloc(W, H) || !wpyr_[0].alloc(W, H)) return;
    for (size_t i = 0, nn = n * 3; i < nn; ++i) sharp.p[i] = work_.p[i];
    float inv_blur = blur_px > 0.3f ? 1.0f / blur_px : 0;
    for (size_t i = 0; i < n; ++i) {
        float w = inv_blur > 0 ? clampf(R[i] * inv_blur, 0.03f, 1.0f) : 1.0f;
        float* c = work_.p + i * 3;
        c[0] *= w; c[1] *= w; c[2] *= w;
        float* q = wpyr_[0].p + i * 3;
        q[0] = w; q[1] = 0; q[2] = 0;
    }
    if (!build_pyramid(pyr_, work_, levels) || !build_pyramid(wpyr_, wpyr_[0], levels)) { for (size_t i = 0; i < n * 3; ++i) work_.p[i] = sharp.p[i]; return; }
    // coleta: interpola entre niveis da piramide (sigma ~ 2^(l-1)) -> tmp_
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float r = R[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)];
            float* o = tmp_.at(x, y);
            const float* src = sharp.at(x, y);
            float sigma = r * 0.5f;
            if (sigma < 0.05f) { o[0] = src[0]; o[1] = src[1]; o[2] = src[2]; continue; }
            float lv = sigma <= 1.0f ? sigma : 1.0f + fast_log2(sigma);
            if (lv > static_cast<float>(levels - 1)) lv = static_cast<float>(levels - 1);
            int l0 = static_cast<int>(lv);
            float t = lv - static_cast<float>(l0);
            int l1 = l0 + 1 < levels ? l0 + 1 : l0;
            float a[3], b[3], wa = 0, wb = 0;
            auto fetch = [&](int l, float out3[3], float& wout) {
                if (l == 0) {
                    const float* pm = work_.at(x, y);
                    out3[0] = pm[0]; out3[1] = pm[1]; out3[2] = pm[2];
                    wout = wpyr_[0].at(x, y)[0];
                    return;
                }
                float sc = static_cast<float>(1 << l);
                float fx = (static_cast<float>(x) + 0.5f) / sc - 0.5f, fy = (static_cast<float>(y) + 0.5f) / sc - 0.5f;
                pyr_[l].sample3(fx, fy, out3);
                wout = wpyr_[l].sample(fx, fy, 0);
            };
            fetch(l0, a, wa);
            fetch(l1, b, wb);
            float wsum = lerpf(wa, wb, t);
            if (wsum < 1e-4f) { o[0] = src[0]; o[1] = src[1]; o[2] = src[2]; continue; }
            for (int k = 0; k < 3; ++k) o[k] = lerpf(a[k], b[k], t) / wsum;
        }
    });
    // redemoinho: arrasto tangencial que cresce com o raio e com o desfoque
    if (L.swirl > 0.01f) {
        par::rows(H, [&](int32_t ya, int32_t yb) {
        for (int32_t y = ya; y < yb; ++y)
            for (int32_t x = 0; x < W; ++x) {
                float r = R[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)];
                float* o = work_.at(x, y);
                float dx = static_cast<float>(x) - cx, dy = static_cast<float>(y) - cy;
                float rr = sqrtf_(dx * dx + dy * dy);
                float len = L.swirl * r * 1.6f * (0.3f + rr / hd);
                if (len < 0.75f || rr < 1) { const float* q = tmp_.at(x, y); o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; continue; }
                float tx = -dy / rr, ty = dx / rr;
                float acc[3] = {0, 0, 0};
                for (int k = 0; k < 7; ++k) {
                    float s = (static_cast<float>(k) / 6.0f - 0.5f) * len;
                    float c3[3];
                    tmp_.sample3(static_cast<float>(x) + tx * s, static_cast<float>(y) + ty * s, c3);
                    acc[0] += c3[0]; acc[1] += c3[1]; acc[2] += c3[2];
                }
                o[0] = acc[0] / 7; o[1] = acc[1] / 7; o[2] = acc[2] / 7;
            }
        });
    } else {
        for (size_t i = 0; i < n * 3; ++i) work_.p[i] = tmp_.p[i];
    }
    // bokeh: realces desfocados viram discos com o formato da lente
    const float T = 0.80f;
    int step = 2;
    long long cost = 0;
    for (int32_t y = 0; y < H; y += 2)
        for (int32_t x = 0; x < W; x += 2) {
            float r = R[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)];
            const float* b = sharp.at(x, y);
            if (r >= 2.5f && 0.2126f * b[0] + 0.7152f * b[1] + 0.0722f * b[2] > T) cost += static_cast<long long>(r * r * 4);
        }
    while (cost > 6000000LL && step < 16) { step *= 2; cost /= 4; }
    float sc = static_cast<float>(step * step);
    for (int32_t y = step / 2; y < H; y += step)
        for (int32_t x = step / 2; x < W; x += step) {
            float r = R[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)];
            if (r < 2.5f) continue;
            const float* b = sharp.at(x, y);
            float lum = 0.2126f * b[0] + 0.7152f * b[1] + 0.0722f * b[2];
            if (lum <= T) continue;
            float e = clampf((lum - T) / (1.0f - T), 0, 4) * 1.8f;
            float col[3] = {b[0] * e * sc, b[1] * e * sc, b[2] * e * sc};
            float dx = static_cast<float>(x) - cx, dy = static_cast<float>(y) - cy;
            float rn = sqrtf_(dx * dx + dy * dy) / hd;
            float rr = sqrtf_(dx * dx + dy * dy);
            float ox = rr > 0 ? -dx / rr : 0, oy = rr > 0 ? -dy / rr : 0;
            float shift = L.cat_eye * rn * r * 0.9f;   // disco deslocado para o centro: olho de gato
            int32_t ir = static_cast<int32_t>(r) + 1;
            float area = 0;
            for (int pass = 0; pass < 2; ++pass) {
                float k = pass ? 1.0f / (area > 0 ? area : 1) : 0;
                for (int32_t yy = -ir; yy <= ir; ++yy) {
                    int32_t py = y + yy;
                    if (pass && (py < 0 || py >= H)) continue;
                    for (int32_t xx = -ir; xx <= ir; ++xx) {
                        float d2 = static_cast<float>(xx * xx + yy * yy);
                        if (d2 > r * r) continue;
                        float ex = static_cast<float>(xx) - ox * shift, ey = static_cast<float>(yy) - oy * shift;
                        if (shift > 0 && ex * ex + ey * ey > r * r) continue;
                        float edge = d2 / (r * r);
                        float w = 1.0f + L.bubble * 2.5f * edge * edge * edge;
                        if (!pass) { area += w; continue; }
                        int32_t px = x + xx;
                        if (px < 0 || px >= W) continue;
                        float* o = work_.at(px, py);
                        o[0] += col[0] * w * k; o[1] += col[1] * w * k; o[2] += col[2] * w * k;
                    }
                }
            }
        }
}

// ---------------------------------------------------------------- 5. carater da lente
inline void Engine::lens_character(const LensEff& L) {
    if (!L.active) return;
    const int32_t W = work_.w, H = work_.h;
    float cx = static_cast<float>(W) * 0.5f, cy = static_cast<float>(H) * 0.5f;
    float hd2 = cx * cx + cy * cy;
    // brilho difuso: realces desfocados (1/8 da resolucao) somados de volta
    FImage glow;
    if (L.bloom > 0.01f) {
        int32_t gw = kstd::max_i32(1, W / 8), gh = kstd::max_i32(1, H / 8);
        if (glow.alloc(gw, gh)) {
            for (int32_t y = 0; y < gh; ++y)
                for (int32_t x = 0; x < gw; ++x) {
                    float acc[3] = {0, 0, 0};
                    int cnt = 0;
                    for (int32_t yy = y * 8; yy < y * 8 + 8 && yy < H; ++yy)
                        for (int32_t xx = x * 8; xx < x * 8 + 8 && xx < W; ++xx) {
                            const float* q = work_.at(xx, yy);
                            float l = 0.2126f * q[0] + 0.7152f * q[1] + 0.0722f * q[2];
                            float k = l > 0.65f ? (l - 0.65f) / (l > 1e-4f ? l : 1e-4f) : 0;
                            acc[0] += q[0] * k; acc[1] += q[1] * k; acc[2] += q[2] * k; ++cnt;
                        }
                    float* o = glow.at(x, y);
                    for (int k = 0; k < 3; ++k) o[k] = cnt ? acc[k] / static_cast<float>(cnt) : 0;
                }
            size_t gn = glow.count();
            if (planes(kstd::max_i32(static_cast<int32_t>(gn), 1), static_cast<size_t>(kstd::max_i32(W, H)))) {
                for (int k = 0; k < 3; ++k) {
                    for (size_t i = 0; i < gn; ++i) planeA_[i] = glow.p[i * 3 + static_cast<size_t>(k)];
                    box_blur_plane(planeA_, gw, gh, 2, line_);
                    box_blur_plane(planeA_, gw, gh, 2, line_);
                    for (size_t i = 0; i < gn; ++i) glow.p[i * 3 + static_cast<size_t>(k)] = planeA_[i];
                }
            }
        }
    }
    float mean[3] = {0, 0, 0};
    if (L.flare > 0) {
        for (size_t i = 0, n = work_.count(); i < n; i += 7) for (int k = 0; k < 3; ++k) mean[k] += work_.p[i * 3 + static_cast<size_t>(k)];
        float cnt = static_cast<float>((work_.count() + 6) / 7);
        for (float& m : mean) m /= cnt;
    }
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float* c = work_.at(x, y);
            float dx = static_cast<float>(x) - cx, dy = static_cast<float>(y) - cy;
            float rn2 = (dx * dx + dy * dy) / hd2;
            float vig = 1.0f - L.vignette * 0.85f * smooth(0.0f, 1.0f, rn2);
            float g3[3] = {0, 0, 0};
            if (glow.p) glow.sample3((static_cast<float>(x) + 0.5f) / 8.0f - 0.5f, (static_cast<float>(y) + 0.5f) / 8.0f - 0.5f, g3);
            for (int k = 0; k < 3; ++k) {
                float v = c[k] + L.bloom * 0.7f * g3[k];
                v = v * (1.0f - L.flare * 0.6f) + L.flare * mean[k];
                c[k] = v * vig;
            }
            c[0] *= 1.0f + 0.07f * L.warm;
            c[2] *= 1.0f - 0.07f * L.warm;
        }
    });
    glow.release();
}

// ---------------------------------------------------------------- 6. tom
inline bool Engine::tone(const Params& p) {
    float key[6 + 2 * MAX_CURVE + 1] = {p.highlights, p.shadows, p.whites, p.blacks, p.contrast, static_cast<float>(p.ncurve)};
    for (int i = 0; i < MAX_CURVE; ++i) { key[6 + i] = p.cx[i]; key[6 + MAX_CURVE + i] = p.cy[i]; }
    key[6 + 2 * MAX_CURVE] = 1;
    bool same = tone_key_valid_;
    for (size_t i = 0; same && i < sizeof(key) / sizeof(key[0]); ++i) same = key[i] == tone_key_[i];
    if (!tone_) { tone_ = static_cast<float*>(kmalloc(sizeof(float) * (TONE_N + 1))); same = false; }
    if (!tone_) return false;
    if (!same) {
        float hl = clampf(p.highlights, -100, 100) / 100.0f, sh = clampf(p.shadows, -100, 100) / 100.0f;
        float wh = clampf(p.whites, -100, 100) / 100.0f, bl = clampf(p.blacks, -100, 100) / 100.0f;
        float co = clampf(p.contrast, -100, 100) / 100.0f;
        auto s7 = [](float u) {
            const float k = 7.0f;
            float lo = 1.0f / (1.0f + expf_(k * 0.5f)), hi = 1.0f / (1.0f + expf_(-k * 0.5f));
            return (1.0f / (1.0f + expf_(-k * (u - 0.5f))) - lo) / (hi - lo);
        };
        for (int i = 0; i <= TONE_N; ++i) {
            float x = i <= 3072 ? static_cast<float>(i) / 3072.0f : 1.0f + static_cast<float>(i - 3072) * (15.0f / 1024.0f);
            float u = x <= 0.0031308f ? x * 12.92f : 1.055f * powf_(x, 1.0f / 2.4f) - 0.055f;   // sRGB (estendido acima de 1)
            // realces: negativos comprimem a faixa alta (recupera acima de 1); positivos clareiam
            const float knee = 0.70f;
            if (hl < 0 && u > knee) { float d = u - knee; u = knee + d / (1.0f + (-hl) * 3.33f * d); }
            if (u > 1) u = 1;
            if (hl > 0 && u > 0.4f) { float s = sinf_(3.14159265f * (u - 0.4f) / 0.6f); u += 0.14f * hl * s * s; }
            if (sh != 0 && u < 0.6f) { float s = sinf_(3.14159265f * u / 0.6f); u += 0.14f * sh * s * s; }
            u += wh * 0.20f * smooth(0.35f, 1.0f, u);
            u += bl * 0.12f * (1.0f - smooth(0.0f, 0.45f, u));
            u = clampf(u, 0, 1);
            u = u + co * (s7(u) - u);
            u = clampf(u, 0, 1);
            if (!p.curve_identity()) u = curve_eval(p, u);
            tone_[i] = clampf(u, 0, 1);
        }
        for (size_t i = 0; i < sizeof(key) / sizeof(key[0]); ++i) tone_key_[i] = key[i];
        tone_key_valid_ = true;
    }
    float* d = work_.p;
    const float* tn = tone_;
    const size_t row = static_cast<size_t>(work_.w) * 3;
    par::rows(work_.h, [&](int32_t y0, int32_t y1) {
        for (size_t i = static_cast<size_t>(y0) * row, n = static_cast<size_t>(y1) * row; i < n; ++i) {
            float x = d[i];
            float f;
            if (x <= 0) { d[i] = tn[0]; continue; }
            if (x < 1.0f) f = x * 3072.0f;
            else if (x < 16.0f) f = 3072.0f + (x - 1.0f) * (1024.0f / 15.0f);
            else { d[i] = tn[TONE_N]; continue; }
            int k = static_cast<int>(f);
            if (k >= TONE_N) { d[i] = tn[TONE_N]; continue; }
            float t = f - static_cast<float>(k);
            d[i] = tn[k] + (tn[k + 1] - tn[k]) * t;
        }
    });
    return true;
}

// ---------------------------------------------------------------- 7. cor
inline void Engine::color(const Params& p) {
    const int32_t W = work_.w, H = work_.h;
    float sat = clampf(p.saturation, -100, 100) / 100.0f, vib = clampf(p.vibrance, -100, 100) / 100.0f;
    bool local = false;
    for (const Mask& k : p.mask) if (k.on && (k.saturation != 0 || k.contrast != 0)) local = true;
    if (sat == 0 && vib == 0 && !local) return;
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float* c = work_.at(x, y);
            float s = sat, ctr = 0;
            if (local) {
                float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(W), v = (static_cast<float>(y) + 0.5f) / static_cast<float>(H);
                for (int k = 0; k < MAX_MASKS; ++k) {
                    const Mask& mk = p.mask[k];
                    if (!mk.on || (mk.saturation == 0 && mk.contrast == 0)) continue;
                    float w = mask_weight(p, k, u, v);
                    s += w * mk.saturation / 100.0f;
                    ctr += w * mk.contrast / 100.0f;
                }
            }
            if (ctr != 0) for (int k = 0; k < 3; ++k) c[k] = clampf(0.5f + (c[k] - 0.5f) * (1.0f + ctr * 0.6f), 0, 1);
            float mx = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
            float mn = c[0] < c[1] ? (c[0] < c[2] ? c[0] : c[2]) : (c[1] < c[2] ? c[1] : c[2]);
            float chroma = mx - mn;
            float w = (1.0f - chroma) * (1.0f - chroma);
            if (c[0] > c[1] && c[1] > c[2]) w *= 0.5f;                 // tons de pele: vibracao mais branda
            float f = 1.0f + s + vib * w;
            if (f < 0) f = 0;
            float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            for (int k = 0; k < 3; ++k) c[k] = clampf(l + (c[k] - l) * f, 0, 1);
        }
    });
}

// ---------------------------------------------------------------- 8. pelicula
inline void Engine::film(const Params& p, float& grain_extra, float& grain_size) {
    grain_extra = 0; grain_size = 1;
    if (p.film < 0 || p.film >= FILMS || p.film_amount <= 0) return;
    const FilmStock& s = film_stock(p.film);
    float amount = clampf(p.film_amount, 0, 100) / 100.0f;
    float key[5] = {static_cast<float>(p.film), amount, p.film_contrast, p.film_sat, p.film_warmth};
    bool same = film_key_valid_ && film_.data;
    for (int i = 0; same && i < 5; ++i) same = key[i] == film_key_[i];
    if (!same) {
        FilmAdjust a{amount, clampf(p.film_contrast, -50, 50) / 100.0f, clampf(p.film_sat, -50, 50) / 100.0f, clampf(p.film_warmth, -50, 50) / 50.0f};
        if (!film_.build([&](const float in[3], float out[3]) { film_eval(s, a, in, out); })) return;
        for (int i = 0; i < 5; ++i) film_key_[i] = key[i];
        film_key_valid_ = true;
    }
    {
        const size_t W0 = static_cast<size_t>(work_.w);
        par::rows(work_.h, [&](int32_t y0, int32_t y1) {
            for (size_t i = static_cast<size_t>(y0) * W0, n = static_cast<size_t>(y1) * W0; i < n; ++i) film_.apply(work_.p + i * 3);
        });
    }
    grain_extra = s.grain * amount * clampf(p.film_grain, 0, 200) / 100.0f;
    grain_size = s.grain_size;
    // halacao: realces vazam um brilho vermelho-alaranjado em volta
    float hal = s.halation * amount * clampf(p.film_halation, 0, 200) / 100.0f;
    if (hal <= 0.01f) return;
    const int32_t W = work_.w, H = work_.h;
    int32_t gw = kstd::max_i32(1, W / 4), gh = kstd::max_i32(1, H / 4);
    size_t gn = static_cast<size_t>(gw) * static_cast<size_t>(gh);
    if (!planes(kstd::max_i32(static_cast<int32_t>(gn), 1), static_cast<size_t>(kstd::max_i32(W, H)))) return;
    for (int32_t y = 0; y < gh; ++y)
        for (int32_t x = 0; x < gw; ++x) {
            float acc = 0;
            int cnt = 0;
            for (int32_t yy = y * 4; yy < y * 4 + 4 && yy < H; ++yy)
                for (int32_t xx = x * 4; xx < x * 4 + 4 && xx < W; ++xx) {
                    const float* q = work_.at(xx, yy);
                    float l = 0.2126f * q[0] + 0.7152f * q[1] + 0.0722f * q[2];
                    acc += l > 0.78f ? (l - 0.78f) / 0.22f : 0; ++cnt;
                }
            planeA_[static_cast<size_t>(y) * static_cast<size_t>(gw) + static_cast<size_t>(x)] = cnt ? acc / static_cast<float>(cnt) : 0;
        }
    int32_t r = kstd::max_i32(1, static_cast<int32_t>(static_cast<float>(kstd::max_i32(W, H)) * 0.004f));
    box_blur_plane(planeA_, gw, gh, r, line_);
    box_blur_plane(planeA_, gw, gh, r, line_);
    box_blur_plane(planeA_, gw, gh, r, line_);
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float gx = clampf((static_cast<float>(x) + 0.5f) / 4.0f - 0.5f, 0, static_cast<float>(gw - 1));
            float gy = clampf((static_cast<float>(y) + 0.5f) / 4.0f - 0.5f, 0, static_cast<float>(gh - 1));
            int32_t x0 = static_cast<int32_t>(gx), y0 = static_cast<int32_t>(gy);
            int32_t x1 = x0 + 1 < gw ? x0 + 1 : x0, y1 = y0 + 1 < gh ? y0 + 1 : y0;
            float tx = gx - static_cast<float>(x0), ty = gy - static_cast<float>(y0);
            auto at = [&](int32_t xx, int32_t yy) { return planeA_[static_cast<size_t>(yy) * static_cast<size_t>(gw) + static_cast<size_t>(xx)]; };
            float h = lerpf(lerpf(at(x0, y0), at(x1, y0), tx), lerpf(at(x0, y1), at(x1, y1), tx), ty) * hal;
            float* c = work_.at(x, y);
            c[0] = clampf(c[0] + h * 0.85f, 0, 1); c[1] = clampf(c[1] + h * 0.22f, 0, 1); c[2] = clampf(c[2] + h * 0.05f, 0, 1);
        }
    });
}

// ---------------------------------------------------------------- 9. nitidez
inline void Engine::sharpen(const Params& p, const LensEff& L) {
    float amount = clampf(p.sharpen, 0, 150) / 100.0f * 1.2f;
    if (amount <= 0 && L.soft <= 0) return;
    const int32_t W = work_.w, H = work_.h;
    size_t n = work_.count();
    if (!planes(n, static_cast<size_t>(kstd::max_i32(W, H)))) return;
    float* Y = planeA_;
    float* B = planeB_;
    for (size_t i = 0; i < n; ++i) { const float* c = work_.p + i * 3; Y[i] = B[i] = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
    int32_t r = kstd::max_i32(1, static_cast<int32_t>(clampf(p.sharpen_radius, 0.5f, 3) + 0.5f));
    box_blur_plane(B, W, H, r, line_);
    box_blur_plane(B, W, H, r, line_);
    float cx = static_cast<float>(W) * 0.5f, cy = static_cast<float>(H) * 0.5f, hd2 = cx * cx + cy * cy;
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x);
            float dx = static_cast<float>(x) - cx, dy = static_cast<float>(y) - cy;
            float a = amount - L.soft * (0.35f + 0.65f * (dx * dx + dy * dy) / hd2);
            if (a < -0.9f) a = -0.9f;
            float d = (Y[i] - B[i]) * a;
            float* c = work_.p + i * 3;
            c[0] = clampf(c[0] + d, 0, 1); c[1] = clampf(c[1] + d, 0, 1); c[2] = clampf(c[2] + d, 0, 1);
        }
    });
}

// ---------------------------------------------------------------- 10. vinheta de efeito e grao
inline void Engine::post(const Params& p, float grain_extra, float film_grain_size, bool mono) {
    const int32_t W = work_.w, H = work_.h;
    float vig = clampf(p.vignette, -100, 100) / 100.0f;
    float g = clampf(p.grain, 0, 100) / 100.0f + grain_extra;
    if (vig == 0 && g <= 0) return;
    float v0 = 0.25f + clampf(p.vignette_mid, 0, 100) / 100.0f * 0.9f;
    float vw = 0.08f + clampf(p.vignette_feather, 0, 100) / 100.0f * 0.9f;
    float size = p.grain > 0 ? 1.0f + clampf(p.grain_size, 0, 100) / 100.0f * 3.0f : film_grain_size;
    float cell = size * (unit() * 1.2f > 0.5f ? unit() * 1.2f : 0.5f);
    float inv_cell = 1.0f / cell;
    float rough = clampf(p.grain_rough, 0, 100) / 100.0f * 0.5f;
    float amp = g * 0.11f;
    par::rows(H, [&](int32_t ya, int32_t yb) {
    for (int32_t y = ya; y < yb; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float* c = work_.at(x, y);
            if (vig != 0) {
                float dx = (static_cast<float>(x) + 0.5f) / static_cast<float>(W) * 2 - 1, dy = (static_cast<float>(y) + 0.5f) / static_cast<float>(H) * 2 - 1;
                float w = smooth(v0, v0 + vw, sqrtf_(dx * dx + dy * dy));
                for (int k = 0; k < 3; ++k) c[k] = vig < 0 ? c[k] * (1.0f + vig * w) : c[k] + (1.0f - c[k]) * vig * w;
            }
            if (g > 0) {
                float fx = static_cast<float>(x) * inv_cell, fy = static_cast<float>(y) * inv_cell;
                int32_t ix = floori(fx), iy = floori(fy);
                float tx = fx - static_cast<float>(ix), ty = fy - static_cast<float>(iy);
                tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty);
                float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                float a = amp * (0.25f + 3.0f * l * (1.0f - l));
                auto grain_noise = [&](uint32_t seed) {
                    float n00 = noise_at(ix, iy, seed), n10 = noise_at(ix + 1, iy, seed), n01 = noise_at(ix, iy + 1, seed), n11 = noise_at(ix + 1, iy + 1, seed);
                    return lerpf(lerpf(lerpf(n00, n10, tx), lerpf(n01, n11, tx), ty), noise_at(x, y, seed + 5u), rough);
                };
                float base_n = grain_noise(17u);
                for (int k = 0; k < 3; ++k) {
                    float nz = mono ? base_n : lerpf(base_n, grain_noise(17u + 7919u * static_cast<uint32_t>(k + 1)), 0.3f);
                    c[k] = clampf(c[k] + a * nz, 0, 1);
                }
            }
        }
    });
}

// ---------------------------------------------------------------- pipeline completo
inline bool Engine::render(const Params& p, uint32_t* out, Histogram* hist) {
    if (!base_.p || !work_.p || !tmp_.p) return false;
    LensEff L = lens_effective(p);
    geometry(p, L);
    if (p.nr_luma > 0 || p.nr_color > 0) denoise(p);
    expose(p);
    if (p.blur > 0 || L.field > 0) optics(p, L);
    lens_character(L);
    if (!tone(p)) return false;
    color(p);
    float gx = 0, gs = 1;
    film(p, gx, gs);
    sharpen(p, L);
    bool mono = p.film >= 0 && p.film < FILMS && film_stock(p.film).type == 2 && p.film_amount >= 99.0f;
    post(p, gx, gs, mono);
    const size_t W0 = static_cast<size_t>(work_.w);
    par::rows(work_.h, [&](int32_t y0, int32_t y1) {
        for (size_t i = static_cast<size_t>(y0) * W0, n = static_cast<size_t>(y1) * W0; i < n; ++i) {
            const float* c = work_.p + i * 3;
            uint32_t r = static_cast<uint32_t>(clampf(c[0], 0, 1) * 255.0f + 0.5f);
            uint32_t g = static_cast<uint32_t>(clampf(c[1], 0, 1) * 255.0f + 0.5f);
            uint32_t b = static_cast<uint32_t>(clampf(c[2], 0, 1) * 255.0f + 0.5f);
            out[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    });
    if (hist) {
        for (int i = 0; i < 256; ++i) hist->r[i] = hist->g[i] = hist->b[i] = hist->l[i] = 0;
        hist->peak = 1;
        for (size_t i = 0, n = work_.count(); i < n; ++i) {
            uint32_t r = (out[i] >> 16) & 0xFF, g = (out[i] >> 8) & 0xFF, b = out[i] & 0xFF;
            ++hist->r[r]; ++hist->g[g]; ++hist->b[b]; ++hist->l[(r * 54 + g * 183 + b * 19) >> 8];
        }
    }
    if (hist) {
        for (int i = 1; i < 255; ++i) {   // pico sem os extremos (cortes nao achatam o grafico)
            uint32_t m = hist->r[i] > hist->g[i] ? hist->r[i] : hist->g[i];
            if (hist->b[i] > m) m = hist->b[i];
            if (m > hist->peak) hist->peak = m;
        }
    }
    return true;
}

// ------------------------------------------------------------------ predefinicoes de fabrica
constexpr int BUILTIN_PRESETS = 12;
inline const char* builtin_preset(int i, Params& p) {
    Params d;
    for (int m = 0; m < MAX_MASKS; ++m) d.mask[m] = p.mask[m];   // predefinicao nao mexe em mascaras nem no foco
    d.focus_x = p.focus_x; d.focus_y = p.focus_y; d.focus_size = p.focus_size; d.auto_depth = p.auto_depth;
    d.fix_distortion = p.fix_distortion; d.fix_ca = p.fix_ca; d.fix_vignette = p.fix_vignette;
    const char* name = "Natural";
    switch (i) {
        case 0: break;
        case 1: name = "Retrato Portra 400"; d.film = 1; d.film_amount = 85; d.exposure = 0.15f; d.contrast = -10; d.shadows = 20; d.vibrance = 10; break;
        case 2: name = "Paisagem Ektar"; d.film = 3; d.highlights = -35; d.shadows = 25; d.vibrance = 15; d.sharpen = 40; break;
        case 3: name = "P&B Tri-X"; d.film = 11; d.contrast = 20; d.grain = 15; d.vignette = -20; break;
        case 4: name = "Cromo Ektachrome"; d.film = 7; d.highlights = -20; d.blacks = -10; break;
        case 5: name = "Kodachrome 64"; d.film = 8; d.highlights = -25; d.vignette = -15; break;
        case 6: name = "Cinema 500T noturno"; d.film = 10; d.temp = -15; d.shadows = 15; d.vignette = -25; break;
        case 7: name = "Retrato Helios-44"; d.lens_a = 0; d.blur = 55; d.film = 1; d.film_amount = 60; break;
        case 8: name = "Sonho Petzval 85"; d.lens_a = 3; d.blur = 70; d.vignette = -10; break;
        case 9: name = "Olho de peixe Optex 4 mm"; d.lens_a = 4; d.vignette = -15; break;
        case 10: name = "Cinema Ultra Prime"; d.lens_a = 6; d.film = 9; d.film_amount = 80; d.blur = 25; break;
        case 11: name = "Dourado Gold 200"; d.film = 4; d.temp = 8; d.grain = 10; break;
        default: break;
    }
    p = d;
    return name;
}
inline const char* builtin_preset_name(int i) { Params t; return builtin_preset(i, t); }


// v1.8: Integracao Cinema Pro (ACEScct, OKLab, LUT 3D Tetraedrica Kodak 2383,
// Dehancer Halation/Bloom/Grain, Dehaze Guided Filter de He et al. e Escopos Broadcast).
inline bool apply_cinema_pro_v18(uint32_t* rgba, int w, int h,
                                 const color_science::FilmGradeParams& grade,
                                 color_science::ScopeBuffers* out_scopes = nullptr) {
    static color_science::Lut3D s_kodak2383{};
    if (!s_kodak2383.ready) s_kodak2383.build_kodak_2383(0.30f);
    bool ok = color_science::apply_film_grade_rgba(rgba, w, h, grade, &s_kodak2383);
    if (ok && out_scopes) color_science::compute_broadcast_scopes(rgba, w, h, *out_scopes);
    return ok;
}

} // namespace lume

