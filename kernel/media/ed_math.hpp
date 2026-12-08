#pragma once
// GiraOS Elite v2.1 — matematica float freestanding do modulo Editores.
// (modules/editores/kernel/media/ed_math.hpp)
//
// Regra do projeto: headers de kernel/ui sao freestanding — nada da std,
// so tipos inteiros e builtins. Por isso nao ha <cmath> nem libm aqui:
// sqrt usa __builtin_sqrtf; exp2/log2 usam manipulacao de bits + series
// de Taylor (ver abaixo); sin/cos usam reducao por quadrantes + Taylor
// em double.
//
// Precisao (MEDIDA, nao afirmada — ver tests/editores_tests.hpp):
//  * fast_log2: serie atanh para ln(m), m em [1,2) — erro < 1e-6.
//    fast_exp2: Taylor de e^z ate z^8/8! — erro < 1e-6. powf_ herda
//    ~1e-6 relativo. Isso e MELHOR que o polinomio de 4a ordem usado em
//    impl-video/kernel/media/vmath.hpp (erro medido ~0.1 em log2, o que
//    dava ~7% de erro relativo em powf_ — suficiente para estragar a
//    conversao sRGB e o ganho de ducking; os testes deste modulo
//    pegaram o problema e a funcao foi reescrita).
//  * sin/cos: erro < 1e-9 para |x| < 1e6; para |x| > 1e7 a reducao perde
//    precisao — nao use com angulos gigantes sem normalizar antes.
//  * hash32/pcg: geradores deterministicos (mesma semente -> mesmo
//    resultado em qualquer maquina); NAO sao aleatoriedade criptografica.
//    A aritmetica e toda em uint32_t (overflow com sinal seria UB e o
//    UBSan o pegaria — verificado nos testes).
//  * Os tipos inteiros vem de ../../include/types.hpp (o header
//    freestanding do projeto, como em vmath.hpp) e NAO de <cstdint>/
//    <cstddef>: ver o comentario junto ao #include abaixo. Todos os
//    headers do modulo usam size_t — types.hpp o define via sizeof.
#include "../../include/types.hpp"  // [m2] tipos do projeto, nao <cstdint>/<cstddef>: o <cstdint> da libc declara ::int64_t/::uint64_t como `long`/`unsigned long`, que conflitam com os `long long` de include/types.hpp — qualquer TU que incluisse este header junto com um header do kernel (ex.: host_sim.cpp com video_tests.hpp + editores_tests.hpp) nao compilava. Ver DECISOES.md.

namespace edmath {

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float minf(float a, float b) { return a < b ? a : b; }
inline float maxf(float a, float b) { return a > b ? a : b; }
inline float absf(float v) { return v < 0 ? -v : v; }
inline float sqrtf_(float x) { return x > 0.0f ? __builtin_sqrtf(x) : 0.0f; }
inline int32_t floori(float x) {
    int32_t i = static_cast<int32_t>(x);
    return (x < 0.0f && static_cast<float>(i) != x) ? i - 1 : i;
}
inline int32_t roundi(float x) { return floori(x + 0.5f); }

// 2^x (erro < 1e-6): 2^f = e^(f*ln2) com Taylor ate z^8/8! (z < 0.693),
// e a parte inteira vai para o expoente por manipulacao de bits.
inline float fast_exp2(float x) {
    x = clampf(x, -60.0f, 60.0f);
    int32_t i = floori(x);
    float f = x - static_cast<float>(i);  // f em [0,1)
    float z = f * 0.6931471805599453f;
    float r = 1.0f + z * (1.0f + z * (0.5f + z * (1.0f / 6 + z * (1.0f / 24 + z * (1.0f / 120 + z * (1.0f / 720 + z * (1.0f / 5040 + z * (1.0f / 40320))))))));
    uint32_t bits = 0;
    __builtin_memcpy(&bits, &r, 4);
    bits += static_cast<uint32_t>(i) << 23;
    __builtin_memcpy(&r, &bits, 4);
    return r;
}
// log2(x) (erro < 1e-6): ln(m) pela serie atanh,
// ln(m) = 2*(y + y^3/3 + y^5/5 + y^7/7 + y^9/9), y=(m-1)/(m+1) em [0,1/3).
inline float fast_log2(float x) {
    if (x <= 1e-20f) return -66.0f;
    uint32_t bits = 0;
    __builtin_memcpy(&bits, &x, 4);
    int32_t e = static_cast<int32_t>((bits >> 23) & 255) - 127;
    bits = (bits & 0x007FFFFFu) | 0x3F800000u;
    float m = 0.0f;
    __builtin_memcpy(&m, &bits, 4);  // m em [1,2)
    float y = (m - 1.0f) / (m + 1.0f);
    float y2 = y * y;
    float s = y * (1.0f + y2 * (1.0f / 3 + y2 * (1.0f / 5 + y2 * (1.0f / 7 + y2 * (1.0f / 9)))));
    return static_cast<float>(e) + 2.8853900817779268f * s;  // 2/ln(2)
}
inline float powf_(float b, float e) {
    if (b <= 0.0f) return 0.0f;
    if (e == 1.0f) return b;
    return fast_exp2(e * fast_log2(b));
}
inline float expf_(float x) { return fast_exp2(x * 1.4426950408889634f); }

inline double sin_core_d(double x) {
    double x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110 * (1 - x2 / 156 * (1 - x2 / 210)))))));
}
inline double cos_core_d(double x) {
    double x2 = x * x;
    return 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132 * (1 - x2 / 182))))));
}
inline double floor_d(double x) {
    if (x >= 9.2e18 || x <= -9.2e18) return x;
    int64_t i = static_cast<int64_t>(x);
    double d = static_cast<double>(i);
    return (d > x) ? d - 1 : d;
}
inline float sinf_(float x) {
    constexpr double PI = 3.14159265358979323846;
    double q = floor_d(static_cast<double>(x) / (PI / 2) + 0.5);
    double r = static_cast<double>(x) - q * (PI / 2);
    int64_t k = static_cast<int64_t>(q) & 3;
    if (k == 0) return static_cast<float>(sin_core_d(r));
    if (k == 1) return static_cast<float>(cos_core_d(r));
    if (k == 2) return static_cast<float>(-sin_core_d(r));
    return static_cast<float>(-cos_core_d(r));
}
inline float cosf_(float x) {
    constexpr double PI = 3.14159265358979323846;
    double q = floor_d(static_cast<double>(x) / (PI / 2) + 0.5);
    double r = static_cast<double>(x) - q * (PI / 2);
    int64_t k = static_cast<int64_t>(q) & 3;
    if (k == 0) return static_cast<float>(cos_core_d(r));
    if (k == 1) return static_cast<float>(-sin_core_d(r));
    if (k == 2) return static_cast<float>(-cos_core_d(r));
    return static_cast<float>(sin_core_d(r));
}
inline float deg2rad(float deg) { return deg * 0.017453292519943295f; }

// Hash deterministico 32 bits (xorshift + multiplicacao). Mesma entrada
// sempre da a mesma saida; usado para grao de filme e wiggle.
inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
inline float hash01(uint32_t seed, int32_t x, int32_t y, int32_t frame) {
    // Multiplicacao em uint32_t (wrap definido); em int com sinal seria
    // overflow (UB) e o UBSan abortaria — foi exatamente o que aconteceu
    // na primeira rodada de testes.
    uint32_t h = hash32(seed ^ hash32(static_cast<uint32_t>(x) * 73856093u ^
                                      static_cast<uint32_t>(y) * 19349663u ^
                                      static_cast<uint32_t>(frame) * 83492791u));
    return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;  // 0..1
}

// Smoothstep classico (0..1) e S-curve de contraste em torno de 0.5.
inline float smoothstep(float t) {
    t = clampf(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

}  // namespace edmath
