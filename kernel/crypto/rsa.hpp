#pragma once
// Verificacao de assinaturas RSA: PKCS#1 v1.5 (RFC 8017 8.2) e PSS (8.1),
// com SHA-256/384/512. Chaves de 1024 a 4096 bits.
#include "bignum.hpp"

namespace crypto {

// Aplica a operacao publica: em = s^e mod n (big-endian, k = tamanho do modulo).
inline bool rsa_public(const uint8_t* n_be, size_t nlen, const uint8_t* e_be, size_t elen, const uint8_t* sig, size_t slen, uint8_t* em, size_t& k) {
    while (nlen && !n_be[0]) { ++n_be; --nlen; }
    if (nlen < 256 || nlen > 512) return false;                  // 2048..4096 bits (RSA-1024 rejeitado)
    k = nlen;
    if (slen != k) return false;
    Mont mt;
    if (!mt.init(n_be, nlen)) return false;
    uint32_t s[BN_MAX], e[BN_MAX], r[BN_MAX];
    if (!bn_from_be(s, mt.n, sig, slen) || bn_cmp(s, mt.m, mt.n) >= 0) return false;   // s < n
    if (!bn_from_be(e, mt.n, e_be, elen)) return false;
    int eb = bn_bits(e, mt.n);
    if (eb < 2 || eb > 64 || !(e[0] & 1)) return false;         // expoente impar >= 3 e <= 64 bits
    mt.to(s, s);
    mt.pow(r, s, e, eb);
    mt.from(r, r);
    bn_to_be(em, k, r, mt.n);
    return true;
}

inline bool rsa_pkcs1_verify(const uint8_t* n_be, size_t nlen, const uint8_t* e_be, size_t elen, HashAlg h, const uint8_t* hash, const uint8_t* sig, size_t slen) {
    static constexpr uint8_t P256[] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20};
    static constexpr uint8_t P384[] = {0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30};
    static constexpr uint8_t P512[] = {0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40};
    uint8_t em[512], want[512];
    size_t k = 0;
    if (!rsa_public(n_be, nlen, e_be, elen, sig, slen, em, k)) return false;
    const uint8_t* pre = h == HashAlg::SHA256 ? P256 : h == HashAlg::SHA384 ? P384 : P512;
    size_t hl = hash_size(h), tl = 19 + hl;
    if (k < tl + 11) return false;
    want[0] = 0; want[1] = 1;
    memset(want + 2, 0xFF, k - tl - 3);
    want[k - tl - 1] = 0;
    memcpy(want + k - tl, pre, 19);
    memcpy(want + k - hl, hash, hl);
    return ct_equal(em, want, k);                               // comparacao do bloco inteiro (sem parser)
}

inline void mgf1(HashAlg h, const uint8_t* seed, size_t slen, uint8_t* mask, size_t mlen) {
    size_t hl = hash_size(h);
    uint8_t buf[64 + 4], out[64];
    memcpy(buf, seed, slen);
    for (uint32_t c = 0, done = 0; done < mlen; ++c) {
        buf[slen] = static_cast<uint8_t>(c >> 24); buf[slen + 1] = static_cast<uint8_t>(c >> 16);
        buf[slen + 2] = static_cast<uint8_t>(c >> 8); buf[slen + 3] = static_cast<uint8_t>(c);
        hash_of(h, buf, slen + 4, out);
        size_t take = mlen - done < hl ? mlen - done : hl;
        memcpy(mask + done, out, take);
        done += static_cast<uint32_t>(take);
    }
}

// salt_len < 0: aceita qualquer tamanho de sal.
inline bool rsa_pss_verify(const uint8_t* n_be, size_t nlen, const uint8_t* e_be, size_t elen, HashAlg h, const uint8_t* hash, const uint8_t* sig, size_t slen, int salt_len) {
    uint8_t m[512];
    size_t k = 0;
    if (!rsa_public(n_be, nlen, e_be, elen, sig, slen, m, k)) return false;
    while (nlen && !n_be[0]) { ++n_be; --nlen; }
    uint32_t nn[BN_MAX];
    bn_from_be(nn, BN_MAX, n_be, nlen);
    size_t mod_bits = static_cast<size_t>(bn_bits(nn, BN_MAX));
    size_t em_bits = mod_bits - 1, em_len = (em_bits + 7) / 8;
    size_t hl = hash_size(h);
    const uint8_t* em = m + (k - em_len);
    if (k > em_len && m[0] != 0) return false;
    if (em_len < hl + 2 || em[em_len - 1] != 0xBC) return false;
    size_t db_len = em_len - hl - 1;
    const uint8_t* hh = em + db_len;
    uint8_t top = static_cast<uint8_t>(0xFF >> (8 * em_len - em_bits));
    if (em[0] & ~top) return false;
    uint8_t db[512];
    mgf1(h, hh, hl, db, db_len);
    for (size_t i = 0; i < db_len; ++i) db[i] ^= em[i];
    db[0] &= top;
    size_t i = 0;
    while (i < db_len && db[i] == 0) ++i;
    if (i == db_len || db[i] != 1) return false;
    size_t salt = db_len - i - 1;
    if (salt_len >= 0 && salt != static_cast<size_t>(salt_len)) return false;
    uint8_t mp[8 + 64 + 512];
    memset(mp, 0, 8);
    memcpy(mp + 8, hash, hl);
    memcpy(mp + 8 + hl, db + i + 1, salt);
    uint8_t h2[64];
    hash_of(h, mp, 8 + hl + salt, h2);
    return ct_equal(h2, hh, hl);
}

} // namespace crypto

