#pragma once
// SHA-256, SHA-384 e SHA-512 (FIPS 180-4), HMAC (RFC 2104) e HKDF (RFC 5869).
// Incrementais, sem alocacao. Usados pelo TLS 1.3, X.509 e pelo gerador
// de numeros aleatorios do kernel.
#include "../../include/types.hpp"
#include "../../arch/cpu.hpp"

#if defined(__x86_64__)
#ifndef _MM_MALLOC_H_INCLUDED
#define _MM_MALLOC_H_INCLUDED 1
#endif
#ifndef __MM_MALLOC_H
#define __MM_MALLOC_H 1
#endif
#include <immintrin.h>
#define GIRA_X86_SHANI 1
#elif defined(__aarch64__)
#include <arm_neon.h>
#define GIRA_ARM64_SHA2 1
#endif

namespace crypto {

// Comparacao em tempo constante (nao vaza onde os bytes diferem).
inline bool ct_equal(const void* a, const void* b, size_t n) {
    const uint8_t* x = static_cast<const uint8_t*>(a);
    const uint8_t* y = static_cast<const uint8_t*>(b);
    uint8_t d = 0;
    for (size_t i = 0; i < n; ++i) d |= static_cast<uint8_t>(x[i] ^ y[i]);
    return d == 0;
}

inline void secure_zero(void* p, size_t n) noexcept { // apaga segredos com barreira volatil anti-DSE
    if (!p || !n) return;
    volatile uint8_t* v = static_cast<volatile uint8_t*>(p);
    while (n--) *v++ = 0;
#if defined(__GNUC__) || defined(__clang__)
    asm volatile("" : : "r"(p) : "memory");
#endif
}

inline void wipe(void* p, size_t n) noexcept {
    secure_zero(p, n);
}

struct Sha256 {
    static constexpr size_t SIZE = 32, BLOCK = 64;
    static constexpr uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

    // valor inicial no proprio membro: construtor constante (objetos constinit do kernel)
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint64_t len = 0;
    uint8_t  buf[64] = {};
    size_t   n = 0;

    static inline bool& hw_accel_enabled() { static bool on = true; return on; }
    static inline bool use_hw() {
#if defined(GIRA_X86_SHANI)
        return hw_accel_enabled() && cpu::features().sha && cpu::features().sse41 && cpu::features().ssse3;
#elif defined(GIRA_ARM64_SHA2)
        return hw_accel_enabled() && cpu::features().arm_sha2;
#else
        return false;
#endif
    }

    static inline const char* hw_sha_label() {
#if defined(GIRA_X86_SHANI)
        if (use_hw()) return "Intel SHA-NI (hardware)";
#elif defined(GIRA_ARM64_SHA2)
        if (use_hw()) return "ARMv8-SHA2 (hardware)";
#endif
        return "SHA-256 (software)";
    }

    void init() {
        static constexpr uint32_t IV[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        for (int i = 0; i < 8; ++i) h[i] = IV[i];
        len = 0; n = 0;
    }
    static uint32_t ror(uint32_t x, int r) { return (x >> r) | (x << (32 - r)); }

#if defined(GIRA_X86_SHANI)
    __attribute__((target("sha,sse4.1,ssse3"))) void block_shani(const uint8_t* p) {
        const __m128i mask = _mm_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL);
        __m128i tmp = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h)), 0xB1);     // C D A B
        __m128i st1 = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h + 4)), 0x1B); // E F G H
        __m128i st0 = _mm_alignr_epi8(tmp, st1, 8);                                                       // A B E F
        st1 = _mm_blend_epi16(st1, tmp, 0xF0);                                                            // C D G H
        __m128i abef_save = st0, cdgh_save = st1;

        __m128i m0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 0)), mask);
        __m128i m1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16)), mask);
        __m128i m2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 32)), mask);
        __m128i m3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 48)), mask);

#define GIRA_SHANI_RND4(M, IDX) do { \
            __m128i msg = _mm_add_epi32((M), _mm_loadu_si128(reinterpret_cast<const __m128i*>(K + (IDX)))); \
            st1 = _mm_sha256rnds2_epu32(st1, st0, msg); \
            msg = _mm_shuffle_epi32(msg, 0x0E); \
            st0 = _mm_sha256rnds2_epu32(st0, st1, msg); \
        } while (0)
#define GIRA_SHANI_SCHED(A, B, C, D) do { \
            (A) = _mm_sha256msg1_epu32((A), (B)); \
            (A) = _mm_add_epi32((A), _mm_alignr_epi8((D), (C), 4)); \
            (A) = _mm_sha256msg2_epu32((A), (D)); \
        } while (0)

        GIRA_SHANI_RND4(m0, 0);  GIRA_SHANI_RND4(m1, 4);  GIRA_SHANI_RND4(m2, 8);  GIRA_SHANI_RND4(m3, 12);
        GIRA_SHANI_SCHED(m0, m1, m2, m3); GIRA_SHANI_RND4(m0, 16);
        GIRA_SHANI_SCHED(m1, m2, m3, m0); GIRA_SHANI_RND4(m1, 20);
        GIRA_SHANI_SCHED(m2, m3, m0, m1); GIRA_SHANI_RND4(m2, 24);
        GIRA_SHANI_SCHED(m3, m0, m1, m2); GIRA_SHANI_RND4(m3, 28);
        GIRA_SHANI_SCHED(m0, m1, m2, m3); GIRA_SHANI_RND4(m0, 32);
        GIRA_SHANI_SCHED(m1, m2, m3, m0); GIRA_SHANI_RND4(m1, 36);
        GIRA_SHANI_SCHED(m2, m3, m0, m1); GIRA_SHANI_RND4(m2, 40);
        GIRA_SHANI_SCHED(m3, m0, m1, m2); GIRA_SHANI_RND4(m3, 44);
        GIRA_SHANI_SCHED(m0, m1, m2, m3); GIRA_SHANI_RND4(m0, 48);
        GIRA_SHANI_SCHED(m1, m2, m3, m0); GIRA_SHANI_RND4(m1, 52);
        GIRA_SHANI_SCHED(m2, m3, m0, m1); GIRA_SHANI_RND4(m2, 56);
        GIRA_SHANI_SCHED(m3, m0, m1, m2); GIRA_SHANI_RND4(m3, 60);

#undef GIRA_SHANI_SCHED
#undef GIRA_SHANI_RND4

        st0 = _mm_add_epi32(st0, abef_save);
        st1 = _mm_add_epi32(st1, cdgh_save);

        tmp = _mm_shuffle_epi32(st0, 0x1B); // A B E F
        st1 = _mm_shuffle_epi32(st1, 0xB1); // G H C D
        st0 = _mm_blend_epi16(tmp, st1, 0xF0); // A B C D
        st1 = _mm_alignr_epi8(st1, tmp, 8);    // E F G H
        _mm_storeu_si128(reinterpret_cast<__m128i*>(h), st0);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(h + 4), st1);
    }
#elif defined(GIRA_ARM64_SHA2)
    __attribute__((target("sha2"))) void block_arm64_sha2(const uint8_t* p) {
        uint32x4_t st0 = vld1q_u32(h);
        uint32x4_t st1 = vld1q_u32(h + 4);
        uint32x4_t abcd_save = st0, efgh_save = st1;
        uint32x4_t m0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 0)));
        uint32x4_t m1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16)));
        uint32x4_t m2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 32)));
        uint32x4_t m3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 48)));

#define GIRA_ARM_RND4(M, IDX) do { \
            uint32x4_t wk = vaddq_u32((M), vld1q_u32(K + (IDX))); \
            uint32x4_t t0 = st0; \
            st0 = vsha256hq_u32(st0, st1, wk); \
            st1 = vsha256h2q_u32(st1, t0, wk); \
        } while (0)
#define GIRA_ARM_SCHED(A, B, C, D) do { \
            (A) = vsha256su1q_u32(vsha256su0q_u32((A), (B)), (C), (D)); \
        } while (0)

        GIRA_ARM_RND4(m0, 0);  GIRA_ARM_RND4(m1, 4);  GIRA_ARM_RND4(m2, 8);  GIRA_ARM_RND4(m3, 12);
        GIRA_ARM_SCHED(m0, m1, m2, m3); GIRA_ARM_RND4(m0, 16);
        GIRA_ARM_SCHED(m1, m2, m3, m0); GIRA_ARM_RND4(m1, 20);
        GIRA_ARM_SCHED(m2, m3, m0, m1); GIRA_ARM_RND4(m2, 24);
        GIRA_ARM_SCHED(m3, m0, m1, m2); GIRA_ARM_RND4(m3, 28);
        GIRA_ARM_SCHED(m0, m1, m2, m3); GIRA_ARM_RND4(m0, 32);
        GIRA_ARM_SCHED(m1, m2, m3, m0); GIRA_ARM_RND4(m1, 36);
        GIRA_ARM_SCHED(m2, m3, m0, m1); GIRA_ARM_RND4(m2, 40);
        GIRA_ARM_SCHED(m3, m0, m1, m2); GIRA_ARM_RND4(m3, 44);
        GIRA_ARM_SCHED(m0, m1, m2, m3); GIRA_ARM_RND4(m0, 48);
        GIRA_ARM_SCHED(m1, m2, m3, m0); GIRA_ARM_RND4(m1, 52);
        GIRA_ARM_SCHED(m2, m3, m0, m1); GIRA_ARM_RND4(m2, 56);
        GIRA_ARM_SCHED(m3, m0, m1, m2); GIRA_ARM_RND4(m3, 60);

#undef GIRA_ARM_SCHED
#undef GIRA_ARM_RND4

        vst1q_u32(h, vaddq_u32(st0, abcd_save));
        vst1q_u32(h + 4, vaddq_u32(st1, efgh_save));
    }
#endif

    void block_sw(const uint8_t* p) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) { uint32_t v; memcpy(&v, p + 4 * i, 4); w[i] = __builtin_bswap32(v); }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void block(const uint8_t* p) {
#if defined(GIRA_X86_SHANI)
        if (use_hw()) { block_shani(p); return; }
#elif defined(GIRA_ARM64_SHA2)
        if (use_hw()) { block_arm64_sha2(p); return; }
#endif
        block_sw(p);
    }
    void update(const void* data, size_t len_in) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        len += len_in;
        while (len_in) {
            if (n == 0 && len_in >= 64) { block(p); p += 64; len_in -= 64; continue; }
            size_t take = 64 - n < len_in ? 64 - n : len_in;
            memcpy(buf + n, p, take);
            n += take; p += take; len_in -= take;
            if (n == 64) { block(buf); n = 0; }
        }
    }
    void final(uint8_t* out) {
        uint64_t bits = len * 8;
        buf[n++] = 0x80;
        if (n > 56) {
            memset(buf + n, 0, 64 - n);
            block(buf);
            n = 0;
        }
        memset(buf + n, 0, 56 - n);
        uint64_t be_bits = __builtin_bswap64(bits);
        memcpy(buf + 56, &be_bits, 8);
        block(buf);
        n = 0;
        for (int i = 0; i < 8; ++i) { uint32_t v = __builtin_bswap32(h[i]); memcpy(out + 4 * i, &v, 4); }
        wipe(buf, sizeof(buf));
    }
    static void hash(const void* d, size_t n, uint8_t* out) { Sha256 s; s.update(d, n); s.final(out); }
};

struct Sha512 {
    static constexpr size_t SIZE = 64, BLOCK = 128;
    uint64_t h[8] = {};
    uint64_t len = 0;
    uint8_t  buf[128] = {};
    size_t   n = 0;
    size_t   out_len = 64;

    Sha512() { init(); }
    void init() {
        static constexpr uint64_t IV[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                           0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
        for (int i = 0; i < 8; ++i) h[i] = IV[i];
        len = 0; n = 0; out_len = 64;
    }
    static uint64_t ror(uint64_t x, int r) { return (x >> r) | (x << (64 - r)); }
    void block(const uint8_t* p) {
        static constexpr uint64_t K[80] = {
            0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
            0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
            0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
            0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
            0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
            0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
            0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
            0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
            0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
            0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
            0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
            0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
            0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
            0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};
        uint64_t w[80];
        for (int i = 0; i < 16; ++i) { uint64_t v; memcpy(&v, p + 8 * i, 8); w[i] = __builtin_bswap64(v); }
        for (int i = 16; i < 80; ++i) {
            uint64_t s0 = ror(w[i - 15], 1) ^ ror(w[i - 15], 8) ^ (w[i - 15] >> 7);
            uint64_t s1 = ror(w[i - 2], 19) ^ ror(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 80; ++i) {
            uint64_t t1 = hh + (ror(e, 14) ^ ror(e, 18) ^ ror(e, 41)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            uint64_t t2 = (ror(a, 28) ^ ror(a, 34) ^ ror(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const void* data, size_t len_in) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        len += len_in;
        while (len_in) {
            if (n == 0 && len_in >= 128) { block(p); p += 128; len_in -= 128; continue; }
            size_t take = 128 - n < len_in ? 128 - n : len_in;
            memcpy(buf + n, p, take);
            n += take; p += take; len_in -= take;
            if (n == 128) { block(buf); n = 0; }
        }
    }
    void final(uint8_t* out) {
        uint64_t bits = len * 8;                       // mensagens < 2^61 bytes: a metade alta e zero
        buf[n++] = 0x80;
        if (n > 112) {
            memset(buf + n, 0, 128 - n);
            block(buf);
            n = 0;
        }
        memset(buf + n, 0, 120 - n);
        uint64_t be_bits = __builtin_bswap64(bits);
        memcpy(buf + 120, &be_bits, 8);
        block(buf);
        n = 0;
        for (size_t i = 0; i < out_len; ++i) out[i] = static_cast<uint8_t>(h[i / 8] >> (56 - 8 * (i % 8)));
        wipe(buf, sizeof(buf));
    }
    static void hash(const void* d, size_t n, uint8_t* out) { Sha512 s; s.update(d, n); s.final(out); }
};

struct Sha384 : Sha512 {
    static constexpr size_t SIZE = 48;
    Sha384() { init(); }
    void init() {
        static constexpr uint64_t IV[8] = {0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
                                           0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL};
        for (int i = 0; i < 8; ++i) h[i] = IV[i];
        len = 0; n = 0; out_len = 48;
    }
    static void hash(const void* d, size_t n, uint8_t* out) { Sha384 s; s.update(d, n); s.final(out); }
};

template <typename H>
struct Hmac {
    H inner, outer;
    void init(const void* key, size_t klen) {
        uint8_t k[H::BLOCK] = {};
        if (klen > H::BLOCK) { H::hash(key, klen, k); }
        else memcpy(k, key, klen);
        uint8_t ipad[H::BLOCK], opad[H::BLOCK];
        for (size_t i = 0; i < H::BLOCK; ++i) { ipad[i] = static_cast<uint8_t>(k[i] ^ 0x36); opad[i] = static_cast<uint8_t>(k[i] ^ 0x5c); }
        inner.init(); inner.update(ipad, H::BLOCK);
        outer.init(); outer.update(opad, H::BLOCK);
        wipe(k, sizeof(k)); wipe(ipad, sizeof(ipad)); wipe(opad, sizeof(opad));
    }
    void update(const void* d, size_t n) { inner.update(d, n); }
    void final(uint8_t* out) {
        uint8_t ih[H::SIZE];
        inner.final(ih);
        outer.update(ih, H::SIZE);
        outer.final(out);
        secure_zero(ih, sizeof(ih));
    }
    static void mac(const void* key, size_t klen, const void* d, size_t n, uint8_t* out) {
        Hmac h; h.init(key, klen); h.update(d, n); h.final(out);
        secure_zero(&h, sizeof(h));
    }
};

template <typename H>
inline void hkdf_extract(const void* salt, size_t slen, const void* ikm, size_t ilen, uint8_t* prk) {
    uint8_t zero[H::SIZE] = {};
    if (!salt || !slen) { salt = zero; slen = H::SIZE; }
    Hmac<H>::mac(salt, slen, ikm, ilen, prk);
}

template <typename H>
inline bool hkdf_expand(const uint8_t* prk, size_t plen, const void* info, size_t ilen, uint8_t* out, size_t olen) {
    if (olen > 255 * H::SIZE) return false;
    uint8_t t[H::SIZE];
    size_t tlen = 0, done = 0;
    for (uint8_t i = 1; done < olen; ++i) {
        Hmac<H> h;
        h.init(prk, plen);
        h.update(t, tlen);
        h.update(info, ilen);
        h.update(&i, 1);
        h.final(t);
        secure_zero(&h, sizeof(h));
        tlen = H::SIZE;
        size_t take = olen - done < H::SIZE ? olen - done : H::SIZE;
        memcpy(out + done, t, take);
        done += take;
    }
    wipe(t, sizeof(t));
    return true;
}

} // namespace crypto

