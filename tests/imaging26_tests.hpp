#pragma once
// v2.6 — testes quantitativos de kernel/photo/ciencia26.hpp. Cada teste
// mede contra uma verdade conhecida (imagem/trajetoria sintetica gerada
// aqui) e imprime os numeros, que vao para docs/ESTADO-v2.6.md.
#include "../kernel/photo/ciencia26.hpp"
#include "../kernel/photo/heal.hpp"
#include "../kernel/media/fx.hpp"
#include <cstdio>

namespace img26test {

struct Rng { uint64_t s; uint32_t u() { s = s * 6364136223846793005ULL + 1442695040888963407ULL; return static_cast<uint32_t>(s >> 33); }
    float f() { return (u() & 0xFFFFFF) / 16777216.0f; }
    float gauss() { float a = f() + 1e-7f, b = f(); return static_cast<float>(kmath::sqrt(-2.0 * kmath::log(a)) * kmath::cos(6.283185307179586 * b)); } };

inline bool nova(img::Image& im, int w, int h) { const char* e = nullptr; return img::alloc(im, w, h, &e); }
// contraste local: desvio medio da luminancia em blocos 16x16 (o que o CLAHE amplifica)
inline double contraste_local(const img::Image& im) {
    double tot = 0; int nb = 0;
    for (int by = 0; by + 16 <= im.h; by += 16) for (int bx = 0; bx + 16 <= im.w; bx += 16) {
        double s = 0, s2 = 0;
        for (int y = by; y < by + 16; ++y) for (int x = bx; x < bx + 16; ++x) { double v = ciencia::luma8(im.px[static_cast<size_t>(y) * im.w + x]); s += v; s2 += v * v; }
        double m = s / 256; tot += kmath::sqrt(s2 / 256 - m * m); ++nb;
    }
    return nb ? tot / nb : 0;
}
inline double desvio_luma(const img::Image& im) {
    double s = 0, s2 = 0; size_t n = static_cast<size_t>(im.w) * im.h;
    for (size_t i = 0; i < n; ++i) { double y = ciencia::luma8(im.px[i]); s += y; s2 += y * y; }
    double m = s / n; return kmath::sqrt(s2 / n - m * m);
}

inline void test_clahe() {
    img::Image a; nova(a, 160, 120); Rng r{7};
    // cena de baixo contraste: dois "objetos" em fundo nebuloso, faixa 100..150
    for (int y = 0; y < 120; ++y) for (int x = 0; x < 160; ++x) {
        int v = 110 + (x * 20) / 160 + static_cast<int>(r.f() * 6);
        if ((x - 50) * (x - 50) + (y - 60) * (y - 60) < 400) v += 14;
        if (x > 100 && x < 140 && y > 30 && y < 90) v -= 12;
        a.px[static_cast<size_t>(y) * 160 + x] = ciencia::rgb(v + 10, v, v - 14);
    }
    double d0 = contraste_local(a), g0 = desvio_luma(a);
    ciencia::clahe(a, 8, 3.0f);
    double d1 = contraste_local(a), g1 = desvio_luma(a);
    printf("  [imagem] CLAHE: contraste local %.2f -> %.2f (x%.2f); global %.1f -> %.1f\n", d0, d1, d1 / d0, g0, g1);
    CHECK(d1 > d0 * 2.0, "CLAHE: contraste local aumenta mais de 2x numa cena enevoada");
    CHECK(d1 < d0 * 3.6, "CLAHE: ganho limitado pelo clip (inclinacao maxima ~ clip) — nao estoura ruido");
    // cromaticidade preservada: R > G > B continua valendo (era quente, continua quente)
    int quentes = 0; for (size_t i = 0; i < 160u * 120u; ++i) { uint32_t p = a.px[i]; quentes += ciencia::R(p) >= ciencia::G(p) && ciencia::G(p) >= ciencia::B(p); }
    CHECK(quentes > 160 * 120 * 98 / 100, "CLAHE: aplica so na luminancia (cromaticidade preservada)");
    // imagem lisa: o limite de contraste impede amplificar ruido
    img::Image f; nova(f, 64, 64); for (size_t i = 0; i < 64u * 64u; ++i) f.px[i] = ciencia::rgb(128, 128, 128);
    ciencia::clahe(f, 8, 2.0f);
    int mn = 255, mx = 0; for (size_t i = 0; i < 64u * 64u; ++i) { int y = ciencia::luma8(f.px[i]); mn = y < mn ? y : mn; mx = y > mx ? y : mx; }
    CHECK(mx - mn <= 1, "CLAHE: area lisa continua lisa (sem amplificar ruido)");
    a.release(); f.release();
}

inline void test_branco() {
    // cena com refletancias aleatorias (media acromatica) sob iluminante quente
    img::Image a; nova(a, 128, 96); Rng r{11};
    const float* L = ciencia::srgb_lin();
    (void)L;
    const double ilu[3] = {1.30, 1.0, 0.62};   // ~3000 K em relacao a D65
    auto enc = [](double c) { if (c <= 0) return 0; if (c >= 1) return 255; double v = c <= 0.0031308 ? c * 12.92 : 1.055 * kmath::pow(c, 1 / 2.4) - 0.055; return static_cast<int>(v * 255 + 0.5); };
    for (int by = 0; by < 96; by += 8) for (int bx = 0; bx < 128; bx += 8) {
        double rf[3] = {0.05 + 0.6 * r.f(), 0.05 + 0.6 * r.f(), 0.05 + 0.6 * r.f()};
        for (int y = by; y < by + 8; ++y) for (int x = bx; x < bx + 8; ++x) {
            double t = 0.85 + 0.3 * r.f();   // sombreamento
            a.px[static_cast<size_t>(y) * 128 + x] = ciencia::rgb(enc(rf[0] * ilu[0] * t), enc(rf[1] * ilu[1] * t), enc(rf[2] * ilu[2] * t));
        }
    }
    double neutro[3] = {1, 1, 1};
    double e_sem = ciencia::erro_angular(ilu, neutro);
    for (int m = 0; m < 2; ++m) {
        ciencia::Ganhos g = ciencia::estimar_branco(a, m);
        double est[3] = {1.0 / g.r, 1.0 / g.g, 1.0 / g.b};
        double e = ciencia::erro_angular(est, ilu);
        printf("  [imagem] balanco de branco %s: erro angular %.2f graus (sem correcao: %.2f)\n", m ? "Gray-Edge" : "Shades-of-Gray", e, e_sem);
        CHECK(g.ok && e < 3.0, m ? "branco: Gray-Edge estima o iluminante com erro < 3 graus" : "branco: Shades-of-Gray estima o iluminante com erro < 3 graus");
    }
    ciencia::Ganhos g = ciencia::estimar_branco(a, 0);
    ciencia::aplicar_branco(a, g);
    double sr = 0, sb = 0; for (size_t i = 0; i < 128u * 96u; ++i) { sr += ciencia::R(a.px[i]); sb += ciencia::B(a.px[i]); }
    CHECK(sr / sb > 0.9 && sr / sb < 1.1, "branco: depois da correcao o vermelho medio ~ azul medio (neutro)");
    a.release();
}

inline void test_inpaint() {
    // textura listrada com ruido: a difusao vira cinza; o exemplar refaz as listras
    const int W = 96, H = 96;
    img::Image gt, ex, df; nova(gt, W, H); nova(ex, W, H); nova(df, W, H); Rng r{3};
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        int v = ((x / 4) & 1) ? 200 : 60; v += static_cast<int>(r.f() * 8) - 4;
        gt.px[static_cast<size_t>(y) * W + x] = ciencia::rgb(v, v - 20, v - 40);
    }
    uint8_t* m = static_cast<uint8_t*>(kmalloc(W * H));
    for (int i = 0; i < W * H; ++i) { m[i] = 0; ex.px[i] = df.px[i] = gt.px[i]; }
    for (int y = 38; y < 58; ++y) for (int x = 38; x < 58; ++x) { m[y * W + x] = 1; ex.px[y * W + x] = df.px[y * W + x] = 0xFFFF00FFu; }
    int nb = ciencia::inpaint_exemplar(ex, m, 9, 40);
    heal::inpaint(df, m, 8);
    double pe = ciencia::psnr(ex, gt, m), pd = ciencia::psnr(df, gt, m);
    printf("  [imagem] inpainting em textura: exemplar %.1f dB x difusao %.1f dB (%d blocos)\n", pe, pd, nb);
    CHECK(nb > 0 && pe > 22.0, "inpainting por exemplar: PSNR > 22 dB dentro do buraco (textura sintetizada)");
    CHECK(pe > pd + 8.0, "inpainting por exemplar: > 8 dB melhor que a difusao em textura");
    bool fora = true; for (int i = 0; i < W * H; ++i) if (!m[i] && ex.px[i] != gt.px[i]) fora = false;
    CHECK(fora, "inpainting: pixels fora da mascara intactos");
    bool cheio = true; for (int i = 0; i < W * H; ++i) if (ex.px[i] == 0xFFFF00FFu) cheio = false;
    CHECK(cheio, "inpainting: nenhum pixel da mascara ficou sem preencher");
    CHECK(ciencia::inpaint_exemplar(ex, m, 9, 40) > 0 && ciencia::inpaint_exemplar(ex, nullptr) == 0, "inpainting: entradas invalidas recusadas");
    kfree(m); gt.release(); ex.release(); df.release();
}

inline void test_cortes() {
    // 120 quadros 64x36: cenas A[0,30) B[30,60) (flash em 45) C[60,90), dissolve C->D em [90,105), D[105,120)
    const int W = 64, H = 36, N = 120;
    static uint32_t f[W * H];
    Rng r{5};
    auto cena = [&](int c, int x, int y, int t) -> uint32_t {
        static const int pal[4][3] = {{200, 60, 40}, {40, 160, 80}, {50, 70, 200}, {220, 210, 90}};
        int xx = x + t;   // panoramica de 1 px por quadro
        int tex = ((xx / 6 + y / 6) & 1) ? 30 : -30;
        return ciencia::rgb(pal[c][0] + tex, pal[c][1] + tex, pal[c][2] + tex);
    };
    ciencia::DetectorCortes det; det.reset();
    for (int t = 0; t < N; ++t) {
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
            uint32_t p;
            if (t < 30) p = cena(0, x, y, t);
            else if (t < 60) p = t == 45 ? ciencia::rgb(250, 250, 250) : cena(1, x, y, t);
            else if (t < 90) p = cena(2, x, y, t);
            else if (t < 105) { uint32_t a = cena(2, x, y, t), b = cena(3, x, y, t); int k = (t - 89) * 256 / 16;
                p = ciencia::rgb((static_cast<int>(ciencia::R(a)) * (256 - k) + static_cast<int>(ciencia::R(b)) * k) >> 8, (static_cast<int>(ciencia::G(a)) * (256 - k) + static_cast<int>(ciencia::G(b)) * k) >> 8, (static_cast<int>(ciencia::B(a)) * (256 - k) + static_cast<int>(ciencia::B(b)) * k) >> 8); }
            else p = cena(3, x, y, t);
            int n = static_cast<int>(r.f() * 10) - 5;   // ruido de sensor
            f[y * W + x] = ciencia::rgb(static_cast<int>(ciencia::R(p)) + n, static_cast<int>(ciencia::G(p)) + n, static_cast<int>(ciencia::B(p)) + n);
        }
        det.quadro(ciencia::assinatura(f, W, H));
    }
    det.quadro(ciencia::assinatura(f, W, H));   // empurra o ultimo candidato
    printf("  [video] cortes detectados:"); for (int i = 0; i < det.ncortes; ++i) printf(" %d", det.cortes[i]); printf(" (esperado: 30 60)\n");
    CHECK(det.ncortes == 2 && det.cortes[0] == 30 && det.cortes[1] == 60, "cortes de cena: precisao e revocacao 100% (2/2, quadro exato)");
    bool flash = true; for (int i = 0; i < det.ncortes; ++i) if (det.cortes[i] == 45 || det.cortes[i] == 46) flash = false;
    CHECK(flash, "cortes de cena: flash de 1 quadro rejeitado (nao e corte)");
    bool dis = true; for (int i = 0; i < det.ncortes; ++i) if (det.cortes[i] >= 90 && det.cortes[i] <= 105) dis = false;
    CHECK(dis, "cortes de cena: dissolve gradual nao vira corte seco falso");
    printf("  [video] transicoes graduais:"); for (int i = 0; i < det.ngrad; ++i) printf(" [%d..%d]", det.grad_ini[i], det.grad_fim[i]); printf(" (esperado ~[90..104])\n");
    CHECK(det.ngrad == 1 && det.grad_ini[0] >= 88 && det.grad_ini[0] <= 93 && det.grad_fim[0] >= 101 && det.grad_fim[0] <= 106, "cortes de cena: dissolve detectado como transicao gradual (twin comparison)");
}

inline void test_estabilizacao() {
    // trajetoria intencional (panoramica + balanco lento) + tremor gaussiano sigma = 3 px
    const int N = 300;
    static float tru[N], z[N], s[N], ma[N];
    Rng r{9};
    for (int k = 0; k < N; ++k) { tru[k] = 0.8f * k + 15.0f * static_cast<float>(kmath::sin(6.283185307179586 * k / 150.0)); z[k] = tru[k] + 3.0f * r.gauss(); }
    CHECK(ciencia::suavizar_rts(z, N, 0.002f, 9.0f, s), "estabilizacao: suavizador RTS executa");
    for (int k = 0; k < N; ++k) { double a = 0; int c = 0; for (int j = k - 7; j <= k + 7; ++j) if (j >= 0 && j < N) { a += z[j]; ++c; } ma[k] = static_cast<float>(a / c); }
    double e_raw = 0, e_rts = 0, e_ma = 0;
    for (int k = 10; k < N - 10; ++k) { e_raw += (z[k] - tru[k]) * (z[k] - tru[k]); e_rts += (s[k] - tru[k]) * (s[k] - tru[k]); e_ma += (ma[k] - tru[k]) * (ma[k] - tru[k]); }
    int m = N - 20; e_raw = kmath::sqrt(e_raw / m); e_rts = kmath::sqrt(e_rts / m); e_ma = kmath::sqrt(e_ma / m);
    printf("  [video] estabilizacao: tremor RMS %.2f px -> RTS %.2f px (media movel 15: %.2f px)\n", e_raw, e_rts, e_ma);
    CHECK(e_rts < e_raw * 0.35, "estabilizacao: RTS remove > 65% do tremor");
    CHECK(e_rts <= e_ma, "estabilizacao: RTS >= media movel (otimo para tremor gaussiano)");
    // fim a fim: quadros reais com tremor -> estimate_shift -> RTS
    const int W = 96, H = 72, PAD = 24;
    img::Image base; nova(base, W + 2 * PAD, H + 2 * PAD);
    for (int y = 0; y < base.h; ++y) for (int x = 0; x < base.w; ++x) { uint32_t v = (static_cast<uint32_t>(x * 37 + y * 91) * 2654435761u) >> 24; base.px[static_cast<size_t>(y) * base.w + x] = ciencia::rgb(static_cast<int>(v), static_cast<int>(v ^ 0x55), 128); }
    static uint32_t fa[W * H], fb[W * H];
    const int M = 60; static float zx[M], sx[M]; static int jx[M];
    float acc = 0; zx[0] = 0; int prevj = 0;
    for (int k = 0; k < M; ++k) {
        jx[k] = static_cast<int>(3.0f * r.gauss()); if (jx[k] > 6) jx[k] = 6; if (jx[k] < -6) jx[k] = -6;
        uint32_t* dst = (k & 1) ? fb : fa;
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) dst[y * W + x] = base.px[static_cast<size_t>(y + PAD) * base.w + x + PAD + jx[k]];
        if (k) {
            int32_t dx = 0, dy = 0; float cf = 0;
            vfx::estimate_shift((k & 1) ? fa : fb, dst, W, H, 8, dx, dy, cf);
            acc += static_cast<float>(-dx);   // conteudo andou -dx => camera andou +dx
            zx[k] = acc;
        }
        prevj = jx[k];
    }
    (void)prevj;
    ciencia::suavizar_rts(zx, M, 0.002f, 9.0f, sx);
    double raw = 0, res = 0; double m0 = 0, m1 = 0;
    for (int k = 0; k < M; ++k) { m0 += zx[k] - (jx[k] - jx[0]); m1 += sx[k]; }
    int certos = 0;
    for (int k = 1; k < M; ++k) certos += static_cast<int>(zx[k]) == jx[k] - jx[0];
    for (int k = 0; k < M; ++k) { double cam = jx[k] - jx[0]; double corr = sx[k] - zx[k]; double final = cam + corr - (m1 / M); raw += cam * cam; res += final * final; }
    (void)m0;
    raw = kmath::sqrt(raw / M); res = kmath::sqrt(res / M);
    printf("  [video] fim a fim: deslocamento medido exato em %d/%d quadros; tremor %.2f px -> %.2f px apos estabilizar\n", certos, M - 1, raw, res);
    CHECK(certos >= M - 3, "estabilizacao: estimate_shift mede o deslocamento exato (+-0 px)");
    CHECK(res < raw * 0.35, "estabilizacao fim a fim: tremor residual < 35% do original");
    base.release();
}

inline void test_imaging26() {
    test_clahe();
    test_branco();
    test_inpaint();
    test_cortes();
    test_estabilizacao();
}

} // namespace img26test
