#pragma once
// WPA3-SAE (IEEE 802.11-2020 §12.4), grupo 19 (P-256), SHA-256, H2E (hash-to-element).
//   PT: pwd-seed = HKDF-Extract(SSID, senha); u1/u2 = HKDF-Expand(...), PT = SSWU(u1)+SSWU(u2); PWE = val*PT (val dos MACs).
//   Commit: rand, mask em [2, n-1]; scalar = (rand+mask) mod n; elemento = -(mask*PWE).
//   K = rand*(scalar_par*PWE + elemento_par); keyseed = HMAC(0^32, x(K));
//   KCK||PMK = KDF-SHA256(keyseed, "SAE KCK and PMK", scalar_A+scalar_B mod n, 512 bits).
//   Confirm = HMAC(KCK, sc || scalar || elemento || scalar_par || elemento_par).
// Sem libc. Vetores: tests/wpa3_sae_vectors.hpp (gerados por tests/wpa3_sae_gen.py).
// Interoperabilidade: tests/interop/ liga esta implementacao ao sae.c ORIGINAL do hostap (make test-sae-interop).
// Roteador real: NAO validado.
#include "../include/types.hpp"
#include "../kernel/crypto/ecc.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/crypto/prf_sha256.hpp"

namespace wpa3 {

using crypto::Curve;
using crypto::Jac;
using crypto::Mont;
using crypto::EC_L;
using crypto::BN_MAX;

// Fonte de aleatoriedade injetada (o driver passa o RNG do kernel; testes passam valores fixos).
struct SaeRandSource {
    bool (*fill)(void* ctx, uint8_t* out, size_t n);
    void* ctx;
};

// v (EC_L limbos) = be (32 bytes); true se 2 <= v < n.
inline bool sc_in_range(const uint32_t* v, const Curve& c) {
    uint32_t two[EC_L] = {2};
    return crypto::bn_cmp(v, two, c.fn.n) >= 0 && crypto::bn_cmp(v, c.fn.m, c.fn.n) < 0;
}

// Reduz um valor de 48 bytes (384 bits) modulo p, como residuo. Usa 2^256 mod p = R mod p:
// valor = hi * 2^256 + lo  ->  residuo = to_mont_domain(hi) + lo (mod p).
inline void reduce48_mod_p(const Curve& c, const uint8_t be48[48], uint32_t out[EC_L]) {
    const Mont& f = c.fp;
    uint32_t hi[EC_L] = {}, lo[EC_L] = {};
    crypto::bn_from_be(hi, f.n, be48, 16);        // 128 bits mais significativos
    crypto::bn_from_be(lo, f.n, be48 + 16, 32);   // 256 bits menos significativos
    if (crypto::bn_cmp(lo, f.m, f.n) >= 0) crypto::bn_sub(lo, lo, f.m, f.n);  // lo < 2^256 < 2p
    uint32_t hi_res[EC_L] = {};
    f.to(hi_res, hi);                              // hi * R mod p
    f.add(out, hi_res, lo);                        // residuo: soma modular comum
}

// Mapeamento SSWU de P-256 (Z = -10). `u` e residuo plano; `u_odd` e a paridade de u.
// Espelha sswu() da referencia (sae.c). Saida: ponto jacobiano (z = 1).
inline void sswu_p256(const Curve& c, const uint32_t* u, bool u_odd, Jac& out) {
    const Mont& f = c.fp;
    const int n = f.n;
    uint32_t zero[EC_L] = {}, plain[EC_L] = {}, three[EC_L] = {3}, ten[EC_L] = {10};
    uint32_t a[EC_L] = {}, z[EC_L] = {}, b[EC_L] = {};
    crypto::bn_sub(plain, f.m, three, n); f.to(a, plain);     // a = p - 3
    crypto::bn_sub(plain, f.m, ten, n);   f.to(z, plain);     // z = p - 10
    memcpy(b, c.b, sizeof(b));                                 // b ja em Montgomery

    uint32_t u_m[EC_L] = {}, u2[EC_L] = {}, t1[EC_L] = {}, t2[EC_L] = {}, m[EC_L] = {}, t[EC_L] = {};
    f.to(u_m, u);
    f.mul(u2, u_m, u_m);                                       // u^2
    f.mul(t1, z, u2);                                          // z u^2
    f.mul(t2, t1, t1);                                         // z^2 u^4
    f.add(m, t1, t2);                                          // m = z^2 u^4 + z u^2
    const bool m_zero = crypto::bn_is_zero(m, n);
    f.inv(t, m);                                               // t = 1/m, 0 se m == 0

    uint32_t x1a[EC_L] = {}, x1b[EC_L] = {}, negb[EC_L] = {};
    f.mul(t1, z, a); f.inv(t1, t1); f.mul(x1a, b, t1);         // x1a = b / (z a)
    f.sub(negb, zero, b);                                      // -b
    f.inv(t2, a); f.mul(t1, negb, t2);                         // -b/a
    f.add(t2, f.one, t);                                       // 1 + t
    f.mul(x1b, t1, t2);                                        // x1b = (-b/a)(1 + t)

    uint32_t mask_m = m_zero ? 0xFFFFFFFFu : 0u;
    uint32_t x1[EC_L] = {};
    for (int i = 0; i < n; ++i) x1[i] = (x1a[i] & mask_m) | (x1b[i] & ~mask_m);

    uint32_t gx1[EC_L] = {}, gx2[EC_L] = {}, x2[EC_L] = {};
    f.mul(t1, x1, x1); f.mul(t1, t1, x1);                     // x1^3
    f.mul(t2, a, x1); f.add(t1, t1, t2); f.add(gx1, t1, b);    // gx1 = x1^3 + a x1 + b
    f.mul(t1, z, u2); f.mul(x2, t1, x1);                       // x2 = z u^2 x1
    f.mul(t1, x2, x2); f.mul(t1, t1, x2);                      // x2^3
    f.mul(t2, a, x2); f.add(t1, t1, t2); f.add(gx2, t1, b);    // gx2

    // is_qr: gx1^((p-1)/2) em {0, 1}
    uint32_t e_half[EC_L] = {}, e_quarter[EC_L] = {}, tmp[EC_L] = {};
    {
        uint32_t one_plain[EC_L] = {1};
        crypto::bn_sub(e_half, f.m, one_plain, n);             // p - 1
        for (int i = 0; i < n; ++i) {                          // >> 1
            uint32_t next = (i + 1 < n) ? (e_half[i + 1] & 1u) : 0u;
            e_half[i] = (e_half[i] >> 1) | (next << 31);
        }
        uint32_t one_p[EC_L] = {1};
        crypto::bn_add(e_quarter, f.m, one_p, n);              // p + 1
        for (int s = 0; s < 2; ++s) {                          // >> 2
            for (int i = 0; i < n; ++i) {
                uint32_t next = (i + 1 < n) ? (e_quarter[i + 1] & 1u) : 0u;
                e_quarter[i] = (e_quarter[i] >> 1) | (next << 31);
            }
        }
    }
    f.pow(tmp, gx1, e_half, crypto::bn_bits(e_half, n));
    const bool is_qr = crypto::bn_is_zero(tmp, n) || crypto::bn_cmp(tmp, f.one, n) == 0;
    const uint32_t mq = is_qr ? 0xFFFFFFFFu : 0u;

    uint32_t v[EC_L] = {}, x[EC_L] = {}, y[EC_L] = {}, yplain[EC_L] = {};
    for (int i = 0; i < n; ++i) {
        v[i] = (gx1[i] & mq) | (gx2[i] & ~mq);
        x[i] = (x1[i] & mq) | (x2[i] & ~mq);
    }
    f.pow(y, v, e_quarter, crypto::bn_bits(e_quarter, n));    // sqrt, p = 3 mod 4
    f.from(yplain, y);
    const bool y_odd = (yplain[0] & 1u) != 0;
    if (u_odd != y_odd) f.sub(y, zero, y);                     // P = (x, p - y)

    out = Jac();
    memcpy(out.x, x, sizeof(uint32_t) * size_t(n));
    memcpy(out.y, y, sizeof(uint32_t) * size_t(n));
    memcpy(out.z, f.one, sizeof(uint32_t) * size_t(n));
    out.inf = false;
}

// H2E (802.11-2020 12.4.4.2.3 e 12.4.5.2): PT = SSWU(u1) + SSWU(u2); PWE = val * PT, com
// val = HKDF-Extract(0^32, MAX(macA,macB) || MIN(macA,macB)) mod (n-1) + 1. Os MACs sao os dos dois lados
// (a ordem dos argumentos nao importa). Saida: ponto jacobiano. false em falha.
inline bool h2e_pwe(const Curve& c, const uint8_t* ssid, size_t slen, const uint8_t* pw, size_t plen,
                    const uint8_t mac_a[6], const uint8_t mac_b[6], Jac& pwe) {
    uint8_t seed[32];
    crypto::Hmac<crypto::Sha256>::mac(ssid, slen, pw, plen, seed);   // pwd-seed = HKDF-Extract(SSID, senha)
    static const char info1[] = "SAE Hash to Element u1 P1";
    static const char info2[] = "SAE Hash to Element u2 P2";
    uint8_t ok[48], okb[48];
    if (!crypto::hkdf_expand<crypto::Sha256>(seed, 32, info1, sizeof(info1) - 1, ok, 48) ||
        !crypto::hkdf_expand<crypto::Sha256>(seed, 32, info2, sizeof(info2) - 1, okb, 48)) {
        crypto::wipe(seed, sizeof(seed)); crypto::wipe(ok, sizeof(ok)); crypto::wipe(okb, sizeof(okb));
        return false;
    }
    uint32_t u1[EC_L] = {}, u2[EC_L] = {};
    reduce48_mod_p(c, ok, u1);
    reduce48_mod_p(c, okb, u2);
    Jac p1, p2, pt;
    sswu_p256(c, u1, (u1[0] & 1u) != 0, p1);
    sswu_p256(c, u2, (u2[0] & 1u) != 0, p2);
    crypto::ec_add(c, pt, p1, p2);
    crypto::wipe(seed, sizeof(seed));
    crypto::wipe(ok, sizeof(ok));
    crypto::wipe(okb, sizeof(okb));
    crypto::wipe(u1, sizeof(u1)); crypto::wipe(u2, sizeof(u2));   // derivados da senha
    crypto::wipe(&p1, sizeof(p1)); crypto::wipe(&p2, sizeof(p2));
    if (pt.inf) return false;
    // val: 256 bits < 2*(n-1), entao reduzir mod (n-1) e no maximo uma subtracao.
    uint8_t macs[12], zero[32] = {}, h[32];
    const bool a_hi = memcmp(mac_a, mac_b, 6) > 0;
    memcpy(macs, a_hi ? mac_a : mac_b, 6);
    memcpy(macs + 6, a_hi ? mac_b : mac_a, 6);
    crypto::Hmac<crypto::Sha256>::mac(zero, 32, macs, 12, h);
    const int n = c.fn.n;
    uint32_t v[EC_L] = {}, nm1[EC_L] = {}, one[EC_L] = {1};
    crypto::bn_from_be(v, n, h, 32);
    crypto::bn_sub(nm1, c.fn.m, one, n);
    if (crypto::bn_cmp(v, nm1, n) >= 0) crypto::bn_sub(v, v, nm1, n);
    crypto::bn_add(v, v, one, n);
    crypto::ec_mul(c, pwe, pt, v, 256);
    crypto::wipe(&pt, sizeof(pt));
    return !pwe.inf;
}

// Sessao SAE de um lado (estacao ou AP). Uso: begin -> make_commit -> process_peer_commit
// -> make_confirm / verify_peer_confirm -> pmk().
class SaeSession {
public:
    static constexpr size_t SCALAR_LEN = 32;
    static constexpr size_t ELEM_LEN = 64;   // x || y, sem prefixo 04

    SaeSession() { c_.p256(); }
    // Copia permitida (o driver e copiado/movido nos testes). Cada copia zera
    // os proprios segredos ao ser destruida.
    ~SaeSession() { wipe(); }

    void wipe() {
        crypto::wipe(own_s_, sizeof(own_s_)); crypto::wipe(own_e_, sizeof(own_e_));
        crypto::wipe(rand_, sizeof(rand_)); crypto::wipe(peer_s_, sizeof(peer_s_));
        crypto::wipe(peer_e_, sizeof(peer_e_)); crypto::wipe(kck_, sizeof(kck_));
        crypto::wipe(pmk_, sizeof(pmk_));
        crypto::wipe(&pwe_, sizeof(pwe_));
        have_pwe_ = have_commit_ = have_peer_ = ready_ = false;
        send_ctr_ = 0;   // sessao nova: o contador de confirm recomeca
    }

    // Deriva o PWE (H2E) de SSID, senha e dos MACs dos dois lados (estacao e AP, em qualquer ordem).
    // Retorna false se a senha/SSID/MAC forem invalidos.
    bool begin(const uint8_t* ssid, size_t slen, const uint8_t* pw, size_t plen,
               const uint8_t mac_a[6], const uint8_t mac_b[6]) {
        if (!ssid || slen == 0 || slen > 32 || !pw || plen < 8 || plen > 63 || !mac_a || !mac_b) return false;
        have_pwe_ = h2e_pwe(c_, ssid, slen, pw, plen, mac_a, mac_b, pwe_);
        return have_pwe_;
    }

    // Commit com aleatoriedade do chamador (amostragem por rejeicao em [2, n-1]).
    bool make_commit(const SaeRandSource& rs, uint8_t scalar_out[32], uint8_t elem_out[64]) {
        uint8_t r[32], m[32];
        for (int tries = 0; tries < 64; ++tries) {
            if (!draw(rs, r) || !draw(rs, m)) return false;
            if (make_commit_fixed(r, m, scalar_out, elem_out)) return true;
        }
        return false;
    }

    // Commit com rand e mask dados (uso em testes e em vetores). rand/mask: 32 bytes BE.
    bool make_commit_fixed(const uint8_t rand_be[32], const uint8_t mask_be[32], uint8_t scalar_out[32], uint8_t elem_out[64]) {
        if (!have_pwe_) return false;
        const int n = c_.fn.n;
        uint32_t r[EC_L] = {}, m[EC_L] = {}, s[EC_L] = {};
        crypto::bn_from_be(r, n, rand_be, 32);
        crypto::bn_from_be(m, n, mask_be, 32);
        if (!sc_in_range(r, c_) || !sc_in_range(m, c_)) return false;
        uint32_t carry = crypto::bn_add(s, r, m, n);
        if (carry || crypto::bn_cmp(s, c_.fn.m, n) >= 0) crypto::bn_sub(s, s, c_.fn.m, n);
        if (crypto::bn_is_zero(s, n)) return false;
        uint32_t one[EC_L] = {1};
        if (crypto::bn_cmp(s, one, n) == 0) return false;      // rand + mask != 0, 1
        // elemento = -(mask * PWE)
        Jac mp;
        crypto::ec_mul(c_, mp, pwe_, m, 256);
        Jac ne = crypto::ec_neg(c_, mp);
        uint8_t ex[32], ey[32];
        if (!crypto::ec_to_affine(c_, ne, ex, ey, 32)) return false;
        crypto::bn_to_be(own_s_, 32, s, n);
        memcpy(own_e_, ex, 32);
        memcpy(own_e_ + 32, ey, 32);
        memcpy(rand_, rand_be, 32);
        memcpy(scalar_out, own_s_, 32);
        memcpy(elem_out, own_e_, 64);
        have_commit_ = true;
        crypto::wipe(ex, sizeof(ex)); crypto::wipe(ey, sizeof(ey));
        return true;
    }

    // Recebe o commit do par, valida e calcula K, keyseed, KCK e PMK.
    // false = rejeitar (escalar invalido, ponto fora da curva ou infinito, reflexao, K infinito).
    bool process_peer_commit(const uint8_t peer_scalar[32], const uint8_t peer_elem[64]) {
        if (!have_commit_) return false;
        const int n = c_.fn.n;
        uint32_t ps[EC_L] = {};
        crypto::bn_from_be(ps, n, peer_scalar, 32);
        if (!sc_in_range(ps, c_)) return false;
        if (memcmp(peer_scalar, own_s_, 32) == 0 && memcmp(peer_elem, own_e_, 64) == 0) return false;  // reflexao

        uint8_t pub[65];
        pub[0] = 0x04;
        memcpy(pub + 1, peer_elem, 64);
        Jac pe;
        if (!crypto::ec_load_point(c_, pub, 65, pe)) return false;

        // K = rand * (scalar_par * PWE + elemento_par)
        uint32_t r[EC_L] = {};
        crypto::bn_from_be(r, n, rand_, 32);
        Jac a, b, k;
        crypto::ec_mul(c_, a, pwe_, ps, 256);
        crypto::ec_add(c_, b, a, pe);
        crypto::ec_mul(c_, k, b, r, 256);
        uint8_t kx[32], ky[32];
        if (!crypto::ec_to_affine(c_, k, kx, ky, 32)) return false;

        // keyseed = HMAC(0^32, x(K)); val = (scalar_A + scalar_B) mod n
        uint8_t zero32[32] = {}, keyseed[32];
        crypto::Hmac<crypto::Sha256>::mac(zero32, 32, kx, 32, keyseed);
        uint32_t sum[EC_L] = {}, own[EC_L] = {};
        crypto::bn_from_be(own, n, own_s_, 32);
        uint32_t carry = crypto::bn_add(sum, own, ps, n);
        if (carry || crypto::bn_cmp(sum, c_.fn.m, n) >= 0) crypto::bn_sub(sum, sum, c_.fn.m, n);
        uint8_t val[32];
        crypto::bn_to_be(val, 32, sum, n);

        uint8_t keys[64];
        static const char label[] = "SAE KCK and PMK";
        crypto::sha256_prf(keyseed, 32, label, sizeof(label) - 1, val, 32, keys, 64);
        memcpy(kck_, keys, 32);
        memcpy(pmk_, keys + 32, 32);
        memcpy(peer_s_, peer_scalar, 32);
        memcpy(peer_e_, peer_elem, 64);
        have_peer_ = true;
        ready_ = true;

        crypto::wipe(kx, sizeof(kx)); crypto::wipe(ky, sizeof(ky));
        crypto::wipe(keyseed, sizeof(keyseed)); crypto::wipe(keys, sizeof(keys));
        crypto::wipe(r, sizeof(r));
        return true;
    }

    // Confirm proprio com contador de envio sc (use next_send_confirm()).
    bool make_confirm(uint16_t sc, uint8_t out[32]) const {
        if (!ready_) return false;
        crypto::Hmac<crypto::Sha256> h;
        h.init(kck_, 32);
        uint8_t scb[2] = {static_cast<uint8_t>(sc & 0xFF), static_cast<uint8_t>(sc >> 8)};
        h.update(scb, 2);
        h.update(own_s_, 32);
        h.update(own_e_, 64);
        h.update(peer_s_, 32);
        h.update(peer_e_, 64);
        h.final(out);
        return true;
    }

    // Verifica o confirm do par (sc_par = contador que o par enviou).
    bool verify_peer_confirm(uint16_t peer_sc, const uint8_t peer_confirm[32]) const {
        if (!ready_) return false;
        crypto::Hmac<crypto::Sha256> h;
        h.init(kck_, 32);
        uint8_t scb[2] = {static_cast<uint8_t>(peer_sc & 0xFF), static_cast<uint8_t>(peer_sc >> 8)};
        h.update(scb, 2);
        h.update(peer_s_, 32);
        h.update(peer_e_, 64);
        h.update(own_s_, 32);
        h.update(own_e_, 64);
        uint8_t calc[32];
        h.final(calc);
        bool ok = crypto::ct_equal(calc, peer_confirm, 32);
        crypto::wipe(calc, sizeof(calc));
        return ok;
    }

    uint16_t next_send_confirm() { if (send_ctr_ < 0xFFFF) ++send_ctr_; return send_ctr_; }

    bool ready() const { return ready_; }
    const uint8_t* pmk() const { return pmk_; }   // 32 bytes, valido so se ready()
    const uint8_t* kck() const { return kck_; }   // 32 bytes (KCK do SAE)

private:
    static bool draw(const SaeRandSource& rs, uint8_t out[32]) {
        return rs.fill != nullptr && rs.fill(rs.ctx, out, 32);
    }

    Curve c_;
    Jac pwe_{};
    bool have_pwe_ = false, have_commit_ = false, have_peer_ = false, ready_ = false;
    uint8_t own_s_[32] = {}, own_e_[64] = {}, rand_[32] = {};
    uint8_t peer_s_[32] = {}, peer_e_[64] = {};
    uint8_t kck_[32] = {}, pmk_[32] = {};
    uint16_t send_ctr_ = 0;
};

} // namespace wpa3
