#pragma once
// AES-128/256 (FIPS 197) e AEAD AES-GCM (NIST SP 800-38D).
//
// v1.6 — Seguranca e desempenho de nivel producao:
//  * S-box 100% tempo constante por inversao algebrica em GF(2^8) (x^254 + afim):
//    zero leituras de tabela indexadas por segredos (elimina cache-timing).
//  * Despacho em tempo de execucao para instrucoes de hardware x86_64:
//    - AES-NI (aesenc / aesenclast) quando cpu::features().aes == true;
//    - PCLMULQDQ (carry-less multiply em GF(2^128)) quando cpu::features().pclmul && ssse3.
//  * Fallback GHASH em software: tabela Shoup de 4 bits com selecao em tempo constante
//    por mascaras (32 passos em vez de 128, sem indexacao dependente de dados secretos).
#include "sha2.hpp"
#include "../../arch/cpu.hpp"

#if defined(__x86_64__)
#ifndef _MM_MALLOC_H_INCLUDED
#define _MM_MALLOC_H_INCLUDED 1
#endif
#include <emmintrin.h>
#include <tmmintrin.h>
#include <wmmintrin.h>
#define GIRA_X86_CRYPTO 1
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

    static inline uint8_t xt(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x >> 7) * 0x1bu)); }

    // Caminho 100% software em tempo constante (ARM64, ARMv7, RISC-V e x86_64 sem AES-NI).
    void encrypt_sw(const uint8_t in[16], uint8_t out[16]) const {
        uint8_t s[16];
        for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(in[i] ^ (rk[i / 4] >> (24 - 8 * (i % 4))));
        for (int r = 1; r <= rounds; ++r) {
            uint8_t t[16];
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
        wipe(s, sizeof(s));
    }

#if defined(GIRA_X86_CRYPTO)
    static inline __m128i load_rk_ni(const uint32_t* w) {
        uint8_t b[16];
        for (int i = 0; i < 4; ++i) {
            b[4 * i + 0] = static_cast<uint8_t>(w[i] >> 24);
            b[4 * i + 1] = static_cast<uint8_t>(w[i] >> 16);
            b[4 * i + 2] = static_cast<uint8_t>(w[i] >> 8);
            b[4 * i + 3] = static_cast<uint8_t>(w[i]);
        }
        return _mm_loadu_si128(reinterpret_cast<const __m128i*>(b));
    }

    __attribute__((target("aes,sse2"))) void encrypt_ni(const uint8_t in[16], uint8_t out[16]) const {
        __m128i m = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in));
        m = _mm_xor_si128(m, load_rk_ni(rk));
        for (int r = 1; r < rounds; ++r) m = _mm_aesenc_si128(m, load_rk_ni(rk + 4 * r));
        m = _mm_aesenclast_si128(m, load_rk_ni(rk + 4 * rounds));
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
        wipe(ks, sizeof(ks));
        wipe(k, sizeof(k));
    }
#endif

    static inline bool& hw_accel_enabled() { static bool on = true; return on; }
    static inline bool use_aesni() {
#if defined(GIRA_X86_CRYPTO)
        return hw_accel_enabled() && cpu::features().aes;
#else
        return false;
#endif
    }
    static inline bool use_pclmul() {
#if defined(GIRA_X86_CRYPTO)
        return hw_accel_enabled() && cpu::features().pclmul && cpu::features().ssse3;
#else
        return false;
#endif
    }

    void encrypt(const uint8_t in[16], uint8_t out[16]) const {
#if defined(GIRA_X86_CRYPTO)
        if (use_aesni()) { encrypt_ni(in, out); return; }
#endif
        encrypt_sw(in, out);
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
#endif

    // Multiplicacao em GF(2^128) (interface compativel com chamadas diretas).
    static void gmul(uint8_t x[16], const uint8_t h[16]) {
#if defined(GIRA_X86_CRYPTO)
        if (Aes::use_pclmul()) { gmul_pclmul(x, h); return; }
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
        wipe(ks, sizeof(ks));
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
        wipe(h, sizeof(h));
        wipe(&tab, sizeof(tab));
        wipe(ek, sizeof(ek));
    }
    static void j0_of(const uint8_t iv[12], uint8_t j0[16]) { memcpy(j0, iv, 12); j0[12] = j0[13] = j0[14] = 0; j0[15] = 1; }

    static bool seal(const uint8_t* key, size_t klen, const uint8_t iv[12], const uint8_t* aad, size_t alen, const uint8_t* pt, size_t n, uint8_t* out) {
        Aes a;
        if (!a.set_key(key, klen)) return false;
        uint8_t j0[16];
        j0_of(iv, j0);
        ctr(a, j0, pt, out, n);
        tag_of(a, j0, aad, alen, out, n, out + n);
        wipe(&a, sizeof(a));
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
        wipe(&a, sizeof(a));
        return ok;
    }
};

} // namespace crypto
