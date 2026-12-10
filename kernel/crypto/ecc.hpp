#pragma once
// Verificacao ECDSA (FIPS 186-4) nas curvas NIST P-256 e P-384, coordenadas
// jacobianas com a = -3. So verificacao: dados publicos, sem tempo constante.
#include "bignum.hpp"

namespace crypto {

constexpr int EC_L = 12;                          // limbos de 32 bits (P-384)

struct Curve {
    int      bytes = 0;                           // 32 ou 48
    Mont     fp, fn;                              // corpo primo e ordem do grupo
    uint32_t b[EC_L] = {}, gx[EC_L] = {}, gy[EC_L] = {};   // em forma de Montgomery (mod p)

    static uint8_t hexv(char c) { return static_cast<uint8_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10); }
    static void hex(const char* s, uint8_t* out, size_t n) { for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(hexv(s[2 * i]) << 4 | hexv(s[2 * i + 1])); }

    bool load(int nbytes, const char* p, const char* n, const char* bb, const char* x, const char* y) {
        bytes = nbytes;
        uint8_t t[48] = {};
        hex(p, t, size_t(nbytes)); if (!fp.init(t, size_t(nbytes))) return false;
        hex(n, t, size_t(nbytes)); if (!fn.init(t, size_t(nbytes))) return false;
        uint32_t v[BN_MAX];
        hex(bb, t, size_t(nbytes)); bn_from_be(v, fp.n, t, size_t(nbytes)); fp.to(b, v);
        hex(x, t, size_t(nbytes)); bn_from_be(v, fp.n, t, size_t(nbytes)); fp.to(gx, v);
        hex(y, t, size_t(nbytes)); bn_from_be(v, fp.n, t, size_t(nbytes)); fp.to(gy, v);
        return true;
    }
    bool p256() {
        return load(32, "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff",
                    "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551",
                    "5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b",
                    "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296",
                    "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5");
    }
    bool p384() {
        return load(48, "fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffeffffffff0000000000000000ffffffff",
                    "ffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52973",
                    "b3312fa7e23ee7e4988e056be3f82d19181d9c6efe8141120314088f5013875ac656398d8a2ed19d2a85c8edd3ec2aef",
                    "aa87ca22be8b05378eb1c71ef320ad746e1d3b628ba79b9859f741e082542a385502f25dbf55296c3a545e3872760ab7",
                    "3617de4a96262c6f5d9e98bf9292dc29f8f41dbd289a147ce9da3113b5f0b8c00a60b1ce1d7e819d7a431d7c90ea0e5f");
    }
};

struct Jac { uint32_t x[EC_L] = {}, y[EC_L] = {}, z[EC_L] = {}; bool inf = true; };

inline void ec_dbl(const Curve& c, Jac& r, const Jac& p) {
    const Mont& f = c.fp;
    if (p.inf || bn_is_zero(p.y, f.n)) { r.inf = true; return; }
    uint32_t delta[EC_L], gamma[EC_L], beta[EC_L], alpha[EC_L], t1[EC_L], t2[EC_L], x3[EC_L], y3[EC_L], z3[EC_L];
    f.mul(delta, p.z, p.z);
    f.mul(gamma, p.y, p.y);
    f.mul(beta, p.x, gamma);
    f.sub(t1, p.x, delta); f.add(t2, p.x, delta); f.mul(alpha, t1, t2);
    f.add(t1, alpha, alpha); f.add(alpha, t1, alpha);           // alpha = 3(x-d)(x+d)
    f.mul(x3, alpha, alpha);
    f.add(t1, beta, beta); f.add(t1, t1, t1); f.add(t2, t1, t1); // t1 = 4b, t2 = 8b
    f.sub(x3, x3, t2);
    f.add(z3, p.y, p.z); f.mul(z3, z3, z3); f.sub(z3, z3, gamma); f.sub(z3, z3, delta);
    f.sub(t1, t1, x3); f.mul(y3, alpha, t1);
    f.mul(t2, gamma, gamma); f.add(t2, t2, t2); f.add(t2, t2, t2); f.add(t2, t2, t2);
    f.sub(y3, y3, t2);
    memcpy(r.x, x3, sizeof(x3)); memcpy(r.y, y3, sizeof(y3)); memcpy(r.z, z3, sizeof(z3));
    r.inf = false;
}

inline void ec_add(const Curve& c, Jac& r, const Jac& p, const Jac& q) {
    const Mont& f = c.fp;
    if (p.inf) { r = q; return; }
    if (q.inf) { r = p; return; }
    uint32_t z1z1[EC_L], z2z2[EC_L], u1[EC_L], u2[EC_L], s1[EC_L], s2[EC_L], h[EC_L], rr[EC_L], hh[EC_L], hhh[EC_L], v[EC_L], t[EC_L];
    f.mul(z1z1, p.z, p.z); f.mul(z2z2, q.z, q.z);
    f.mul(u1, p.x, z2z2); f.mul(u2, q.x, z1z1);
    f.mul(s1, p.y, q.z); f.mul(s1, s1, z2z2);
    f.mul(s2, q.y, p.z); f.mul(s2, s2, z1z1);
    f.sub(h, u2, u1); f.sub(rr, s2, s1);
    if (bn_is_zero(h, f.n)) {
        if (bn_is_zero(rr, f.n)) { ec_dbl(c, r, p); return; }  // P == Q
        r.inf = true; return;                                   // P == -Q
    }
    f.mul(hh, h, h); f.mul(hhh, h, hh); f.mul(v, u1, hh);
    Jac o;
    f.mul(o.x, rr, rr); f.sub(o.x, o.x, hhh); f.add(t, v, v); f.sub(o.x, o.x, t);
    f.sub(t, v, o.x); f.mul(o.y, rr, t); f.mul(t, s1, hhh); f.sub(o.y, o.y, t);
    f.mul(o.z, p.z, q.z); f.mul(o.z, o.z, h);
    o.inf = false;
    r = o;
}

// Chave publica nao comprimida (04 || X || Y), conferida contra a curva.
inline bool ec_load_point(const Curve& c, const uint8_t* pub, size_t len, Jac& out) {
    const Mont& f = c.fp;
    if (len != size_t(1 + 2 * c.bytes) || pub[0] != 4) return false;
    uint32_t x[BN_MAX], y[BN_MAX];
    bn_from_be(x, f.n, pub + 1, size_t(c.bytes));
    bn_from_be(y, f.n, pub + 1 + c.bytes, size_t(c.bytes));
    if (bn_cmp(x, f.m, f.n) >= 0 || bn_cmp(y, f.m, f.n) >= 0) return false;
    Jac p;
    f.to(p.x, x); f.to(p.y, y);
    memcpy(p.z, f.one, sizeof(uint32_t) * size_t(f.n));
    p.inf = false;
    uint32_t l[EC_L], r[EC_L], t[EC_L];                          // y^2 == x^3 - 3x + b
    f.mul(l, p.y, p.y);
    f.mul(r, p.x, p.x); f.mul(r, r, p.x);
    f.add(t, p.x, p.x); f.add(t, t, p.x); f.sub(r, r, t); f.add(r, r, c.b);
    if (bn_cmp(l, r, f.n) != 0) return false;
    out = p;
    return true;
}

// Verifica (r, s) sobre `hash` (truncado ao tamanho da ordem) com a chave `pub`.
inline bool ecdsa_verify(const Curve& c, const uint8_t* pub, size_t plen, const uint8_t* hash, size_t hlen,
                         const uint8_t* r_be, size_t rlen, const uint8_t* s_be, size_t slen) {
    const Mont& f = c.fp;
    const Mont& o = c.fn;
    Jac q;
    if (!ec_load_point(c, pub, plen, q)) return false;
    uint32_t r[BN_MAX], s[BN_MAX], e[BN_MAX];
    if (!bn_from_be(r, o.n, r_be, rlen) || !bn_from_be(s, o.n, s_be, slen)) return false;
    if (bn_is_zero(r, o.n) || bn_is_zero(s, o.n) || bn_cmp(r, o.m, o.n) >= 0 || bn_cmp(s, o.m, o.n) >= 0) return false;
    size_t take = hlen < size_t(c.bytes) ? hlen : size_t(c.bytes);   // ordens de 256/384 bits: trunca em bytes
    bn_from_be(e, o.n, hash, take);
    if (bn_cmp(e, o.m, o.n) >= 0) bn_sub(e, e, o.m, o.n);
    uint32_t sm[BN_MAX], w[BN_MAX], u1[BN_MAX], u2[BN_MAX], t[BN_MAX];
    o.to(sm, s);
    o.inv(w, sm);
    o.to(t, e); o.mul(u1, t, w); o.from(u1, u1);
    o.to(t, r); o.mul(u2, t, w); o.from(u2, u2);
    Jac g;
    memcpy(g.x, c.gx, sizeof(c.gx)); memcpy(g.y, c.gy, sizeof(c.gy));
    memcpy(g.z, f.one, sizeof(uint32_t) * size_t(f.n));
    g.inf = false;
    Jac gq;
    ec_add(c, gq, g, q);
    Jac acc;
    int bits = bn_bits(u1, o.n) > bn_bits(u2, o.n) ? bn_bits(u1, o.n) : bn_bits(u2, o.n);
    for (int i = bits - 1; i >= 0; --i) {                         // truque de Shamir
        ec_dbl(c, acc, acc);
        bool a = bn_bit(u1, i), b = bn_bit(u2, i);
        if (a && b) ec_add(c, acc, acc, gq);
        else if (a) ec_add(c, acc, acc, g);
        else if (b) ec_add(c, acc, acc, q);
    }
    if (acc.inf) return false;
    uint32_t zi[BN_MAX], x[BN_MAX];
    f.inv(zi, acc.z);
    f.mul(t, zi, zi);
    f.mul(x, acc.x, t);
    f.from(x, x);
    if (bn_cmp(x, o.m, o.n) >= 0) bn_sub(x, x, o.m, o.n);           // x mod n (p < 2n nessas curvas)
    return bn_cmp(x, r, o.n) == 0;
}

// ---- Operacoes para SAE (WPA3): multiplicacao escalar, afim, negacao.
// Escalares SAE sao segredos. ec_mul faz double-and-add-always: cada bit gera
// um dbl e um add, e a escolha do resultado e mascarada (sem desvio por bit).
// Limite honesto: ec_dbl/ec_add ainda tem ramos de caso especial (infinito,
// P==Q); a garantia de tempo constante e parcial e fica para revisao de
// side-channel.
inline void jac_select(Jac& r, const Jac& a, const Jac& b, uint32_t mask) {  // mask = 0 -> b, ~0 -> a
    for (int i = 0; i < EC_L; ++i) {
        r.x[i] = (a.x[i] & mask) | (b.x[i] & ~mask);
        r.y[i] = (a.y[i] & mask) | (b.y[i] & ~mask);
        r.z[i] = (a.z[i] & mask) | (b.z[i] & ~mask);
    }
    const bool take_a = (mask & 1u) != 0;
    r.inf = take_a ? a.inf : b.inf;
}

// r = k * p, k em limbos de 32 bits sem Montgomery; kbits = numero de bits do ramo (ex.: 256).
inline void ec_mul(const Curve& c, Jac& r, const Jac& p, const uint32_t* k, int kbits) {
    Jac acc;
    acc.inf = true;
    for (int i = kbits - 1; i >= 0; --i) {
        Jac d, s, sel;
        ec_dbl(c, d, acc);
        ec_add(c, s, d, p);
        uint32_t mask = 0u - ((k[i / 32] >> (i % 32)) & 1u);   // ~0 se o bit e 1
        jac_select(sel, s, d, mask);
        acc = sel;
    }
    r = acc;
}

// Coordenadas afins (x, y) em big-endian de `len` bytes. false se for o ponto no infinito.
inline bool ec_to_affine(const Curve& c, const Jac& p, uint8_t* x_be, uint8_t* y_be, size_t len) {
    if (p.inf) return false;
    const Mont& f = c.fp;
    uint32_t zi[EC_L], zi2[EC_L], zi3[EC_L], x[EC_L], y[EC_L];
    f.inv(zi, p.z);
    f.mul(zi2, zi, zi);
    f.mul(zi3, zi2, zi);
    f.mul(x, p.x, zi2);
    f.mul(y, p.y, zi3);
    f.from(x, x);
    f.from(y, y);
    bn_to_be(x_be, len, x, f.n);
    bn_to_be(y_be, len, y, f.n);
    return true;
}

// -P (y -> p - y) para um ponto de coordenadas jacobianas.
inline Jac ec_neg(const Curve& c, const Jac& p) {
    Jac r = p;
    uint32_t zero[EC_L] = {};
    c.fp.sub(r.y, zero, p.y);
    return r;
}

// Le uma assinatura ECDSA em DER: SEQUENCE { INTEGER r, INTEGER s }.
inline bool ecdsa_der(const uint8_t* d, size_t n, const uint8_t*& r, size_t& rl, const uint8_t*& s, size_t& sl) {
    if (n < 8 || d[0] != 0x30) return false;
    size_t i = 2, len = d[1];
    if (d[1] == 0x81) { len = d[2]; i = 3; }
    else if (d[1] & 0x80) return false;
    if (i + len != n) return false;
    auto integer = [&](const uint8_t*& p, size_t& l) {
        if (i + 2 > n || d[i] != 0x02) return false;
        l = d[i + 1];
        if (l == 0 || l > 0x7F || i + 2 + l > n) return false;
        p = d + i + 2;
        if (p[0] & 0x80) return false;                           // negativo
        if (l > 1 && p[0] == 0 && !(p[1] & 0x80)) return false;  // zero a esquerda desnecessario (DER)
        i += 2 + l;
        return true;
    };
    return integer(r, rl) && integer(s, sl) && i == n;
}

} // namespace crypto

