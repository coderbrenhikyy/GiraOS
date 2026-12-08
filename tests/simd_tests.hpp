#pragma once
// v1.3: caminhos AVX2 de ui/pixel_ops.hpp. Cada rotina e comparada bit a bit
// com a referencia escalar (pix::blend) e com o caminho SSE2 (AVX2 desligado),
// em tamanhos de 0 a 300 pixels, ponteiros desalinhados e alfas 0..255. Mede
// tambem o ganho (so informativo: depende da CPU do hospedeiro).

namespace simd_t {
inline uint32_t rnd(uint64_t& s) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return static_cast<uint32_t>(s); }

// Ciclos do contador de tempo da CPU (o relogio do simulador e virtual).
template <class F> double cycles(F&& f, int reps) {
    uint64_t t0 = __builtin_ia32_rdtsc();
    for (int r = 0; r < reps; ++r) f();
    return static_cast<double>(__builtin_ia32_rdtsc() - t0);
}
// Vetor minimo (este arquivo e incluido dentro de um namespace: sem <vector>).
struct Buf {
    uint32_t* p = nullptr; size_t n = 0;
    explicit Buf(size_t k) : p(static_cast<uint32_t*>(malloc(k * 4))), n(k) { memset(p, 0, k * 4); }
    ~Buf() { free(p); }
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf& o) { memcpy(p, o.p, n * 4); return *this; }
    bool operator!=(const Buf& o) const { return memcmp(p, o.p, n * 4) != 0; }
    uint32_t& operator[](size_t i) { return p[i]; }
    uint32_t* data() { return p; }
    size_t size() const { return n; }
    uint32_t* begin() { return p; }
    uint32_t* end() { return p + n; }
};
} // namespace simd_t

void test_simd() {
    using namespace simd_t;
#if defined(GIRA_AVX2)
    cpu::detect(false);                       // os testes unitarios rodam antes do hal::init
    const bool hw = cpu::features().avx2;
    printf("  CPU do hospedeiro: %s\n", hw ? "com AVX2 (o caminho novo roda)" : "sem AVX2 (so a equivalencia SSE2/escalar e testada)");
    Buf base(400), a1(400), a2(400), ref(400), src(400);
    uint64_t seed = 0x9E3779B97F4A7C15ULL;
    int bad_span = 0, bad_over = 0, bad_fill = 0, bad_diff = 0, cases = 0;
    static const uint32_t ALPHAS[] = {0u, 1u, 77u, 128u, 200u, 254u, 255u};
    for (uint32_t alpha : ALPHAS) {
        for (size_t n = 0; n <= 300; n += (n < 40 ? 1 : 13)) {
            for (size_t off = 0; off < 3; ++off) {
                for (auto& v : base) v = rnd(seed);
                for (auto& v : src) v = rnd(seed);
                uint32_t c = rnd(seed);
                ++cases;
                // blend_span: escalar x AVX2 x SSE2
                for (size_t i = 0; i < 400; ++i) ref[i] = (i >= off && i < off + n) ? (alpha >= 255 ? c | 0xFF000000u : alpha == 0 ? base[i] : pix::blend(base[i], c, alpha)) : base[i];
                a1 = base; a2 = base;
                pix::avx2::enabled() = true;  pix::blend_span(a1.data() + off, c, alpha, n);
                pix::avx2::enabled() = false; pix::blend_span(a2.data() + off, c, alpha, n);
                if (a1 != ref || a2 != ref) ++bad_span;
                // blend_over
                for (size_t i = 0; i < 400; ++i) ref[i] = (i >= off && i < off + n) ? pix::blend(src[i], c, alpha) : base[i];
                a1 = base; a2 = base;
                pix::avx2::enabled() = true;  pix::blend_over(a1.data() + off, src.data() + off, c, alpha, n);
                pix::avx2::enabled() = false; pix::blend_over(a2.data() + off, src.data() + off, c, alpha, n);
                if (a1 != ref || a2 != ref) ++bad_over;
                // fill
                for (size_t i = 0; i < 400; ++i) ref[i] = (i >= off && i < off + n) ? c : base[i];
                a1 = base; a2 = base;
                pix::avx2::enabled() = true;  pix::fill(a1.data() + off, c, n);
                pix::avx2::enabled() = false; pix::fill(a2.data() + off, c, n);
                if (a1 != ref || a2 != ref) ++bad_fill;
                // first_diff / last_diff com 0, 1 ou 2 diferencas em posicoes aleatorias
                a1 = base; a2 = base;
                size_t p1 = n ? rnd(seed) % n : 0, p2 = n ? rnd(seed) % n : 0;
                int kind = static_cast<int>(rnd(seed) % 3);
                if (n && kind >= 1) a2[off + p1] ^= 1u << (rnd(seed) % 32);
                if (n && kind == 2) a2[off + p2] ^= 0x80000000u;
                size_t f0 = 0; while (f0 < n && a1[off + f0] == a2[off + f0]) ++f0;
                size_t l0 = n; while (l0 > f0 && a1[off + l0 - 1] == a2[off + l0 - 1]) --l0;
                pix::avx2::enabled() = true;
                size_t fa = pix::first_diff(a1.data() + off, a2.data() + off, n), la = pix::last_diff(a1.data() + off, a2.data() + off, fa, n);
                pix::avx2::enabled() = false;
                size_t fs = pix::first_diff(a1.data() + off, a2.data() + off, n), ls = pix::last_diff(a1.data() + off, a2.data() + off, fs, n);
                if (fa != f0 || fs != f0 || la != l0 || ls != l0) ++bad_diff;
            }
        }
    }
    pix::avx2::enabled() = true;
    auto msg = [&](char* m, const char* what) {
        m[0] = '\0';
        kstd::strcat_safe(m, what, 128);
        kstd::strcat_safe(m, " AVX2 = SSE2 = escalar em ", 128);
        kstd::cat_u64(m, static_cast<uint64_t>(cases), 128);
        kstd::strcat_safe(m, " casos", 128);
        return m;
    };
    char m[128];
    CHECK(bad_span == 0, msg(m, "blend_span"));
    CHECK(bad_over == 0, msg(m, "blend_over"));
    CHECK(bad_fill == 0, msg(m, "fill"));
    CHECK(bad_diff == 0, msg(m, "first_diff/last_diff"));
    if (hw) {
        // Medicao (informativa): uma tela 1920x1080 de mistura e de comparacao.
        Buf fb(1920 * 1080), bg(1920 * 1080), cp(1920 * 1080);
        for (auto& v : bg) v = rnd(seed);
        cp = bg;
        volatile size_t sink = 0;
        auto blend_run = [&] { pix::blend_over(fb.data(), bg.data(), 0x203040u, 150, fb.size()); };
        auto diff_run = [&] { sink = sink + pix::first_diff(bg.data(), cp.data(), bg.size()); };
        pix::avx2::enabled() = false;
        double s1 = cycles(blend_run, 40), s2 = cycles(diff_run, 40);
        pix::avx2::enabled() = true;
        double v1 = cycles(blend_run, 40), v2 = cycles(diff_run, 40);
        const double px = 40.0 * 1920 * 1080;
        printf("  1920x1080 x 40 (ciclos/pixel): mistura SSE2 %.2f, AVX2 %.2f (%.2fx); comparacao SSE2 %.2f, AVX2 %.2f (%.2fx)\n",
               s1 / px, v1 / px, s1 / v1, s2 / px, v2 / px, s2 / v2);
        CHECK(v1 > 0 && v2 > 0, "medicao AVX2 executada");
    }
#else
    CHECK(true, "AVX2 nao se aplica nesta arquitetura");
#endif
}

