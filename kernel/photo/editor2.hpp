#pragma once
// Editor de foto high-end — ajustes nao-destrutivos estilo Lightroom +
// Photoshop, sobre o motor Lume (kernel/photo/develop.hpp).
//
// O QUE E: a foto original nunca e alterada. A edicao e um conjunto de
// parametros (lume::Params + extras deste arquivo) e uma pilha de camadas de
// ajuste; cada render refaz a imagem a partir do original. Sobre o Lume,
// este arquivo acrescenta:
//   * curvas RGB por canal + curva mestra (Hermite monotona);
//   * HSL por 8 bandas de matiz (matiz/saturacao/luminosidade por cor);
//   * claridade (contraste de media frequencia na luminancia) e dehaze
//     (prior de canal escuro, He et al. 2009, aproximacao de escala unica);
//   * mascaras com matematica real: gradiente linear, radial (elipse) e
//     pincel (rasterizacao de traco com queda suave);
//   * camadas de ajuste com mascara, opacidade e modos de mesclagem;
//   * historico/desfazer por instantaneos de texto e predefinicoes.
// LIMITES HONESTOS:
//   * A mesclagem de camadas acontece no espaco sRGB 8 bits (display), nao
//     em linear 16 bits como no Photoshop: em ajustes extremos pode haver
//     banding leve. Os ajustes tonais do Lume continuam em linear.
//   * Os extras (curvas RGB, HSL, claridade, dehaze) sao aplicados sobre o
//     render 8 bits do Lume; o ideal seria aplica-los em float antes da
//     quantizacao — pendente, ver INTEGRACAO.md.
//   * O historico nao guarda tracos de pincel (raster): desfazer nao
//     desfaz um traco de pincel, so os parametros. Pendente.
//   * Sem deteccao de assunto por IA: a mascara "assunto" do Lume continua
//     sendo a estimativa heuristica (nitidez + pele + posicao) do develop.hpp.
#include "../../include/types.hpp"
#include "../kmath.hpp"
#include "../image.hpp"
#include "develop.hpp"

namespace photoed {

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothf(float a, float b, float x) { float t = clampf((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
inline float lum3(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

// ------------------------------------------------------------------- curvas
// Curva de pontos monotona (Hermite de Fritsch-Carlson, mesma matematica do
// lume::curve_eval, aqui independente por canal). Garante saida crescente.
struct Curve {
    static constexpr int MAX_PTS = 8;
    int32_t n = 2;
    float   x[MAX_PTS] = {0, 1, 0, 0, 0, 0, 0, 0};
    float   y[MAX_PTS] = {0, 1, 0, 0, 0, 0, 0, 0};
    bool identity() const { return n == 2 && x[0] == 0 && y[0] == 0 && x[1] == 1 && y[1] == 1; }
    float eval(float v) const {
        if (n < 2) return v;
        if (v <= x[0]) return y[0];
        if (v >= x[n - 1]) return y[n - 1];
        float d[MAX_PTS], m[MAX_PTS];
        for (int i = 0; i + 1 < n; ++i) { float dx = x[i + 1] - x[i]; d[i] = dx > 1e-6f ? (y[i + 1] - y[i]) / dx : 0; }
        m[0] = d[0]; m[n - 1] = d[n - 2];
        for (int i = 1; i + 1 < n; ++i) m[i] = (d[i - 1] * d[i] <= 0) ? 0 : (d[i - 1] + d[i]) * 0.5f;
        for (int i = 0; i + 1 < n; ++i) {
            if (d[i] == 0) { m[i] = 0; m[i + 1] = 0; continue; }
            float a = m[i] / d[i], b = m[i + 1] / d[i], s = a * a + b * b;
            if (s > 9) { float t = 3.0f / static_cast<float>(kmath::sqrt(static_cast<double>(s))); m[i] = t * a * d[i]; m[i + 1] = t * b * d[i]; }
        }
        int k = 0;
        while (k + 2 < n && v > x[k + 1]) ++k;
        float h = x[k + 1] - x[k];
        if (h <= 1e-6f) return y[k];
        float t = (v - x[k]) / h, t2 = t * t, t3 = t2 * t;
        return (2 * t3 - 3 * t2 + 1) * y[k] + (t3 - 2 * t2 + t) * h * m[k] + (-2 * t3 + 3 * t2) * y[k + 1] + (t3 - t2) * h * m[k + 1];
    }
    int insert(float px, float py) {
        if (n >= MAX_PTS || px <= 0.01f || px >= 0.99f) return -1;
        int i = 0;
        while (i < n && x[i] < px) ++i;
        if ((i > 0 && px - x[i - 1] < 0.02f) || (i < n && x[i] - px < 0.02f)) return -1;
        for (int k = n; k > i; --k) { x[k] = x[k - 1]; y[k] = y[k - 1]; }
        x[i] = px; y[i] = clampf(py, 0, 1);
        ++n;
        return i;
    }
    void move(int i, float px, float py) {
        if (i < 0 || i >= n) return;
        if (i == 0) px = 0;
        else if (i == n - 1) px = 1;
        else px = clampf(px, x[i - 1] + 0.02f, x[i + 1] - 0.02f);
        x[i] = px; y[i] = clampf(py, 0, 1);
    }
    void remove(int i) {
        if (i <= 0 || i >= n - 1) return;
        for (int k = i; k + 1 < n; ++k) { x[k] = x[k + 1]; y[k] = y[k + 1]; }
        --n;
    }
};

// Curvas RGB: a mestra age sobre os tres canais, depois cada canal tem a
// sua. Avaliadas em espaco de exibicao (sRGB codificado), como no Lightroom.
struct CurvesRGB {
    Curve master, r, g, b;
    bool identity() const { return master.identity() && r.identity() && g.identity() && b.identity(); }
    void apply(lume::FImage& im) const {
        if (identity() || !im.p) return;
        const Curve* ch[3] = {&r, &g, &b};
        for (size_t i = 0, n = im.count(); i < n; ++i) {
            float* c = im.p + i * 3;
            for (int k = 0; k < 3; ++k) {
                float v = lume::srgb_enc(clampf(c[k], 0, 1));
                v = master.eval(v);
                v = ch[k]->eval(v);
                c[k] = lume::srgb_dec(clampf(v, 0, 1));
            }
        }
    }
};

// ---------------------------------------------------------------------- HSL
inline void rgb_to_hsv(const float rgb[3], float hsv[3]) {
    float mx = rgb[0] > rgb[1] ? (rgb[0] > rgb[2] ? rgb[0] : rgb[2]) : (rgb[1] > rgb[2] ? rgb[1] : rgb[2]);
    float mn = rgb[0] < rgb[1] ? (rgb[0] < rgb[2] ? rgb[0] : rgb[2]) : (rgb[1] < rgb[2] ? rgb[1] : rgb[2]);
    float d = mx - mn;
    hsv[2] = mx;
    hsv[1] = mx > 1e-6f ? d / mx : 0;
    if (d <= 1e-6f) { hsv[0] = 0; return; }
    if (mx == rgb[0]) hsv[0] = 60.0f * (rgb[1] - rgb[2]) / d;
    else if (mx == rgb[1]) hsv[0] = 60.0f * ((rgb[2] - rgb[0]) / d + 2.0f);
    else hsv[0] = 60.0f * ((rgb[0] - rgb[1]) / d + 4.0f);
    if (hsv[0] < 0) hsv[0] += 360.0f;
}
inline void hsv_to_rgb(const float hsv[3], float rgb[3]) {
    float h = hsv[0], s = clampf(hsv[1], 0, 1), v = clampf(hsv[2], 0, 1);
    if (s <= 0) { rgb[0] = rgb[1] = rgb[2] = v; return; }
    float hh = h / 60.0f;
    int hi = static_cast<int>(hh) % 6;
    float f = hh - static_cast<float>(static_cast<int>(hh));
    float p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    switch (hi) {
        case 0: rgb[0] = v; rgb[1] = t; rgb[2] = p; break;
        case 1: rgb[0] = q; rgb[1] = v; rgb[2] = p; break;
        case 2: rgb[0] = p; rgb[1] = v; rgb[2] = t; break;
        case 3: rgb[0] = p; rgb[1] = q; rgb[2] = v; break;
        case 4: rgb[0] = t; rgb[1] = p; rgb[2] = v; break;
        default: rgb[0] = v; rgb[1] = p; rgb[2] = q; break;
    }
}

// 8 bandas de matiz (0=R, 1=laranja, 2=amarelo, 3=verde, 4=ciano, 5=azul,
// 6=violeta, 7=magenta), cada uma com desvio de matiz em graus (-180..180),
// saturacao e luminosidade em -100..100. Entre bandas vizinhas ha
// interpolacao linear, sem salto.
struct HslBand { float hue = 0, sat = 0, lum = 0; };
struct Hsl {
    HslBand band[8];
    bool identity() const {
        for (const auto& b : band) if (b.hue != 0 || b.sat != 0 || b.lum != 0) return false;
        return true;
    }
    void apply(lume::FImage& im) const {
        if (identity() || !im.p) return;
        for (size_t i = 0, n = im.count(); i < n; ++i) {
            float* c = im.p + i * 3;
            float srgb[3] = {lume::srgb_enc(clampf(c[0], 0, 1)), lume::srgb_enc(clampf(c[1], 0, 1)), lume::srgb_enc(clampf(c[2], 0, 1))};
            float hsv[3];
            rgb_to_hsv(srgb, hsv);
            if (hsv[1] <= 1e-4f) continue;   // cinza: sem matiz para ajustar
            float f = hsv[0] / 45.0f;        // 0..8
            int i0 = static_cast<int>(f) % 8, i1 = (i0 + 1) % 8;
            float t = f - static_cast<float>(static_cast<int>(f));
            float dh = lerpf(band[i0].hue, band[i1].hue, t);
            float ds = lerpf(band[i0].sat, band[i1].sat, t);
            float dl = lerpf(band[i0].lum, band[i1].lum, t);
            hsv[0] += dh;
            if (hsv[0] < 0) hsv[0] += 360.0f;
            if (hsv[0] >= 360.0f) hsv[0] -= 360.0f;
            hsv[1] = clampf(hsv[1] * (1.0f + ds / 100.0f), 0, 1);
            hsv[2] = clampf(hsv[2] * (1.0f + dl / 100.0f), 0, 1);
            float out[3];
            hsv_to_rgb(hsv, out);
            for (int k = 0; k < 3; ++k) c[k] = lume::srgb_dec(clampf(out[k], 0, 1));
        }
    }
};

// ------------------------------------------------------------------ claridade
// Contraste de media frequencia: detalhe = luminancia - borrao(luminancia),
// somado de volta so na luminancia (os canais ganham o mesmo delta, logo a
// cor nao muda). amount -100..100; positivo = mais "mordida", negativo =
// pele/ceu mais lisos. Raio do borrao ~ 1/128 da menor dimensao.
inline void apply_clarity(lume::FImage& im, float amount) {
    if (!im.p || amount == 0) return;
    int32_t w = im.w, h = im.h;
    int32_t r = kstd::max_i32(1, kstd::min_i32(w, h) / 128);
    float* plane = static_cast<float*>(kmalloc(sizeof(float) * im.count()));
    float* tmp = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(kstd::max_i32(w, h))));
    if (!plane || !tmp) { if (plane) kfree(plane); if (tmp) kfree(tmp); return; }
    for (size_t i = 0, n = im.count(); i < n; ++i) plane[i] = lum3(im.p + i * 3);
    lume::box_blur_plane(plane, w, h, r, tmp);
    float strength = clampf(amount, -100, 100) / 100.0f * 0.6f;
    for (size_t i = 0, n = im.count(); i < n; ++i) {
        float d = (lum3(im.p + i * 3) - plane[i]) * strength;
        float* c = im.p + i * 3;
        for (int k = 0; k < 3; ++k) c[k] = clampf(c[k] + d, 0, 1);
    }
    kfree(plane); kfree(tmp);
}

// --------------------------------------------------------------------- dehaze
// Prior de canal escuro (He, Sun & Tang 2009), aproximacao de escala unica:
//   D(x)  = min(R, G, B) por pixel (o "canal escuro");
//   A     = luz atmosferica: media por canal dos pixels com luminancia no
//           0,1% mais claro (aproxima o "top 0.1% brightest dark-channel");
//   t(x)  = 1 - w * min_c(I_c(x) / A_c), com w = 0,95 * amount/100,
//           suavizado por borrao de caixa (no lugar do guided filter do
//           artigo original) e preso a [0,1; 1];
//   J(x)  = (I(x) - A) / t(x) + A.
// amount 0..100. Funciona para nevoa/neblina uniforme; nao separa nevoa de
// ceu claro nem recupera detalhe onde a nevoa ja saturou o sensor.
inline void apply_dehaze(lume::FImage& im, float amount) {
    if (!im.p || amount <= 0) return;
    amount = clampf(amount, 0, 100);
    int32_t w = im.w, h = im.h;
    size_t n = im.count();
    uint32_t hist[256] = {};
    for (size_t i = 0; i < n; ++i) {
        const float* c = im.p + i * 3;
        uint32_t l = static_cast<uint32_t>(clampf(lume::srgb_enc(lum3(c)), 0, 1) * 255.0f + 0.5f);
        hist[l]++;
    }
    size_t target = n / 1000 + 1;   // 0,1%
    size_t acc = 0;
    int32_t thr = 255;
    for (int32_t l = 255; l >= 0; --l) { acc += hist[static_cast<size_t>(l)]; if (acc >= target) { thr = l; break; } }
    double sum[3] = {0, 0, 0};
    size_t cnt = 0;
    for (size_t i = 0; i < n; ++i) {
        const float* c = im.p + i * 3;
        uint32_t l = static_cast<uint32_t>(clampf(lume::srgb_enc(lum3(c)), 0, 1) * 255.0f + 0.5f);
        if (static_cast<int32_t>(l) < thr) continue;
        for (int k = 0; k < 3; ++k) sum[k] += c[k];
        ++cnt;
    }
    if (!cnt) return;
    float A[3] = {static_cast<float>(sum[0] / cnt), static_cast<float>(sum[1] / cnt), static_cast<float>(sum[2] / cnt)};
    for (int k = 0; k < 3; ++k) if (A[k] < 0.05f) A[k] = 0.05f;
    float omega = 0.95f * amount / 100.0f;
    float* tmap = static_cast<float*>(kmalloc(sizeof(float) * n));
    float* tmp = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(kstd::max_i32(w, h))));
    if (!tmap || !tmp) { if (tmap) kfree(tmap); if (tmp) kfree(tmp); return; }
    for (size_t i = 0; i < n; ++i) {
        const float* c = im.p + i * 3;
        float m = c[0] / A[0];
        if (c[1] / A[1] < m) m = c[1] / A[1];
        if (c[2] / A[2] < m) m = c[2] / A[2];
        tmap[i] = 1.0f - omega * m;
    }
    int32_t r = kstd::max_i32(1, kstd::min_i32(w, h) / 100);
    lume::box_blur_plane(tmap, w, h, r, tmp);
    for (size_t i = 0; i < n; ++i) {
        float t = clampf(tmap[i], 0.1f, 1.0f);
        float* c = im.p + i * 3;
        for (int k = 0; k < 3; ++k) c[k] = clampf((c[k] - A[k]) / t + A[k], 0, 1);
    }
    kfree(tmap); kfree(tmp);
}

// ------------------------------------------------------------------ vibrancia
// Saturacao que protege o que ja e saturado e os tons de pele (matiz
// 10..50 graus, saturacao 0,15..0,85): o ganho cai onde a cor ja e forte.
// amount -100..100. (O Lume ja tem vibrance; esta versao opera sobre a
// imagem float dos extras, com a mesma ideia e protecao de pele explicita.)
inline void apply_vibrance(lume::FImage& im, float amount) {
    if (!im.p || amount == 0) return;
    amount = clampf(amount, -100, 100) / 100.0f;
    for (size_t i = 0, n = im.count(); i < n; ++i) {
        float* c = im.p + i * 3;
        float srgb[3] = {lume::srgb_enc(clampf(c[0], 0, 1)), lume::srgb_enc(clampf(c[1], 0, 1)), lume::srgb_enc(clampf(c[2], 0, 1))};
        float hsv[3];
        rgb_to_hsv(srgb, hsv);
        float skin = smoothf(5, 20, hsv[0]) * (1.0f - smoothf(40, 55, hsv[0])) * smoothf(0.15f, 0.3f, hsv[1]) * (1.0f - smoothf(0.6f, 0.85f, hsv[1]));
        float gain = 1.0f + amount * (1.0f - hsv[1]) * (1.0f - 0.6f * skin);
        float L = 0.2126f * srgb[0] + 0.7152f * srgb[1] + 0.0722f * srgb[2];
        for (int k = 0; k < 3; ++k) {
            float v = L + (srgb[k] - L) * gain;
            c[k] = lume::srgb_dec(clampf(v, 0, 1));
        }
    }
}

// ------------------------------------------------------------- mascara pincel
// Grade float no tamanho da imagem (0 = fora, 1 = dentro), preenchida por
// tracos: cada segmento e amostrado em passos de meio raio e cada ponto
// carimba um disco com queda suave (smoothstep). Memoria: 4 bytes/pixel.
class BrushMask {
public:
    int32_t w = 0, h = 0;
    float*  m = nullptr;
    bool alloc(int32_t W, int32_t H) {
        if (m && w == W && h == H) return true;
        release();
        if (W <= 0 || H <= 0) return false;
        m = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(W) * static_cast<size_t>(H)));
        if (!m) return false;
        w = W; h = H;
        clear();
        return true;
    }
    void release() { if (m) kfree(m); m = nullptr; w = h = 0; }
    void clear() { if (m) for (size_t i = 0, n = static_cast<size_t>(w) * static_cast<size_t>(h); i < n; ++i) m[i] = 0; }
    bool empty() const {
        if (!m) return true;
        for (size_t i = 0, n = static_cast<size_t>(w) * static_cast<size_t>(h); i < n; ++i) if (m[i] > 0.001f) return false;
        return true;
    }
    // Traco de (x0, y0) a (x1, y1) em pixels, raio em pixels, fluxo 0..1.
    void stroke(float x0, float y0, float x1, float y1, float radius, float flow) {
        if (!m || radius <= 0) return;
        flow = clampf(flow, 0, 1);
        float dx = x1 - x0, dy = y1 - y0;
        float dist = static_cast<float>(kmath::sqrt(static_cast<double>(dx * dx + dy * dy)));
        int steps = static_cast<int>(dist / (radius * 0.5f)) + 1;
        if (steps > 512) steps = 512;
        for (int s = 0; s <= steps; ++s) {
            float t = steps ? static_cast<float>(s) / static_cast<float>(steps) : 0;
            stamp(x0 + dx * t, y0 + dy * t, radius, flow);
        }
    }
    void stamp(float cx, float cy, float radius, float flow) {
        if (!m || radius <= 0) return;
        int32_t x0 = static_cast<int32_t>(kmath::floor(static_cast<double>(cx - radius)));
        int32_t x1 = static_cast<int32_t>(kmath::floor(static_cast<double>(cx + radius))) + 1;
        int32_t y0 = static_cast<int32_t>(kmath::floor(static_cast<double>(cy - radius)));
        int32_t y1 = static_cast<int32_t>(kmath::floor(static_cast<double>(cy + radius))) + 1;
        for (int32_t y = y0; y <= y1; ++y) {
            if (y < 0 || y >= h) continue;
            for (int32_t x = x0; x <= x1; ++x) {
                if (x < 0 || x >= w) continue;
                float d = static_cast<float>(kmath::sqrt(static_cast<double>((x - cx) * (x - cx) + (y - cy) * (y - cy)))) / radius;
                if (d >= 1) continue;
                float f = 1.0f - d;
                f = f * f * (3 - 2 * f);
                float& v = m[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
                v = clampf(v + flow * f, 0, 1);
            }
        }
    }
    // Peso bilinear em coordenadas normalizadas (0..1).
    float weight(float u, float v) const {
        if (!m) return 0;
        float x = clampf(u, 0, 1) * static_cast<float>(w - 1);
        float y = clampf(v, 0, 1) * static_cast<float>(h - 1);
        int32_t x0 = static_cast<int32_t>(x), y0 = static_cast<int32_t>(y);
        int32_t x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
        float tx = x - static_cast<float>(x0), ty = y - static_cast<float>(y0);
        float a = m[static_cast<size_t>(y0) * static_cast<size_t>(w) + static_cast<size_t>(x0)];
        float b = m[static_cast<size_t>(y0) * static_cast<size_t>(w) + static_cast<size_t>(x1)];
        float c = m[static_cast<size_t>(y1) * static_cast<size_t>(w) + static_cast<size_t>(x0)];
        float d = m[static_cast<size_t>(y1) * static_cast<size_t>(w) + static_cast<size_t>(x1)];
        return lerpf(lerpf(a, b, tx), lerpf(c, d, tx), ty);
    }
};

// ------------------------------------------------------------------- mascaras
enum class MaskKind : uint8_t { NONE = 0, RADIAL = 1, LINEAR = 2, BRUSH = 3 };
struct LayerMask {
    MaskKind kind = MaskKind::NONE;
    bool     invert = false;
    float    feather = 50;      // 0..100
    float    x0 = 0.5f, y0 = 0.5f;   // radial: centro | linear: efeito total
    float    x1 = 0.75f, y1 = 0.75f; // radial: borda   | linear: efeito zero
    BrushMask brush;                // BRUSH: grade pintada
    // Peso em (u, v) normalizados. img_w/img_h corrigem o aspecto da elipse.
    float weight(float u, float v, int32_t img_w, int32_t img_h) const {
        float wgt = 1;
        if (kind == MaskKind::NONE) wgt = 1;
        else if (kind == MaskKind::BRUSH) wgt = brush.weight(u, v);
        else if (kind == MaskKind::RADIAL) {
            float W = img_w > 0 ? static_cast<float>(img_w) : 1, H = img_h > 0 ? static_cast<float>(img_h) : 1;
            float rx = (x1 - x0) * W, ry = (y1 - y0) * H;
            if (rx < 0) rx = -rx;
            if (ry < 0) ry = -ry;
            if (rx < 1) rx = 1;
            if (ry < 1) ry = 1;
            float dx = (u - x0) * W / rx, dy = (v - y0) * H / ry;
            float d = static_cast<float>(kmath::sqrt(static_cast<double>(dx * dx + dy * dy)));
            float f = clampf(feather, 0, 100) / 100.0f;
            wgt = d <= 1.0f - f ? 1.0f : 1.0f - smoothf(1.0f - f - 1e-4f, 1.0f, d);
        } else {  // LINEAR: projecao sobre o segmento; peso 1 no inicio, 0 no fim
            float ax = (x1 - x0) * img_w, ay = (y1 - y0) * img_h;
            float l2 = ax * ax + ay * ay;
            if (l2 < 1) return 0;
            float t = ((u - x0) * img_w * ax + (v - y0) * img_h * ay) / l2;
            float f = clampf(feather, 0, 100) / 100.0f;
            if (f < 0.05f) f = 0.05f;
            wgt = 1.0f - smoothf(0.0f, f, t);
        }
        return invert ? 1.0f - wgt : wgt;
    }
};

// ------------------------------------------------------------------- mesclagem
enum class Blend : uint8_t { NORMAL = 0, MULTIPLY, SCREEN, OVERLAY, SOFT_LIGHT, LIGHTEN, DARKEN };
inline const char* blend_name(Blend b) {
    switch (b) {
        case Blend::MULTIPLY: return "Multiplicar";
        case Blend::SCREEN: return "Tela";
        case Blend::OVERLAY: return "Sobrepor";
        case Blend::SOFT_LIGHT: return "Luz suave";
        case Blend::LIGHTEN: return "Clarear";
        case Blend::DARKEN: return "Escurecer";
        default: return "Normal";
    }
}
// Mescla um pixel ja ajustado (adj) sobre a base, em sRGB 0..1, com
// intensidade a (0..1). As formulas sao as classicas do Photoshop, aplicadas
// por canal; NORMAL apenas interpola.
inline void blend_pixel(const float base[3], const float adj[3], Blend mode, float a, float out[3]) {
    for (int k = 0; k < 3; ++k) {
        float b = base[k], s = adj[k], m = s;
        switch (mode) {
            case Blend::MULTIPLY: m = b * s; break;
            case Blend::SCREEN: m = 1 - (1 - b) * (1 - s); break;
            case Blend::OVERLAY: m = b < 0.5f ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s); break;
            case Blend::SOFT_LIGHT: m = s < 0.5f ? b - (1 - 2 * s) * b * (1 - b) : b + (2 * s - 1) * (static_cast<float>(kmath::sqrt(static_cast<double>(b))) - b); break;
            case Blend::LIGHTEN: m = b > s ? b : s; break;
            case Blend::DARKEN: m = b < s ? b : s; break;
            default: break;
        }
        out[k] = clampf(lerpf(b, m, a), 0, 1);
    }
}

// -------------------------------------------------------------------- camadas
constexpr int MAX_LAYERS = 8;
struct Layer {
    char       name[32] = "Camada";
    lume::Params adj;                 // ajustes desta camada (mesmo modelo do Lume)
    LayerMask  mask;
    float      opacity = 100;        // 0..100
    Blend      blend = Blend::NORMAL;
    bool       on = true;
};

// ------------------------------------------------------------------- historico
// Pilha de desfazer/refazer por instantaneos de texto (o mesmo formato de
// Editor::serialize). Capacidade 32 de cada lado; o mais antigo cai quando
// cheia. Os tracos de pincel NAO entram no instantaneo (ver cabecalho).
class History {
public:
    static constexpr int MAX = 32;
    void clear() {
        for (int i = 0; i < npast_; ++i) { kfree(past_[i]); past_[i] = nullptr; }
        for (int i = 0; i < nfuture_; ++i) { kfree(future_[i]); future_[i] = nullptr; }
        if (held_) { kfree(held_); held_ = nullptr; }
        npast_ = nfuture_ = 0;
    }
    void push(const char* text, size_t len) {
        if (!text || !len) return;
        char* copy = static_cast<char*>(kmalloc(len + 1));
        if (!copy) return;
        for (size_t i = 0; i < len; ++i) copy[i] = text[i];
        copy[len] = 0;
        if (npast_ == MAX) { kfree(past_[0]); for (int i = 1; i < MAX; ++i) past_[i - 1] = past_[i]; --npast_; }
        past_[npast_++] = copy;
        for (int i = 0; i < nfuture_; ++i) { kfree(future_[i]); future_[i] = nullptr; }
        nfuture_ = 0;
    }
    // Retorna o instantaneo para restaurar, ou nullptr quando nao ha.
    // O ponteiro devolvido pertence ao History e continua valido ate o
    // proximo undo/redo/clear: o chamador deve usa-lo de imediato.
    const char* undo(const char* current, size_t current_len) {
        if (npast_ == 0) return nullptr;
        push_future(current, current_len);
        if (held_) kfree(held_);
        held_ = past_[--npast_];
        past_[npast_] = nullptr;
        return held_;
    }
    const char* redo(const char* current, size_t current_len) {
        if (nfuture_ == 0) return nullptr;
        push_past_raw(current, current_len);
        if (held_) kfree(held_);
        held_ = future_[--nfuture_];
        future_[nfuture_] = nullptr;
        return held_;
    }
    int undo_depth() const { return npast_; }
    int redo_depth() const { return nfuture_; }
    ~History() { clear(); }
private:
    char* past_[MAX] = {};
    char* future_[MAX] = {};
    char* held_ = nullptr;   // ultimo instantaneo devolvido por undo/redo
    int   npast_ = 0, nfuture_ = 0;
    void push_future(const char* text, size_t len) {
        if (!text || !len) return;
        char* copy = static_cast<char*>(kmalloc(len + 1));
        if (!copy) return;
        for (size_t i = 0; i < len; ++i) copy[i] = text[i];
        copy[len] = 0;
        if (nfuture_ == MAX) { kfree(future_[0]); for (int i = 1; i < MAX; ++i) future_[i - 1] = future_[i]; --nfuture_; }
        future_[nfuture_++] = copy;
    }
    void push_past_raw(const char* text, size_t len) {
        if (!text || !len) return;
        char* copy = static_cast<char*>(kmalloc(len + 1));
        if (!copy) return;
        for (size_t i = 0; i < len; ++i) copy[i] = text[i];
        copy[len] = 0;
        if (npast_ == MAX) { kfree(past_[0]); for (int i = 1; i < MAX; ++i) past_[i - 1] = past_[i]; --npast_; }
        past_[npast_++] = copy;
    }
};

// --------------------------------------------------------------------- editor
class Editor {
public:
    void release() {
        base_eng_.release(); layer_eng_.release(); work_.release();
        if (tmp_) kfree(tmp_);
        tmp_ = nullptr; tmp_n_ = 0;
        hist_.clear();
    }
    int32_t width() const { return base_eng_.width(); }
    int32_t height() const { return base_eng_.height(); }
    const lume::Params& base() const { return base_; }
    lume::Params& base() { return base_; }
    const CurvesRGB& curves() const { return curves_; }
    CurvesRGB& curves() { return curves_; }
    const Hsl& hsl() const { return hsl_; }
    Hsl& hsl() { return hsl_; }
    float clarity() const { return clarity_; }
    float dehaze() const { return dehaze_; }
    void set_clarity(float v) { clarity_ = clampf(v, -100, 100); }
    void set_dehaze(float v) { dehaze_ = clampf(v, 0, 100); }
    int layer_count() const { return n_layers_; }
    const Layer& layer(int i) const { return layers_[(i >= 0 && i < n_layers_) ? i : 0]; }
    Layer& layer(int i) { return layers_[(i >= 0 && i < n_layers_) ? i : 0]; }
    History& history() { return hist_; }

    bool set_source(const img::Image& src, int32_t W, int32_t H) {
        if (!base_eng_.set_source(src, W, H)) return false;
        if (!layer_eng_.set_source(src, W, H)) return false;
        if (!work_.alloc(W, H)) return false;
        if (!tmp_alloc(static_cast<size_t>(W) * static_cast<size_t>(H))) return false;
        return true;
    }

    // Render completo: base (Lume) -> extras -> camadas. Devolve false se
    // nao ha fonte. `hist` recebe o histograma do resultado, se pedido.
    bool render(uint32_t* out, lume::Histogram* hist = nullptr) {
        if (!out || base_eng_.width() <= 0) return false;
        if (!base_eng_.render(base_, out, nullptr)) return false;
        apply_extras(out);
        for (int li = 0; li < n_layers_; ++li) {
            const Layer& L = layers_[li];
            if (!L.on || L.opacity <= 0) continue;
            if (!layer_eng_.render(L.adj, tmp_, nullptr)) continue;
            float op = clampf(L.opacity, 0, 100) / 100.0f;
            int32_t W = base_eng_.width(), H = base_eng_.height();
            for (int32_t y = 0; y < H; ++y) {
                for (int32_t x = 0; x < W; ++x) {
                    size_t i = static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x);
                    float m = L.mask.weight((static_cast<float>(x) + 0.5f) / static_cast<float>(W),
                                            (static_cast<float>(y) + 0.5f) / static_cast<float>(H), W, H);
                    float a = op * m;
                    if (a <= 0) continue;
                    uint32_t bp = out[i], ap = tmp_[i];
                    float base[3] = {static_cast<float>((bp >> 16) & 255) / 255.0f, static_cast<float>((bp >> 8) & 255) / 255.0f, static_cast<float>(bp & 255) / 255.0f};
                    float adj[3] = {static_cast<float>((ap >> 16) & 255) / 255.0f, static_cast<float>((ap >> 8) & 255) / 255.0f, static_cast<float>(ap & 255) / 255.0f};
                    float o[3];
                    blend_pixel(base, adj, L.blend, a, o);
                    out[i] = 0xFF000000u | (static_cast<uint32_t>(o[0] * 255.0f + 0.5f) << 16) |
                             (static_cast<uint32_t>(o[1] * 255.0f + 0.5f) << 8) | static_cast<uint32_t>(o[2] * 255.0f + 0.5f);
                }
            }
        }
        if (hist) {
            for (int c = 0; c < 256; ++c) hist->r[c] = hist->g[c] = hist->b[c] = hist->l[c] = 0;
            hist->peak = 0;
            size_t n = base_eng_.base().count();
            for (size_t i = 0; i < n; ++i) {
                uint32_t px = out[i];
                uint32_t r = (px >> 16) & 255, g = (px >> 8) & 255, b = px & 255;
                uint32_t l = (r * 54 + g * 183 + b * 19) >> 8;
                hist->r[r]++; hist->g[g]++; hist->b[b]++; hist->l[l]++;
            }
            for (int c = 0; c < 256; ++c) {
                if (hist->r[c] > hist->peak) hist->peak = hist->r[c];
                if (hist->g[c] > hist->peak) hist->peak = hist->g[c];
                if (hist->b[c] > hist->peak) hist->peak = hist->b[c];
                if (hist->l[c] > hist->peak) hist->peak = hist->l[c];
            }
        }
        return true;
    }

    void render_before(uint32_t* out) const { base_eng_.render_before(out); }

    // ---- camadas
    int add_layer(const char* name) {
        if (n_layers_ >= MAX_LAYERS) return -1;
        Layer& L = layers_[n_layers_];
        L = Layer{};
        if (name) kstd::strcpy_safe(L.name, name, sizeof(L.name));
        return n_layers_++;
    }
    bool remove_layer(int i) {
        if (i < 0 || i >= n_layers_) return false;
        layers_[i].mask.brush.release();
        for (int k = i; k + 1 < n_layers_; ++k) layers_[k] = layers_[k + 1];
        --n_layers_;
        return true;
    }
    bool move_layer(int i, int dir) {
        int j = i + dir;
        if (i < 0 || i >= n_layers_ || j < 0 || j >= n_layers_) return false;
        Layer t = layers_[i]; layers_[i] = layers_[j]; layers_[j] = t;
        return true;
    }

    // ---- historico
    void push_history() {
        kbuf s;
        serialize(s);
        hist_.push(s.data, s.size);
        s.release();
    }
    bool undo() {
        kbuf cur;
        serialize(cur);
        const char* snap = hist_.undo(cur.data, cur.size);
        cur.release();
        if (!snap) return false;
        return parse(snap, kstd::strlen(snap));
    }
    bool redo() {
        kbuf cur;
        serialize(cur);
        const char* snap = hist_.redo(cur.data, cur.size);
        cur.release();
        if (!snap) return false;
        return parse(snap, kstd::strlen(snap));
    }

    // ---- serializacao (texto; o app salva como ".fotoedit")
    void serialize(kbuf& out) const {
        out.clear();
        out.append("photoed 1\n");
        out.append("base\n");
        kbuf tmp;
        lume::serialize(base_, tmp, false);
        out.append(tmp.data, tmp.size);
        tmp.release();
        char v[32];
        auto num = [&](float f) { lume::fmt_float(v, sizeof(v), f); out.append(v); };
        out.append("extras ");
        num(clarity_); out.push(' '); num(dehaze_); out.push('\n');
        out.append("curva-mestra");
        for (int i = 0; i < curves_.master.n; ++i) { out.push(' '); num(curves_.master.x[i]); out.push(':'); num(curves_.master.y[i]); }
        out.push('\n');
        const Curve* ch[3] = {&curves_.r, &curves_.g, &curves_.b};
        const char* cn[3] = {"curva-r", "curva-g", "curva-b"};
        for (int k = 0; k < 3; ++k) {
            out.append(cn[k]);
            for (int i = 0; i < ch[k]->n; ++i) { out.push(' '); num(ch[k]->x[i]); out.push(':'); num(ch[k]->y[i]); }
            out.push('\n');
        }
        out.append("hsl");
        for (int b = 0; b < 8; ++b) { out.push(' '); num(hsl_.band[b].hue); out.push(':'); num(hsl_.band[b].sat); out.push(':'); num(hsl_.band[b].lum); }
        out.push('\n');
        for (int li = 0; li < n_layers_; ++li) {
            const Layer& L = layers_[li];
            out.append("camada ");
            out.append(L.name);
            out.push(' ');
            num(L.opacity); out.push(' ');
            out.append_i64(static_cast<int64_t>(L.blend)); out.push(' ');
            out.append_i64(L.on ? 1 : 0); out.push(' ');
            out.append_i64(static_cast<int64_t>(L.mask.kind)); out.push(' ');
            out.append_i64(L.mask.invert ? 1 : 0); out.push(' ');
            num(L.mask.feather); out.push(' '); num(L.mask.x0); out.push(' '); num(L.mask.y0); out.push(' '); num(L.mask.x1); out.push(' '); num(L.mask.y1);
            out.push('\n');
            lume::serialize(L.adj, tmp, false);
            out.append(tmp.data, tmp.size);
            tmp.release();
        }
        out.append("fim\n");
    }
    bool parse(const char* text, size_t len) {
        if (!text || len < 9 || !kstd::starts_with(text, "photoed ")) return false;
        // Separa os blocos "lume" (base e cada camada) e interpreta o resto.
        Editor tmp_state;
        tmp_state.base_ = lume::Params{};
        bool have_base = false, have_extras = false;
        kbuf block;
        int section = 0;   // 0 = fora, 1 = base, 2 = camada
        int cur_layer = -1;
        size_t i = 0;
        char line[1024];
        auto flush_block = [&]() {
            if (!block.size) return;
            if (section == 1) { have_base = lume::parse(block.data, block.size, tmp_state.base_, false); }
            else if (section == 2 && cur_layer >= 0 && cur_layer < MAX_LAYERS) { lume::parse(block.data, block.size, tmp_state.layers_[cur_layer].adj, false); }
            block.clear();
        };
        while (i < len) {
            size_t k = 0;
            while (i < len && text[i] != '\n') { if (k + 1 < sizeof(line)) line[k++] = text[i]; ++i; }
            ++i;
            line[k] = 0;
            if (k && line[k - 1] == '\r') line[--k] = 0;
            if (kstd::streq(line, "base")) { flush_block(); section = 1; continue; }
            if (kstd::starts_with(line, "camada ")) {
                flush_block();
                section = 2;
                if (tmp_state.n_layers_ >= MAX_LAYERS) { section = 0; cur_layer = -1; continue; }
                cur_layer = tmp_state.n_layers_++;
                Layer& L = tmp_state.layers_[cur_layer];
                L = Layer{};
                const char* s = line + 7;
                char nm[32];
                size_t q = 0;
                while (*s && *s != ' ' && q + 1 < sizeof(nm)) nm[q++] = *s++;
                nm[q] = 0;
                kstd::strcpy_safe(L.name, nm, sizeof(L.name));
                float v;
                if (lume::parse_float(s, v)) L.opacity = clampf(v, 0, 100);
                if (lume::parse_float(s, v)) L.blend = (v >= 0 && v <= 6) ? static_cast<Blend>(static_cast<int>(v)) : Blend::NORMAL;
                if (lume::parse_float(s, v)) L.on = v != 0;
                if (lume::parse_float(s, v)) L.mask.kind = (v >= 0 && v <= 3) ? static_cast<MaskKind>(static_cast<int>(v)) : MaskKind::NONE;
                if (lume::parse_float(s, v)) L.mask.invert = v != 0;
                if (lume::parse_float(s, v)) L.mask.feather = clampf(v, 0, 100);
                if (lume::parse_float(s, v)) L.mask.x0 = clampf(v, -1, 2);
                if (lume::parse_float(s, v)) L.mask.y0 = clampf(v, -1, 2);
                if (lume::parse_float(s, v)) L.mask.x1 = clampf(v, -1, 2);
                if (lume::parse_float(s, v)) L.mask.y1 = clampf(v, -1, 2);
                continue;
            }
            if (kstd::streq(line, "fim")) { flush_block(); section = 0; break; }
            if (kstd::starts_with(line, "extras ")) {
                const char* s = line + 7;
                float v;
                if (lume::parse_float(s, v)) tmp_state.clarity_ = clampf(v, -100, 100);
                if (lume::parse_float(s, v)) tmp_state.dehaze_ = clampf(v, 0, 100);
                have_extras = true;
                continue;
            }
            if (kstd::starts_with(line, "curva-")) {
                const char* s = line;
                Curve* c = nullptr;
                if (kstd::starts_with(s, "curva-mestra")) { c = &tmp_state.curves_.master; s += 12; }
                else if (kstd::starts_with(s, "curva-r")) { c = &tmp_state.curves_.r; s += 7; }
                else if (kstd::starts_with(s, "curva-g")) { c = &tmp_state.curves_.g; s += 7; }
                else if (kstd::starts_with(s, "curva-b")) { c = &tmp_state.curves_.b; s += 7; }
                if (c) {
                    Curve nc;
                    nc.n = 0;
                    float last = -1;
                    bool ok = true;
                    while (*s && ok) {
                        float x, y;
                        if (!lume::parse_float(s, x)) break;
                        if (*s != ':') { ok = false; break; }
                        ++s;
                        if (!lume::parse_float(s, y)) { ok = false; break; }
                        if (nc.n >= Curve::MAX_PTS || x <= last || x < 0 || x > 1) { ok = false; break; }
                        nc.x[nc.n] = x; nc.y[nc.n] = clampf(y, 0, 1); ++nc.n;
                        last = x;
                    }
                    if (ok && nc.n >= 2 && nc.x[0] == 0 && nc.x[nc.n - 1] == 1) *c = nc;
                }
                continue;
            }
            if (kstd::starts_with(line, "hsl")) {
                const char* s = line + 3;
                bool ok = true;
                for (int b = 0; b < 8 && ok; ++b) {
                    float a, c2, d;
                    if (!lume::parse_float(s, a) || *s != ':' || (++s, !lume::parse_float(s, c2)) || *s != ':' || (++s, !lume::parse_float(s, d))) { ok = false; break; }
                    tmp_state.hsl_.band[b].hue = clampf(a, -180, 180);
                    tmp_state.hsl_.band[b].sat = clampf(c2, -100, 100);
                    tmp_state.hsl_.band[b].lum = clampf(d, -100, 100);
                }
                (void)ok;
                continue;
            }
            if (section == 1 || section == 2) { block.append(line, k); block.push('\n'); continue; }
        }
        flush_block();
        if (!have_base && !have_extras) return false;
        base_ = tmp_state.base_;
        clarity_ = tmp_state.clarity_;
        dehaze_ = tmp_state.dehaze_;
        curves_ = tmp_state.curves_;
        hsl_ = tmp_state.hsl_;
        // Camadas: troca o conjunto (pinceis antigos sao liberados; pinceis
        // nao sao serializados, ver cabecalho).
        for (int li = 0; li < n_layers_; ++li) layers_[li].mask.brush.release();
        n_layers_ = tmp_state.n_layers_;
        for (int li = 0; li < n_layers_; ++li) layers_[li] = tmp_state.layers_[li];
        return true;
    }

    // Tom automatico (heuristica, nao medicao): expoe para a mediana ficar
    // perto do cinza 18% linear e abre brancos/pretos pelos percentis 1/99.
    // Devolve false sem fonte. E um ponto de partida, nao uma verdade.
    bool suggest_auto_tone() {
        const lume::FImage& b = base_eng_.base();
        if (!b.p) return false;
        uint32_t hist[256] = {};
        for (size_t i = 0, n = b.count(); i < n; ++i) {
            uint32_t l = static_cast<uint32_t>(clampf(lum3(b.p + i * 3), 0, 1) * 255.0f + 0.5f);
            hist[l]++;
        }
        auto percentile = [&](float q) {
            size_t target = static_cast<size_t>(static_cast<double>(q) * static_cast<double>(b.count()));
            size_t acc = 0;
            for (int l = 0; l < 256; ++l) { acc += hist[static_cast<size_t>(l)]; if (acc >= target) return static_cast<float>(l) / 255.0f; }
            return 1.0f;
        };
        float p1 = percentile(0.01f), p50 = percentile(0.5f), p99 = percentile(0.99f);
        if (p50 > 1e-4f) base_.exposure = clampf(static_cast<float>(kmath::log(0.18 / static_cast<double>(p50)) / kmath::log(2.0)), -2, 2);
        base_.whites = clampf((0.85f - p99) * 200.0f, -100, 100);
        base_.blacks = clampf((0.02f - p1) * 300.0f, -100, 100);
        return true;
    }

private:
    lume::Engine base_eng_, layer_eng_;
    lume::FImage work_;
    uint32_t* tmp_ = nullptr;
    size_t tmp_n_ = 0;
    lume::Params base_;
    CurvesRGB curves_;
    Hsl hsl_;
    float clarity_ = 0, dehaze_ = 0;
    Layer layers_[MAX_LAYERS];
    int n_layers_ = 0;
    History hist_;

    bool tmp_alloc(size_t n) {
        if (tmp_ && tmp_n_ >= n) return true;
        if (tmp_) kfree(tmp_);
        tmp_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * n));
        tmp_n_ = tmp_ ? n : 0;
        return tmp_ != nullptr;
    }
    // Extras sobre o render 8 bits: converte para linear float, aplica
    // curvas/HSL/claridade/dehaze e volta. Ver limites no cabecalho.
    void apply_extras(uint32_t* out) {
        if (!out) return;
        bool need = !curves_.identity() || !hsl_.identity() || clarity_ != 0 || dehaze_ != 0;
        if (!need) return;
        int32_t W = base_eng_.width(), H = base_eng_.height();
        if (!work_.alloc(W, H)) return;
        for (size_t i = 0, n = work_.count(); i < n; ++i) {
            uint32_t px = out[i];
            float* c = work_.p + i * 3;
            c[0] = lume::srgb_dec(static_cast<float>((px >> 16) & 255) / 255.0f);
            c[1] = lume::srgb_dec(static_cast<float>((px >> 8) & 255) / 255.0f);
            c[2] = lume::srgb_dec(static_cast<float>(px & 255) / 255.0f);
        }
        curves_.apply(work_);
        hsl_.apply(work_);
        if (clarity_ != 0) apply_clarity(work_, clarity_);
        if (dehaze_ != 0) apply_dehaze(work_, dehaze_);
        for (size_t i = 0, n = work_.count(); i < n; ++i) {
            const float* c = work_.p + i * 3;
            out[i] = 0xFF000000u | (static_cast<uint32_t>(clampf(lume::srgb_enc(c[0]), 0, 1) * 255.0f + 0.5f) << 16) |
                     (static_cast<uint32_t>(clampf(lume::srgb_enc(c[1]), 0, 1) * 255.0f + 0.5f) << 8) |
                     static_cast<uint32_t>(clampf(lume::srgb_enc(c[2]), 0, 1) * 255.0f + 0.5f);
        }
    }
};

// --------------------------------------------------------------- predefinicoes
constexpr int BUILTIN_PRESETS = 6;
inline const char* builtin_preset_name(int i) {
    static constexpr const char* N[BUILTIN_PRESETS] = {"Natural", "Retrato quente", "Paisagem viva", "Cinema frio", "Preto e branco suave", "Dourado de fim de tarde"};
    return N[(i >= 0 && i < BUILTIN_PRESETS) ? i : 0];
}
inline const char* builtin_preset_desc(int i) {
    static constexpr const char* D[BUILTIN_PRESETS] = {
        "Zera todos os ajustes.",
        "Pele aquecida, realces contidos e claridade negativa (pele lisa).",
        "Vibracao e claridade para ceu, mar e vegetacao; dehaze leve.",
        "Temperatura fria, sombras azuladas e contraste contido.",
        "Saturacao zerada, contraste suave e curva em S leve.",
        "Temperatura quente, realces dourados e vinheta leve."};
    return D[(i >= 0 && i < BUILTIN_PRESETS) ? i : 0];
}
// Preenche p (base do Lume) e os extras com a predefinicao. Nao mexe em
// camadas nem em mascaras: a predefinicao e um ponto de partida global.
inline void builtin_preset(int i, lume::Params& p, CurvesRGB& curves, Hsl& hsl, float& clarity, float& dehaze) {
    p = lume::Params{};
    curves = CurvesRGB{};
    hsl = Hsl{};
    clarity = 0; dehaze = 0;
    switch (i) {
        case 1:  // Retrato quente
            p.temp = 12; p.vibrance = 15; p.highlights = -15; p.shadows = 10;
            clarity = -12;
            break;
        case 2:  // Paisagem viva
            p.vibrance = 30; p.saturation = 8; p.contrast = 10; p.highlights = -10;
            clarity = 25; dehaze = 20;
            hsl.band[3].sat = 12;   // verdes
            hsl.band[5].sat = 10;   // azuis
            break;
        case 3:  // Cinema frio
            p.temp = -18; p.tint = 4; p.contrast = 12; p.shadows = -8; p.highlights = -5;
            p.saturation = -6;
            break;
        case 4:  // Preto e branco suave
            p.saturation = -100; p.contrast = 14;
            curves.master.n = 3; curves.master.x[1] = 0.5f; curves.master.y[1] = 0.55f; curves.master.x[2] = 1; curves.master.y[2] = 1;
            break;
        case 5:  // Dourado de fim de tarde
            p.temp = 22; p.tint = -4; p.highlights = -12; p.shadows = 8; p.vignette = -22; p.vignette_mid = 50; p.vignette_feather = 60;
            p.vibrance = 12;
            break;
        default: break;  // Natural
    }
}

} // namespace photoed
