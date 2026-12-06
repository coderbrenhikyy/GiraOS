#pragma once
// Upscaling REAL de imagem — pipeline classico de alta qualidade.
//
// HONESTIDADE, LEIA ANTES DE USAR:
//   Isto NAO e IA treinada e NAO e um modelo estilo Topaz Gigapixel/Photo AI.
//   Nao ha rede neural, nao ha pesos treinados e nenhum detalhe novo e
//   "inventado": cada pixel de saida e uma combinacao linear dos pixels de
//   entrada (reamostragem) mais nitidez guiada por borda. O que este pipeline
//   faz de verdade:
//     1. reamostragem Lanczos-3 separavel (filtro de reconstrucao com lobulos
//        negativos: preserva bordas melhor que bilinear/bicubico e nao borra
//        tanto quanto um filtro de caixa);
//     2. reducao de ruido leve ANTES do aumento (bilateral 3x3), para o
//        upscaling nao amplificar o ruido do sensor/JPEG;
//     3. nitidez adaptativa DEPOIS do aumento (unsharp mask ponderado pela
//        magnitude do gradiente de Sobel): afia onde ha borda real e poupa
//        areas planas, para nao criar textura falsa nem halos fortes.
//   O que um modelo treinado (Topaz, Real-ESRGAN, etc.) faria alem disto:
//   reconhecer padroes (texto, pele, folhagem, tijolo) e sintetizar detalhe
//   plausivel de alta frequencia que nao existe na entrada. Este pipeline
//   NAO faz isso: uma borda ficara mais nitida, mas um texto borrado
//   continuara borrado (apenas mais nitido nas bordas que ja existem).
//   PENDENTE para um modelo real: runtime ONNX, pesos treinados (~10-100 MB),
//   aceleracao por GPU/NPU e um conjunto de testes com fotos reais.
//   Nada disso existe no GiraOS v2.1 e nada aqui deve ser apresentado como tal.
//
// Uso tipico: upscale::upscale(src, 2, opts, dst) ou 4. Todas as funcoes
// operam em float sRGB 0..1 (o mesmo espaco dos pixels 8 bits de entrada);
// a reamostragem Lanczos em espaco gama e o comportamento padrao dos
// ampliadores classicos (ImageMagick, etc.) e evita o "brilho" de bordas
// que a interpolacao linear pura produziria em alguns casos.
#include "../../include/types.hpp"
#include "../kmath.hpp"
#include "../image.hpp"

namespace upscale {

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

// ---------------------------------------------------------------- imagem float
struct ImgF {
    int32_t w = 0, h = 0;
    float*  p = nullptr;   // RGB intercalado, sRGB 0..1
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
};

inline bool from_image(const img::Image& src, ImgF& out) {
    if (!src.px || src.w <= 0 || src.h <= 0 || !out.alloc(src.w, src.h)) return false;
    for (size_t i = 0, n = out.count(); i < n; ++i) {
        uint32_t px = src.px[i];
        float* o = out.p + i * 3;
        o[0] = static_cast<float>((px >> 16) & 255) / 255.0f;
        o[1] = static_cast<float>((px >> 8) & 255) / 255.0f;
        o[2] = static_cast<float>(px & 255) / 255.0f;
    }
    return true;
}

inline bool to_image(const ImgF& src, img::Image& out) {
    if (!src.p || src.w <= 0 || src.h <= 0) return false;
    const char* err = nullptr;
    if (!img::alloc(out, src.w, src.h, &err)) return false;
    for (size_t i = 0, n = src.count(); i < n; ++i) {
        const float* c = src.p + i * 3;
        uint32_t r = static_cast<uint32_t>(clampf(c[0], 0, 1) * 255.0f + 0.5f);
        uint32_t g = static_cast<uint32_t>(clampf(c[1], 0, 1) * 255.0f + 0.5f);
        uint32_t b = static_cast<uint32_t>(clampf(c[2], 0, 1) * 255.0f + 0.5f);
        out.px[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    out.format = "upscale";
    return true;
}

// ------------------------------------------------------------------ Lanczos-3
// L(x) = sinc(x) * sinc(x/3), |x| < 3. a = 3 (tres lobulos).
inline float sinc(float x) {
    if (x == 0) return 1.0f;
    float px = static_cast<float>(kmath::PI) * x;
    return static_cast<float>(kmath::sin(static_cast<double>(px))) / px;
}
inline float lanczos3(float x) {
    if (x < -3.0f || x >= 3.0f) return 0.0f;
    return sinc(x) * sinc(x / 3.0f);
}

// Pesos de uma linha de saida: para cada posicao de saida o, a coordenada de
// origem e (o + 0.5)/scale - 0.5; os taps sao os pixels de origem em
// [ceil(pos-3), floor(pos+3)] com peso L(i - pos), normalizados para somar 1
// (o que garante que uma imagem plana saira EXATAMENTE plana).
struct LineWeights {
    int32_t first = 0, count = 0;
    float   w[6];
};
inline LineWeights line_weights(int32_t o, int32_t src_n, float scale) {
    LineWeights lw;
    float pos = (static_cast<float>(o) + 0.5f) / scale - 0.5f;
    int32_t lo = static_cast<int32_t>(kmath::floor(static_cast<double>(pos - 3.0f))) + 1;
    int32_t hi = static_cast<int32_t>(kmath::floor(static_cast<double>(pos + 3.0f)));
    float sum = 0;
    for (int32_t i = lo; i <= hi; ++i) {
        float wt = lanczos3(static_cast<float>(i) - pos);
        if (wt == 0) continue;
        lw.w[lw.count] = wt;
        if (lw.count == 0) lw.first = i;
        ++lw.count;
        sum += wt;
    }
    if (sum != 0) { float inv = 1.0f / sum; for (int k = 0; k < lw.count; ++k) lw.w[k] *= inv; }
    (void)src_n;
    return lw;
}

// Reamostragem Lanczos-3 separavel por um fator inteiro (2 ou 4).
// src_n e o tamanho de origem no eixo; dst_n = src_n * factor.
inline bool resample_axis(const float* src, int32_t src_n, int32_t lines, int32_t stride_in, int32_t stride_out,
                          int32_t factor, float* dst) {
    // src: lines linhas de src_n amostras (passo stride_in, em floats);
    // dst: lines linhas de src_n*factor amostras (passo stride_out).
    int32_t dst_n = src_n * factor;
    float scale = static_cast<float>(factor);
    for (int32_t o = 0; o < dst_n; ++o) {
        LineWeights lw = line_weights(o, src_n, scale);
        for (int32_t l = 0; l < lines; ++l) {
            const float* srow = src + static_cast<size_t>(l) * static_cast<size_t>(stride_in);
            float* drow = dst + static_cast<size_t>(l) * static_cast<size_t>(stride_out);
            float acc = 0;
            for (int k = 0; k < lw.count; ++k) {
                int32_t i = lw.first + k;
                if (i < 0) i = 0;
                if (i > src_n - 1) i = src_n - 1;   // espelho de borda (clamp)
                acc += srow[i] * lw.w[k];
            }
            drow[o] = acc;
        }
    }
    return true;
}

inline bool lanczos(const ImgF& src, int32_t factor, ImgF& dst) {
    if (!src.p || src.w <= 0 || src.h <= 0 || (factor != 2 && factor != 4)) return false;
    int32_t dw = src.w * factor, dh = src.h * factor;
    ImgF tmp;
    if (!dst.alloc(dw, dh) || !tmp.alloc(dw, src.h)) return false;
    // Passagem horizontal: trata cada canal separadamente (stride 3).
    for (int c = 0; c < 3; ++c) {
        // Extrai o canal para um plano temporario contiguo por linha.
        float* plane = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(src.w) * static_cast<size_t>(src.h)));
        float* plane2 = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(dw) * static_cast<size_t>(src.h)));
        float* plane3 = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(dw) * static_cast<size_t>(dh)));
        if (!plane || !plane2 || !plane3) { if (plane) kfree(plane); if (plane2) kfree(plane2); if (plane3) kfree(plane3); return false; }
        for (int32_t y = 0; y < src.h; ++y)
            for (int32_t x = 0; x < src.w; ++x)
                plane[static_cast<size_t>(y) * static_cast<size_t>(src.w) + static_cast<size_t>(x)] = src.at(x, y)[c];
        resample_axis(plane, src.w, src.h, src.w, dw, factor, plane2);
        // Passagem vertical: transpõe a lógica por coluna (stride = dw).
        // resample_axis opera sobre linhas; para colunas, tratamos cada coluna
        // como uma "linha" de comprimento src.h com passo dw.
        for (int32_t x = 0; x < dw; ++x) {
            // reúne a coluna em vetor contíguo
            float* col = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(src.h)));
            float* cold = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(dh)));
            if (!col || !cold) { if (col) kfree(col); if (cold) kfree(cold); kfree(plane); kfree(plane2); kfree(plane3); return false; }
            for (int32_t y = 0; y < src.h; ++y) col[y] = plane2[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)];
            resample_axis(col, src.h, 1, src.h, dh, factor, cold);
            for (int32_t y = 0; y < dh; ++y) plane3[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)] = cold[y];
            kfree(col); kfree(cold);
        }
        for (int32_t y = 0; y < dh; ++y)
            for (int32_t x = 0; x < dw; ++x)
                dst.at(x, y)[c] = plane3[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)];
        kfree(plane); kfree(plane2); kfree(plane3);
    }
    tmp.release();
    return true;
}

// ------------------------------------------------------- reducao de ruido leve
// Bilateral 3x3: peso espacial fixo (vizinho ortogonal 0.5, diagonal 0.25) x
// peso de alcance gaussiano na diferenca de luminancia. amount 0..100 mistura
// o resultado com o original. Aplicado ANTES do aumento para o ruido nao ser
// ampliado junto com o sinal.
inline void denoise_light(ImgF& im, float amount) {
    if (!im.p || amount <= 0) return;
    amount = clampf(amount, 0, 100) / 100.0f;
    float sigma_r = 0.08f;   // diferencas de luminancia acima disto sao "borda", nao ruido
    ImgF tmp;
    if (!tmp.alloc(im.w, im.h)) return;
    for (int32_t y = 0; y < im.h; ++y) {
        for (int32_t x = 0; x < im.w; ++x) {
            const float* c = im.at(x, y);
            float lum0 = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            float acc[3] = {0, 0, 0}, wsum = 0;
            for (int32_t dy = -1; dy <= 1; ++dy) {
                for (int32_t dx = -1; dx <= 1; ++dx) {
                    int32_t xx = x + dx, yy = y + dy;
                    if (xx < 0) xx = 0;
                    if (xx > im.w - 1) xx = im.w - 1;
                    if (yy < 0) yy = 0;
                    if (yy > im.h - 1) yy = im.h - 1;
                    const float* n = im.at(xx, yy);
                    float lum = 0.2126f * n[0] + 0.7152f * n[1] + 0.0722f * n[2];
                    float dl = lum - lum0;
                    float wr = static_cast<float>(kmath::exp(static_cast<double>(-(dl * dl) / (2.0f * sigma_r * sigma_r))));
                    float ws = (dx == 0 && dy == 0) ? 1.0f : ((dx == 0 || dy == 0) ? 0.5f : 0.25f);
                    float wgt = ws * wr;
                    wsum += wgt;
                    for (int k = 0; k < 3; ++k) acc[k] += n[k] * wgt;
                }
            }
            float* o = tmp.at(x, y);
            for (int k = 0; k < 3; ++k) o[k] = lerpf(c[k], acc[k] / wsum, amount);
        }
    }
    for (size_t i = 0, n = im.count() * 3; i < n; ++i) im.p[i] = tmp.p[i];
    tmp.release();
}

// ------------------------------------------------- nitidez guiada por borda
// Unsharp mask com peso pela magnitude do gradiente (Sobel na luminancia):
//   peso = smoothstep(t0, t1, |gradiente|)  -> 0 em area plana, 1 em borda.
//   saida = img + amount * peso * (img - borrao_caixa(img))
// Assim o afiamento nao cria textura em ceu/parede lisa nem halos fortes.
// amount 0..100 (tipico 30..60); t0/t1 sao limiares de gradiente em 0..1.
inline void sharpen_edge_guided(ImgF& im, float amount, float t0 = 0.02f, float t1 = 0.12f) {
    if (!im.p || amount <= 0) return;
    amount = clampf(amount, 0, 100) / 100.0f;
    ImgF blur;
    if (!blur.alloc(im.w, im.h)) return;
    // Borrao de caixa 3x3 separavel (duas passagens com soma corrida por linha).
    float* tmp = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(im.w > im.h ? im.w : im.h)));
    if (!tmp) { blur.release(); return; }
    for (int c = 0; c < 3; ++c) {
        for (int32_t y = 0; y < im.h; ++y) {
            float s = 0;
            for (int k = -1; k <= 1; ++k) { int32_t xx = k < 0 ? 0 : (k > im.w - 1 ? im.w - 1 : k); s += im.at(xx, y)[c]; }
            for (int32_t x = 0; x < im.w; ++x) {
                tmp[x] = s / 3.0f;
                int32_t xa = x + 2 < im.w ? x + 2 : im.w - 1, xb = x - 1 < 0 ? 0 : x - 1;
                s += im.at(xa, y)[c] - im.at(xb, y)[c];
            }
            for (int32_t x = 0; x < im.w; ++x) blur.at(x, y)[c] = tmp[x];
        }
        for (int32_t x = 0; x < im.w; ++x) {
            float s = 0;
            for (int k = -1; k <= 1; ++k) { int32_t yy = k < 0 ? 0 : (k > im.h - 1 ? im.h - 1 : k); s += blur.at(x, yy)[c]; }
            for (int32_t y = 0; y < im.h; ++y) {
                tmp[y] = s / 3.0f;
                int32_t ya = y + 2 < im.h ? y + 2 : im.h - 1, yb = y - 1 < 0 ? 0 : y - 1;
                s += blur.at(x, ya)[c] - blur.at(x, yb)[c];
            }
            for (int32_t y = 0; y < im.h; ++y) blur.at(x, y)[c] = tmp[y];
        }
    }
    kfree(tmp);
    for (int32_t y = 0; y < im.h; ++y) {
        for (int32_t x = 0; x < im.w; ++x) {
            auto lum_at = [&](int32_t xx, int32_t yy) {
                if (xx < 0) xx = 0;
                if (xx > im.w - 1) xx = im.w - 1;
                if (yy < 0) yy = 0;
                if (yy > im.h - 1) yy = im.h - 1;
                const float* q = im.at(xx, yy);
                return 0.2126f * q[0] + 0.7152f * q[1] + 0.0722f * q[2];
            };
            float gx = -lum_at(x - 1, y - 1) - 2 * lum_at(x - 1, y) - lum_at(x - 1, y + 1)
                       + lum_at(x + 1, y - 1) + 2 * lum_at(x + 1, y) + lum_at(x + 1, y + 1);
            float gy = -lum_at(x - 1, y - 1) - 2 * lum_at(x, y - 1) - lum_at(x + 1, y - 1)
                       + lum_at(x - 1, y + 1) + 2 * lum_at(x, y + 1) + lum_at(x + 1, y + 1);
            float mag = static_cast<float>(kmath::sqrt(static_cast<double>(gx * gx + gy * gy))) / 4.0f;
            float wgt = clampf((mag - t0) / (t1 - t0), 0, 1);
            wgt = wgt * wgt * (3 - 2 * wgt);   // smoothstep
            float* o = im.at(x, y);
            const float* b = blur.at(x, y);
            for (int k = 0; k < 3; ++k) o[k] = clampf(o[k] + amount * wgt * (o[k] - b[k]), 0, 1);
        }
    }
    blur.release();
}

// ------------------------------------------------------------------ pipeline
struct Options {
    int32_t factor = 2;        // 2 ou 4
    float   denoise = 25;      // 0..100 (0 = desligado)
    float   sharpen = 40;      // 0..100 (0 = desligado)
    float   edge_t0 = 0.02f;   // limiar inferior do gradiente
    float   edge_t1 = 0.12f;   // limiar superior do gradiente
};

inline bool upscale(const img::Image& src, const Options& opt, img::Image& dst) {
    if (!src.px || src.w <= 0 || src.h <= 0 || (opt.factor != 2 && opt.factor != 4)) return false;
    if (static_cast<int64_t>(src.w) * opt.factor > 16384 || static_cast<int64_t>(src.h) * opt.factor > 16384) return false;
    ImgF f, up;
    if (!from_image(src, f)) return false;
    if (opt.denoise > 0) denoise_light(f, opt.denoise);
    if (!lanczos(f, opt.factor, up)) { f.release(); return false; }
    if (opt.sharpen > 0) sharpen_edge_guided(up, opt.sharpen, opt.edge_t0, opt.edge_t1);
    bool ok = to_image(up, dst);
    f.release(); up.release();
    return ok;
}

// ------------------------------------------------------------------ metricas
// Erro quadratico medio por canal (0..65025) e PSNR em dB. PSNR >= 999 =
// imagens identicas. Medido sempre contra uma referencia conhecida (nos
// testes: a imagem original antes da reducao por media de area).
inline double mse(const img::Image& a, const img::Image& b) {
    if (!a.px || !b.px || a.w != b.w || a.h != b.h) return -1;
    double s = 0;
    size_t n = static_cast<size_t>(a.w) * static_cast<size_t>(a.h);
    for (size_t i = 0; i < n; ++i) {
        uint32_t x = a.px[i], y = b.px[i];
        for (int c = 0; c < 3; ++c) {
            double d = static_cast<double>(static_cast<int>((x >> (16 - 8 * c)) & 255) - static_cast<int>((y >> (16 - 8 * c)) & 255));
            s += d * d;
        }
    }
    return s / (static_cast<double>(n) * 3.0);
}
inline double psnr(const img::Image& a, const img::Image& b) {
    double m = mse(a, b);
    if (m < 0) return -1;
    if (m == 0) return 999.0;
    return 10.0 * kmath::log(65025.0 / m) / kmath::log(10.0);
}

// Reducao por media de area (referencia honesta para os testes): cada pixel
// de saida e a media exata do bloco correspondente da entrada.
inline bool downscale_area(const img::Image& src, int32_t factor, img::Image& dst) {
    if (!src.px || src.w <= 0 || src.h <= 0 || factor < 2 || src.w % factor != 0 || src.h % factor != 0) return false;
    const char* err = nullptr;
    if (!img::alloc(dst, src.w / factor, src.h / factor, &err)) return false;
    for (int32_t y = 0; y < dst.h; ++y) {
        for (int32_t x = 0; x < dst.w; ++x) {
            int64_t r = 0, g = 0, b = 0;
            for (int32_t yy = 0; yy < factor; ++yy)
                for (int32_t xx = 0; xx < factor; ++xx) {
                    uint32_t px = src.px[static_cast<size_t>(y * factor + yy) * static_cast<size_t>(src.w) + static_cast<size_t>(x * factor + xx)];
                    r += (px >> 16) & 255; g += (px >> 8) & 255; b += px & 255;
                }
            int64_t n = static_cast<int64_t>(factor) * factor;
            dst.px[static_cast<size_t>(y) * static_cast<size_t>(dst.w) + static_cast<size_t>(x)] =
                0xFF000000u | (static_cast<uint32_t>(r / n) << 16) | (static_cast<uint32_t>(g / n) << 8) | static_cast<uint32_t>(b / n);
        }
    }
    dst.format = "area";
    return true;
}

} // namespace upscale
