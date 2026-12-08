#pragma once
// ChaCha20, Poly1305 e o AEAD ChaCha20-Poly1305 (RFC 8439). Tempo constante:
// so somas, XOR e rotacoes; Poly1305 em limbos de 26 bits (sem divisao).
#include "sha2.hpp"

namespace crypto {

inline uint32_t le32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24; }
inline void put_le32(uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); p[2] = static_cast<uint8_t>(v >> 16); p[3] = static_cast<uint8_t>(v >> 24); }

inline void chacha20_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
    for (int i = 0; i < 8; ++i) s[4 + i] = le32(key + 4 * i);
    s[12] = counter;
    for (int i = 0; i < 3; ++i) s[13 + i] = le32(nonce + 4 * i);
    uint32_t x[16];
    for (int i = 0; i < 16; ++i) x[i] = s[i];
    auto rotl = [](uint32_t v, int r) { return (v << r) | (v >> (32 - r)); };
    auto qr = [&](int a, int b, int c, int d) {
        x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 16);
        x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 12);
        x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 8);
        x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 7);
    };
    for (int i = 0; i < 10; ++i) {
        qr(0, 4, 8, 12); qr(1, 5, 9, 13); qr(2, 6, 10, 14); qr(3, 7, 11, 15);
        qr(0, 5, 10, 15); qr(1, 6, 11, 12); qr(2, 7, 8, 13); qr(3, 4, 9, 14);
    }
    for (int i = 0; i < 16; ++i) put_le32(out + 4 * i, x[i] + s[i]);
    wipe(x, sizeof(x)); wipe(s, sizeof(s));
}

inline void chacha20_xor(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], const uint8_t* in, uint8_t* out, size_t n) {
    uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
    for (int i = 0; i < 8; ++i) s[4 + i] = le32(key + 4 * i);
    for (int i = 0; i < 3; ++i) s[13 + i] = le32(nonce + 4 * i);
    uint32_t x[16], ks_w[16];
    auto rotl = [](uint32_t v, int r) { return (v << r) | (v >> (32 - r)); };
    auto qr = [&](int a, int b, int c, int d) {
        x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 16);
        x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 12);
        x[a] += x[b]; x[d] = rotl(x[d] ^ x[a], 8);
        x[c] += x[d]; x[b] = rotl(x[b] ^ x[c], 7);
    };
    while (n) {
        s[12] = counter++;
        for (int i = 0; i < 16; ++i) x[i] = s[i];
        for (int i = 0; i < 10; ++i) {
            qr(0, 4, 8, 12); qr(1, 5, 9, 13); qr(2, 6, 10, 14); qr(3, 7, 11, 15);
            qr(0, 5, 10, 15); qr(1, 6, 11, 12); qr(2, 7, 8, 13); qr(3, 4, 9, 14);
        }
        for (int i = 0; i < 16; ++i) ks_w[i] = x[i] + s[i];
        const auto* ks = reinterpret_cast<const uint8_t*>(ks_w);
        if (n >= 64) {
            for (int i = 0; i < 8; ++i) {
                uint64_t a, b;
                memcpy(&a, in + 8 * i, 8);
                memcpy(&b, ks + 8 * i, 8);
                uint64_t r = a ^ b;
                memcpy(out + 8 * i, &r, 8);
            }
            in += 64; out += 64; n -= 64;
        } else {
            for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(in[i] ^ ks[i]);
            n = 0;
        }
    }
    wipe(ks_w, sizeof(ks_w)); wipe(x, sizeof(x)); wipe(s, sizeof(s));
}

// Poly1305 (versao "donna" de 32 bits).
struct Poly1305 {
    uint32_t r[5] = {}, h[5] = {}, pad[4] = {};
    uint8_t  buf[16] = {};
    size_t   n = 0;

    void init(const uint8_t key[32]) {
        r[0] = (le32(key)) & 0x3ffffff;
        r[1] = (le32(key + 3) >> 2) & 0x3ffff03;
        r[2] = (le32(key + 6) >> 4) & 0x3ffc0ff;
        r[3] = (le32(key + 9) >> 6) & 0x3f03fff;
        r[4] = (le32(key + 12) >> 8) & 0x00fffff;
        for (int i = 0; i < 5; ++i) h[i] = 0;
        for (int i = 0; i < 4; ++i) pad[i] = le32(key + 16 + 4 * i);
        n = 0;
    }
    void blocks(const uint8_t* m, size_t len, uint32_t hibit) {
        uint32_t r0 = r[0], r1 = r[1], r2 = r[2], r3 = r[3], r4 = r[4];
        uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
        uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4];
        while (len >= 16) {
            h0 += (le32(m)) & 0x3ffffff;
            h1 += (le32(m + 3) >> 2) & 0x3ffffff;
            h2 += (le32(m + 6) >> 4) & 0x3ffffff;
            h3 += (le32(m + 9) >> 6) & 0x3ffffff;
            h4 += (le32(m + 12) >> 8) | hibit;
            uint64_t d0 = uint64_t(h0) * r0 + uint64_t(h1) * s4 + uint64_t(h2) * s3 + uint64_t(h3) * s2 + uint64_t(h4) * s1;
            uint64_t d1 = uint64_t(h0) * r1 + uint64_t(h1) * r0 + uint64_t(h2) * s4 + uint64_t(h3) * s3 + uint64_t(h4) * s2;
            uint64_t d2 = uint64_t(h0) * r2 + uint64_t(h1) * r1 + uint64_t(h2) * r0 + uint64_t(h3) * s4 + uint64_t(h4) * s3;
            uint64_t d3 = uint64_t(h0) * r3 + uint64_t(h1) * r2 + uint64_t(h2) * r1 + uint64_t(h3) * r0 + uint64_t(h4) * s4;
            uint64_t d4 = uint64_t(h0) * r4 + uint64_t(h1) * r3 + uint64_t(h2) * r2 + uint64_t(h3) * r1 + uint64_t(h4) * r0;
            uint32_t c;
            c = uint32_t(d0 >> 26); h0 = uint32_t(d0) & 0x3ffffff;
            d1 += c; c = uint32_t(d1 >> 26); h1 = uint32_t(d1) & 0x3ffffff;
            d2 += c; c = uint32_t(d2 >> 26); h2 = uint32_t(d2) & 0x3ffffff;
            d3 += c; c = uint32_t(d3 >> 26); h3 = uint32_t(d3) & 0x3ffffff;
            d4 += c; c = uint32_t(d4 >> 26); h4 = uint32_t(d4) & 0x3ffffff;
            h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff;
            h1 += c;
            m += 16; len -= 16;
        }
        h[0] = h0; h[1] = h1; h[2] = h2; h[3] = h3; h[4] = h4;
    }
    void update(const uint8_t* m, size_t len) {
        if (n) {
            size_t take = 16 - n < len ? 16 - n : len;
            memcpy(buf + n, m, take); n += take; m += take; len -= take;
            if (n < 16) return;
            blocks(buf, 16, 1u << 24); n = 0;
        }
        size_t full = len & ~static_cast<size_t>(15);
        if (full) { blocks(m, full, 1u << 24); m += full; len -= full; }
        if (len) { memcpy(buf, m, len); n = len; }
    }
    void final(uint8_t tag[16]) {
        if (n) {
            buf[n] = 1;
            for (size_t i = n + 1; i < 16; ++i) buf[i] = 0;
            blocks(buf, 16, 0);
        }
        uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4], c;
        c = h1 >> 26; h1 &= 0x3ffffff; h2 += c; c = h2 >> 26; h2 &= 0x3ffffff;
        h3 += c; c = h3 >> 26; h3 &= 0x3ffffff; h4 += c; c = h4 >> 26; h4 &= 0x3ffffff;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
        uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
        uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
        uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
        uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
        uint32_t g4 = h4 + c - (1u << 26);
        uint32_t mask = (g4 >> 31) - 1;                 // h >= p ? usa g : usa h (sem desvio)
        g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
        mask = ~mask;
        h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2; h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;
        h0 = (h0 | (h1 << 26)); h1 = ((h1 >> 6) | (h2 << 20)); h2 = ((h2 >> 12) | (h3 << 14)); h3 = ((h3 >> 18) | (h4 << 8));
        uint64_t f;
        f = uint64_t(h0) + pad[0]; h0 = uint32_t(f);
        f = uint64_t(h1) + pad[1] + (f >> 32); h1 = uint32_t(f);
        f = uint64_t(h2) + pad[2] + (f >> 32); h2 = uint32_t(f);
        f = uint64_t(h3) + pad[3] + (f >> 32); h3 = uint32_t(f);
        put_le32(tag, h0); put_le32(tag + 4, h1); put_le32(tag + 8, h2); put_le32(tag + 12, h3);
        wipe(this, sizeof(*this));
    }
};

// AEAD (RFC 8439 2.8). seal: out = cifrado || tag(16). open: false se o tag nao confere.
struct ChaChaPoly {
    static constexpr size_t KEY = 32, TAG = 16;
    static void mac(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t alen, const uint8_t* ct, size_t clen, uint8_t tag[16]) {
        uint8_t otk[64];
        chacha20_block(key, 0, nonce, otk);
        Poly1305 p;
        p.init(otk);
        static constexpr uint8_t zero[16] = {};
        p.update(aad, alen);
        if (alen % 16) p.update(zero, 16 - alen % 16);
        p.update(ct, clen);
        if (clen % 16) p.update(zero, 16 - clen % 16);
        uint8_t lens[16];
        for (int i = 0; i < 8; ++i) { lens[i] = static_cast<uint8_t>(uint64_t(alen) >> (8 * i)); lens[8 + i] = static_cast<uint8_t>(uint64_t(clen) >> (8 * i)); }
        p.update(lens, 16);
        p.final(tag);
        wipe(otk, sizeof(otk));
    }
    static void seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t alen, const uint8_t* pt, size_t n, uint8_t* out) {
        chacha20_xor(key, 1, nonce, pt, out, n);
        mac(key, nonce, aad, alen, out, n, out + n);
    }
    static bool open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t alen, const uint8_t* in, size_t n, uint8_t* out) {
        if (n < TAG) return false;
        size_t clen = n - TAG;
        uint8_t tag[16];
        mac(key, nonce, aad, alen, in, clen, tag);
        if (!ct_equal(tag, in + clen, 16)) return false;   // so decifra depois de autenticar
        chacha20_xor(key, 1, nonce, in, out, clen);
        return true;
    }
};

} // namespace crypto

