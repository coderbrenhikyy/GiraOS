#pragma once
#include "../include/types.hpp"

// Matematica de ponto flutuante freestanding (sem libm): usada pelos
// decodificadores de audio (IMDCT, sintese polifasica, FFT do espectro).
namespace kmath {
constexpr double PI = 3.14159265358979323846;

inline double fabs(double x) { return x < 0 ? -x : x; }

inline double sqrt(double x) {
    if (x <= 0) return 0;
#if defined(__x86_64__)
    double r;
    asm("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
#elif defined(__aarch64__)
    double r;
    asm("fsqrt %d0, %d1" : "=w"(r) : "w"(x));
    return r;
#else
    double r = x > 1 ? x : 1;
    for (int i = 0; i < 60; ++i) r = 0.5 * (r + x / r);
    return r;
#endif
}

inline double floor(double x) {
    if (x >= 9.2e18 || x <= -9.2e18) return x;
    int64_t i = static_cast<int64_t>(x);
    double d = static_cast<double>(i);
    return (d > x) ? d - 1 : d;
}

// sin/cos: reducao para [-pi/4, pi/4] + polinomios de Taylor ate o grau 15.
inline double sin_core(double x) {
    double x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110 * (1 - x2 / 156 * (1 - x2 / 210)))))));
}
inline double cos_core(double x) {
    double x2 = x * x;
    return 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132 * (1 - x2 / 182))))));
}
inline double sin(double x) {
    double q = floor(x / (PI / 2) + 0.5);
    double r = x - q * (PI / 2);
    int64_t k = static_cast<int64_t>(q) & 3;
    switch (k) {
        case 0: return sin_core(r);
        case 1: return cos_core(r);
        case 2: return -sin_core(r);
        default: return -cos_core(r);
    }
}
inline double cos(double x) { return sin(x + PI / 2); }

// exp: 2^k * e^r com |r| <= ln2/2.
inline double exp(double x) {
    if (x > 700) return 1e300;
    if (x < -700) return 0;
    constexpr double LN2 = 0.69314718055994530942;
    double k = floor(x / LN2 + 0.5);
    double r = x - k * LN2;
    double term = 1, sum = 1;
    for (int i = 1; i < 20; ++i) { term *= r / i; sum += term; }
    int64_t ki = static_cast<int64_t>(k);
    double p = 1;
    double b = ki >= 0 ? 2.0 : 0.5;
    for (int64_t n = ki >= 0 ? ki : -ki; n; n >>= 1, b *= b) if (n & 1) p *= b;
    return sum * p;
}

// log: separa mantissa/expoente e usa atanh: ln(m) = 2*atanh((m-1)/(m+1)).
inline double log(double x) {
    if (x <= 0) return -1e300;
    int e = 0;
    while (x > 2) { x *= 0.5; ++e; }
    while (x < 1) { x *= 2; --e; }
    double s = (x - 1) / (x + 1), s2 = s * s, term = s, sum = 0;
    for (int i = 1; i < 60; i += 2) { sum += term / i; term *= s2; }
    return 2 * sum + e * 0.69314718055994530942;
}

inline double pow(double b, double e) {
    if (b == 0) return e == 0 ? 1 : 0;
    if (b < 0) {
        double ie = floor(e);
        double r = exp(e * log(-b));
        return (ie == e && (static_cast<int64_t>(ie) & 1)) ? -r : r;
    }
    return exp(e * log(b));
}

inline int16_t clip16(int32_t v) { return static_cast<int16_t>(v > 32767 ? 32767 : (v < -32768 ? -32768 : v)); }
inline int16_t clip16f(float v) {
    float s = v * 32768.0f;
    if (s >= 32767.0f) return 32767;
    if (s <= -32768.0f) return -32768;
    return static_cast<int16_t>(s >= 0 ? s + 0.5f : s - 0.5f);
}

// FFT complexa radix-2 in-place (n potencia de 2).
inline void fft(float* re, float* im, int n, bool inverse = false) {
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = 2 * PI / len * (inverse ? 1 : -1);
        float wr = static_cast<float>(cos(ang)), wi = static_cast<float>(sin(ang));
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; ++k) {
                int a = i + k, b = a + len / 2;
                float tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
}
} // namespace kmath

