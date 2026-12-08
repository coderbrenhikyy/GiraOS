#pragma once
// AES-128/256 (FIPS 197) e AEAD AES-GCM (NIST SP 800-38D).
//
// v1.6/v1.7 — Seguranca e desempenho de nivel producao em x86_64 e ARM64:
//  * S-box 100% tempo constante por inversao algebrica em GF(2^8) (x^254 + afim):
//    zero leituras de tabela indexadas por segredos (elimina cache-timing).
//  * Despacho em tempo de execucao para instrucoes de hardware:
//    - x86_64: AES-NI (aesenc/aesenclast) e PCLMULQDQ (carry-less multiply GF(2^128));
//    - ARM64 : ARMv8-AES (vaeseq_u8/vaesmcq_u8) e ARMv8-PMULL (vmull_p64).
//  * Fallback GHASH em software: tabela Shoup de 4 bits com selecao em tempo constante
//    por mascaras (32 passos em vez de 128, sem indexacao dependente de dados secretos).
#include "sha2.hpp"
#include "../../arch/cpu.hpp"

#if defined(__x86_64__)
#ifndef _MM_MALLOC_H_INCLUDED
#define _MM_MALLOC_H_INCLUDED 1
#endif
#ifndef __MM_MALLOC_H
#define __MM_MALLOC_H 1
#endif
#include <emmintrin.h>
#include <tmmintrin.h>
#include <wmmintrin.h>
#define GIRA_X86_CRYPTO 1
#elif defined(__aarch64__)
#include <arm_neon.h>
#define GIRA_ARM64_CRYPTO 1
#endif

namespace crypto {

struct Aes {
    uint32_t rk[60] = {};
    int      rounds = 0;

    // Multiplicacao em GF(2^8) modulo x^8 + x^4 + x^3 + x + 1 (0x1B), 100% tempo constante.
    static inline uint8_t gf_mul(uint8_t a, uint8_t b) {
        uint8_t p = 0;
        for (int i = 0; i < 8; ++i) {
            uint8_t m = static_cast<uint8_t>(0u - (b & 1u));
            p ^= static_cast<uint8_t>(a & m);
            uint8_t hi = static_cast<uint8_t>(0u - ((a >> 7) & 1u));
            a = static_cast<uint8_t>((a << 1) ^ (0x1Bu & hi));
            b >>= 1;
        }
        return p;
    }
    // Quadrado em GF(2^8) e linear (x^(2k) mod 0x11B): 100% tempo constante e sem laco.
    static inline uint8_t gf_sq(uint8_t a) {
        return static_cast<uint8_t>(
            ((0u - ((a >> 0) & 1u)) & 0x01u) ^
            ((0u - ((a >> 1) & 1u)) & 0x04u) ^
            ((0u - ((a >> 2) & 1u)) & 0x10u) ^
            ((0u - ((a >> 3) & 1u)) & 0x40u) ^
            ((0u - ((a >> 4) & 1u)) & 0x1Bu) ^
            ((0u - ((a >> 5) & 1u)) & 0x6Cu) ^
            ((0u - ((a >> 6) & 1u)) & 0xABu) ^
            ((0u - ((a >> 7) & 1u)) & 0x9Au));
    }
    static inline uint8_t rotl8(uint8_t x, int r) { return static_cast<uint8_t>((x << r) | (x >> (8 - r))); }

    // S-box FIPS 197 em tempo constante: inverso multiplicativo x^254 em GF(2^8) + transformacao afim.
    static inline uint8_t ct_sbox(uint8_t x) {
        uint8_t x2   = gf_sq(x);
        uint8_t x3   = gf_mul(x2, x);
        uint8_t x6   = gf_sq(x3);
        uint8_t x12  = gf_sq(x6);
        uint8_t x15  = gf_mul(x12, x3);
        uint8_t x30  = gf_sq(x15);
        uint8_t x60  = gf_sq(x30);
        uint8_t x120 = gf_sq(x60);
        uint8_t x240 = gf_sq(x120);
        uint8_t x252 = gf_mul(x240, x12);
        uint8_t inv  = gf_mul(x252, x2); // x^254: 0 -> 0, x != 0 -> x^(-1)
        return static_cast<uint8_t>(inv ^ rotl8(inv, 1) ^ rotl8(inv, 2) ^ rotl8(inv, 3) ^ rotl8(inv, 4) ^ 0x63u);
    }

    // S-box inversa FIPS 197 em tempo constante: afim inversa + x^254 em GF(2^8).
    static inline uint8_t ct_inv_sbox(uint8_t y) {
        uint8_t x    = static_cast<uint8_t>(rotl8(y, 1) ^ rotl8(y, 3) ^ rotl8(y, 6) ^ 0x05u);
        uint8_t x2   = gf_sq(x);
        uint8_t x3   = gf_mul(x2, x);
        uint8_t x6   = gf_sq(x3);
        uint8_t x12  = gf_sq(x6);
        uint8_t x15  = gf_mul(x12, x3);
        uint8_t x30  = gf_sq(x15);
        uint8_t x60  = gf_sq(x30);
        uint8_t x120 = gf_sq(x60);
        uint8_t x240 = gf_sq(x120);
        uint8_t x252 = gf_mul(x240, x12);
        return gf_mul(x252, x2);
    }

    static inline uint32_t sub_word(uint32_t w) {
        return (static_cast<uint32_t>(ct_sbox(static_cast<uint8_t>(w >> 24))) << 24) |
               (static_cast<uint32_t>(ct_sbox(static_cast<uint8_t>(w >> 16))) << 16) |
               (static_cast<uint32_t>(ct_sbox(static_cast<uint8_t>(w >> 8)))  << 8)  |
                static_cast<uint32_t>(ct_sbox(static_cast<uint8_t>(w)));
    }

    bool set_key(const uint8_t* key, size_t len) {
        int nk = len == 16 ? 4 : len == 32 ? 8 : 0;
        if (!nk) return false;
        rounds = nk + 6;
        for (int i = 0; i < nk; ++i) {
            rk[i] = (static_cast<uint32_t>(key[4 * i]) << 24) |
                    (static_cast<uint32_t>(key[4 * i + 1]) << 16) |
                    (static_cast<uint32_t>(key[4 * i + 2]) << 8) |
                     static_cast<uint32_t>(key[4 * i + 3]);
        }
        uint32_t rcon = 1;
        for (int i = nk; i < 4 * (rounds + 1); ++i) {
            uint32_t t = rk[i - 1];
            if (i % nk == 0) {
                t = sub_word((t << 8) | (t >> 24)) ^ (rcon << 24);
                rcon = (rcon << 1) ^ ((rcon >> 7) * 0x11bu);
            } else if (nk == 8 && i % nk == 4) {
                t = sub_word(t);
            }
            rk[i] = rk[i - nk] ^ t;
        }
        return true;
    }

    void clear() noexcept {
        secure_zero(rk, sizeof(rk));
        rounds = 0;
    }

    static inline uint8_t xt(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x >> 7) * 0x1bu)); }

    // Caminho 100% software em tempo constante (ARM64, ARMv7, RISC-V e x86_64 sem AES-NI).
    void encrypt_sw(const uint8_t in[16], uint8_t out[16]) const {
        uint8_t s[16];
        for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(in[i] ^ (rk[i / 4] >> (24 - 8 * (i % 4))));
        uint8_t t[16]{};
        for (int r = 1; r <= rounds; ++r) {
            for (int c = 0; c < 4; ++c)
                for (int row = 0; row < 4; ++row)
                    t[4 * c + row] = ct_sbox(s[4 * ((c + row) % 4) + row]);
            if (r != rounds) {
                for (int c = 0; c < 4; ++c) {
                    uint8_t* a = t + 4 * c;
                    uint8_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], all = static_cast<uint8_t>(a0 ^ a1 ^ a2 ^ a3);
                    a[0] = static_cast<uint8_t>(a0 ^ all ^ xt(static_cast<uint8_t>(a0 ^ a1)));
                    a[1] = static_cast<uint8_t>(a1 ^ all ^ xt(static_cast<uint8_t>(a1 ^ a2)));
                    a[2] = static_cast<uint8_t>(a2 ^ all ^ xt(static_cast<uint8_t>(a2 ^ a3)));
                    a[3] = static_cast<uint8_t>(a3 ^ all ^ xt(static_cast<uint8_t>(a3 ^ a0)));
                }
            }
            for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(t[i] ^ (rk[4 * r + i / 4] >> (24 - 8 * (i % 4))));
        }
        memcpy(out, s, 16);
        secure_zero(t, sizeof(t));
        secure_zero(s, sizeof(s));
    }

    // Decifragem AES em software 100% tempo constante (para CBC, RFC 3394 Key Unwrap, HLS AES-128).
    void decrypt_sw(const uint8_t in[16], uint8_t out[16]) const {
        uint8_t s[16];
        for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(in[i] ^ (rk[4 * rounds + i / 4] >> (24 - 8 * (i % 4))));
        uint8_t t[16]{};
        for (int r = rounds - 1; r >= 0; --r) {
            for (int c = 0; c < 4; ++c)
                for (int row = 0; row < 4; ++row)
                    t[4 * ((c + row) % 4) + row] = ct_inv_sbox(s[4 * c + row]);
            for (int i = 0; i < 16; ++i) t[i] = static_cast<uint8_t>(t[i] ^ (rk[4 * r + i / 4] >> (24 - 8 * (i % 4))));
            if (r > 0) {
                for (int c = 0; c < 4; ++c) {
                    const uint8_t* a = t + 4 * c;
                    s[4 * c + 0] = static_cast<uint8_t>(gf_mul(a[0], 0x0Eu) ^ gf_mul(a[1], 0x0Bu) ^ gf_mul(a[2], 0x0Du) ^ gf_mul(a[3], 0x09u));
                    s[4 * c + 1] = static_cast<uint8_t>(gf_mul(a[0], 0x09u) ^ gf_mul(a[1], 0x0Eu) ^ gf_mul(a[2], 0x0Bu) ^ gf_mul(a[3], 0x0Du));
                    s[4 * c + 2] = static_cast<uint8_t>(gf_mul(a[0], 0x0Du) ^ gf_mul(a[1], 0x09u) ^ gf_mul(a[2], 0x0Eu) ^ gf_mul(a[3], 0x0Bu));
                    s[4 * c + 3] = static_cast<uint8_t>(gf_mul(a[0], 0x0Bu) ^ gf_mul(a[1], 0x0Du) ^ gf_mul(a[2], 0x09u) ^ gf_mul(a[3], 0x0Eu));
                }
            } else {
                memcpy(s, t, 16);
            }
        }
        memcpy(out, s, 16);
        secure_zero(t, sizeof(t));
        secure_zero(s, sizeof(s));
    }

#if defined(GIRA_X86_CRYPTO)
    static inline __m128i load_rk_ni(const uint32_t* w) {
        return _mm_set_epi32(
            static_cast<int>(__builtin_bswap32(w[3])),
            static_cast<int>(__builtin_bswap32(w[2])),
            static_cast<int>(__builtin_bswap32(w[1])),
            static_cast<int>(__builtin_bswap32(w[0])));
    }

    __attribute__((target("aes,sse2"))) void encrypt_ni(const uint8_t in[16], uint8_t out[16]) const {
        __m128i m = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in));
        m = _mm_xor_si128(m, load_rk_ni(rk));
        for (int r = 1; r < rounds; ++r) m = _mm_aesenc_si128(m, load_rk_ni(rk + 4 * r));
        m = _mm_aesenclast_si128(m, load_rk_ni(rk + 4 * rounds));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out), m);
    }

    __attribute__((target("aes,sse2"))) void decrypt_ni(const uint8_t in[16], uint8_t out[16]) const {
        __m128i m = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in));
        m = _mm_xor_si128(m, load_rk_ni(rk + 4 * rounds));
        for (int r = rounds - 1; r >= 1; --r)
            m = _mm_aesdec_si128(m, _mm_aesimc_si128(load_rk_ni(rk + 4 * r)));
        m = _mm_aesdeclast_si128(m, load_rk_ni(rk));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out), m);
    }

    __attribute__((target("aes,sse2"))) void ctr_ni(const uint8_t j0[16], const uint8_t* in, uint8_t* out, size_t n) const {
        __m128i k[15];
        for (int r = 0; r <= rounds; ++r) k[r] = load_rk_ni(rk + 4 * r);
        uint8_t cb[16], ks[16];
        memcpy(cb, j0, 16);
        while (n) {
            for (int i = 15; i >= 12; --i) if (++cb[i]) break;
            __m128i m = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(cb)), k[0]);
            for (int r = 1; r < rounds; ++r) m = _mm_aesenc_si128(m, k[r]);
            m = _mm_aesenclast_si128(m, k[rounds]);
            if (n >= 16) {
                __m128i pt = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_xor_si128(pt, m));
                in += 16; out += 16; n -= 16;
            } else {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(ks), m);
                for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(in[i] ^ ks[i]);
                n = 0;
            }
        }
        secure_zero(cb, sizeof(cb));
        secure_zero(ks, sizeof(ks));
        secure_zero(k, sizeof(k));
    }
#elif defined(GIRA_ARM64_CRYPTO)
    static inline uint8x16_t load_rk_arm64(const uint32_t* w) {
        uint8_t b[16];
        for (int i = 0; i < 4; ++i) {
            b[4 * i + 0] = static_cast<uint8_t>(w[i] >> 24);
            b[4 * i + 1] = static_cast<uint8_t>(w[i] >> 16);
            b[4 * i + 2] = static_cast<uint8_t>(w[i] >> 8);
            b[4 * i + 3] = static_cast<uint8_t>(w[i]);
        }
        return vld1q_u8(b);
    }

    __attribute__((target("aes"))) void encrypt_arm64(const uint8_t in[16], uint8_t out[16]) const {
        uint8x16_t st = vld1q_u8(in);
        for (int r = 0; r < rounds - 1; ++r) st = vaesmcq_u8(vaeseq_u8(st, load_rk_arm64(rk + 4 * r)));
        st = vaeseq_u8(st, load_rk_arm64(rk + 4 * (rounds - 1)));
        st = veorq_u8(st, load_rk_arm64(rk + 4 * rounds));
        vst1q_u8(out, st);
    }

    __attribute__((target("aes"))) void decrypt_arm64(const uint8_t in[16], uint8_t out[16]) const {
        uint8x16_t st = vld1q_u8(in);
        st = vaesimcq_u8(vaesdq_u8(st, load_rk_arm64(rk + 4 * rounds)));
        for (int r = rounds - 1; r >= 2; --r)
            st = vaesimcq_u8(vaesdq_u8(st, vaesimcq_u8(load_rk_arm64(rk + 4 * r))));
        st = vaesdq_u8(st, vaesimcq_u8(load_rk_arm64(rk + 4)));
        st = veorq_u8(st, load_rk_arm64(rk));
        vst1q_u8(out, st);
    }

    __attribute__((target("aes"))) void ctr_arm64(const uint8_t j0[16], const uint8_t* in, uint8_t* out, size_t n) const {
        uint8x16_t k[15];
        for (int r = 0; r <= rounds; ++r) k[r] = load_rk_arm64(rk + 4 * r);
        uint8_t cb[16], ks[16];
        memcpy(cb, j0, 16);
        while (n) {
            for (int i = 15; i >= 12; --i) if (++cb[i]) break;
            uint8x16_t st = vld1q_u8(cb);
            for (int r = 0; r < rounds - 1; ++r) st = vaesmcq_u8(vaeseq_u8(st, k[r]));
            st = vaeseq_u8(st, k[rounds - 1]);
            st = veorq_u8(st, k[rounds]);
            if (n >= 16) {
                uint8x16_t pt = vld1q_u8(in);
                vst1q_u8(out, veorq_u8(pt, st));
                in += 16; out += 16; n -= 16;
            } else {
                vst1q_u8(ks, st);
                for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(in[i] ^ ks[i]);
                n = 0;
            }
        }
        secure_zero(cb, sizeof(cb));
        secure_zero(ks, sizeof(ks));
        secure_zero(k, sizeof(k));
    }
#endif

    static inline bool& hw_accel_enabled() { static bool on = true; return on; }
    static inline bool use_aesni() {
#if defined(GIRA_X86_CRYPTO)
        return hw_accel_enabled() && cpu::features().aes;
#elif defined(GIRA_ARM64_CRYPTO)
        return hw_accel_enabled() && cpu::features().arm_aes;
#else
        return false;
#endif
    }
    static inline bool use_pclmul() {
#if defined(GIRA_X86_CRYPTO)
        return hw_accel_enabled() && cpu::features().pclmul && cpu::features().ssse3;
#elif defined(GIRA_ARM64_CRYPTO)
        return hw_accel_enabled() && cpu::features().arm_pmull;
#else
        return false;
#endif
    }
    static inline const char* hw_aes_label() {
#if defined(GIRA_X86_CRYPTO)
        if (use_aesni()) return use_pclmul() ? "AES-NI + PCLMULQDQ (hardware)" : "AES-NI (hardware) + Shoup 4-bit CT";
#elif defined(GIRA_ARM64_CRYPTO)
        if (use_aesni()) return use_pclmul() ? "ARMv8-AES + PMULL (hardware)" : "ARMv8-AES (hardware) + Shoup 4-bit CT";
#endif
        return "CT GF(2^8) S-box + Shoup 4-bit CT (software)";
    }

    void encrypt(const uint8_t in[16], uint8_t out[16]) const {
#if defined(GIRA_X86_CRYPTO)
        if (use_aesni()) { encrypt_ni(in, out); return; }
#elif defined(GIRA_ARM64_CRYPTO)
        if (use_aesni()) { encrypt_arm64(in, out); return; }
#endif
        encrypt_sw(in, out);
    }
    void decrypt(const uint8_t in[16], uint8_t out[16]) const {
#if defined(GIRA_X86_CRYPTO)
        if (use_aesni()) { decrypt_ni(in, out); return; }
#elif defined(GIRA_ARM64_CRYPTO)
        if (use_aesni()) { decrypt_arm64(in, out); return; }
#endif
        decrypt_sw(in, out);
    }
};

struct AesGcm {
    static constexpr size_t TAG = 16;

    // Tabela Shoup de 4 bits (H * 0..15 em GF(2^128) refletido), consultada em tempo constante.
    struct GHashTable {
        uint64_t mh[16] = {};
        uint64_t ml[16] = {};

        static inline void mul_x(uint64_t& vh, uint64_t& vl) {
            uint64_t lsb = vl & 1ULL;
            vl = (vl >> 1) | (vh << 63);
            vh = (vh >> 1) ^ (0xE100000000000000ULL & (0ULL - lsb));
        }

        void init(const uint8_t h[16]) {
            uint64_t vh = 0, vl = 0;
            for (int i = 0; i < 8; ++i) { vh = (vh << 8) | h[i]; vl = (vl << 8) | h[8 + i]; }
            mh[0] = 0; ml[0] = 0;
            // bit 3 (0x8) = H*1, bit 2 (0x4) = H*x, bit 1 (0x2) = H*x^2, bit 0 (0x1) = H*x^3
            mh[8] = vh; ml[8] = vl;
            mul_x(vh, vl); mh[4] = vh; ml[4] = vl;
            mul_x(vh, vl); mh[2] = vh; ml[2] = vl;
            mul_x(vh, vl); mh[1] = vh; ml[1] = vl;
            for (int i = 2; i < 16; i <<= 1) {
                for (int j = 1; j < i; ++j) {
                    mh[i + j] = mh[i] ^ mh[j];
                    ml[i + j] = ml[i] ^ ml[j];
                }
            }
        }

        // Multiplica x por H em 32 passos de 4 bits, 100% tempo constante (varredura mascarada de 16 entradas).
        void mul_sw(uint8_t x[16]) const {
            uint64_t zh = 0, zl = 0;
            for (int byte_i = 15; byte_i >= 0; --byte_i) {
                uint8_t b = x[byte_i];
                for (int half = 0; half < 2; ++half) {
                    uint32_t nib = half == 0 ? static_cast<uint32_t>(b & 0xFu) : static_cast<uint32_t>(b >> 4);
                    // Multiplica acumulador por x^4 antes de somar (para nibbles menos significativos primeiro)
                    if (byte_i != 15 || half != 0) {
                        uint64_t r = zl & 0xFULL;
                        zl = (zl >> 4) | (zh << 60);
                        zh = (zh >> 4)
                           ^ ((0ULL - ((r >> 0) & 1ULL)) & 0x1C20000000000000ULL)
                           ^ ((0ULL - ((r >> 1) & 1ULL)) & 0x3840000000000000ULL)
                           ^ ((0ULL - ((r >> 2) & 1ULL)) & 0x7080000000000000ULL)
                           ^ ((0ULL - ((r >> 3) & 1ULL)) & 0xE100000000000000ULL);
                    }
                    uint64_t th = 0, tl = 0;
                    for (uint32_t j = 0; j < 16; ++j) {
                        uint64_t m = 0ULL - static_cast<uint64_t>(j == nib);
                        th ^= mh[j] & m;
                        tl ^= ml[j] & m;
                    }
                    zh ^= th;
                    zl ^= tl;
                }
            }
            for (int i = 0; i < 8; ++i) {
                x[i]     = static_cast<uint8_t>(zh >> (56 - 8 * i));
                x[8 + i] = static_cast<uint8_t>(zl >> (56 - 8 * i));
            }
        }
    };

#if defined(GIRA_X86_CRYPTO)
    // Multiplicacao em GF(2^128) (GCM refletido) com instrucao de hardware PCLMULQDQ (Intel/Gueron).
    __attribute__((target("pclmul,sse2,ssse3")))
    static void gmul_pclmul(uint8_t x[16], const uint8_t h[16]) {
        const __m128i bswap = _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        __m128i a = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(x)), bswap);
        __m128i b = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h)), bswap);

        __m128i tmp3 = _mm_clmulepi64_si128(a, b, 0x00);
        __m128i tmp4 = _mm_clmulepi64_si128(a, b, 0x10);
        __m128i tmp5 = _mm_clmulepi64_si128(a, b, 0x01);
        __m128i tmp6 = _mm_clmulepi64_si128(a, b, 0x11);

        tmp4 = _mm_xor_si128(tmp4, tmp5);
        tmp5 = _mm_slli_si128(tmp4, 8);
        tmp4 = _mm_srli_si128(tmp4, 8);
        tmp3 = _mm_xor_si128(tmp3, tmp5);
        tmp6 = _mm_xor_si128(tmp6, tmp4);

        // Desloca produto de 256 bits por 1 bit (convencao refletida do GCM)
        __m128i tmp7 = _mm_srli_epi32(tmp3, 31);
        __m128i tmp8 = _mm_srli_epi32(tmp6, 31);
        tmp3 = _mm_slli_epi32(tmp3, 1);
        tmp6 = _mm_slli_epi32(tmp6, 1);

        __m128i tmp9 = _mm_srli_si128(tmp7, 12);
        tmp8 = _mm_slli_si128(tmp8, 4);
        tmp7 = _mm_slli_si128(tmp7, 4);
        tmp3 = _mm_or_si128(tmp3, tmp7);
        tmp6 = _mm_or_si128(tmp6, tmp8);
        tmp6 = _mm_or_si128(tmp6, tmp9);

        // Reducao modular por x^128 + x^7 + x^2 + x + 1
        tmp7 = _mm_slli_epi32(tmp3, 31);
        tmp8 = _mm_slli_epi32(tmp3, 30);
        tmp9 = _mm_slli_epi32(tmp3, 25);
        tmp7 = _mm_xor_si128(tmp7, tmp8);
        tmp7 = _mm_xor_si128(tmp7, tmp9);
        tmp8 = _mm_srli_si128(tmp7, 4);
        tmp7 = _mm_slli_si128(tmp7, 12);
        tmp3 = _mm_xor_si128(tmp3, tmp7);

        __m128i tmp2 = _mm_srli_epi32(tmp3, 1);
        tmp4 = _mm_srli_epi32(tmp3, 2);
        tmp5 = _mm_srli_epi32(tmp3, 7);
        tmp2 = _mm_xor_si128(tmp2, tmp4);
        tmp2 = _mm_xor_si128(tmp2, tmp5);
        tmp2 = _mm_xor_si128(tmp2, tmp8);
        tmp3 = _mm_xor_si128(tmp3, tmp2);
        tmp6 = _mm_xor_si128(tmp6, tmp3);

        _mm_storeu_si128(reinterpret_cast<__m128i*>(x), _mm_shuffle_epi8(tmp6, bswap));
    }
#elif defined(GIRA_ARM64_CRYPTO)
    static inline uint8x16_t bswap128_arm64(uint8x16_t v) {
        v = vrev64q_u8(v);
        return vextq_u8(v, v, 8);
    }

    // Multiplicacao em GF(2^128) (GCM refletido) com instrucao de hardware ARMv8 PMULL (vmull_p64).
    __attribute__((target("aes")))
    static void gmul_arm64_pmull(uint8_t x[16], const uint8_t h[16]) {
        uint64x2_t a64 = vreinterpretq_u64_u8(bswap128_arm64(vld1q_u8(x)));
        uint64x2_t b64 = vreinterpretq_u64_u8(bswap128_arm64(vld1q_u8(h)));
        poly64_t a_lo = static_cast<poly64_t>(vgetq_lane_u64(a64, 0));
        poly64_t a_hi = static_cast<poly64_t>(vgetq_lane_u64(a64, 1));
        poly64_t b_lo = static_cast<poly64_t>(vgetq_lane_u64(b64, 0));
        poly64_t b_hi = static_cast<poly64_t>(vgetq_lane_u64(b64, 1));

        uint64x2_t p00 = vreinterpretq_u64_p128(vmull_p64(a_lo, b_lo));
        uint64x2_t p01 = vreinterpretq_u64_p128(vmull_p64(a_lo, b_hi));
        uint64x2_t p10 = vreinterpretq_u64_p128(vmull_p64(a_hi, b_lo));
        uint64x2_t p11 = vreinterpretq_u64_p128(vmull_p64(a_hi, b_hi));
        uint64x2_t mid = veorq_u64(p01, p10);

        uint64_t r0 = vgetq_lane_u64(p00, 0);
        uint64_t r1 = vgetq_lane_u64(p00, 1) ^ vgetq_lane_u64(mid, 0);
        uint64_t r2 = vgetq_lane_u64(p11, 0) ^ vgetq_lane_u64(mid, 1);
        uint64_t r3 = vgetq_lane_u64(p11, 1);

        // Desloca produto de 256 bits por 1 bit (convencao refletida do GCM)
        r3 = (r3 << 1) | (r2 >> 63);
        r2 = (r2 << 1) | (r1 >> 63);
        r1 = (r1 << 1) | (r0 >> 63);
        r0 = (r0 << 1);

        // Reducao modular exata por x^128 + x^7 + x^2 + x + 1 (em 2 passos de 64 bits)
        r1 ^= (r0 << 63) ^ (r0 << 62) ^ (r0 << 57);
        r2 ^= r0 ^ (r0 >> 1) ^ (r0 >> 2) ^ (r0 >> 7);
        r2 ^= (r1 << 63) ^ (r1 << 62) ^ (r1 << 57);
        r3 ^= r1 ^ (r1 >> 1) ^ (r1 >> 2) ^ (r1 >> 7);

        uint64x2_t out64 = vcombine_u64(vcreate_u64(r2), vcreate_u64(r3));
        vst1q_u8(x, bswap128_arm64(vreinterpretq_u8_u64(out64)));
    }
#endif

    // Multiplicacao em GF(2^128) (interface compativel com chamadas diretas).
    static void gmul(uint8_t x[16], const uint8_t h[16]) {
#if defined(GIRA_X86_CRYPTO)
        if (Aes::use_pclmul()) { gmul_pclmul(x, h); return; }
#elif defined(GIRA_ARM64_CRYPTO)
        if (Aes::use_pclmul()) { gmul_arm64_pmull(x, h); return; }
#endif
        GHashTable tab;
        tab.init(h);
        tab.mul_sw(x);
        wipe(&tab, sizeof(tab));
    }

    static void ghash_update(uint8_t y[16], const uint8_t h[16], const GHashTable* tab, const uint8_t* d, size_t n) {
#if defined(GIRA_X86_CRYPTO)
        if (Aes::use_pclmul()) {
            while (n) {
                size_t take = n < 16 ? n : 16;
                for (size_t i = 0; i < take; ++i) y[i] ^= d[i];
                gmul_pclmul(y, h);
                d += take; n -= take;
            }
            return;
        }
#elif defined(GIRA_ARM64_CRYPTO)
        if (Aes::use_pclmul()) {
            while (n) {
                size_t take = n < 16 ? n : 16;
                for (size_t i = 0; i < take; ++i) y[i] ^= d[i];
                gmul_arm64_pmull(y, h);
                d += take; n -= take;
            }
            return;
        }
#endif
        (void)h;
        while (n) {
            size_t take = n < 16 ? n : 16;
            for (size_t i = 0; i < take; ++i) y[i] ^= d[i];
            tab->mul_sw(y);
            d += take; n -= take;
        }
    }

    static void ctr(const Aes& a, const uint8_t j0[16], const uint8_t* in, uint8_t* out, size_t n) {
#if defined(GIRA_X86_CRYPTO)
        if (Aes::use_aesni()) { a.ctr_ni(j0, in, out, n); return; }
#elif defined(GIRA_ARM64_CRYPTO)
        if (Aes::use_aesni()) { a.ctr_arm64(j0, in, out, n); return; }
#endif
        uint8_t cb[16], ks[16];
        memcpy(cb, j0, 16);
        while (n) {
            for (int i = 15; i >= 12; --i) if (++cb[i]) break;    // inc32
            a.encrypt_sw(cb, ks);
            size_t take = n < 16 ? n : 16;
            for (size_t i = 0; i < take; ++i) out[i] = static_cast<uint8_t>(in[i] ^ ks[i]);
            in += take; out += take; n -= take;
        }
        secure_zero(cb, sizeof(cb));
        secure_zero(ks, sizeof(ks));
    }

    static void tag_of(const Aes& a, const uint8_t j0[16], const uint8_t* aad, size_t alen, const uint8_t* ct, size_t clen, uint8_t tag[16]) {
        uint8_t h[16] = {}, y[16] = {}, lens[16];
        a.encrypt(h, h);
        GHashTable tab;
        if (!Aes::use_pclmul()) tab.init(h);
        ghash_update(y, h, &tab, aad, alen);
        ghash_update(y, h, &tab, ct, clen);
        uint64_t ab = uint64_t(alen) * 8, cb = uint64_t(clen) * 8;
        for (int i = 0; i < 8; ++i) { lens[i] = static_cast<uint8_t>(ab >> (56 - 8 * i)); lens[8 + i] = static_cast<uint8_t>(cb >> (56 - 8 * i)); }
        ghash_update(y, h, &tab, lens, 16);
        uint8_t ek[16];
        a.encrypt(j0, ek);
        for (int i = 0; i < 16; ++i) tag[i] = static_cast<uint8_t>(y[i] ^ ek[i]);
        secure_zero(h, sizeof(h));
        secure_zero(y, sizeof(y));
        secure_zero(lens, sizeof(lens));
        secure_zero(&tab, sizeof(tab));
        secure_zero(ek, sizeof(ek));
    }
    static void j0_of(const uint8_t iv[12], uint8_t j0[16]) { memcpy(j0, iv, 12); j0[12] = j0[13] = j0[14] = 0; j0[15] = 1; }

    static bool seal(const uint8_t* key, size_t klen, const uint8_t iv[12], const uint8_t* aad, size_t alen, const uint8_t* pt, size_t n, uint8_t* out) {
        Aes a;
        if (!a.set_key(key, klen)) return false;
        uint8_t j0[16];
        j0_of(iv, j0);
        ctr(a, j0, pt, out, n);
        tag_of(a, j0, aad, alen, out, n, out + n);
        secure_zero(j0, sizeof(j0));
        secure_zero(&a, sizeof(a));
        return true;
    }
    static bool open(const uint8_t* key, size_t klen, const uint8_t iv[12], const uint8_t* aad, size_t alen, const uint8_t* in, size_t n, uint8_t* out) {
        if (n < TAG) return false;
        Aes a;
        if (!a.set_key(key, klen)) return false;
        uint8_t j0[16], tag[16];
        j0_of(iv, j0);
        size_t clen = n - TAG;
        tag_of(a, j0, aad, alen, in, clen, tag);
        bool ok = ct_equal(tag, in + clen, 16);
        if (ok) ctr(a, j0, in, out, clen);
        secure_zero(j0, sizeof(j0));
        secure_zero(tag, sizeof(tag));
        secure_zero(&a, sizeof(a));
        return ok;
    }
};

// AES-CBC (128/256 bits) com suporte opcional a preenchimento PKCS#7 (usado por HLS AES-128).
struct AesCbc {
    static bool encrypt(const uint8_t* key, size_t klen, const uint8_t iv[16],
                        const uint8_t* pt, size_t n, uint8_t* out, size_t* out_len = nullptr, bool pkcs7 = false) {
        if (!pkcs7 && (n % 16) != 0) return false;
        Aes a;
        if (!a.set_key(key, klen)) return false;
        uint8_t prev[16], blk[16]{};
        memcpy(prev, iv, 16);
        size_t full = (n / 16) * 16;
        for (size_t off = 0; off < full; off += 16) {
            for (int i = 0; i < 16; ++i) blk[i] = static_cast<uint8_t>(pt[off + i] ^ prev[i]);
            a.encrypt(blk, out + off);
            memcpy(prev, out + off, 16);
        }
        size_t total = full;
        if (pkcs7) {
            size_t rem = n - full;
            uint8_t pad = static_cast<uint8_t>(16 - rem);
            for (size_t i = 0; i < rem; ++i) blk[i] = pt[full + i];
            for (size_t i = rem; i < 16; ++i) blk[i] = pad;
            for (int i = 0; i < 16; ++i) blk[i] ^= prev[i];
            a.encrypt(blk, out + full);
            total = full + 16;
        }
        if (out_len) *out_len = total;
        wipe(blk, sizeof(blk));
        wipe(&a, sizeof(a));
        wipe(prev, sizeof(prev));
        return true;
    }

    static bool decrypt(const uint8_t* key, size_t klen, const uint8_t iv[16],
                        const uint8_t* ct, size_t n, uint8_t* out, size_t* out_len = nullptr, bool pkcs7 = false) {
        if (n == 0 || (n % 16) != 0) return false;
        Aes a;
        if (!a.set_key(key, klen)) return false;
        uint8_t prev[16], cur[16], dec[16]{};
        memcpy(prev, iv, 16);
        for (size_t off = 0; off < n; off += 16) {
            memcpy(cur, ct + off, 16); // permite in-place (out == ct)
            a.decrypt(cur, dec);
            for (int i = 0; i < 16; ++i) out[off + i] = static_cast<uint8_t>(dec[i] ^ prev[i]);
            memcpy(prev, cur, 16);
        }
        wipe(dec, sizeof(dec));
        wipe(&a, sizeof(a));
        wipe(prev, sizeof(prev));
        wipe(cur, sizeof(cur));
        size_t total = n;
        if (pkcs7) {
            uint8_t pad = out[n - 1];
            uint8_t bad = static_cast<uint8_t>((pad == 0) | (pad > 16));
            uint8_t check_n = bad ? 0 : pad;
            for (uint8_t i = 0; i < 16; ++i) {
                uint8_t mask = static_cast<uint8_t>(0u - static_cast<uint8_t>(i < check_n));
                bad |= static_cast<uint8_t>((out[n - 1 - i] ^ pad) & mask);
            }
            if (bad) {
                wipe(out, n);
                return false;
            }
            total = n - pad;
        }
        if (out_len) *out_len = total;
        return true;
    }
};

} // namespace crypto

