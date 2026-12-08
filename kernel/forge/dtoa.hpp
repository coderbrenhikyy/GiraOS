#pragma once
#include "../../include/types.hpp"

// Conversao double -> decimal mais curta que retorna o mesmo valor
// (algoritmo de Steele-White/Burger-Dybvig com aritmetica exata de inteiros
// grandes). Usada pelo repr() do Python e pelo Number#toString do JS.
namespace forge::dtoa {

struct Big {
    uint32_t w[90];
    int n = 0;
    void set(uint64_t v) { n = 0; while (v) { w[n++] = static_cast<uint32_t>(v); v >>= 32; } }
    void mul(uint32_t m) {
        uint64_t c = 0;
        for (int i = 0; i < n; ++i) { uint64_t t = static_cast<uint64_t>(w[i]) * m + c; w[i] = static_cast<uint32_t>(t); c = t >> 32; }
        if (c && n < 90) w[n++] = static_cast<uint32_t>(c);
    }
    void shl(int bits) { while (bits >= 16) { mul(1u << 16); bits -= 16; } if (bits) mul(1u << bits); }
    void add(const Big& o) {
        uint64_t c = 0;
        int m = n > o.n ? n : o.n;
        for (int i = 0; i < m; ++i) { uint64_t t = c + (i < n ? w[i] : 0) + (i < o.n ? o.w[i] : 0); w[i] = static_cast<uint32_t>(t); c = t >> 32; }
        n = m;
        if (c && n < 90) w[n++] = static_cast<uint32_t>(c);
    }
    void sub(const Big& o) { // assume *this >= o
        int64_t b = 0;
        for (int i = 0; i < n; ++i) { int64_t t = static_cast<int64_t>(w[i]) - (i < o.n ? o.w[i] : 0) - b; b = t < 0; w[i] = static_cast<uint32_t>(t + (b ? (int64_t(1) << 32) : 0)); }
        while (n && !w[n - 1]) --n;
    }
    static int cmp(const Big& a, const Big& b) {
        if (a.n != b.n) return a.n < b.n ? -1 : 1;
        for (int i = a.n - 1; i >= 0; --i) if (a.w[i] != b.w[i]) return a.w[i] < b.w[i] ? -1 : 1;
        return 0;
    }
};

// digits: ate 17 digitos ASCII; retorna quantidade; exp10: posicao do ponto
// (valor = 0.d1d2d3... * 10^exp10). v deve ser finito e > 0.
inline int shortest(double v, char* digits, int& exp10) {
    uint64_t bits;
    __builtin_memcpy(&bits, &v, 8);
    int be = static_cast<int>((bits >> 52) & 0x7FF);
    uint64_t f = bits & ((uint64_t(1) << 52) - 1);
    int e;
    if (be == 0) e = -1074; else { f |= uint64_t(1) << 52; e = be - 1075; }
    bool even = (f & 1) == 0;
    Big r, s, mp, mm;
    bool unequal = (f == (uint64_t(1) << 52)) && be > 1;
    if (e >= 0) {
        r.set(f); r.shl(e + (unequal ? 2 : 1));
        s.set(unequal ? 4 : 2);
        mp.set(1); mp.shl(e + (unequal ? 1 : 0));
        mm.set(1); mm.shl(e);
    } else {
        r.set(f); r.shl(unequal ? 2 : 1);
        s.set(1); s.shl(-e + (unequal ? 2 : 1));
        mp.set(unequal ? 2 : 1);
        mm.set(1);
    }
    // estimativa de k e ajuste
    int k = 0;
    {
        // log10(v) aproximado por expoente binario
        int est = static_cast<int>((e + 52) * 0.30102999566398114 + 0.999);
        k = est;
        if (k > 0) { for (int i = 0; i < k; ++i) s.mul(10); }
        else if (k < 0) { for (int i = 0; i < -k; ++i) { r.mul(10); mp.mul(10); mm.mul(10); } }
    }
    for (int guard = 0; guard < 40; ++guard) { // r + m+ >= s  (> para impar)
        Big t = r; t.add(mp);
        int c = Big::cmp(t, s);
        if (c > 0 || (c == 0 && even)) { s.mul(10); ++k; } else break;
    }
    for (int guard = 0; guard < 40; ++guard) {
        Big t = r; t.add(mp); t.mul(10);
        int c = Big::cmp(t, s);
        if (c < 0 || (c == 0 && !even)) { r.mul(10); mp.mul(10); mm.mul(10); --k; } else break;
    }
    int nd = 0;
    for (;;) {
        r.mul(10); mp.mul(10); mm.mul(10);
        int d = 0;
        while (Big::cmp(r, s) >= 0) { r.sub(s); ++d; }
        int c1 = Big::cmp(r, mm);
        Big t = r; t.add(mp);
        int c2 = Big::cmp(t, s);
        bool tc1 = c1 < 0 || (c1 == 0 && even);
        bool tc2 = c2 > 0 || (c2 == 0 && even);
        if (!tc1 && !tc2) { digits[nd++] = static_cast<char>('0' + d); if (nd >= 17) break; continue; }
        if (tc1 && tc2) { Big r2 = r; r2.mul(2); if (Big::cmp(r2, s) >= 0) ++d; }
        else if (tc2) ++d;
        digits[nd++] = static_cast<char>('0' + d);
        break;
    }
    // propagacao (d == 10 em casos de borda)
    for (int i = nd - 1; i > 0; --i) if (digits[i] > '9') { digits[i] = '0'; digits[i - 1]++; }
    if (digits[0] > '9') { digits[0] = '1'; ++k; }
    while (nd > 1 && digits[nd - 1] == '0') --nd;
    exp10 = k;
    return nd;
}

// formata no estilo Python (repr) ou JavaScript (Number#toString)
inline void format(double v, kbuf& o, bool python) {
    if (v != v) { o.append(python ? "nan" : "NaN"); return; }
    if (v > 1.7976931348623157e308 || v < -1.7976931348623157e308) { o.append(v > 0 ? (python ? "inf" : "Infinity") : (python ? "-inf" : "-Infinity")); return; }
    if (v == 0) { uint64_t b; __builtin_memcpy(&b, &v, 8); if (b >> 63) o.push('-'); o.append(python ? "0.0" : "0"); return; }
    if (v < 0) { o.push('-'); v = -v; }
    char d[20];
    int k;
    int n = shortest(v, d, k);
    // valor = 0.d * 10^k  => expoente cientifico = k - 1
    int sci = k - 1;
    bool fixed = python ? (sci >= -5 && sci < 16) : (sci >= -7 && sci < 21);
    if (fixed) {
        if (k <= 0) {
            o.append("0.");
            for (int i = 0; i < -k; ++i) o.push('0');
            o.append(d, static_cast<size_t>(n));
        } else if (k >= n) {
            o.append(d, static_cast<size_t>(n));
            for (int i = n; i < k; ++i) o.push('0');
            if (python) o.append(".0");
        } else {
            o.append(d, static_cast<size_t>(k));
            o.push('.');
            o.append(d + k, static_cast<size_t>(n - k));
        }
        return;
    }
    o.push(d[0]);
    if (n > 1) { o.push('.'); o.append(d + 1, static_cast<size_t>(n - 1)); }
    o.push('e');
    if (sci < 0) { o.push('-'); sci = -sci; } else o.push('+');
    if (python && sci < 10) o.push('0');
    o.append_i64(sci);
}
} // namespace forge::dtoa

