#pragma once
// Aritmetica modular de inteiros grandes (Montgomery, limbos de 32 bits) para
// VERIFICAR assinaturas RSA e ECDSA. Opera so sobre dados publicos (chaves
// publicas, assinaturas, hashes), por isso nao precisa de tempo constante.
// Modulos impares de ate 4096 bits.
#include "sha2.hpp"

namespace crypto {

constexpr int BN_MAX = 130;                      // 4096 bits + folga

enum class HashAlg : uint8_t { SHA256, SHA384, SHA512 };
inline size_t hash_size(HashAlg h) { return h == HashAlg::SHA256 ? 32 : h == HashAlg::SHA384 ? 48 : 64; }
inline void hash_of(HashAlg h, const void* d, size_t n, uint8_t* out) {
    if (h == HashAlg::SHA256) Sha256::hash(d, n, out);
    else if (h == HashAlg::SHA384) Sha384::hash(d, n, out);
    else Sha512::hash(d, n, out);
}

inline int bn_cmp(const uint32_t* a, const uint32_t* b, int n) {
    for (int i = n - 1; i >= 0; --i) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}
inline uint32_t bn_sub(uint32_t* r, const uint32_t* a, const uint32_t* b, int n) {
    uint64_t borrow = 0;
    for (int i = 0; i < n; ++i) { uint64_t d = uint64_t(a[i]) - b[i] - borrow; r[i] = static_cast<uint32_t>(d); borrow = (d >> 63) & 1; }
    return static_cast<uint32_t>(borrow);
}
inline uint32_t bn_add(uint32_t* r, const uint32_t* a, const uint32_t* b, int n) {
    uint64_t c = 0;
    for (int i = 0; i < n; ++i) { uint64_t s = uint64_t(a[i]) + b[i] + c; r[i] = static_cast<uint32_t>(s); c = s >> 32; }
    return static_cast<uint32_t>(c);
}
inline bool bn_is_zero(const uint32_t* a, int n) { for (int i = 0; i < n; ++i) if (a[i]) return false; return true; }

// Big-endian -> limbos (little-endian). false se nao couber em n limbos.
inline bool bn_from_be(uint32_t* out, int n, const uint8_t* be, size_t len) {
    while (len && !be[0]) { ++be; --len; }
    if (len > size_t(n) * 4) return false;
    for (int i = 0; i < n; ++i) out[i] = 0;
    for (size_t i = 0; i < len; ++i) out[i / 4] |= static_cast<uint32_t>(be[len - 1 - i]) << (8 * (i % 4));
    return true;
}
inline void bn_to_be(uint8_t* be, size_t len, const uint32_t* a, int n) {
    for (size_t i = 0; i < len; ++i) {
        size_t limb = i / 4;
        be[len - 1 - i] = limb < size_t(n) ? static_cast<uint8_t>(a[limb] >> (8 * (i % 4))) : 0;
    }
}
inline int bn_bits(const uint32_t* a, int n) {
    for (int i = n - 1; i >= 0; --i) if (a[i]) { int b = 32; while (!(a[i] >> (b - 1))) --b; return i * 32 + b; }
    return 0;
}
inline bool bn_bit(const uint32_t* a, int i) { return (a[i / 32] >> (i % 32)) & 1; }

struct Mont {
    int      n = 0;
    uint32_t m[BN_MAX] = {};
    uint32_t m0inv = 0;           // -m^-1 mod 2^32
    uint32_t one[BN_MAX] = {};    // R mod m (o 1 em forma de Montgomery)
    uint32_t rr[BN_MAX] = {};     // R^2 mod m

    bool init(const uint8_t* be, size_t len) {
        while (len && !be[0]) { ++be; --len; }
        if (!len || len > (BN_MAX - 2) * 4) return false;
        n = static_cast<int>((len + 3) / 4);
        bn_from_be(m, n, be, len);
        if (!(m[0] & 1)) return false;               // Montgomery exige modulo impar
        uint32_t x = m[0];
        for (int i = 0; i < 5; ++i) x *= 2 - m[0] * x;   // Newton: x = m0^-1 mod 2^32
        m0inv = 0 - x;
        uint32_t t[BN_MAX] = {1};
        for (int i = 0; i < 2 * 32 * n; ++i) {         // 2^(32n) e depois 2^(64n) mod m
            uint32_t carry = t[n - 1] >> 31;
            for (int k = n - 1; k > 0; --k) t[k] = (t[k] << 1) | (t[k - 1] >> 31);
            t[0] <<= 1;
            if (carry || bn_cmp(t, m, n) >= 0) bn_sub(t, t, m, n);
            if (i == 32 * n - 1) memcpy(one, t, sizeof(uint32_t) * size_t(n));
        }
        memcpy(rr, t, sizeof(uint32_t) * size_t(n));
        return true;
    }
    // r = a * b * R^-1 mod m (r pode ser a ou b).
    void mul(uint32_t* r, const uint32_t* a, const uint32_t* b) const {
        uint32_t t[BN_MAX + 2] = {};
        for (int i = 0; i < n; ++i) {
            uint64_t c = 0;
            for (int j = 0; j < n; ++j) { uint64_t s = uint64_t(a[j]) * b[i] + t[j] + c; t[j] = static_cast<uint32_t>(s); c = s >> 32; }
            uint64_t s = uint64_t(t[n]) + c;
            t[n] = static_cast<uint32_t>(s);
            t[n + 1] = static_cast<uint32_t>(s >> 32);
            uint32_t q = t[0] * m0inv;
            s = uint64_t(q) * m[0] + t[0];
            c = s >> 32;
            for (int j = 1; j < n; ++j) { s = uint64_t(q) * m[j] + t[j] + c; t[j - 1] = static_cast<uint32_t>(s); c = s >> 32; }
            s = uint64_t(t[n]) + c;
            t[n - 1] = static_cast<uint32_t>(s);
            t[n] = t[n + 1] + static_cast<uint32_t>(s >> 32);
        }
        if (t[n] || bn_cmp(t, m, n) >= 0) bn_sub(t, t, m, n);
        memcpy(r, t, sizeof(uint32_t) * size_t(n));
    }
    void to(uint32_t* r, const uint32_t* a) const { mul(r, a, rr); }
    void from(uint32_t* r, const uint32_t* a) const { uint32_t u[BN_MAX] = {1}; mul(r, a, u); }
    void add(uint32_t* r, const uint32_t* a, const uint32_t* b) const {
        uint32_t c = bn_add(r, a, b, n);
        if (c || bn_cmp(r, m, n) >= 0) bn_sub(r, r, m, n);
    }
    void sub(uint32_t* r, const uint32_t* a, const uint32_t* b) const {
        if (bn_sub(r, a, b, n)) bn_add(r, r, m, n);
    }
    // r = base^exp (base e r em forma de Montgomery; exp em limbos, ebits bits).
    void pow(uint32_t* r, const uint32_t* base, const uint32_t* exp, int ebits) const {
        uint32_t acc[BN_MAX];
        memcpy(acc, one, sizeof(uint32_t) * size_t(n));
        for (int i = ebits - 1; i >= 0; --i) {
            mul(acc, acc, acc);
            if (bn_bit(exp, i)) mul(acc, acc, base);
        }
        memcpy(r, acc, sizeof(uint32_t) * size_t(n));
    }
    // Inverso por Fermat (m primo): a^(m-2). a e r em forma de Montgomery.
    void inv(uint32_t* r, const uint32_t* a) const {
        uint32_t e[BN_MAX], two[BN_MAX] = {2};
        bn_sub(e, m, two, n);
        pow(r, a, e, bn_bits(e, n));
    }
};

} // namespace crypto

