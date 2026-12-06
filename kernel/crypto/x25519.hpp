#pragma once
// X25519 (RFC 7748), no estilo do TweetNaCl: 16 limbos de 16 bits em int64,
// escada de Montgomery com trocas condicionais por mascara (tempo constante).
#include "sha2.hpp"

namespace crypto {

namespace x25519_detail {
using gf = int64_t[16];

inline void car(gf o) {
    for (int i = 0; i < 16; ++i) {
        o[i] += (int64_t(1) << 16);
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * (int64_t(1) << 16);
    }
}
inline void sel(gf p, gf q, int b) {
    int64_t c = ~(int64_t(b) - 1);
    for (int i = 0; i < 16; ++i) { int64_t t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}
inline void pack(uint8_t* o, const gf n) {
    gf m, t;
    for (int i = 0; i < 16; ++i) t[i] = n[i];
    car(t); car(t); car(t);
    for (int j = 0; j < 2; ++j) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; ++i) { m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1); m[i - 1] &= 0xffff; }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = static_cast<int>((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; ++i) { o[2 * i] = static_cast<uint8_t>(t[i] & 0xff); o[2 * i + 1] = static_cast<uint8_t>(t[i] >> 8); }
}
inline void unpack(gf o, const uint8_t* n) {
    for (int i = 0; i < 16; ++i) o[i] = n[2 * i] + (int64_t(n[2 * i + 1]) << 8);
    o[15] &= 0x7fff;
}
inline void add(gf o, const gf a, const gf b) { for (int i = 0; i < 16; ++i) o[i] = a[i] + b[i]; }
inline void sub(gf o, const gf a, const gf b) { for (int i = 0; i < 16; ++i) o[i] = a[i] - b[i]; }
inline void mul(gf o, const gf a, const gf b) {
    int64_t t[31] = {};
    for (int i = 0; i < 16; ++i) for (int j = 0; j < 16; ++j) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; ++i) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; ++i) o[i] = t[i];
    car(o); car(o);
}
inline void sqr(gf o, const gf a) { mul(o, a, a); }
inline void inv(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; ++a) c[a] = i[a];
    for (int a = 253; a >= 0; --a) {
        sqr(c, c);
        if (a != 2 && a != 4) mul(c, c, i);
    }
    for (int a = 0; a < 16; ++a) o[a] = c[a];
}
} // namespace x25519_detail

// out = escalar * ponto (u-coordenada de 32 bytes, little-endian).
inline void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
    using namespace x25519_detail;
    uint8_t z[32];
    for (int i = 0; i < 32; ++i) z[i] = scalar[i];
    z[31] = static_cast<uint8_t>((z[31] & 127) | 64);
    z[0] &= 248;
    gf x, a, b, c, d, e, f;
    static constexpr gf A121665 = {0xDB41, 1};
    unpack(x, point);
    for (int i = 0; i < 16; ++i) { b[i] = x[i]; d[i] = a[i] = c[i] = 0; }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        sel(a, b, r); sel(c, d, r);
        add(e, a, c); sub(a, a, c); add(c, b, d); sub(b, b, d);
        sqr(d, e); sqr(f, a); mul(a, c, a); mul(c, b, e);
        add(e, a, c); sub(a, a, c); sqr(b, a); sub(c, d, f);
        mul(a, c, A121665); add(a, a, d); mul(c, c, a); mul(a, d, f);
        mul(d, b, x); sqr(b, e);
        sel(a, b, r); sel(c, d, r);
    }
    inv(c, c);
    mul(a, a, c);
    pack(out, a);
    wipe(z, sizeof(z));
}

inline void x25519_base(uint8_t pub[32], const uint8_t priv[32]) {
    static constexpr uint8_t base[32] = {9};
    x25519(pub, priv, base);
}

} // namespace crypto

