#pragma once
// Camera (v1.2): fontes, sensor virtual, processamento (ISP) e analises.
//
// HONESTIDADE: o GiraOS ainda nao tem driver de camera real — nem UVC (camera
// USB, que depende de um driver xHCI integrado) nem CSI (Raspberry Pi). Por
// isso probe_real_devices() devolve 0 e o app diz isso. Para o app poder ser
// usado e testado ha uma CAMERA VIRTUAL, sempre identificada como simulacao:
// uma cena sintetica (dia, retrato, noite) passa por um sensor simulado
// (exposicao = luz x obturador x ISO, ruido de fotons e de leitura que cresce
// com o ISO, saturacao, foco com desfoque por distancia, lente suja opcional).
// Os controles da camera virtual sao reais *para esse sensor simulado*; os que
// dependem de hardware que ela nao tem (abertura variavel, flash,
// estabilizacao, zoom optico, panoramica, gestos) aparecem como indisponiveis.
#include "kmath.hpp"
#include "heap.hpp"

namespace camera {

struct Caps {
    bool        real;
    const char* name;
    bool        iso, shutter, aperture, focus, flash, stabilization, optical_zoom, panorama, gestures;
    int32_t     iso_min, iso_max;
    float       sh_min, sh_max, fnumber;
};
// Nenhum driver de camera no sistema: nenhuma fonte real.
inline int probe_real_devices() { return 0; }
inline Caps virtual_caps() { return {false, "Câmera virtual (simulação)", true, true, false, true, false, false, false, false, false, 100, 6400, 1.0f / 8000, 30.0f, 2.0f}; }

enum class Scene : uint8_t { DAY = 0, PORTRAIT, NIGHT };
inline const char* scene_name(Scene s) { static constexpr const char* N[3] = {"Parque ao sol", "Retrato", "Cidade à noite"}; return N[static_cast<int>(s) % 3]; }

struct Shot {
    Scene    scene = Scene::DAY;
    float    shutter = 1.0f / 125;
    int32_t  iso = 100;
    float    focus_m = 3.0f;
    float    t = 0;              // segundos (nuvens se movem)
    bool     dirty_lens = false;
    uint32_t seed = 1;
};

inline uint32_t hash(uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return x; }
inline float frand(uint32_t h) { return static_cast<float>(h & 0xFFFFFF) / 16777216.0f; }
inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

// Radiancia linear (pode passar de 1) e profundidade (m) da cena em (u, v).
inline void scene_sample(Scene sc, float u, float v, float t, float L[3], float& depth) {
    auto set = [&](float r, float g, float b) { L[0] = r; L[1] = g; L[2] = b; };
    auto ell = [](float u0, float v0, float cu, float cv, float ru, float rv) { float a = (u0 - cu) / ru, b = (v0 - cv) / rv; return a * a + b * b; };
    if (sc == Scene::NIGHT) {
        depth = 1e4f;
        set(0.002f, 0.003f, 0.008f + 0.01f * (1 - v));
        uint32_t cell = hash(static_cast<uint32_t>(u * 900) * 7919u + static_cast<uint32_t>(v * 600) * 104729u);
        if (v < 0.55f && (cell & 1023) < 3) { float b = 0.4f + 2.0f * frand(cell >> 10); set(b, b, b * 1.05f); }
        if (ell(u, v, 0.2f, 0.2f, 0.025f, 0.033f) < 1) set(3.0f, 2.9f, 2.6f);
        // predios com janelas acesas
        int band = static_cast<int>(u * 22);
        float top = 0.45f + 0.25f * frand(hash(static_cast<uint32_t>(band) + 77u));
        if (v > top) {
            depth = 300;
            set(0.004f, 0.004f, 0.006f);
            int wx = static_cast<int>(u * 160), wy = static_cast<int>(v * 120);
            if ((wx % 3) && (wy % 3) && (hash(static_cast<uint32_t>(wx * 131 + wy * 977)) % 3 == 0)) set(0.55f, 0.38f, 0.16f);
        }
        if (v > 0.93f) { depth = 20; set(0.01f, 0.01f, 0.012f); }
        for (int k = 0; k < 6; ++k) {                                    // postes de luz
            float lu = 0.08f + 0.16f * static_cast<float>(k), lv = 0.86f;
            if (ell(u, v, lu, lv, 0.006f, 0.008f) < 1) { depth = 40; set(6.0f, 4.2f, 1.8f); }
        }
        return;
    }
    if (sc == Scene::PORTRAIT) {
        depth = 10;
        float g = 0.06f + 0.05f * v;
        float leaf = frand(hash(static_cast<uint32_t>(u * 90) * 13u + static_cast<uint32_t>(v * 70) * 7u));
        set((0.04f + 0.03f * u) * (0.5f + leaf), (g + 0.03f) * (0.5f + leaf), 0.006f + 0.004f * leaf);
        uint32_t cell = hash(static_cast<uint32_t>(u * 60) * 31u + static_cast<uint32_t>(v * 40) * 17u);
        if ((cell & 15) == 0 && v < 0.7f) { float cx = (static_cast<float>(static_cast<int>(u * 60)) + 0.5f) / 60, cy = (static_cast<float>(static_cast<int>(v * 40)) + 0.5f) / 40;
            if (ell(u, v, cx, cy, 0.004f, 0.006f) < 1) set(4.0f, 3.0f, 1.4f); }
        // pessoa: rosto, cabelo, ombros
        if (ell(u, v, 0.5f, 0.34f, 0.105f, 0.15f) < 1 && v < 0.33f) { depth = 1.2f; set(0.05f, 0.03f, 0.02f); }
        if (ell(u, v, 0.5f, 0.38f, 0.085f, 0.125f) < 1) {
            depth = 1.2f;
            set(0.45f, 0.30f, 0.22f);
            if (ell(u, v, 0.465f, 0.36f, 0.012f, 0.008f) < 1 || ell(u, v, 0.535f, 0.36f, 0.012f, 0.008f) < 1) set(0.03f, 0.02f, 0.02f);
            if (ell(u, v, 0.5f, 0.45f, 0.03f, 0.008f) < 1) set(0.30f, 0.08f, 0.08f);
        }
        if (v > 0.5f && ell(u, v, 0.5f, 0.95f, 0.26f, 0.45f) < 1) {
            depth = 1.3f;
            float stripe = (static_cast<int>(v * 120) & 1) ? 0.10f : 0.25f;
            set(stripe, stripe * 0.6f, stripe * 0.9f);
        }
        return;
    }
    // dia: ceu, sol, nuvem, morros, grama com textura e uma pessoa
    float horizon = 0.52f + 0.03f * static_cast<float>(kmath::sin(u * 9.0));
    if (v < horizon) {
        depth = 1e4f;
        set(0.30f + 0.5f * v, 0.48f + 0.45f * v, 1.0f + 0.2f * v);
        float sd = ell(u, v, 0.80f, 0.18f, 0.03f, 0.04f);
        if (sd < 1) set(40, 36, 30);
        else if (sd < 6) { float k = (6 - sd) / 5 * 1.5f; L[0] += k; L[1] += k * 0.9f; L[2] += k * 0.6f; }
        float cx = 0.25f + 0.02f * t;
        if (ell(u, v, cx, 0.22f, 0.09f, 0.035f) < 1 || ell(u, v, cx + 0.05f, 0.19f, 0.06f, 0.04f) < 1) set(1.5f, 1.5f, 1.55f);
        if (v > horizon - 0.08f) { depth = 300; set(0.07f, 0.11f, 0.13f); }
    } else {
        depth = 1.6f / (v - 0.45f);
        uint32_t tex = hash(static_cast<uint32_t>(u * 400) * 31u + static_cast<uint32_t>(v * 300) * 101u);
        float k = 0.7f + 0.6f * frand(tex);
        set(0.05f * k, 0.12f * k, 0.03f * k);
    }
    if (ell(u, v, 0.40f, 0.43f, 0.04f, 0.055f) < 1) { depth = 3.0f; set(0.40f, 0.27f, 0.20f); }
    if (v > 0.48f && v < 0.80f && u > 0.35f && u < 0.45f) { depth = 3.0f; set(0.32f, 0.04f, 0.04f); }
}

struct Frame {                      // sinal linear do sensor (0..1 por canal)
    int32_t w = 0, h = 0;
    float*  p = nullptr;
    float   mean = 0;               // media com peso no centro (para o AE)
    float   clipped = 0;            // fracao de pixels saturados
    bool alloc(int32_t W, int32_t H) {
        if (p && w == W && h == H) return true;
        release();
        p = static_cast<float*>(kmalloc(sizeof(float) * 3 * static_cast<size_t>(W) * static_cast<size_t>(H)));
        if (!p) return false;
        w = W; h = H;
        return true;
    }
    void release() { if (p) kfree(p); p = nullptr; w = h = 0; }
};

// Expoe a cena no sensor virtual. crop (u0,v0,u1,v1) permite medir so uma parte (foco).
inline bool expose(const Shot& s, int32_t W, int32_t H, Frame& f, float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1) {
    if (!f.alloc(W, H)) return false;
    const float K = 60.0f;
    float gain = s.shutter * static_cast<float>(s.iso) / 100.0f * K;
    float A = 0.012f;                                     // f/2 fixa: raio do desfoque por dioptria (fracao da imagem)
    float isof = static_cast<float>(s.iso) / 100.0f;
    double acc = 0, wacc = 0;
    size_t clip = 0;
    for (int32_t y = 0; y < H; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float u = u0 + (u1 - u0) * (static_cast<float>(x) + 0.5f) / static_cast<float>(W);
            float v = v0 + (v1 - v0) * (static_cast<float>(y) + 0.5f) / static_cast<float>(H);
            float L[3], depth;
            scene_sample(s.scene, u, v, s.t, L, depth);
            float r = A * (1.0f / (depth > 0.1f ? depth : 0.1f) - 1.0f / s.focus_m);
            if (r < 0) r = -r;
            if (r > 0.03f) r = 0.03f;
            if (r > 0.7f * (u1 - u0) / static_cast<float>(W)) {  // desfoque (limite = 0,7 pixel deste recorte): anel de 6 + centro
                static constexpr float RING[6][2] = {{1, 0}, {0.5f, 0.866f}, {-0.5f, 0.866f}, {-1, 0}, {-0.5f, -0.866f}, {0.5f, -0.866f}};
                float acc3[3] = {L[0], L[1], L[2]};
                for (const auto& q : RING) {
                    float Lq[3], dq;
                    scene_sample(s.scene, u + q[0] * r * 0.75f, v + q[1] * r, s.t, Lq, dq);
                    acc3[0] += Lq[0]; acc3[1] += Lq[1]; acc3[2] += Lq[2];
                }
                for (int c = 0; c < 3; ++c) L[c] = acc3[c] / 7.0f;
            }
            float* o = f.p + (static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 3;
            bool sat = false;
            for (int c = 0; c < 3; ++c) {
                float e = L[c] * gain;
                float sig = 0.02f * __builtin_sqrtf(e > 0 ? (e < 1 ? e : 1) : 0) * __builtin_sqrtf(isof) * 0.5f + 0.0015f * isof;
                uint32_t hsh = hash(s.seed * 2654435761u ^ static_cast<uint32_t>((y * W + x) * 3 + c));
                float gss = (frand(hsh) + frand(hash(hsh)) + frand(hash(hsh + 1)) - 1.5f) * 2.0f;
                e += gss * sig;
                if (e >= 1) { e = 1; sat = true; }
                if (e < 0) e = 0;
                o[c] = e;
            }
            clip += sat;
            float wgt = 1.0f + 2.0f * (1.0f - (((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f)) * 4.0f));
            if (wgt < 0.2f) wgt = 0.2f;
            acc += (0.2126 * o[0] + 0.7152 * o[1] + 0.0722 * o[2]) * wgt;
            wacc += wgt;
        }
    if (s.dirty_lens) {                                   // veu e brilho espalhado da lente suja
        float m = static_cast<float>(acc / (wacc > 0 ? wacc : 1));
        float veil = 0.12f + 0.6f * m;
        for (size_t i = 0, n = static_cast<size_t>(W) * static_cast<size_t>(H) * 3; i < n; ++i) f.p[i] = clampf(f.p[i] * 0.72f + veil * 0.28f, 0, 1);
    }
    f.mean = static_cast<float>(acc / (wacc > 0 ? wacc : 1));
    f.clipped = static_cast<float>(clip) / static_cast<float>(static_cast<size_t>(W) * static_cast<size_t>(H));
    return true;
}

// ------------------------------------------------------------------ processamento (ISP)
struct Isp {
    float wb[3] = {1, 1, 1};
    float ev = 0, contrast = 0, saturation = 0, sharpness = 0.35f;
    bool  denoise = false;
};
inline void process(const Frame& f, const Isp& isp, uint32_t* out) {
    const int32_t W = f.w, H = f.h;
    float k = static_cast<float>(kmath::pow(2.0, isp.ev));
    auto tone = [&](float x) {
        x *= k;
        if (x <= 0) return 0.0f;
        float y = x <= 0.0031308f ? x * 12.92f : 1.055f * static_cast<float>(kmath::pow(x, 1.0 / 2.4)) - 0.055f;
        y = clampf(y, 0, 1);
        float c = isp.contrast;
        return clampf(y + c * (y - 0.5f) * (1 - (2 * y - 1) * (2 * y - 1)), 0, 1);
    };
    // tabela de tom (4096 pontos sobre 0..1 do sinal)
    static float lut[4097];
    for (int i = 0; i <= 4096; ++i) lut[i] = tone(static_cast<float>(i) / 4096.0f);
    float* Y = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(W) * static_cast<size_t>(H)));
    for (int32_t y = 0; y < H; ++y)
        for (int32_t x = 0; x < W; ++x) {
            const float* p = f.p + (static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 3;
            float c[3];
            for (int ch = 0; ch < 3; ++ch) {
                float v = clampf(p[ch] * isp.wb[ch], 0, 1);
                float fi = v * 4096.0f;
                int i = static_cast<int>(fi);
                c[ch] = i >= 4096 ? lut[4096] : lut[i] + (lut[i + 1] - lut[i]) * (fi - static_cast<float>(i));
            }
            float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            float sat = 1.0f + isp.saturation;
            for (int ch = 0; ch < 3; ++ch) c[ch] = clampf(l + (c[ch] - l) * sat, 0, 1);
            if (Y) Y[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = l;
            out[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] =
                0xFF000000u | (static_cast<uint32_t>(c[0] * 255 + 0.5f) << 16) | (static_cast<uint32_t>(c[1] * 255 + 0.5f) << 8) | static_cast<uint32_t>(c[2] * 255 + 0.5f);
        }
    // nitidez (mascara 3x3) e reducao de ruido simples em ISO alto
    if (Y && (isp.sharpness > 0 || isp.denoise)) {
        for (int32_t y = 1; y + 1 < H; ++y)
            for (int32_t x = 1; x + 1 < W; ++x) {
                size_t i = static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x);
                float m = (Y[i - 1] + Y[i + 1] + Y[i - static_cast<size_t>(W)] + Y[i + static_cast<size_t>(W)] + Y[i]) / 5.0f;
                float d = isp.denoise ? (m - Y[i]) * 0.6f : (Y[i] - m) * isp.sharpness * 1.5f;
                uint32_t px = out[i];
                int r = static_cast<int>((px >> 16) & 255) + static_cast<int>(d * 255), g = static_cast<int>((px >> 8) & 255) + static_cast<int>(d * 255), b = static_cast<int>(px & 255) + static_cast<int>(d * 255);
                r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
                out[i] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
            }
    }
    if (Y) kfree(Y);
}

// Balanco de branco automatico: media so dos pixels quase neutros (cinza), que
// revelam a cor da luz; o "mundo cinza" puro erra em cena dominada por uma cor
// (fundo verde deixava a pele azulada). Sem cinzas suficientes: neutro.
inline void auto_wb(const Frame& f, float wb[3]) {
    double s[3] = {0, 0, 0};
    size_t n = 0, total = static_cast<size_t>(f.w) * static_cast<size_t>(f.h);
    for (size_t i = 0; i < total; i += 3) {
        const float* p = f.p + i * 3;
        float l = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
        if (l < 0.02f || l > 0.9f) continue;
        float mx = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
        float mn = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
        if (mx <= 0 || (mx - mn) / mx > 0.35f) continue;
        s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; ++n;
    }
    if (n < total / 3 / 50 + 8) { wb[0] = wb[1] = wb[2] = 1; return; }
    for (int c = 0; c < 3; ++c) wb[c] = clampf(static_cast<float>(s[1] / (s[c] > 1e-9 ? s[c] : 1e-9)), 0.5f, 2.5f);
}

// Exposicao automatica: leva a media (com peso no centro) a ~18%. Programa:
// obturador ate 1/30 s em ISO 100; depois sobe o ISO ate 6400; depois o
// obturador ate 1/8 s. Retorna true se mesmo no limite ainda falta luz.
inline bool auto_expose(float measured, float& shutter, int32_t& iso, float target = 0.18f) {
    float ratio = clampf(target / (measured > 1e-4f ? measured : 1e-4f), 0.125f, 8.0f);
    ratio = static_cast<float>(kmath::pow(ratio, 0.7));
    float prod = shutter * static_cast<float>(iso) / 100.0f * ratio;
    const float hand = 1.0f / 30.0f;
    if (prod <= hand) { shutter = clampf(prod, 1.0f / 8000, hand); iso = 100; }
    else if (prod <= hand * 64) { shutter = hand; iso = static_cast<int32_t>(prod / hand * 100.0f); }
    else { iso = 6400; shutter = clampf(prod / 64.0f, hand, 0.125f); }
    if (iso < 100) iso = 100;
    if (iso > 6400) iso = 6400;
    return iso >= 6400 && shutter >= 0.124f && measured < target * 0.5f;
}

// ------------------------------------------------------------------ analises
struct Face { float u, v, w, h; };
// Rostos pela pele (YCbCr) em celulas de 64x48 e componentes conectados.
inline int detect_faces(const uint32_t* px, int32_t W, int32_t H, Face* out, int max) {
    constexpr int CW = 64, CH = 48;
    static uint8_t cell[CW * CH];
    static int16_t stack[CW * CH];
    for (int cy = 0; cy < CH; ++cy)
        for (int cx = 0; cx < CW; ++cx) {
            int skin = 0, tot = 0;
            for (int32_t y = cy * H / CH; y < (cy + 1) * H / CH; ++y)
                for (int32_t x = cx * W / CW; x < (cx + 1) * W / CW; ++x) {
                    uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)];
                    float R = static_cast<float>((p >> 16) & 255), G = static_cast<float>((p >> 8) & 255), B = static_cast<float>(p & 255);
                    float Yv = 0.299f * R + 0.587f * G + 0.114f * B;
                    float cb = 128 - 0.168736f * R - 0.331264f * G + 0.5f * B, cr = 128 + 0.5f * R - 0.418688f * G - 0.081312f * B;
                    skin += cb >= 77 && cb <= 127 && cr >= 137 && cr <= 173 && Yv > 50;
                    ++tot;
                }
            cell[cy * CW + cx] = tot && skin * 2 > tot ? 1 : 0;
        }
    int n = 0;
    for (int i = 0; i < CW * CH && n < max; ++i) {
        if (cell[i] != 1) continue;
        int sp = 0, minx = CW, maxx = 0, miny = CH, maxy = 0, area = 0;
        stack[sp++] = static_cast<int16_t>(i);
        cell[i] = 2;
        while (sp) {
            int c = stack[--sp];
            int cx = c % CW, cy = c / CW;
            ++area;
            if (cx < minx) minx = cx;
            if (cx > maxx) maxx = cx;
            if (cy < miny) miny = cy;
            if (cy > maxy) maxy = cy;
            const int nb[4] = {c - 1, c + 1, c - CW, c + CW};
            const bool ok[4] = {cx > 0, cx + 1 < CW, cy > 0, cy + 1 < CH};
            for (int k = 0; k < 4; ++k) if (ok[k] && cell[nb[k]] == 1) { cell[nb[k]] = 2; stack[sp++] = static_cast<int16_t>(nb[k]); }
        }
        float bw = static_cast<float>(maxx - minx + 1), bh = static_cast<float>(maxy - miny + 1);
        float aspect = bw / bh * (static_cast<float>(W) / CW) / (static_cast<float>(H) / CH);
        if (area >= 6 && aspect > 0.45f && aspect < 1.7f && static_cast<float>(area) > bw * bh * 0.45f)
            out[n++] = Face{(static_cast<float>(minx) + bw / 2) / CW, (static_cast<float>(miny) + bh / 2) / CH, bw / CW, bh / CH};
    }
    return n;
}

struct Stats { float p1, p99, mean; };
inline Stats stats(const uint32_t* px, size_t n) {
    uint32_t h[256] = {};
    double s = 0;
    for (size_t i = 0; i < n; ++i) { uint32_t p = px[i]; uint32_t l = (((p >> 16) & 255) * 54 + ((p >> 8) & 255) * 183 + (p & 255) * 19) >> 8; ++h[l]; s += l; }
    Stats st{0, 255, n ? static_cast<float>(s / static_cast<double>(n)) : 0};
    size_t acc = 0;
    bool got1 = false;
    for (int i = 0; i < 256; ++i) {
        acc += h[i];
        if (!got1 && acc >= n / 100) { st.p1 = static_cast<float>(i); got1 = true; }
        if (acc >= n * 99 / 100) { st.p99 = static_cast<float>(i); break; }
    }
    return st;
}
// Lente suja pelo "canal escuro" (He, Sun e Tang, 2009): em cenas limpas quase
// todo trecho tem algum canal de cor bem escuro; um veu (lente suja, nevoa)
// levanta esse minimo em todo o quadro. Usa o percentil 25 dos trechos 8x8
// (o ceu, claro, fica de fora). E uma estimativa: nevoa real tambem dispara.
inline float dark_channel_p25(const uint32_t* px, int32_t W, int32_t H) {
    uint32_t h[256] = {};
    int n = 0;
    for (int32_t by = 0; by + 8 <= H; by += 8)
        for (int32_t bx = 0; bx + 8 <= W; bx += 8) {
            uint32_t mn = 255;
            for (int32_t y = by; y < by + 8; ++y)
                for (int32_t x = bx; x < bx + 8; ++x) {
                    uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)];
                    uint32_t r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                    uint32_t m = r < g ? (r < b ? r : b) : (g < b ? g : b);
                    if (m < mn) mn = m;
                }
            ++h[mn]; ++n;
        }
    int acc = 0;
    for (int i = 0; i < 256; ++i) { acc += static_cast<int>(h[i]); if (acc * 4 >= n) return static_cast<float>(i); }
    return 255;
}
inline bool dirty_lens(const uint32_t* px, int32_t W, int32_t H) { return dark_channel_p25(px, W, H) > 50; }

// Mistura de exposicoes (HDR): pesos pela boa exposicao, ignorando saturados.
inline void merge_hdr(const Frame* f, const float* exposure, int n, Frame& out) {
    if (!out.alloc(f[0].w, f[0].h)) return;
    for (size_t i = 0, c = static_cast<size_t>(out.w) * static_cast<size_t>(out.h) * 3; i < c; ++i) {
        float num = 0, den = 0;
        for (int k = 0; k < n; ++k) {
            float v = f[k].p[i];
            float q = (v - 0.5f) * 2.0f, b = 1.0f - q * q;            // sino: 1 no meio, 0 nos extremos
            float w = v >= 0.98f ? 0.0f : b * b + 1e-4f;
            num += w * v / exposure[k];
            den += w;
        }
        float rad = den > 0 ? num / den : f[n - 1].p[i] / exposure[n - 1];
        out.p[i] = rad * (1 + rad / 16.0f) / (1 + rad);          // Reinhard estendido
    }
}

} // namespace camera

