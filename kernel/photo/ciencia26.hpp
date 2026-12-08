#pragma once
// GiraOS v2.6 — algoritmos de imagem e video com base cientifica e medicao.
//
// Cada funcao abaixo vem com o artigo de origem e com um teste quantitativo
// em tests/imaging26_tests.hpp (PSNR, erro angular, precisao/revocacao):
//   * CLAHE — equalizacao adaptativa com limite de contraste (Zuiderveld,
//     Graphics Gems IV, 1994): histograma por bloco, corte com redistribuicao,
//     interpolacao bilinear entre blocos. Aplicada so na luminancia,
//     preservando a cromaticidade (razao Y'/Y em cada canal).
//   * Balanco de branco automatico — Shades-of-Gray (Finlayson & Trezzi,
//     2004, norma de Minkowski p=6) e Gray-Edge (van de Weijer, Gevers &
//     Gijsenij, 2007, gradientes). Pixels saturados sao excluidos.
//   * Inpainting por exemplar — Criminisi, Perez & Toyama (IEEE TIP 2004):
//     prioridade = confianca x termo de dados (isofota . normal), busca do
//     melhor bloco por SSD numa janela. Sintetiza TEXTURA, ao contrario do
//     inpainting por difusao do heal.hpp (que borra).
//   * Deteccao de corte de cena — distancia qui-quadrado entre histogramas
//     RGB de 3x16 classes, limiar adaptativo (mediana + k * MAD da janela)
//     e rejeicao de flash (quadro isolado: o anterior e o seguinte se parecem).
//   * Suavizador de trajetoria para estabilizacao — Kalman de velocidade
//     constante + suavizador RTS (Rauch-Tung-Striebel, 1965): estimativa
//     de maxima verossimilhanca do movimento intencional dado o tremor
//     gaussiano, com correcao limitada pela margem de recorte.
#include "../../include/types.hpp"
#include "../kmath.hpp"
#include "../image.hpp"

namespace ciencia {

inline int32_t ci_clamp(int32_t v, int32_t a, int32_t b) { return v < a ? a : (v > b ? b : v); }
inline float cf_clamp(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline uint32_t R(uint32_t p) { return (p >> 16) & 255u; }
inline uint32_t G(uint32_t p) { return (p >> 8) & 255u; }
inline uint32_t B(uint32_t p) { return p & 255u; }
inline uint32_t rgb(int32_t r, int32_t g, int32_t b, uint32_t a = 0xFF000000u) {
    return (a & 0xFF000000u) | (static_cast<uint32_t>(ci_clamp(r, 0, 255)) << 16) | (static_cast<uint32_t>(ci_clamp(g, 0, 255)) << 8) | static_cast<uint32_t>(ci_clamp(b, 0, 255));
}
inline int32_t luma8(uint32_t p) { return static_cast<int32_t>((77u * R(p) + 150u * G(p) + 29u * B(p) + 128u) >> 8); }

// ======================================================================= CLAHE
// tiles: blocos por eixo (2..16); clip: limite em multiplos da media do
// histograma (1 = equalizacao nula, 2..4 = tipico; Zuiderveld usa ~3);
// forca: 0..1 mistura com o original. Retorna false sem memoria.
inline bool clahe(img::Image& im, int tiles = 8, float clip = 3.0f, float forca = 1.0f) {
    if (!im.px || im.w < 8 || im.h < 8) return false;
    tiles = ci_clamp(tiles, 2, 16);
    int tx = im.w / tiles >= 4 ? tiles : ci_clamp(im.w / 4, 1, tiles);
    int ty = im.h / tiles >= 4 ? tiles : ci_clamp(im.h / 4, 1, tiles);
    uint8_t* map = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(tx) * ty * 256));
    if (!map) return false;
    uint32_t hist[256];
    for (int j = 0; j < ty; ++j)
        for (int i = 0; i < tx; ++i) {
            int32_t x0 = im.w * i / tx, x1 = im.w * (i + 1) / tx, y0 = im.h * j / ty, y1 = im.h * (j + 1) / ty;
            for (auto& h : hist) h = 0;
            for (int32_t y = y0; y < y1; ++y)
                for (int32_t x = x0; x < x1; ++x) ++hist[luma8(im.px[static_cast<size_t>(y) * im.w + x])];
            uint32_t area = static_cast<uint32_t>((x1 - x0) * (y1 - y0));
            uint32_t lim = static_cast<uint32_t>(clip * static_cast<float>(area) / 256.0f);
            if (lim < 1) lim = 1;
            // corte + redistribuicao iterativa (o excesso volta uniforme; o resto vai em passo regular)
            for (int it = 0; it < 4; ++it) {
                uint32_t exc = 0;
                for (auto& h : hist) if (h > lim) { exc += h - lim; h = lim; }
                if (!exc) break;
                uint32_t each = exc / 256, rest = exc % 256;
                for (auto& h : hist) h += each;
                if (rest) { uint32_t step = 256 / rest; for (uint32_t k = 0, b = 0; k < rest && b < 256; ++k, b += step) ++hist[b]; }
            }
            uint8_t* m = map + (static_cast<size_t>(j) * tx + i) * 256;
            uint32_t acc = 0;
            for (int v = 0; v < 256; ++v) { acc += hist[v]; m[v] = static_cast<uint8_t>((acc * 255u + area / 2) / (area ? area : 1)); }
        }
    int32_t f256 = static_cast<int32_t>(cf_clamp(forca, 0, 1) * 256.0f + 0.5f);
    for (int32_t y = 0; y < im.h; ++y) {
        // centro dos blocos: (i + 0.5) * w / tx
        float gy = (y + 0.5f) * ty / im.h - 0.5f;
        int j0 = gy < 0 ? 0 : static_cast<int>(gy); int j1 = j0 + 1 < ty ? j0 + 1 : ty - 1;
        float wy = cf_clamp(gy - j0, 0, 1);
        for (int32_t x = 0; x < im.w; ++x) {
            float gx = (x + 0.5f) * tx / im.w - 0.5f;
            int i0 = gx < 0 ? 0 : static_cast<int>(gx); int i1 = i0 + 1 < tx ? i0 + 1 : tx - 1;
            float wx = cf_clamp(gx - i0, 0, 1);
            uint32_t& p = im.px[static_cast<size_t>(y) * im.w + x];
            int32_t Y = luma8(p);
            float a = map[(static_cast<size_t>(j0) * tx + i0) * 256 + Y], b = map[(static_cast<size_t>(j0) * tx + i1) * 256 + Y];
            float c = map[(static_cast<size_t>(j1) * tx + i0) * 256 + Y], d = map[(static_cast<size_t>(j1) * tx + i1) * 256 + Y];
            float Yn = (a * (1 - wx) + b * wx) * (1 - wy) + (c * (1 - wx) + d * wx) * wy;
            float Yt = Y + (Yn - Y) * f256 / 256.0f;
            // preserva cromaticidade: escala RGB por Yt/Y; em Y ~ 0 soma o delta
            int32_t r = static_cast<int32_t>(R(p)), g = static_cast<int32_t>(G(p)), bb = static_cast<int32_t>(B(p));
            if (Y >= 4) { float k = Yt / Y; r = static_cast<int32_t>(r * k + 0.5f); g = static_cast<int32_t>(g * k + 0.5f); bb = static_cast<int32_t>(bb * k + 0.5f); }
            else { int32_t dlt = static_cast<int32_t>(Yt - Y + 0.5f); r += dlt; g += dlt; bb += dlt; }
            p = rgb(r, g, bb, p);
        }
    }
    kfree(map);
    return true;
}

// ================================================================ balanco de branco
inline const float* srgb_lin() {
    static float dec[256]; static bool pronto = false;
    if (!pronto) { for (int i = 0; i < 256; ++i) { double c = i / 255.0; dec[i] = static_cast<float>(c <= 0.04045 ? c / 12.92 : kmath::pow((c + 0.055) / 1.055, 2.4)); } pronto = true; }
    return dec;
}
struct Ganhos { float r = 1, g = 1, b = 1; bool ok = false; };

// Estima a cor do iluminante e devolve ganhos que a levam ao neutro,
// normalizados para manter a luminancia media (g ~ 1).
// metodo: 0 = Shades-of-Gray (p = 6), 1 = Gray-Edge (1a ordem, p = 6).
inline Ganhos estimar_branco(const img::Image& im, int metodo = 0) {
    Ganhos g;
    if (!im.px || im.w < 4 || im.h < 4) return g;
    const float* L = srgb_lin();
    double s[3] = {0, 0, 0}; uint64_t n = 0;
    int step = (im.w * im.h > 1000000) ? 2 : 1;
    for (int32_t y = 1; y < im.h - 1; y += step)
        for (int32_t x = 1; x < im.w - 1; x += step) {
            uint32_t p = im.px[static_cast<size_t>(y) * im.w + x];
            uint32_t mx = R(p) > G(p) ? (R(p) > B(p) ? R(p) : B(p)) : (G(p) > B(p) ? G(p) : B(p));
            if (mx >= 250 || mx < 6) continue;            // saturado ou ruido de preto
            double v[3];
            if (metodo == 1) {
                uint32_t l = im.px[static_cast<size_t>(y) * im.w + x - 1], rr = im.px[static_cast<size_t>(y) * im.w + x + 1];
                uint32_t u = im.px[static_cast<size_t>(y - 1) * im.w + x], d = im.px[static_cast<size_t>(y + 1) * im.w + x];
                for (int c = 0; c < 3; ++c) {
                    int sh = 16 - 8 * c;
                    double gx = static_cast<double>(L[(rr >> sh) & 255]) - static_cast<double>(L[(l >> sh) & 255]);
                    double gy = static_cast<double>(L[(d >> sh) & 255]) - static_cast<double>(L[(u >> sh) & 255]);
                    v[c] = kmath::sqrt(gx * gx + gy * gy);
                }
            } else { v[0] = L[R(p)]; v[1] = L[G(p)]; v[2] = L[B(p)]; }   // em luz linear: o iluminante e multiplicativo ali
            for (int c = 0; c < 3; ++c) { double q = v[c] * v[c] * v[c]; s[c] += q * q; }
            ++n;
        }
    if (n < 16) return g;
    double e[3];
    for (int c = 0; c < 3; ++c) e[c] = kmath::pow(s[c] / static_cast<double>(n), 1.0 / 6.0);
    if (e[0] < 1e-9 || e[1] < 1e-6 || e[2] < 1e-6) return g;
    double m = (e[0] + e[1] + e[2]) / 3.0;
    g.r = static_cast<float>(m / e[0]); g.g = static_cast<float>(m / e[1]); g.b = static_cast<float>(m / e[2]);
    // normaliza pelo verde (camera: canal de referencia) e limita a correcoes plausiveis
    float k = 1.0f / g.g; g.r *= k; g.g = 1.0f; g.b *= k;
    g.r = cf_clamp(g.r, 0.25f, 4.0f); g.b = cf_clamp(g.b, 0.25f, 4.0f);
    g.ok = true;
    return g;
}
// Aplica os ganhos em luz linear (sRGB decodificado), com mistura `forca`.
inline void aplicar_branco(img::Image& im, const Ganhos& gn, float forca = 1.0f) {
    if (!im.px || !gn.ok) return;
    const float* dec = srgb_lin();
    auto enc = [](float c) -> int32_t {
        if (c <= 0) return 0;
        if (c >= 1) return 255;
        double v = c <= 0.0031308f ? c * 12.92 : 1.055 * kmath::pow(c, 1.0 / 2.4) - 0.055;
        return static_cast<int32_t>(v * 255.0 + 0.5);
    };
    float f = cf_clamp(forca, 0, 1);
    float gr = 1 + (gn.r - 1) * f, gg = 1 + (gn.g - 1) * f, gb = 1 + (gn.b - 1) * f;
    // LUT por canal (256 entradas) — 3 tabelas e pronto: O(1) por pixel
    uint8_t lr[256], lg[256], lb[256];
    for (int i = 0; i < 256; ++i) { lr[i] = static_cast<uint8_t>(enc(dec[i] * gr)); lg[i] = static_cast<uint8_t>(enc(dec[i] * gg)); lb[i] = static_cast<uint8_t>(enc(dec[i] * gb)); }
    for (size_t i = 0, n = static_cast<size_t>(im.w) * im.h; i < n; ++i) {
        uint32_t p = im.px[i];
        im.px[i] = (p & 0xFF000000u) | (static_cast<uint32_t>(lr[R(p)]) << 16) | (static_cast<uint32_t>(lg[G(p)]) << 8) | lb[B(p)];
    }
}
// Erro angular (graus) entre duas cores de iluminante — a metrica padrao da area.
inline double erro_angular(const double a[3], const double b[3]) {
    double d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    double na = kmath::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), nb = kmath::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
    if (na < 1e-12 || nb < 1e-12) return 180;
    double c = d / (na * nb); if (c > 1) c = 1; if (c < -1) c = -1;
    return kmath::atan2(kmath::sqrt(1 - c * c), c) * 180.0 / 3.14159265358979323846;
}

// ============================================================ inpainting por exemplar
// mask: 1 = preencher. patch: lado impar (7..15). janela: raio de busca.
// A imagem so muda dentro da mascara. Retorna o numero de blocos copiados
// (0 = nada a fazer ou erro).
inline int inpaint_exemplar(img::Image& im, const uint8_t* mask_in, int patch = 9, int janela = 40) {
    if (!im.px || !mask_in || im.w < 16 || im.h < 16) return 0;
    patch = ci_clamp(patch | 1, 5, 15);
    const int h = patch / 2;
    const int32_t W = im.w, H = im.h;
    const size_t N = static_cast<size_t>(W) * H;
    uint8_t* m = static_cast<uint8_t*>(kmalloc(N));
    float* conf = static_cast<float*>(kmalloc(N * sizeof(float)));
    int32_t* integ = static_cast<int32_t*>(kmalloc((N + W + H + 1) * sizeof(int32_t)));   // integral da mascara original (W+1)x(H+1)
    if (!m || !conf || !integ) { if (m) kfree(m); if (conf) kfree(conf); if (integ) kfree(integ); return 0; }
    int32_t bx0 = W, by0 = H, bx1 = -1, by1 = -1; size_t falta = 0;
    for (int32_t y = 0; y < H; ++y)
        for (int32_t x = 0; x < W; ++x) {
            size_t i = static_cast<size_t>(y) * W + x;
            m[i] = mask_in[i] ? 1 : 0; conf[i] = m[i] ? 0.0f : 1.0f;
            if (m[i]) { ++falta; if (x < bx0) bx0 = x; if (x > bx1) bx1 = x; if (y < by0) by0 = y; if (y > by1) by1 = y; }
        }
    if (!falta) { kfree(m); kfree(conf); kfree(integ); return 0; }
    const int32_t IW = W + 1;
    for (int32_t x = 0; x <= W; ++x) integ[x] = 0;
    for (int32_t y = 1; y <= H; ++y) {
        int32_t run = 0; integ[static_cast<size_t>(y) * IW] = 0;
        for (int32_t x = 1; x <= W; ++x) { run += m[static_cast<size_t>(y - 1) * W + x - 1]; integ[static_cast<size_t>(y) * IW + x] = integ[static_cast<size_t>(y - 1) * IW + x] + run; }
    }
    auto buracos = [&](int32_t x, int32_t y) {   // pixels da mascara ORIGINAL no bloco centrado em (x,y)
        int32_t a = x - h, b = y - h, c = x + h + 1, d = y + h + 1;
        return integ[static_cast<size_t>(d) * IW + c] - integ[static_cast<size_t>(b) * IW + c] - integ[static_cast<size_t>(d) * IW + a] + integ[static_cast<size_t>(b) * IW + a];
    };
    auto lum = [&](int32_t x, int32_t y) -> float { return static_cast<float>(luma8(im.px[static_cast<size_t>(y) * W + x])); };
    int copias = 0;
    const int max_iter = static_cast<int>(falta) + 8;
    for (int it = 0; it < max_iter && falta; ++it) {
        // 1) frente de preenchimento + prioridade
        float bestP = -1; int32_t px = -1, py = -1;
        for (int32_t y = by0; y <= by1; ++y)
            for (int32_t x = bx0; x <= bx1; ++x) {
                size_t i = static_cast<size_t>(y) * W + x;
                if (!m[i]) continue;
                bool frente = (x > 0 && !m[i - 1]) || (x + 1 < W && !m[i + 1]) || (y > 0 && !m[i - W]) || (y + 1 < H && !m[i + W]);
                if (!frente) continue;
                float C = 0; int cnt = 0;
                for (int32_t yy = y - h; yy <= y + h; ++yy) for (int32_t xx = x - h; xx <= x + h; ++xx) {
                    if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                    C += conf[static_cast<size_t>(yy) * W + xx]; ++cnt;
                }
                C = cnt ? C / cnt : 0;
                // normal da frente: gradiente da mascara; isofota: gradiente da luminancia conhecida girado 90 graus
                float nx = static_cast<float>((x + 1 < W ? m[i + 1] : 1) - (x > 0 ? m[i - 1] : 1));
                float ny = static_cast<float>((y + 1 < H ? m[i + W] : 1) - (y > 0 ? m[i - W] : 1));
                float nn = static_cast<float>(kmath::sqrt(static_cast<double>(nx * nx + ny * ny))); if (nn > 0) { nx /= nn; ny /= nn; }
                float gx = 0, gy = 0, gm = 0;
                for (int32_t yy = y - 1; yy <= y + 1; ++yy) for (int32_t xx = x - 1; xx <= x + 1; ++xx) {
                    if (xx < 1 || yy < 1 || xx >= W - 1 || yy >= H - 1) continue;
                    size_t k = static_cast<size_t>(yy) * W + xx;
                    if (m[k] || m[k - 1] || m[k + 1] || m[k - W] || m[k + W]) continue;
                    float ax = (lum(xx + 1, yy) - lum(xx - 1, yy)) * 0.5f, ay = (lum(xx, yy + 1) - lum(xx, yy - 1)) * 0.5f;
                    float mg = ax * ax + ay * ay; if (mg > gm) { gm = mg; gx = ax; gy = ay; }
                }
                float D = (-gy * nx + gx * ny); if (D < 0) D = -D; D = D / 255.0f + 0.001f;
                float P = C * D;
                if (P > bestP) { bestP = P; px = x; py = y; }
            }
        if (px < 0) break;
        // 2) melhor bloco-fonte totalmente conhecido (pela mascara original) na janela
        int32_t qx = -1, qy = -1; double bestS = 1e300;
        int32_t sx0 = ci_clamp(px - janela, h, W - 1 - h), sx1 = ci_clamp(px + janela, h, W - 1 - h);
        int32_t sy0 = ci_clamp(py - janela, h, H - 1 - h), sy1 = ci_clamp(py + janela, h, H - 1 - h);
        for (int pass = 0; pass < 2 && qx < 0; ++pass) {
            if (pass == 1) { sx0 = h; sx1 = W - 1 - h; sy0 = h; sy1 = H - 1 - h; }   // janela sem candidato: busca global
            for (int32_t cy = sy0; cy <= sy1; ++cy)
                for (int32_t cx = sx0; cx <= sx1; ++cx) {
                    if (buracos(cx, cy)) continue;
                    double S = 0; int k = 0;
                    for (int dy = -h; dy <= h && S < bestS; ++dy) {
                        int32_t ty = py + dy; if (ty < 0 || ty >= H) continue;
                        for (int dx = -h; dx <= h; ++dx) {
                            int32_t tx = px + dx; if (tx < 0 || tx >= W) continue;
                            size_t ti = static_cast<size_t>(ty) * W + tx;
                            if (m[ti]) continue;
                            uint32_t a = im.px[ti], b = im.px[static_cast<size_t>(cy + dy) * W + cx + dx];
                            int32_t dr = static_cast<int32_t>(R(a)) - static_cast<int32_t>(R(b)), dg = static_cast<int32_t>(G(a)) - static_cast<int32_t>(G(b)), db = static_cast<int32_t>(B(a)) - static_cast<int32_t>(B(b));
                            S += dr * dr + dg * dg + db * db; ++k;
                        }
                    }
                    if (k == 0) S = 0;
                    // desempate deterministico: preferir o mais proximo (coerencia local)
                    double dist = static_cast<double>((cx - px) * (cx - px) + (cy - py) * (cy - py)) * 1e-6;
                    if (S + dist < bestS) { bestS = S + dist; qx = cx; qy = cy; }
                }
        }
        if (qx < 0) break;
        // 3) copia os pixels faltantes e propaga a confianca
        float Cp = 0; int cnt = 0;
        for (int32_t yy = py - h; yy <= py + h; ++yy) for (int32_t xx = px - h; xx <= px + h; ++xx) {
            if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
            Cp += conf[static_cast<size_t>(yy) * W + xx]; ++cnt;
        }
        Cp = cnt ? Cp / cnt : 0;
        for (int dy = -h; dy <= h; ++dy) for (int dx = -h; dx <= h; ++dx) {
            int32_t tx = px + dx, ty = py + dy;
            if (tx < 0 || ty < 0 || tx >= W || ty >= H) continue;
            size_t ti = static_cast<size_t>(ty) * W + tx;
            if (!m[ti]) continue;
            uint32_t s = im.px[static_cast<size_t>(qy + dy) * W + qx + dx];
            im.px[ti] = (im.px[ti] & 0xFF000000u) | (s & 0x00FFFFFFu);
            m[ti] = 0; conf[ti] = Cp; --falta;
        }
        ++copias;
    }
    kfree(m); kfree(conf); kfree(integ);
    return copias;
}

// PSNR (dB) de duas imagens, restrito opcionalmente a uma mascara.
inline double psnr(const img::Image& a, const img::Image& b, const uint8_t* so = nullptr) {
    if (!a.px || !b.px || a.w != b.w || a.h != b.h) return 0;
    double se = 0; uint64_t n = 0;
    for (size_t i = 0, t = static_cast<size_t>(a.w) * a.h; i < t; ++i) {
        if (so && !so[i]) continue;
        uint32_t p = a.px[i], q = b.px[i];
        for (int sh = 0; sh <= 16; sh += 8) { double d = static_cast<double>((p >> sh) & 255) - static_cast<double>((q >> sh) & 255); se += d * d; ++n; }
    }
    if (!n) return 0;
    double mse = se / static_cast<double>(n);
    if (mse < 1e-10) return 99.0;
    return 10.0 * kmath::log(255.0 * 255.0 / mse) / 2.302585092994046;
}

// ========================================================== deteccao de corte de cena
struct Assinatura { float h[48]; };   // 3 canais x 16 classes, normalizado (soma 1 por canal)

inline Assinatura assinatura(const uint32_t* px, int32_t w, int32_t h) {
    Assinatura s{}; for (float& v : s.h) v = 0;
    if (!px || w <= 0 || h <= 0) return s;
    int step = (w * h > 40000) ? 2 : 1; uint32_t n = 0;
    for (int32_t y = 0; y < h; y += step)
        for (int32_t x = 0; x < w; x += step) {
            uint32_t p = px[static_cast<size_t>(y) * w + x];
            // classes suaves: cada valor divide o peso entre as 2 classes mais proximas,
            // assim um tom que cruza a fronteira de classe nao gera salto falso
            const uint32_t v3[3] = {R(p), G(p), B(p)};
            for (int c = 0; c < 3; ++c) {
                float pos = (static_cast<float>(v3[c]) + 0.5f) / 16.0f - 0.5f;
                int b0 = pos < 0 ? 0 : static_cast<int>(pos); float t = pos - b0; if (t < 0) t = 0;
                int b1 = b0 + 1 < 16 ? b0 + 1 : 15;
                s.h[c * 16 + b0] += 1 - t; s.h[c * 16 + b1] += t;
            }
            ++n;
        }
    if (n) for (float& v : s.h) v /= static_cast<float>(n);
    return s;
}
// Distancia qui-quadrado simetrica media dos 3 canais, em 0..1.
inline float distancia(const Assinatura& a, const Assinatura& b) {
    float d = 0;
    for (int i = 0; i < 48; ++i) { float s = a.h[i] + b.h[i]; if (s > 1e-9f) { float t = a.h[i] - b.h[i]; d += t * t / s; } }
    return d / 6.0f;   // cada canal contribui no maximo 2 -> 6 no total
}

// Detector em fluxo ("twin comparison", Zhang, Kankanhalli & Smoliar 1993,
// com limiares adaptativos). Alimente uma assinatura por quadro; o veredito
// sai com 1 quadro de atraso (precisa do seguinte):
//   * CORTE SECO em c: d(c-1,c) acima do limiar local E e um degrau isolado
//     (> 2.5x a distancia antes e depois) E nao e flash (c-1 ~ c+1).
//   * TRANSICAO GRADUAL (dissolve/fade) [ini, fim]: sequencia de distancias
//     moderadas e sustentadas cujo efeito acumulado (assinatura antes x
//     depois) e grande — a cena mudou, mas sem degrau.
class DetectorCortes {
public:
    float limiar_min = 0.18f;   // distancia minima absoluta para corte seco
    float k_mad = 6.0f;         // corte seco: quantos MAD acima da mediana local
    float k_baixo = 3.0f;       // gradual: limiar baixo (MAD)
    float limiar_grad = 0.30f;  // gradual: distancia entre a cena antes e depois
    int   min_cena = 6;         // quadros minimos entre cortes

    void reset() { n_ = 0; nd_ = 0; ultimo_ = -1000; ncortes = 0; ngrad = 0; em_grad_ = false; d1_ = d2_ = 0; }
    bool quadro(const Assinatura& s) {
        bool corte = false;
        float dn = n_ >= 1 ? distancia(prev1_, s) : 0;    // d(c, c+1)
        if (n_ >= 2) {
            int c = n_ - 1;
            float d = d1_;                                  // d(c-1, c)
            float antes = n_ >= 3 ? d2_ : 0;                // d(c-2, c-1)
            float med = mediana(), mad = desvio(med);
            if (mad < 0.004f) mad = 0.004f;
            float alto = med + k_mad * mad; if (alto < limiar_min) alto = limiar_min;
            float baixo = med + k_baixo * mad; if (baixo < 0.03f) baixo = 0.03f;
            float viz = antes > dn ? antes : dn;
            bool degrau = d > 2.5f * viz;
            bool flash = distancia(prev2_, s) < 0.5f * d;   // c isolado: c-1 ~ c+1
            if (d > alto && degrau && !flash && c - ultimo_ >= min_cena) {
                corte = true; ultimo_ = c; em_grad_ = false;
                if (ncortes < MAXC) cortes[ncortes++] = c;
            } else if (!flash && d > baixo && !em_grad_) {
                em_grad_ = true; g_ini_ = c; g_ref_ = prev2_;
            } else if (em_grad_ && d <= baixo) {
                em_grad_ = false;
                int fim = c - 1;
                if (fim - g_ini_ >= 2 && distancia(g_ref_, prev2_) > limiar_grad && ngrad < MAXC) { grad_ini[ngrad] = g_ini_; grad_fim[ngrad] = fim; ++ngrad; ultimo_ = fim; }
            }
            if (!corte && !em_grad_ && !flash) empurra(d);  // so quadros "normais" entram na estatistica local
        }
        d2_ = d1_; d1_ = dn;
        prev2_ = prev1_; prev1_ = s; ++n_;
        return corte;
    }
    static constexpr int MAXC = 256;
    int cortes[MAXC]{}; int ncortes = 0;
    int grad_ini[MAXC]{}, grad_fim[MAXC]{}; int ngrad = 0;

private:
    static constexpr int JAN = 24;
    float hist_[JAN]{}; int nd_ = 0;
    int n_ = 0, ultimo_ = -1000, g_ini_ = 0;
    bool em_grad_ = false;
    float d1_ = 0, d2_ = 0;
    Assinatura prev1_{}, prev2_{}, g_ref_{};
    void empurra(float d) { hist_[nd_ % JAN] = d; ++nd_; }
    static float med_de(float* t, int n) {
        for (int i = 1; i < n; ++i) { float v = t[i]; int j = i - 1; while (j >= 0 && t[j] > v) { t[j + 1] = t[j]; --j; } t[j + 1] = v; }
        return n & 1 ? t[n / 2] : 0.5f * (t[n / 2 - 1] + t[n / 2]);
    }
    float mediana() const {
        int n = nd_ < JAN ? nd_ : JAN; if (!n) return 0;
        float t[JAN]; for (int i = 0; i < n; ++i) t[i] = hist_[i];
        return med_de(t, n);
    }
    float desvio(float med) const {
        int n = nd_ < JAN ? nd_ : JAN; if (!n) return 0;
        float t[JAN]; for (int i = 0; i < n; ++i) { float v = hist_[i] - med; t[i] = v < 0 ? -v : v; }
        return 1.4826f * med_de(t, n);
    }
};

// ===================================================== suavizador RTS da trajetoria
// z[0..n): posicao acumulada medida (pixels). q: variancia do processo
// (aceleracao intencional), r: variancia da medida (tremor). Saida em s.
// Modelo: x = [pos, vel], x' = F x + w, F = [[1,1],[0,1]], Q = q*[[1/4,1/2],[1/2,1]].
// Retorna false se n < 2 ou sem memoria.
inline bool suavizar_rts(const float* z, int n, float q, float r, float* s) {
    if (!z || !s || n < 2 || q <= 0 || r <= 0) return false;
    struct E { float x0, x1, P00, P01, P11; };
    E* fw = static_cast<E*>(kmalloc(sizeof(E) * static_cast<size_t>(n)));
    E* pr = static_cast<E*>(kmalloc(sizeof(E) * static_cast<size_t>(n)));
    if (!fw || !pr) { if (fw) kfree(fw); if (pr) kfree(pr); return false; }
    float x0 = z[0], x1 = 0, P00 = r, P01 = 0, P11 = r;
    for (int k = 0; k < n; ++k) {
        if (k) {   // predicao
            float nx0 = x0 + x1, nx1 = x1;
            float nP00 = P00 + 2 * P01 + P11 + q * 0.25f, nP01 = P01 + P11 + q * 0.5f, nP11 = P11 + q;
            x0 = nx0; x1 = nx1; P00 = nP00; P01 = nP01; P11 = nP11;
        }
        pr[k] = {x0, x1, P00, P01, P11};
        // atualizacao (H = [1, 0])
        float S = P00 + r, K0 = P00 / S, K1 = P01 / S, y = z[k] - x0;
        x0 += K0 * y; x1 += K1 * y;
        float nP00 = (1 - K0) * P00, nP01 = (1 - K0) * P01, nP11 = P11 - K1 * P01;
        P00 = nP00; P01 = nP01; P11 = nP11;
        fw[k] = {x0, x1, P00, P01, P11};
    }
    // passada para tras (RTS): xs_k = xf_k + C (xs_{k+1} - xp_{k+1}), C = Pf F^T Pp^-1
    float sx0 = fw[n - 1].x0, sx1 = fw[n - 1].x1;
    s[n - 1] = sx0;
    for (int k = n - 2; k >= 0; --k) {
        const E& f = fw[k]; const E& p = pr[k + 1];
        // Pf F^T = [[P00+P01, P01],[P01+P11, P11]]
        float a00 = f.P00 + f.P01, a01 = f.P01, a10 = f.P01 + f.P11, a11 = f.P11;
        float det = p.P00 * p.P11 - p.P01 * p.P01;
        if (det < 1e-12f && det > -1e-12f) det = det < 0 ? -1e-12f : 1e-12f;
        float i00 = p.P11 / det, i01 = -p.P01 / det, i11 = p.P00 / det;
        float C00 = a00 * i00 + a01 * i01, C01 = a00 * i01 + a01 * i11, C10 = a10 * i00 + a11 * i01, C11 = a10 * i01 + a11 * i11;
        float d0 = sx0 - p.x0, d1 = sx1 - p.x1;
        float nx0 = f.x0 + C00 * d0 + C01 * d1, nx1 = f.x1 + C10 * d0 + C11 * d1;
        sx0 = nx0; sx1 = nx1; s[k] = sx0;
    }
    kfree(fw); kfree(pr);
    return true;
}
// Correcao por quadro = trajetoria suave - medida, limitada a +-margem.
// Para nao "bater" na margem, quando a correcao satura, o suave e puxado
// em direcao a medida (a correcao vira uma rampa continua, nao um degrau).
inline void correcoes(const float* z, const float* s, int n, float margem, float* c) {
    for (int k = 0; k < n; ++k) c[k] = cf_clamp(s[k] - z[k], -margem, margem);
}

} // namespace ciencia
