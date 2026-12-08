#pragma once
// Papeis de parede procedurais (autorais) e cursores — GiraOS Design Language 4.1.
// Gerados em meia resolucao, ampliados por interpolacao bilinear inteira e
// dithering ordenado Bayer 4x4 inteiro (zero banding nos degrades escuros,
// ultraleve para CPUs sem GPU dedicada como o i3-5005U).

namespace wallpaper {

// Matriz Bayer 4x4 inteira (valores 0..15) para dithering ordenado 12->8 bits.
// Aritmetica 100% inteira (sem float/divisao no loop de pixel).
static constexpr uint8_t BAYER4X4[16] = {
     0,  8,  2, 10,
    12,  4, 14,  6,
     3, 11,  1,  9,
    15,  7, 13,  5,
};

inline int32_t clamp_u8(int32_t v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

// Converte canais em ponto fixo 12 bits (8 bits inteiros + 4 bits fracionarios, 0..4080)
// para ARGB 8 bits usando dithering ordenado Bayer 4x4 sem vies de brilho.
inline uint32_t dither_bayer4x4_rgb12(int32_t r12, int32_t g12, int32_t b12, int32_t x, int32_t y) {
    int32_t d = static_cast<int32_t>(BAYER4X4[((y & 3) << 2) | (x & 3)]);
    uint32_t r8 = static_cast<uint32_t>(clamp_u8((r12 + d) >> 4));
    uint32_t g8 = static_cast<uint32_t>(clamp_u8((g12 + d) >> 4));
    uint32_t b8 = static_cast<uint32_t>(clamp_u8((b12 + d) >> 4));
    return 0xFF000000u | (r8 << 16) | (g8 << 8) | b8;
}

// Interpolacao bilinear inteira sobre grade 8-bit RGB com dithering Bayer 4x4 (0..255).
// Elimina faixas visiveis (banding) tambem na Superficie Translucida GiraOS.
inline uint32_t dither_bayer4x4_bilinear_8(const uint32_t* grid, int32_t gw,
                                           int32_t i0, int32_t j0,
                                           int32_t fx, int32_t fy,
                                           int32_t x, int32_t y) {
    uint32_t p00 = grid[j0 * gw + i0];
    uint32_t p10 = grid[j0 * gw + i0 + 1];
    uint32_t p01 = grid[(j0 + 1) * gw + i0];
    uint32_t p11 = grid[(j0 + 1) * gw + i0 + 1];
    auto interp12 = [fx, fy, p00, p10, p01, p11](int shift) -> int32_t {
        int32_t a = static_cast<int32_t>((p00 >> shift) & 255u);
        int32_t b = static_cast<int32_t>((p10 >> shift) & 255u);
        int32_t c = static_cast<int32_t>((p01 >> shift) & 255u);
        int32_t d = static_cast<int32_t>((p11 >> shift) & 255u);
        int32_t top = (a << 8) + (b - a) * fx;
        int32_t bot = (c << 8) + (d - c) * fx;
        // 8 bits cor + 16 bits fracionarios -> 12 bits (8 + 4 fracionarios)
        return ((top << 8) + (bot - top) * fy) >> 12;
    };
    return dither_bayer4x4_rgb12(interp12(16), interp12(8), interp12(0), x, y);
}

struct V3 { float r, g, b; };
inline V3 v3(Color c) { return {static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b)}; }
inline V3 lerp3(V3 a, V3 b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
inline V3 add3(V3 a, V3 b, float k) { return {a.r + b.r * k, a.g + b.g * k, a.b + b.b * k}; }
inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
inline float smooth(float e0, float e1, float x) { float t = clampf((x - e0) / (e1 - e0), 0, 1); return t * t * (3 - 2 * t); }
inline float fsin(float x) { float s, c; gfont::sincos_deg(x * 57.2957795f, s, c); return s; }
inline float fcos(float x) { float s, c; gfont::sincos_deg(x * 57.2957795f, s, c); return c; }

constexpr const char* NAMES[6] = {"Aurora", "Cata-vento", "Dunas", "Oceano", "Grafite", "Alvorada"};

// Cor do pixel (u, v em [0,1], aspecto = w/h) para o estilo pedido.
inline V3 shade(uint8_t style, float u, float v, float aspect, Color accent, bool dark) {
    V3 ac = v3(accent);
    float x = u * aspect, y = v;
    switch (style % 6) {
        case 1: { // Cata-vento: petalas translucidas em leque
            V3 base = dark ? lerp3({13, 17, 23}, {20, 26, 42}, v) : lerp3({226, 234, 248}, {242, 232, 246}, v);
            V3 c = base;
            float cx = aspect * 0.5f, cy = 0.62f;
            for (int k = 0; k < 7; ++k) {
                float ang = -1.15f + k * 0.38f;
                float ca = fcos(ang), sa = fsin(ang);
                float dx = x - cx, dy = y - cy;
                float lx = dx * ca + dy * sa, ly = -dx * sa + dy * ca;   // eixo da petala
                float px = (lx + 0.30f) / 0.42f, py = ly / 0.11f;
                float e = px * px + py * py;
                if (e < 1.6f) {
                    float a = (1 - smooth(0.55f, 1.25f, e)) * 0.55f;
                    float t = clampf(lx * 1.4f + 0.5f, 0, 1);
                    V3 pc = lerp3(ac, dark ? V3{132, 74, 214} : V3{224, 92, 74}, t * 0.8f);
                    if (!dark) pc = lerp3(pc, {255, 255, 255}, 0.25f);
                    c = lerp3(c, pc, a);
                    // brilho especular na borda superior
                    float rim = smooth(0.75f, 0.95f, e) * (1 - smooth(0.95f, 1.15f, e)) * 0.25f;
                    c = lerp3(c, {255, 255, 255}, rim * (dark ? 0.6f : 0.4f));
                }
            }
            float glow = 1 - smooth(0, 0.9f, (x - cx) * (x - cx) + (y - cy) * (y - cy) * 2.2f);
            return add3(c, ac, glow * (dark ? 0.10f : 0.05f));
        }
        case 2: { // Dunas: camadas onduladas sob um ceu crepuscular
            V3 sky = dark ? lerp3({28, 22, 56}, {214, 112, 86}, smooth(0.0f, 0.62f, v)) : lerp3({120, 170, 230}, {250, 200, 160}, smooth(0, 0.6f, v));
            V3 c = sky;
            float sun = 1 - smooth(0.0f, 0.09f, (x - aspect * 0.70f) * (x - aspect * 0.70f) + (y - 0.42f) * (y - 0.42f) * 1.3f);
            c = lerp3(c, {255, 226, 170}, sun * 0.85f);
            static constexpr float BASE[5] = {0.50f, 0.60f, 0.70f, 0.80f, 0.90f};
            V3 layers_d[5] = {{170, 84, 92}, {124, 56, 82}, {82, 36, 70}, {50, 22, 52}, {26, 12, 32}};
            V3 layers_l[5] = {{240, 170, 140}, {222, 140, 120}, {196, 112, 106}, {160, 84, 92}, {120, 60, 78}};
            for (int k = 0; k < 5; ++k) {
                float yy = BASE[k] + 0.035f * fsin(x * (2.1f + k * 0.7f) + k * 1.7f) + 0.018f * fsin(x * (5.3f + k) + k * 0.4f);
                float a = smooth(yy - 0.004f, yy + 0.004f, y);
                if (a > 0) {
                    V3 lc = dark ? layers_d[k] : layers_l[k];
                    float sh = clampf((y - yy) * 6, 0, 1);
                    lc = lerp3(lc, {lc.r * 0.7f, lc.g * 0.7f, lc.b * 0.75f}, sh);
                    c = lerp3(c, lc, a);
                }
            }
            return c;
        }
        case 3: { // Oceano: azul profundo, feixes de luz e ondas
            V3 c = dark ? lerp3({8, 40, 74}, {2, 8, 22}, smooth(0, 1, v)) : lerp3({150, 210, 245}, {40, 110, 180}, smooth(0, 1, v));
            for (int k = 0; k < 5; ++k) {
                float cx = aspect * (0.15f + k * 0.18f) + 0.25f * (1 - v);
                float d = (x - cx + (y * 0.35f)) * 9;
                float ray = (1 - smooth(0, 1, d * d)) * (1 - v) * 0.12f;
                c = add3(c, {120, 200, 255}, ray);
            }
            float wv = 0.55f + 0.03f * fsin(x * 6 + 1) + 0.015f * fsin(x * 17);
            float band = (1 - smooth(0, 0.004f, (y - wv) * (y - wv))) * 0.35f;
            c = add3(c, ac, band * 0.6f);
            return c;
        }
        case 4: { // Grafite: grafite azulado Cata-vento com vinheta suave
            float r2 = (u - 0.5f) * (u - 0.5f) + (v - 0.45f) * (v - 0.45f);
            V3 c = dark ? lerp3({42, 54, 74}, {13, 17, 23}, smooth(0, 0.55f, r2))
                        : lerp3({247, 250, 253}, {204, 214, 228}, smooth(0, 0.6f, r2));
            return add3(c, ac, (1 - smooth(0, 0.25f, r2)) * 0.05f);
        }
        case 5: { // Alvorada: pasteis luminosos
            V3 c = lerp3({255, 216, 204}, {196, 214, 255}, smooth(0, 1, u * 0.7f + v * 0.3f));
            float b1 = 1 - smooth(0, 0.30f, (x - aspect * 0.25f) * (x - aspect * 0.25f) + (y - 0.30f) * (y - 0.30f));
            float b2 = 1 - smooth(0, 0.35f, (x - aspect * 0.80f) * (x - aspect * 0.80f) + (y - 0.75f) * (y - 0.75f));
            c = lerp3(c, {255, 190, 220}, b1 * 0.55f);
            c = lerp3(c, lerp3(ac, {255, 255, 255}, 0.45f), b2 * 0.5f);
            if (dark) c = lerp3(c, {13, 17, 23}, 0.72f);
            return c;
        }
        default: { // Aurora: faixas de luz sobre o grafite azulado
            V3 c = dark ? lerp3({10, 15, 28}, {18, 24, 44}, v) : lerp3({214, 226, 250}, {236, 228, 250}, v);
            float g1 = 1 - smooth(0, 0.45f, (x - aspect * 0.22f) * (x - aspect * 0.22f) + (y - 0.20f) * (y - 0.20f) * 1.6f);
            float g2 = 1 - smooth(0, 0.40f, (x - aspect * 0.86f) * (x - aspect * 0.86f) + (y - 0.92f) * (y - 0.92f) * 1.4f);
            c = add3(c, ac, g1 * (dark ? 0.42f : 0.20f));
            c = add3(c, {132, 74, 214}, g2 * (dark ? 0.30f : 0.16f));
            for (int k = 0; k < 3; ++k) {
                float cy = 0.40f + k * 0.11f + 0.07f * fsin(x * (1.6f + k * 0.5f) + k * 2.1f);
                float d = (y - cy) / (0.045f + 0.02f * k);
                float band = (1 - smooth(0, 1, d * d)) * (0.6f - k * 0.15f);
                V3 bc = lerp3(ac, k == 1 ? V3{36, 184, 198} : V3{132, 74, 214}, clampf(u, 0, 1));
                c = add3(c, bc, band * (dark ? 0.55f : 0.30f));
            }
            return c;
        }
    }
}
} // namespace wallpaper

inline void Compositor::build_wallpaper(uint8_t index, Color accent, bool dark) {
    if (!wall_) return;
    int32_t W = static_cast<int32_t>(fb_.width), H = static_cast<int32_t>(fb_.height);
    if (W <= 0 || H <= 0) return;
    // 1. gera em meia resolucao (no buffer auxiliar de superficie translucida como rascunho)
    int32_t hw = (W + 1) / 2, hh = (H + 1) / 2;
    uint32_t* half = mica_ ? mica_ : wall_;
    float aspect = static_cast<float>(W) / static_cast<float>(H);
    for (int32_t y = 0; y < hh; ++y) {
        float v = (y + 0.5f) / static_cast<float>(hh);
        for (int32_t x = 0; x < hw; ++x) {
            float u = (x + 0.5f) / static_cast<float>(hw);
            wallpaper::V3 c = wallpaper::shade(index, u, v, aspect, accent, dark);
            // codifica com 2 bits extras de precisao por canal (10 bits, 0..1020) para dithering 12->8
            uint32_t r = static_cast<uint32_t>(wallpaper::clampf(c.r * 4.0f, 0.0f, 1020.0f));
            uint32_t g = static_cast<uint32_t>(wallpaper::clampf(c.g * 4.0f, 0.0f, 1020.0f));
            uint32_t b = static_cast<uint32_t>(wallpaper::clampf(c.b * 4.0f, 0.0f, 1020.0f));
            half[y * hw + x] = (r << 20) | (g << 10) | b;
        }
    }
    // 2. amplia 2x com interpolacao bilinear 12-bit + dithering ordenado Bayer 4x4 inteiro
    // Itera em ordem reversa (H-1..0, W-1..0) para evitar corrupcao in-place quando half == wall_.
    for (int32_t y = H - 1; y >= 0; --y) {
        int32_t fy = y * 128 - 64; if (fy < 0) fy = 0;
        int32_t j0 = kstd::min_i32(fy >> 8, hh - 1);
        int32_t ty = fy & 255;
        int32_t j1 = (ty == 0) ? j0 : kstd::min_i32(j0 + 1, hh - 1);
        for (int32_t x = W - 1; x >= 0; --x) {
            int32_t fx = x * 128 - 64; if (fx < 0) fx = 0;
            int32_t i0 = kstd::min_i32(fx >> 8, hw - 1);
            int32_t tx = fx & 255;
            int32_t i1 = (tx == 0) ? i0 : kstd::min_i32(i0 + 1, hw - 1);
            uint32_t p00 = half[j0 * hw + i0], p10 = half[j0 * hw + i1];
            uint32_t p01 = half[j1 * hw + i0], p11 = half[j1 * hw + i1];
            auto interp12 = [tx, ty, p00, p10, p01, p11](int s) -> int32_t {
                int32_t a = static_cast<int32_t>((p00 >> s) & 1023u);
                int32_t b = static_cast<int32_t>((p10 >> s) & 1023u);
                int32_t c = static_cast<int32_t>((p01 >> s) & 1023u);
                int32_t d = static_cast<int32_t>((p11 >> s) & 1023u);
                int32_t top = (a << 8) + (b - a) * tx;
                int32_t bot = (c << 8) + (d - c) * tx;
                // 10 bits cor + 16 bits bilinear -> 12 bits (8 inteiros + 4 fracionarios exatos p/ Bayer 4x4)
                return ((top << 8) + (bot - top) * ty) >> 14;
            };
            wall_[static_cast<size_t>(y) * W + x] =
                wallpaper::dither_bayer4x4_rgb12(interp12(20), interp12(10), interp12(0), x, y);
        }
    }
    // 3. Superficie Translucida GiraOS: papel de parede pre-desfocado (1/8 + caixa + bilinear c/ Bayer 4x4)
    mica_ready_ = false;
    if (mica_ && small_a_ && small_b_) {
        constexpr int32_t F = 8;
        int32_t gw = (W + F - 1) / F, gh = (H + F - 1) / F;
        if (gw <= sw_ && gh <= sh_) {
            for (int32_t j = 0; j < gh; ++j)
                for (int32_t i = 0; i < gw; ++i) {
                    uint32_t rr = 0, gg = 0, bb = 0, n = 0;
                    for (int32_t yy = j * F; yy < kstd::min_i32(H, j * F + F); yy += 2)
                        for (int32_t xx = i * F; xx < kstd::min_i32(W, i * F + F); xx += 2) {
                            uint32_t p = wall_[static_cast<size_t>(yy) * W + xx];
                            rr += (p >> 16) & 255; gg += (p >> 8) & 255; bb += p & 255; ++n;
                        }
                    if (!n) n = 1;
                    small_a_[j * gw + i] = ((rr / n) << 16) | ((gg / n) << 8) | (bb / n);
                }
            box_blur(small_a_, small_b_, gw, gh, 3);
            box_blur(small_a_, small_b_, gw, gh, 3);
            for (int32_t y = 0; y < H; ++y) {
                int32_t fyq = (y * 256 + 128) / F - 128;
                int32_t j0 = kstd::clamp_i32(fyq >> 8, 0, kstd::max_i32(0, gh - 2));
                int32_t fy = kstd::clamp_i32(fyq - j0 * 256, 0, 255);
                for (int32_t x = 0; x < W; ++x) {
                    int32_t fxq = (x * 256 + 128) / F - 128;
                    int32_t i0 = kstd::clamp_i32(fxq >> 8, 0, kstd::max_i32(0, gw - 2));
                    int32_t fx = kstd::clamp_i32(fxq - i0 * 256, 0, 255);
                    mica_[static_cast<size_t>(y) * W + x] = (gh > 1 && gw > 1)
                        ? wallpaper::dither_bayer4x4_bilinear_8(small_a_, gw, i0, j0, fx, fy, x, y)
                        : (small_a_[0] | 0xFF000000u);
                }
            }
            mica_ready_ = true;
        }
    }
}

// Cursores desenhados por campo de distancia (preenchimento + contorno + sombra).
inline void Compositor::build_cursors() {
    struct Cap { float ax, ay, bx, by, r; };
    float s = static_cast<float>(scale_);
    for (int k = 0; k < static_cast<int>(CursorKind::COUNT); ++k) {
        CursorImg& ci = cursors_[k];
        memset(ci.px, 0, sizeof(ci.px));
        ci.w = ci.h = kstd::min_i32(CUR_MAX, static_cast<int32_t>(28 * s));
        Cap caps[12];
        int nc = 0;
        float poly[20];
        int np = 0;
        bool dark_fill = false;
        switch (static_cast<CursorKind>(k)) {
            case CursorKind::HAND:
                ci.hx = static_cast<int32_t>(7 * s); ci.hy = static_cast<int32_t>(2 * s);
                caps[nc++] = {7, 3, 7, 12, 2.1f};
                caps[nc++] = {10.5f, 10, 10.5f, 13, 2.0f};
                caps[nc++] = {13.8f, 11, 13.8f, 14, 1.9f};
                caps[nc++] = {16.6f, 12.5f, 16.6f, 15, 1.7f};
                caps[nc++] = {5.5f, 14, 9, 21, 3.4f};
                caps[nc++] = {9, 15, 14, 20, 4.2f};
                caps[nc++] = {3.2f, 11.5f, 5.6f, 15.5f, 1.6f};
                break;
            case CursorKind::IBEAM:
                ci.hx = static_cast<int32_t>(5 * s); ci.hy = static_cast<int32_t>(10 * s);
                caps[nc++] = {5, 2, 5, 18, 0.7f};
                caps[nc++] = {2, 1.5f, 8, 1.5f, 0.7f};
                caps[nc++] = {2, 18.5f, 8, 18.5f, 0.7f};
                dark_fill = true;
                break;
            case CursorKind::MOVE:
                ci.hx = static_cast<int32_t>(10 * s); ci.hy = static_cast<int32_t>(10 * s);
                caps[nc++] = {10, 2, 10, 18, 0.9f}; caps[nc++] = {2, 10, 18, 10, 0.9f};
                caps[nc++] = {10, 2, 7.5f, 4.5f, 0.9f}; caps[nc++] = {10, 2, 12.5f, 4.5f, 0.9f};
                caps[nc++] = {10, 18, 7.5f, 15.5f, 0.9f}; caps[nc++] = {10, 18, 12.5f, 15.5f, 0.9f};
                caps[nc++] = {2, 10, 4.5f, 7.5f, 0.9f}; caps[nc++] = {2, 10, 4.5f, 12.5f, 0.9f};
                caps[nc++] = {18, 10, 15.5f, 7.5f, 0.9f}; caps[nc++] = {18, 10, 15.5f, 12.5f, 0.9f};
                dark_fill = true;
                break;
            case CursorKind::RESIZE:
                ci.hx = static_cast<int32_t>(10 * s); ci.hy = static_cast<int32_t>(10 * s);
                caps[nc++] = {3, 3, 17, 17, 0.9f};
                caps[nc++] = {3, 3, 3, 7.5f, 0.9f}; caps[nc++] = {3, 3, 7.5f, 3, 0.9f};
                caps[nc++] = {17, 17, 17, 12.5f, 0.9f}; caps[nc++] = {17, 17, 12.5f, 17, 0.9f};
                dark_fill = true;
                break;
            default: { // seta
                ci.hx = static_cast<int32_t>(2 * s); ci.hy = static_cast<int32_t>(2 * s);
                static constexpr float A[] = {2, 2, 2, 19, 6.2f, 15.2f, 9.2f, 21.8f, 12, 20.6f, 9.1f, 14.2f, 14.6f, 14.2f};
                np = 7;
                for (int i = 0; i < np * 2; ++i) poly[i] = A[i];
                break;
            }
        }
        float outline = 1.15f;
        for (int32_t y = 0; y < ci.h; ++y)
            for (int32_t x = 0; x < ci.w; ++x) {
                auto sdf = [&](float px, float py) {
                    float d = 1e9f;
                    for (int i = 0; i < nc; ++i) {
                        const Cap& c = caps[i];
                        float dx = c.bx - c.ax, dy = c.by - c.ay, l2 = dx * dx + dy * dy;
                        float t = l2 > 0 ? ((px - c.ax) * dx + (py - c.ay) * dy) / l2 : 0;
                        t = t < 0 ? 0 : (t > 1 ? 1 : t);
                        float ex = px - c.ax - dx * t, ey = py - c.ay - dy * t;
                        float v = gfont::fsqrt(ex * ex + ey * ey) - c.r;
                        if (v < d) d = v;
                    }
                    if (np) {
                        bool in = false;
                        float ed = 1e18f;
                        for (int i = 0, j = np - 1; i < np; j = i++) {
                            float xi = poly[i * 2], yi = poly[i * 2 + 1], xj = poly[j * 2], yj = poly[j * 2 + 1];
                            if (((yi > py) != (yj > py)) && (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) in = !in;
                            float ddx = xj - xi, ddy = yj - yi, l2 = ddx * ddx + ddy * ddy;
                            float t = l2 > 0 ? ((px - xi) * ddx + (py - yi) * ddy) / l2 : 0;
                            t = t < 0 ? 0 : (t > 1 ? 1 : t);
                            float ex = px - xi - ddx * t, ey = py - yi - ddy * t;
                            float dd = ex * ex + ey * ey;
                            if (dd < ed) ed = dd;
                        }
                        float v = in ? -gfont::fsqrt(ed) : gfont::fsqrt(ed);
                        if (v < d) d = v;
                    }
                    return d;
                };
                float px = (x + 0.5f) / s, py = (y + 0.5f) / s;
                float d = sdf(px, py) * s;                 // em pixels de tela
                float ds = sdf(px - 0.8f, py - 1.4f) * s;  // sombra deslocada
                // camadas: sombra -> contorno -> preenchimento
                float sh_a = (1 - wallpaper::smooth(-1.0f, 3.5f * s, ds)) * 0.35f;
                float out_a = wallpaper::clampf(0.5f - d, 0, 1);
                float fill_a = wallpaper::clampf(0.5f - (d + outline * s), 0, 1);
                float a = sh_a + out_a * (1 - sh_a);
                if (a <= 0.003f) continue;
                // cor: contorno escuro + preenchimento branco (ou o inverso nos cursores de linha)
                float edge_c = dark_fill ? 255.f : 20.f, fill_c = dark_fill ? 20.f : 255.f;
                float col_on = edge_c + (fill_c - edge_c) * (out_a > 0 ? fill_a / out_a : 0);
                float c = out_a > 0 ? col_on * out_a / (out_a + sh_a * (1 - out_a)) : 0;
                uint32_t cv = static_cast<uint32_t>(wallpaper::clampf(c, 0, 255));
                uint32_t av = static_cast<uint32_t>(wallpaper::clampf(a * 255, 0, 255));
                ci.px[y * CUR_MAX + x] = (av << 24) | (cv << 16) | (cv << 8) | cv;
            }
    }
}
