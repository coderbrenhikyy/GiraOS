#pragma once
#include "../include/types.hpp"

// Matematica de ponto flutuante freestanding (sem libm): usada pelos
// decodificadores de audio (IMDCT, sintese polifasica, FFT do espectro).
// v4.1: blindada contra NaN, +/-Inf, dominios invalidos e conversoes fora de faixa (sem UB/travamentos).
namespace kmath {
constexpr double PI = 3.14159265358979323846;

inline uint64_t double_bits(double x) { return __builtin_bit_cast(uint64_t, x); }
inline uint32_t float_bits(float x)   { return __builtin_bit_cast(uint32_t, x); }

inline bool is_nan(double x) {
    uint64_t b = double_bits(x);
    return ((b >> 52) & 0x7FFULL) == 0x7FFULL && (b & 0xFFFFFFFFFFFFFULL) != 0;
}
inline bool is_inf(double x) {
    uint64_t b = double_bits(x);
    return ((b >> 52) & 0x7FFULL) == 0x7FFULL && (b & 0xFFFFFFFFFFFFFULL) == 0;
}
inline bool is_finite(double x) {
    return ((double_bits(x) >> 52) & 0x7FFULL) != 0x7FFULL;
}
inline bool is_nan_f(float x) {
    uint32_t b = float_bits(x);
    return ((b >> 23) & 0xFFu) == 0xFFu && (b & 0x7FFFFFu) != 0;
}
inline bool is_finite_f(float x) {
    return ((float_bits(x) >> 23) & 0xFFu) != 0xFFu;
}

inline double safe_div(double num, double den, double fallback = 0.0) {
    if (!is_finite(num) || !is_finite(den) || den == 0.0) return fallback;
    double r = num / den;
    return is_finite(r) ? r : fallback;
}

inline double fabs(double x) {
    if (is_nan(x)) return 0.0;
    return __builtin_bit_cast(double, double_bits(x) & 0x7FFFFFFFFFFFFFFFULL);
}

inline double sqrt(double x) {
    if (is_nan(x) || x <= 0.0) return 0.0;
    if (is_inf(x)) return x;
#if defined(__x86_64__)
    double r;
    asm("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
#elif defined(__aarch64__)
    double r;
    asm("fsqrt %d0, %d1" : "=w"(r) : "w"(x));
    return r;
#else
    double r = x > 1.0 ? x : 1.0;
    for (int i = 0; i < 60; ++i) {
        if (r == 0.0) return 0.0;
        r = 0.5 * (r + x / r);
    }
    return r;
#endif
}

inline double floor(double x) {
    // Qualquer double com |x| >= 2^52 ja e inteiro exato; NaN/Inf retornam sem cast para int64_t (evita UB).
    if (!is_finite(x) || x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
    int64_t i = static_cast<int64_t>(x);
    double d = static_cast<double>(i);
    return (d > x) ? d - 1.0 : d;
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
    if (!is_finite(x) || fabs(x) > 1e15) return 0.0;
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
inline double cos(double x) {
    if (!is_finite(x) || fabs(x) > 1e15) return 0.0;
    return sin(x + PI / 2);
}

// exp: 2^k * e^r com |r| <= ln2/2.
inline double exp(double x) {
    if (is_nan(x)) return 0.0;
    if (x > 700.0) return 1e300;
    if (x < -700.0) return 0.0;
    constexpr double LN2 = 0.69314718055994530942;
    double k = floor(x / LN2 + 0.5);
    double r = x - k * LN2;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i < 20; ++i) { term *= r / i; sum += term; }
    int64_t ki = static_cast<int64_t>(k);
    double p = 1.0;
    double b = ki >= 0 ? 2.0 : 0.5;
    for (int64_t n = ki >= 0 ? ki : -ki; n; n >>= 1, b *= b) if (n & 1) p *= b;
    return sum * p;
}

// log: separa mantissa/expoente e usa atanh: ln(m) = 2*atanh((m-1)/(m+1)).
inline double log(double x) {
    if (is_nan(x) || x <= 0.0) return -1e300;
    if (is_inf(x)) return 1e300;
    int e = 0;
    int guard = 0;
    while (x > 2.0 && guard < 2048) { x *= 0.5; ++e; ++guard; }
    while (x < 1.0 && guard < 2048) { x *= 2.0; --e; ++guard; }
    double s = (x - 1.0) / (x + 1.0), s2 = s * s, term = s, sum = 0.0;
    for (int i = 1; i < 60; i += 2) { sum += term / i; term *= s2; }
    return 2.0 * sum + e * 0.69314718055994530942;
}

inline double pow(double b, double e) {
    if (is_nan(b) || is_nan(e)) return 0.0;
    if (e == 0.0) return 1.0;
    if (b == 0.0) return 0.0;
    if (is_inf(e)) {
        double ab = fabs(b);
        if (ab == 1.0) return 1.0;
        return ((ab > 1.0) == (e > 0.0)) ? 1e300 : 0.0;
    }
    if (is_inf(b)) {
        if (e < 0.0) return 0.0;
        double ie = floor(e);
        bool neg_odd = (b < 0.0 && ie == e && fabs(ie) < 4503599627370496.0 && (static_cast<int64_t>(ie) & 1));
        return neg_odd ? -1e300 : 1e300;
    }
    if (b < 0.0) {
        double ie = floor(e);
        double r = exp(e * log(-b));
        bool odd = (ie == e && fabs(ie) < 4503599627370496.0 && (static_cast<int64_t>(ie) & 1));
        return odd ? -r : r;
    }
    return exp(e * log(b));
}

// atan com reducao de faixa: |x|>1 -> pi/2 - atan(1/x); |x|>tan(pi/12) ->
// identidade da soma com pi/6; resto pela serie de Taylor ate x^11
// (|x| <= 0,268 -> erro < 1e-8 rad). Usado em geodesia (clima) e graficos.
inline double atan(double x) {
    if (is_nan(x)) return 0.0;
    if (is_inf(x)) return x > 0.0 ? PI / 2 : -PI / 2;
    bool neg = x < 0.0; if (neg) x = -x;
    bool inv = x > 1.0; if (inv) x = 1.0 / x;
    double off = 0.0;
    constexpr double T15 = 0.26794919243112270;   // tan(pi/12)
    constexpr double R3 = 0.57735026918962576;    // 1/sqrt(3) = tan(pi/6)
    if (x > T15) { x = (x - R3) / (1.0 + R3 * x); off = PI / 6; }
    double x2 = x * x;
    double r = x * (1.0 - x2 * (1.0 / 3 - x2 * (1.0 / 5 - x2 * (1.0 / 7 - x2 * (1.0 / 9 - x2 / 11)))));
    r += off;
    if (inv) r = PI / 2 - r;
    return neg ? -r : r;
}
inline double atan2(double y, double x) {
    if (is_nan(y) || is_nan(x)) return 0.0;
    if (is_inf(x)) {
        if (x > 0.0) return is_inf(y) ? (y > 0.0 ? PI / 4 : -PI / 4) : 0.0;
        return is_inf(y) ? (y > 0.0 ? 3.0 * PI / 4 : -3.0 * PI / 4) : (y < 0.0 ? -PI : PI);
    }
    if (is_inf(y)) return y > 0.0 ? PI / 2 : -PI / 2;
    if (x > 0.0) return atan(y / x);
    if (x < 0.0) return y >= 0.0 ? atan(y / x) + PI : atan(y / x) - PI;
    return y > 0.0 ? PI / 2 : (y < 0.0 ? -PI / 2 : 0.0);
}

inline int16_t clip16(int32_t v) { return static_cast<int16_t>(v > 32767 ? 32767 : (v < -32768 ? -32768 : v)); }
inline int16_t clip16f(float v) {
    if (is_nan_f(v)) return 0;
    float s = v * 32768.0f;
    if (s >= 32767.0f) return 32767;
    if (s <= -32768.0f) return -32768;
    return static_cast<int16_t>(s >= 0.0f ? s + 0.5f : s - 0.5f);
}

// FFT complexa radix-2 in-place (n potencia de 2).
inline void fft(float* re, float* im, int n, bool inverse = false) {
    if (!re || !im || n <= 1 || (n & (n - 1)) != 0) return;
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
