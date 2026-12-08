#pragma once
// GiraOS Elite v2.1 — retoque avancado do Editor de Foto.
// (modules/editores/kernel/photo/retouch2.hpp)
//
// O que este header FAZ (e o que NAO faz):
//  * Separacao de frequencias (Photoshop): low = borrao de caixa da
//    imagem, high = imagem - low + 0.5. Retocar textura (high) sem tocar
//    o tom (low) e vice-versa — o fluxo classico de retoque de pele.
//  * Correcao de distorcao de lente (Brown-Conrady: radial k1/k2 +
//    tangencial p1/p2) por mapeamento inverso com amostragem bilinear.
//    Corrige barril/travesseiro; NAO corrige aberracao cromatica nem
//    vinheta de lente (a vinheta de correcao ja existe no Lume).
//  * Perspectiva: homografia 4 pontos (correcao de keystone) resolvida
//    por eliminacao de Gauss 8x8, com amostragem bilinear.
//  * Tudo em float RGB 0..1, buffers do chamador, sem alocacao.
//  * Inpainting por exemplar (PatchMatch) NAO esta aqui: o modulo
//    impl-photo/kernel/photo/heal.hpp ja cobre difusao/clone/olhos
//    vermelhos, e a sintese por exemplar continua pendente (ver README).
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "../media/ed_math.hpp"

namespace edretouch {

inline const float* px_clamp(const float* src, int32_t w, int32_t h, int32_t x, int32_t y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= w) x = w - 1;
    if (y >= h) y = h - 1;
    return src + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
}

// Amostragem bilinear em float RGB. (sx, sy) em coordenadas de pixel.
inline void sample_bilinear(const float* src, int32_t w, int32_t h, float sx, float sy, float out[3]) {
    int32_t x0 = edmath::floori(sx), y0 = edmath::floori(sy);
    float fx = sx - static_cast<float>(x0), fy = sy - static_cast<float>(y0);
    const float* p00 = px_clamp(src, w, h, x0, y0);
    const float* p10 = px_clamp(src, w, h, x0 + 1, y0);
    const float* p01 = px_clamp(src, w, h, x0, y0 + 1);
    const float* p11 = px_clamp(src, w, h, x0 + 1, y0 + 1);
    for (int c = 0; c < 3; ++c) {
        float t0 = edmath::lerpf(p00[c], p10[c], fx);
        float t1 = edmath::lerpf(p01[c], p11[c], fx);
        out[c] = edmath::lerpf(t0, t1, fy);
    }
}

// Borrão de caixa separavel de raio r (r passadas 3x3). src/dst: w*h*3;
// tmp: w*h*3 (intermediario, distinto de src e dst).
inline void box_blur_rgb(const float* src, float* dst, float* tmp, int32_t w, int32_t h, int32_t r) {
    if (!src || !dst || !tmp || w <= 0 || h <= 0) return;
    if (r < 1) r = 1;
    // Copia src -> dst (passada 0) e itera sobre dst/tmp.
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
    for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    for (int32_t pass = 0; pass < r; ++pass) {
        // Horizontal: dst -> tmp.
        for (int32_t y = 0; y < h; ++y) {
            for (int32_t x = 0; x < w; ++x) {
                const float* a = px_clamp(dst, w, h, x - 1, y);
                const float* b = px_clamp(dst, w, h, x, y);
                const float* c = px_clamp(dst, w, h, x + 1, y);
                float* o = tmp + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
                for (int k = 0; k < 3; ++k) o[k] = (a[k] + b[k] + c[k]) / 3.0f;
            }
        }
        // Vertical: tmp -> dst.
        for (int32_t y = 0; y < h; ++y) {
            for (int32_t x = 0; x < w; ++x) {
                const float* a = px_clamp(tmp, w, h, x, y - 1);
                const float* b = px_clamp(tmp, w, h, x, y);
                const float* c = px_clamp(tmp, w, h, x, y + 1);
                float* o = dst + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
                for (int k = 0; k < 3; ++k) o[k] = (a[k] + b[k] + c[k]) / 3.0f;
            }
        }
    }
}

// Separacao de frequencias: low = borrao (tom/cor), high = img - low + 0.5
// (textura). low/high: w*h*3 cada; scratch: w*h*3 (distinto).
// Retorna false se os parametros forem invalidos.
inline bool frequency_separation(const float* img, int32_t w, int32_t h, int32_t radius,
                                 float* low, float* high, float* scratch) {
    if (!img || !low || !high || !scratch || w <= 0 || h <= 0 || radius < 1) return false;
    box_blur_rgb(img, low, scratch, w, h, radius);
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
    for (size_t i = 0; i < n; ++i) high[i] = edmath::clampf(img[i] - low[i] + 0.5f, 0.0f, 1.0f);
    return true;
}
// Recombina: img = low + (high - 0.5). Erro de ida-e-volta ~0 (float).
inline void frequency_recombine(const float* low, const float* high, int32_t w, int32_t h, float* out) {
    if (!low || !high || !out || w <= 0 || h <= 0) return;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
    for (size_t i = 0; i < n; ++i) out[i] = edmath::clampf(low[i] + (high[i] - 0.5f), 0.0f, 1.0f);
}

// Correcao de distorcao de lente (Brown-Conrady), mapeamento inverso.
// k1/k2: radial; p1/p2: tangencial. Centro (cx, cy) em pixels; f: distancia
// focal em pixels (para normalizar). dst: w*h*3. Retorna false se invalido.
// k1=k2=p1=p2=0 -> identidade (testado).
inline bool lens_correct(const float* src, int32_t w, int32_t h,
                         float k1, float k2, float p1, float p2,
                         float cx, float cy, float f, float* dst) {
    if (!src || !dst || w <= 0 || h <= 0 || f <= 0.0f) return false;
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            float xn = (static_cast<float>(x) - cx) / f;
            float yn = (static_cast<float>(y) - cy) / f;
            float r2 = xn * xn + yn * yn;
            float radial = 1.0f + k1 * r2 + k2 * r2 * r2;
            float xd = xn * radial + 2.0f * p1 * xn * yn + p2 * (r2 + 2.0f * xn * xn);
            float yd = yn * radial + p1 * (r2 + 2.0f * yn * yn) + 2.0f * p2 * xn * yn;
            float sx = xd * f + cx, sy = yd * f + cy;
            float* o = dst + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
            sample_bilinear(src, w, h, sx, sy, o);
        }
    }
    return true;
}

// Homografia 4 pontos: mapeia os cantos src_corners (na imagem de origem,
// ordem: sup-esq, sup-dir, inf-dir, inf-esq) para o retangulo de saida
// ow x oh. Resolve o sistema 8x8 por eliminacao de Gauss com pivoteamento
// parcial. Retorna false se o sistema for singular.
inline bool perspective_quad(const float* src, int32_t sw, int32_t sh,
                             const float src_corners[4][2],
                             float* dst, int32_t ow, int32_t oh) {
    if (!src || !dst || sw <= 0 || sh <= 0 || ow <= 0 || oh <= 0) return false;
    // Destino (0,0)-(ow,oh); incógnitas h11..h32 (h33=1).
    double a[8][9] = {};
    const double dx[4] = {0, static_cast<double>(ow), static_cast<double>(ow), 0};
    const double dy[4] = {0, 0, static_cast<double>(oh), static_cast<double>(oh)};
    for (int i = 0; i < 4; ++i) {
        double X = src_corners[i][0], Y = src_corners[i][1];
        double x = dx[i], y = dy[i];
        a[2 * i][0] = X;
        a[2 * i][1] = Y;
        a[2 * i][2] = 1;
        a[2 * i][6] = -x * X;
        a[2 * i][7] = -x * Y;
        a[2 * i][8] = x;
        a[2 * i + 1][3] = X;
        a[2 * i + 1][4] = Y;
        a[2 * i + 1][5] = 1;
        a[2 * i + 1][6] = -y * X;
        a[2 * i + 1][7] = -y * Y;
        a[2 * i + 1][8] = y;
    }
    auto absd = [](double v) { return v < 0 ? -v : v; };
    for (int col = 0; col < 8; ++col) {
        int piv = col;
        for (int r = col + 1; r < 8; ++r)
            if (absd(a[r][col]) > absd(a[piv][col])) piv = r;
        if (a[piv][col] < 1e-12 && a[piv][col] > -1e-12) return false;
        if (piv != col)
            for (int k = col; k < 9; ++k) {
                double t = a[col][k];
                a[col][k] = a[piv][k];
                a[piv][k] = t;
            }
        double d = a[col][col];
        for (int k = col; k < 9; ++k) a[col][k] /= d;
        for (int r = 0; r < 8; ++r) {
            if (r == col) continue;
            double f = a[r][col];
            if (f == 0.0) continue;
            for (int k = col; k < 9; ++k) a[r][k] -= f * a[col][k];
        }
    }
    double h[8];
    for (int i = 0; i < 8; ++i) h[i] = a[i][8];
    for (int32_t y = 0; y < oh; ++y) {
        for (int32_t x = 0; x < ow; ++x) {
            double X = static_cast<double>(x), Y = static_cast<double>(y);
            double w = h[6] * X + h[7] * Y + 1.0;
            if (w == 0.0) return false;
            double sx = (h[0] * X + h[1] * Y + h[2]) / w;
            double sy = (h[3] * X + h[4] * Y + h[5]) / w;
            float* o = dst + (static_cast<size_t>(y) * static_cast<size_t>(ow) + static_cast<size_t>(x)) * 3;
            sample_bilinear(src, sw, sh, static_cast<float>(sx), static_cast<float>(sy), o);
        }
    }
    return true;
}

}  // namespace edretouch
