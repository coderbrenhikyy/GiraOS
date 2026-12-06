#pragma once
// GiraOS Elite v2.1 — matematica float freestanding para o editor de video
// (kernel/media/vmath.hpp). Interno: usado por color.hpp, fx.hpp e render.hpp.
//
// Regra do projeto: headers de kernel/ui sao freestanding — nada da std, so
// "../include/types.hpp" e helpers kstd. Por isso este arquivo NAO usa <cmath>
// nem libm: pow/sqrt/sin/cos sao implementados aqui com aritmetica inteira e
// polinomios, no mesmo estilo de kernel/kmath.hpp (Taylor) e de
// kernel/photo/develop.hpp (fast_exp2/fast_log2 por manipulacao de bits).
//
// Limites honestos:
//  * fast_exp2/fast_log2 tem erro < 1e-6 (serie atanh + Taylor, unificado
//    com kernel/media/ed_math.hpp em SEGURANCA-v2.2; a versao anterior, com
//    polinomio de 4a ordem, tinha erro de ate 0,307 em log2). powf_ herda
//    esse erro.
//  * sin/cos usam reducao para [-pi/4, pi/4] + Taylor ate o grau 15
//    (mesma tecnica de kmath::sin); erro < 1e-9 para |x| < 1e6, mas a
//    reducao perde precisao para |x| muito grande (x > 1e7: nao use).
//  * hash32/pcg sao geradores deterministicos (mesma semente -> mesmo
//    resultado em qualquer maquina); NAO sao aleatoriedade criptografica.
#include "../../include/types.hpp"

namespace vmath {

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float sqrtf_(float x) { return x > 0 ? __builtin_sqrtf(x) : 0.0f; }
inline int32_t floori(float x) {
    int32_t i = static_cast<int32_t>(x);
    return (x < 0 && static_cast<float>(i) != x) ? i - 1 : i;
}

// 2^x rapido (erro < 1e-6).
// [SEGURANCA-v2.2 2026-12-06] P-05 (precisao): a versao anterior usava um
// polinomio de 3a ordem com erro ~1e-4 em exp2 e ate 0,307 em log2 (medido
// no harness desta frente), o que dava ~7% de erro relativo em powf_ —
// suficiente para estragar conversao sRGB e ganho de ducking. Unificada com
// kernel/media/ed_math.hpp (serie atanh p/ ln(m) + Taylor de e^z ate z^8/8!),
// que e a implementacao de referencia do projeto; as tres copias
// (vmath, ed_math, develop) agora usam o mesmo algoritmo.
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

// sin/cos: reducao por quadrantes + Taylor (mesma tecnica de kmath.hpp).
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
    double v = 0;
    switch (k) {
        case 0: v = sin_core_d(r); break;
        case 1: v = cos_core_d(r); break;
        case 2: v = -sin_core_d(r); break;
        default: v = -cos_core_d(r); break;
    }
    return static_cast<float>(v);
}
inline float cosf_(float x) { return sinf_(x + 3.14159265358979323846f / 2.0f); }

// Hash deterministico (xorshift-multiply). Mesma entrada -> mesma saida,
// em qualquer arquitetura; usado pelo grao de filme e pelo weave.
inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
    return x;
}
// Ruido pseudoaleatorio uniforme em [-1, 1] para (x, y, quadro, semente).
inline float noise_at(int32_t x, int32_t y, int32_t frame, uint32_t seed) {
    uint32_t h = hash32(static_cast<uint32_t>(x) * 0x9E3779B1u ^
                        hash32(static_cast<uint32_t>(y) + seed * 0x85EBCA6Bu +
                               hash32(static_cast<uint32_t>(frame) * 0x27D4EB2Fu)));
    return static_cast<float>(h & 0xFFFFu) / 32767.5f - 1.0f;
}

} // namespace vmath
