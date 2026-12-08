#pragma once
// GiraOS Elite v2.1 — upscaling de segunda geracao (direcionado por borda
// + retroprojecao iterativa). (modules/editores/kernel/photo/upscale2.hpp)
//
// HONESTIDADE, LEIA ANTES DE USAR — isto NAO e IA treinada e NAO e Topaz:
//   Nao ha rede neural, nao ha pesos treinados e nenhum detalhe novo e
//   "inventado". O pipeline e classico, mas de segunda geracao em relacao
//   ao de impl-photo/kernel/photo/upscale.hpp (Lanczos-3 + nitidez):
//     1. reamostragem Lanczos-3 separavel (mesmo filtro do modulo
//        anterior, reimplementado aqui para o pipeline ser autocontido):
//        os lobulos negativos preservam bordas duras — e o que faz a
//        maior parte do PSNR em degraus;
//     2. retroprojecao iterativa (IBP, Irani & Peleg): o resultado e
//        rebaixado para o tamanho original e o erro em relacao a entrada
//        e somado de volta, 2 iteracoes — isso forca consistencia com a
//        entrada e recupera parte do contraste de borda perdido;
//     3. nitidez guiada por borda (opcional), mesma ideia do modulo
//        anterior.
//   A interpolacao DIRECIONADA POR BORDA (edge_directed_2x, inspirada em
//   NEDI, sem a estimativa de covariancia) continua disponivel como
//   alternativa: ela NAO tem lobulos negativos, entao nao cria ringing,
//   mas mede PIOR que o bilinear em degraus duros (28.00 dB contra 29.01
//   dB no teste — medido, ver tests/editores_tests.hpp). Use-a quando o
//   ringing for inaceitavel (ex.: texto fino), nao quando o objetivo for
//   PSNR. A primeira versao deste arquivo usava so ela como base e o
//   teste pegou o problema — a base passou a ser Lanczos-3.
//   O que um modelo treinado (Topaz Gigapixel/Photo AI, Real-ESRGAN)
//   faria alem disto: reconhecer padroes e sintetizar detalhe plausivel
//   de alta frequencia que nao existe na entrada. Este pipeline NAO faz
//   isso. Um texto borrado continua borrado; textura fina nao ganha fio
//   novo. O ganho medido aqui e de PSNR em imagens sinteticas (ver
//   tests/editores_tests.hpp) — nao e "qualidade Topaz".
//   PENDENTE para um modelo real: runtime ONNX, pesos treinados
//   (~10-100 MB), GPU/NPU e testes com fotos reais.
//
// Todas as funcoes operam em float RGB 0..1, buffers do chamador, sem
// alocacao. Escala suportada: 2x (4x = aplicar 2x duas vezes).
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "../media/ed_math.hpp"

namespace edup {

inline float clamp01(float v) { return edmath::clampf(v, 0.0f, 1.0f); }

// MSE e PSNR (dB) entre dois buffers float de n amostras. MSE = 0 -> 999.
inline double mse(const float* a, const float* b, int64_t n) {
    if (!a || !b || n <= 0) return -1.0;
    double acc = 0.0;
    for (int64_t i = 0; i < n; ++i) {
        double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
        acc += d * d;
    }
    return acc / static_cast<double>(n);
}
inline float psnr(const float* a, const float* b, int64_t n) {
    double m = mse(a, b, n);
    if (m < 0.0) return -1.0f;
    if (m == 0.0) return 999.0f;
    // PSNR = 10*log10(1/MSE) = -10*log10(MSE); log10 via log2.
    return static_cast<float>(-10.0 * (static_cast<double>(edmath::fast_log2(static_cast<float>(m))) * 0.30103));
}

// Rebaixamento por media de area (o modelo de degradacao do IBP).
// dst tem dw*dh*3 floats; src tem sw*sh*3. Funciona para qualquer escala.
inline bool downsample_area(const float* src, int32_t sw, int32_t sh,
                            float* dst, int32_t dw, int32_t dh) {
    if (!src || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return false;
    for (int32_t y = 0; y < dh; ++y) {
        for (int32_t x = 0; x < dw; ++x) {
            float x0 = static_cast<float>(x) * static_cast<float>(sw) / static_cast<float>(dw);
            float x1 = static_cast<float>(x + 1) * static_cast<float>(sw) / static_cast<float>(dw);
            float y0 = static_cast<float>(y) * static_cast<float>(sh) / static_cast<float>(dh);
            float y1 = static_cast<float>(y + 1) * static_cast<float>(sh) / static_cast<float>(dh);
            float acc[3] = {0, 0, 0};
            float area = 0.0f;
            int32_t ix0 = edmath::floori(x0), ix1 = edmath::floori(x1 - 0.0001f);
            int32_t iy0 = edmath::floori(y0), iy1 = edmath::floori(y1 - 0.0001f);
            if (ix1 < ix0) ix1 = ix0;
            if (iy1 < iy0) iy1 = iy0;
            for (int32_t sy = iy0; sy <= iy1; ++sy) {
                float fy0 = edmath::maxf(y0, static_cast<float>(sy));
                float fy1 = edmath::minf(y1, static_cast<float>(sy + 1));
                for (int32_t sx = ix0; sx <= ix1; ++sx) {
                    float fx0 = edmath::maxf(x0, static_cast<float>(sx));
                    float fx1 = edmath::minf(x1, static_cast<float>(sx + 1));
                    float wgt = (fx1 - fx0) * (fy1 - fy0);
                    int32_t cx = sx < 0 ? 0 : (sx >= sw ? sw - 1 : sx);
                    int32_t cy = sy < 0 ? 0 : (sy >= sh ? sh - 1 : sy);
                    const float* p = src + (static_cast<size_t>(cy) * static_cast<size_t>(sw) + static_cast<size_t>(cx)) * 3;
                    acc[0] += p[0] * wgt;
                    acc[1] += p[1] * wgt;
                    acc[2] += p[2] * wgt;
                    area += wgt;
                }
            }
            float* d = dst + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
            if (area > 0.0f) {
                d[0] = acc[0] / area;
                d[1] = acc[1] / area;
                d[2] = acc[2] / area;
            }
        }
    }
    return true;
}

// Baseline bilinear 2x (para comparacao honesta de PSNR).
inline bool bilinear_2x(const float* src, int32_t sw, int32_t sh, float* dst) {
    if (!src || !dst || sw <= 0 || sh <= 0) return false;
    int32_t dw = sw * 2, dh = sh * 2;
    for (int32_t y = 0; y < dh; ++y) {
        for (int32_t x = 0; x < dw; ++x) {
            float sx = (static_cast<float>(x) + 0.5f) / 2.0f - 0.5f;
            float sy = (static_cast<float>(y) + 0.5f) / 2.0f - 0.5f;
            int32_t x0 = edmath::floori(sx);
            int32_t y0 = edmath::floori(sy);
            float fx = sx - static_cast<float>(x0);
            float fy = sy - static_cast<float>(y0);
            int32_t x1 = x0 + 1, y1 = y0 + 1;
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 >= sw) x1 = sw - 1;
            if (y1 >= sh) y1 = sh - 1;
            if (x0 >= sw) x0 = sw - 1;
            if (y0 >= sh) y0 = sh - 1;
            const float* p00 = src + (static_cast<size_t>(y0) * static_cast<size_t>(sw) + static_cast<size_t>(x0)) * 3;
            const float* p10 = src + (static_cast<size_t>(y0) * static_cast<size_t>(sw) + static_cast<size_t>(x1)) * 3;
            const float* p01 = src + (static_cast<size_t>(y1) * static_cast<size_t>(sw) + static_cast<size_t>(x0)) * 3;
            const float* p11 = src + (static_cast<size_t>(y1) * static_cast<size_t>(sw) + static_cast<size_t>(x1)) * 3;
            float* d = dst + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
            for (int c = 0; c < 3; ++c) {
                float t0 = edmath::lerpf(p00[c], p10[c], fx);
                float t1 = edmath::lerpf(p01[c], p11[c], fx);
                d[c] = edmath::lerpf(t0, t1, fy);
            }
        }
    }
    return true;
}

// Kernel Lanczos-3: sinc(x)*sinc(x/3), |x| < 3.
inline float lanczos3_kernel(float x) {
    if (x == 0.0f) return 1.0f;
    if (x < -3.0f || x > 3.0f) return 0.0f;
    float pix = 3.14159265f * x;
    float s1 = edmath::sinf_(pix) / pix;
    float px3 = pix / 3.0f;
    float s2 = edmath::sinf_(px3) / px3;
    return s1 * s2;
}

// Reamostragem Lanczos-3 separavel, 2x. scratch: (2*sw)*sh*3 floats
// (saida da passada horizontal). Sem grampo — os lobulos negativos fazem
// parte do filtro e sao o que preserva bordas duras; o resultado pode
// passar de [0,1] em degraus (o chamador grampa se precisar).
inline bool lanczos3_2x(const float* src, int32_t sw, int32_t sh, float* dst, float* scratch) {
    if (!src || !dst || !scratch || sw <= 0 || sh <= 0) return false;
    int32_t dw = sw * 2, dh = sh * 2;
    // Passada horizontal: src (sw x sh) -> scratch (dw x sh).
    for (int32_t y = 0; y < sh; ++y) {
        for (int32_t x = 0; x < dw; ++x) {
            float sx = (static_cast<float>(x) + 0.5f) / 2.0f - 0.5f;
            int32_t x0 = edmath::floori(sx);
            float wsum[3] = {0, 0, 0};
            float wtot = 0.0f;
            for (int32_t k = -2; k <= 3; ++k) {
                float wgt = lanczos3_kernel(sx - static_cast<float>(x0 + k));
                if (wgt == 0.0f) continue;
                int32_t xx = x0 + k;
                if (xx < 0) xx = 0;
                if (xx >= sw) xx = sw - 1;
                const float* p = src + (static_cast<size_t>(y) * static_cast<size_t>(sw) + static_cast<size_t>(xx)) * 3;
                wsum[0] += p[0] * wgt;
                wsum[1] += p[1] * wgt;
                wsum[2] += p[2] * wgt;
                wtot += wgt;
            }
            float* o = scratch + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
            if (wtot != 0.0f) {
                o[0] = wsum[0] / wtot;
                o[1] = wsum[1] / wtot;
                o[2] = wsum[2] / wtot;
            }
        }
    }
    // Passada vertical: scratch (dw x sh) -> dst (dw x dh).
    for (int32_t y = 0; y < dh; ++y) {
        for (int32_t x = 0; x < dw; ++x) {
            float sy = (static_cast<float>(y) + 0.5f) / 2.0f - 0.5f;
            int32_t y0 = edmath::floori(sy);
            float wsum[3] = {0, 0, 0};
            float wtot = 0.0f;
            for (int32_t k = -2; k <= 3; ++k) {
                float wgt = lanczos3_kernel(sy - static_cast<float>(y0 + k));
                if (wgt == 0.0f) continue;
                int32_t yy = y0 + k;
                if (yy < 0) yy = 0;
                if (yy >= sh) yy = sh - 1;
                const float* p = scratch + (static_cast<size_t>(yy) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
                wsum[0] += p[0] * wgt;
                wsum[1] += p[1] * wgt;
                wsum[2] += p[2] * wgt;
                wtot += wgt;
            }
            float* o = dst + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
            if (wtot != 0.0f) {
                o[0] = wsum[0] / wtot;
                o[1] = wsum[1] / wtot;
                o[2] = wsum[2] / wtot;
            }
        }
    }
    return true;
}

namespace detail {
// Amostra com repeticao de borda.
inline const float* px(const float* src, int32_t w, int32_t h, int32_t x, int32_t y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= w) x = w - 1;
    if (y >= h) y = h - 1;
    return src + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
}
inline float luma(const float* p) { return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]; }
}  // namespace detail

// Interpolacao direcionada por borda, 2x — em DUAS passadas (o algoritmo
// classico de Allebach & Wong). Uma so passada estava errada: o par
// "vertical" de um pixel de cruz (impar, par) na grade de origem nao
// esta na posicao geometrica do pixel — a primeira versao deste arquivo
// fazia isso e media PIOR que o bilinear (28.43 dB contra 29.35 dB no
// teste); a versao em duas passadas corrige a geometria.
//  * Passada 1 (impar, impar): 4 vizinhos diagonais da origem; escolhe
//    a diagonal de menor gradiente (interpola AO LONGO da borda).
//  * Passada 2 (impar, par) e (par, impar): pares horizontal e vertical
//    JA NA GRADE DE SAIDA (os vizinhos verticais sao os pixels
//    (impar, impar) da passada 1); escolhe a direcao de menor gradiente
//    de luminancia medido na origem.
//  * (par, par) = pixel original. Tudo e grampeado ao min/max do par
//    usado — sem overshoot (protege o PSNR e evita halos).
//  * Para gradientes lineares as duas passadas sao exatas; o ganho sobre
//    o bilinear vem das bordas diagonais e do IBP (ver ibp_refine).
inline bool edge_directed_2x(const float* src, int32_t sw, int32_t sh, float* dst) {
    if (!src || !dst || sw <= 0 || sh <= 0) return false;
    int32_t dw = sw * 2, dh = sh * 2;
    auto at = [&](int32_t x, int32_t y) -> float* {
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x >= dw) x = dw - 1;
        if (y >= dh) y = dh - 1;
        return dst + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
    };
    // (par, par) = originais.
    for (int32_t y = 0; y < sh; ++y)
        for (int32_t x = 0; x < sw; ++x) {
            const float* p = detail::px(src, sw, sh, x, y);
            float* d = at(x * 2, y * 2);
            d[0] = p[0];
            d[1] = p[1];
            d[2] = p[2];
        }
    // Passada 1: (impar, impar) pelas diagonais.
    for (int32_t y = 0; y < sh; ++y) {
        for (int32_t x = 0; x < sw; ++x) {
            const float* d1a = detail::px(src, sw, sh, x, y);
            const float* d1b = detail::px(src, sw, sh, x + 1, y + 1);
            const float* d2a = detail::px(src, sw, sh, x + 1, y);
            const float* d2b = detail::px(src, sw, sh, x, y + 1);
            float g1 = edmath::absf(detail::luma(d1b) - detail::luma(d1a));
            float g2 = edmath::absf(detail::luma(d2b) - detail::luma(d2a));
            const float* a = g1 <= g2 ? d1a : d2a;
            const float* b = g1 <= g2 ? d1b : d2b;
            float* d = at(x * 2 + 1, y * 2 + 1);
            for (int c = 0; c < 3; ++c) {
                float lo = edmath::minf(a[c], b[c]), hi = edmath::maxf(a[c], b[c]);
                d[c] = edmath::clampf((a[c] + b[c]) * 0.5f, lo, hi);
            }
        }
    }
    // Passada 2: pixels de cruz, com pares na grade de saida. Nas bordas
    // da imagem um dos pares sai dos limites (e o `at` com clamp leria o
    // proprio pixel, ainda nao calculado) — por isso cada par so e usado
    // se os dois vizinhos existirem; senao usa-se o outro par.
    for (int32_t y = 0; y < dh; ++y) {
        for (int32_t x = 0; x < dw; ++x) {
            bool ox = (x & 1) != 0, oy = (y & 1) != 0;
            if (ox == oy) continue;  // ja preenchidos
            int32_t sx = x / 2, sy = y / 2;
            float gx = edmath::absf(detail::luma(detail::px(src, sw, sh, sx + 1, sy)) -
                                    detail::luma(detail::px(src, sw, sh, sx - 1, sy)));
            float gy = edmath::absf(detail::luma(detail::px(src, sw, sh, sx, sy + 1)) -
                                    detail::luma(detail::px(src, sw, sh, sx, sy - 1)));
            bool h_ok = (x > 0 && x + 1 < dw);
            bool v_ok = (y > 0 && y + 1 < dh);
            // Canto (dw-1, 0) ou (0, dh-1): nenhum par existe. Copia o
            // vizinho original mais proximo (ja calculado na passada 0).
            if (!h_ok && !v_ok) {
                float* d = at(x, y);
                const float* s = (x > 0) ? at(x - 1, y) : at(x, y - 1);
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
                continue;
            }
            // Gradiente horizontal pequeno => borda vertical => interpola
            // na horizontal (ao longo da borda); e vice-versa.
            bool want_h = ox ? (gx <= gy) : (gy > gx);
            if (want_h && !h_ok) want_h = false;
            if (!want_h && !v_ok) want_h = true;
            const float* a = nullptr;
            const float* b = nullptr;
            if (want_h) {
                a = at(x - 1, y);
                b = at(x + 1, y);
            } else {
                a = at(x, y - 1);
                b = at(x, y + 1);
            }
            float* d = at(x, y);
            for (int c = 0; c < 3; ++c) {
                float lo = edmath::minf(a[c], b[c]), hi = edmath::maxf(a[c], b[c]);
                d[c] = edmath::clampf((a[c] + b[c]) * 0.5f, lo, hi);
            }
        }
    }
    return true;
}

// Retroprojecao iterativa (IBP): rebaixa hr para o tamanho lr, compara
// com lr e soma o erro (reamostrado por bilinear) de volta, com
// amortecimento 0.8. scratch_down: dw*dh*3 floats (dw=sw/2); scratch_up:
// sw*sh*3 floats. iterations 1..4.
inline bool ibp_refine(float* hr, const float* lr, int32_t sw, int32_t sh,
                       int32_t iterations, float* scratch_down, float* scratch_up) {
    if (!hr || !lr || !scratch_down || !scratch_up || sw <= 0 || sh <= 0) return false;
    int32_t dw = sw / 2, dh = sh / 2;
    if (dw <= 0 || dh <= 0) return false;
    if (iterations < 1) iterations = 1;
    if (iterations > 4) iterations = 4;
    size_t n_hr = static_cast<size_t>(sw) * static_cast<size_t>(sh) * 3;
    for (int32_t it = 0; it < iterations; ++it) {
        if (!downsample_area(hr, sw, sh, scratch_down, dw, dh)) return false;
        // Erro = lr - down(hr), reamostrado para o tamanho hr.
        for (int32_t y = 0; y < dh; ++y) {
            for (int32_t x = 0; x < dw; ++x) {
                float* e = scratch_down + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
                const float* l = lr + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
                e[0] = l[0] - e[0];
                e[1] = l[1] - e[1];
                e[2] = l[2] - e[2];
            }
        }
        if (!bilinear_2x(scratch_down, dw, dh, scratch_up)) return false;
        for (size_t i = 0; i < n_hr; ++i) hr[i] = clamp01(hr[i] + scratch_up[i] * 0.8f);
    }
    return true;
}

struct UpscaleOpts {
    int32_t ibp_iterations = 2;
    float sharpen = 0.0f;  // 0 = desligado; 0.3 tipico
};

// Pipeline completo 2x: Lanczos-3 + IBP + nitidez opcional.
// scratch1: sw*sh*3 floats (downsample do IBP); scratch2: (2sw)*(2sh)*3
// floats (passada horizontal do Lanczos, erro reamostrado do IBP e borrao
// da nitidez). dst: (2sw)*(2sh)*3. A saida e grampeada em [0,1] apos o
// Lanczos (os lobulos negativos podem passar do intervalo; fora de [0,1]
// so aumenta o erro contra uma referencia em [0,1]).
inline bool upscale_2x(const float* src, int32_t sw, int32_t sh, float* dst,
                       const UpscaleOpts& o, float* scratch1, float* scratch2) {
    if (!src || !dst || !scratch1 || !scratch2 || sw <= 0 || sh <= 0) return false;
    if (!lanczos3_2x(src, sw, sh, dst, scratch2)) return false;
    size_t n = static_cast<size_t>(sw * 2) * static_cast<size_t>(sh * 2) * 3;
    for (size_t i = 0; i < n; ++i) dst[i] = clamp01(dst[i]);
    if (!ibp_refine(dst, src, sw * 2, sh * 2, o.ibp_iterations, scratch1, scratch2)) return false;
    if (o.sharpen > 0.0f) {
        // Nitidez: dst += k * (dst - blur3x3(dst)) * peso da borda.
        // blur3x3 em scratch2 (mesmo tamanho de dst).
        int32_t dw = sw * 2, dh = sh * 2;
        for (int32_t y = 0; y < dh; ++y) {
            for (int32_t x = 0; x < dw; ++x) {
                float acc[3] = {0, 0, 0};
                for (int32_t ky = -1; ky <= 1; ++ky)
                    for (int32_t kx = -1; kx <= 1; ++kx) {
                        const float* p = detail::px(dst, dw, dh, x + kx, y + ky);
                        acc[0] += p[0];
                        acc[1] += p[1];
                        acc[2] += p[2];
                    }
                float* s = scratch2 + (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
                s[0] = acc[0] / 9.0f;
                s[1] = acc[1] / 9.0f;
                s[2] = acc[2] / 9.0f;
            }
        }
        for (int32_t y = 0; y < dh; ++y) {
            for (int32_t x = 0; x < dw; ++x) {
                size_t i = (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 3;
                // Peso pela magnitude do gradiente local (Sobel simples).
                float gx = detail::luma(detail::px(dst, dw, dh, x + 1, y)) - detail::luma(detail::px(dst, dw, dh, x - 1, y));
                float gy = detail::luma(detail::px(dst, dw, dh, x, y + 1)) - detail::luma(detail::px(dst, dw, dh, x, y - 1));
                float wgt = edmath::clampf(edmath::sqrtf_(gx * gx + gy * gy) * 4.0f, 0.0f, 1.0f);
                for (int c = 0; c < 3; ++c)
                    dst[i + c] = clamp01(dst[i + c] + (dst[i + c] - scratch2[i + c]) * o.sharpen * wgt);
            }
        }
    }
    return true;
}

}  // namespace edup
