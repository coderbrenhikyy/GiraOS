#pragma once
// Operacoes de pixel do compositor (formato interno 0xAARRGGBB / 0xFFRRGGBB).
// Caminhos vetoriais por arquitetura:
//   x86_64 : SSE2 (sempre presente no x86-64) e, desde a v1.3, AVX2 de verdade
//            quando a CPU tem e o sistema habilitou o estado YMM (XCR0):
//            despacho em tempo de execucao por cpu::features().avx2. (Ate a
//            v1.2 este comentario prometia AVX2, mas so havia SSE2.)
//   ARM64  : NEON/ASIMD (obrigatorio no ARMv8-A e ARMv9-A).
//   ARMv7  : NEON quando compilado com -mfpu=neon.
// Toda rotina tem uma versao escalar equivalente (referencia e simulador).
#include "../include/types.hpp"
#include "../arch/cpu.hpp"

#if defined(__x86_64__) || defined(__SSE2__)
#ifndef _MM_MALLOC_H_INCLUDED
#define _MM_MALLOC_H_INCLUDED 1 // GCC: evita mm_malloc.h (exige libc hospedada)
#endif
#include <emmintrin.h>
#define GIRA_SSE2 1
#endif
#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#define GIRA_NEON 1
#endif

namespace pix {

// v1.3: AVX2 por extensoes vetoriais do compilador (gcc e clang) dentro de
// funcoes com target("avx2"): o resto do binario continua SSE2 e roda em
// qualquer x86-64; estas so sao chamadas se cpu::features().avx2.
// O resultado e identico ao escalar bit a bit (mesma aritmetica de 16 bits).
// Medido (tests/simd_tests.hpp, Xeon 2,3 GHz, tela 1920x1080): mistura com cor
// constante ~1,36x mais rapida que o SSE2; comparacao de linhas ~1,1x (limitada
// pela memoria). Preencher (fill) com AVX2 ficou MAIS LENTO que o SSE2 nessa
// maquina, entao fill continua so SSE2.
#if defined(__x86_64__) && (defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 12))
#define GIRA_AVX2 1
namespace avx2 {
typedef uint8_t  u8x16  __attribute__((vector_size(16), aligned(1)));
typedef uint8_t  u8x32  __attribute__((vector_size(32), aligned(1)));
typedef uint16_t u16x16 __attribute__((vector_size(32)));
typedef uint32_t u32x8  __attribute__((vector_size(32), aligned(1)));
typedef uint64_t u64x4  __attribute__((vector_size(32)));

// Modo de desligar para medir e testar (paralelo/bench): false = so SSE2.
inline bool& enabled() { static bool on = true; return on; }
inline bool use() { return enabled() && cpu::features().avx2; }

// out[i] = mistura(in[i], c, a) para 16 pixels por volta; devolve quantos fez.
__attribute__((target("avx2"))) inline size_t blend_const(uint32_t* out, const uint32_t* in, uint32_t c, uint32_t a, size_t n) {
    const uint16_t ia = static_cast<uint16_t>(255 - a);
    u16x16 ca;
    for (int k = 0; k < 16; ++k) ca[k] = static_cast<uint16_t>(((c >> ((k & 3) * 8)) & 0xFF) * a + 128);
    const u8x32 opaque = (u8x32)(u32x8){0xFF000000u, 0xFF000000u, 0xFF000000u, 0xFF000000u,
                                         0xFF000000u, 0xFF000000u, 0xFF000000u, 0xFF000000u};
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        u8x32 px = *reinterpret_cast<const u8x32*>(in + i);
        u8x16 lo8 = __builtin_shufflevector(px, px, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        u8x16 hi8 = __builtin_shufflevector(px, px, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31);
        u16x16 lo = __builtin_convertvector(lo8, u16x16) * ia + ca;
        u16x16 hi = __builtin_convertvector(hi8, u16x16) * ia + ca;
        lo = (lo + (lo >> 8)) >> 8;
        hi = (hi + (hi >> 8)) >> 8;
        u8x16 rlo = __builtin_convertvector(lo, u8x16), rhi = __builtin_convertvector(hi, u8x16);
        u8x32 r = __builtin_shufflevector(rlo, rhi, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                                          16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31);
        *reinterpret_cast<u8x32*>(out + i) = r | opaque;
    }
    return i;
}

// Blocos de 16 pixels iguais a partir do inicio / a partir do fim.
__attribute__((target("avx2"))) inline size_t same_prefix(const uint32_t* a, const uint32_t* b, size_t n) {
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        u32x8 x = *reinterpret_cast<const u32x8*>(a + i) ^ *reinterpret_cast<const u32x8*>(b + i);
        u32x8 y = *reinterpret_cast<const u32x8*>(a + i + 8) ^ *reinterpret_cast<const u32x8*>(b + i + 8);
        u64x4 z = (u64x4)(x | y);
        if ((z[0] | z[1] | z[2] | z[3]) != 0) break;
    }
    return i;
}
__attribute__((target("avx2"))) inline size_t same_suffix(const uint32_t* a, const uint32_t* b, size_t first, size_t n) {
    size_t last = n;
    while (last >= first + 16) {
        u32x8 x = *reinterpret_cast<const u32x8*>(a + last - 16) ^ *reinterpret_cast<const u32x8*>(b + last - 16);
        u32x8 y = *reinterpret_cast<const u32x8*>(a + last - 8) ^ *reinterpret_cast<const u32x8*>(b + last - 8);
        u64x4 z = (u64x4)(x | y);
        if ((z[0] | z[1] | z[2] | z[3]) != 0) break;
        last -= 16;
    }
    return last;
}
} // namespace avx2
#endif

inline uint32_t swap_rb(uint32_t p) { return (p & 0xFF00FF00u) | ((p >> 16) & 0xFFu) | ((p & 0xFFu) << 16); }

// out = dst + (src - dst) * a/255 por canal (a 0..255), alfa final opaco.
inline uint32_t blend(uint32_t dst, uint32_t src, uint32_t a) {
    if (a >= 255) return src | 0xFF000000u;
    uint32_t ia = 255 - a;
    uint32_t rb = (src & 0xFF00FFu) * a + (dst & 0xFF00FFu) * ia + 0x800080u;
    uint32_t g  = (src & 0x00FF00u) * a + (dst & 0x00FF00u) * ia + 0x008000u;
    rb = ((rb + ((rb >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu;
    g  = ((g + ((g >> 8) & 0x00FF00u)) >> 8) & 0x00FF00u;
    return 0xFF000000u | rb | g;
}

inline uint32_t lerp(uint32_t a, uint32_t b, uint32_t t /*0..255*/) { return blend(a, b, t); }
// Interpolacao preservando o canal alfa (imagens ARGB).
inline uint32_t lerp4(uint32_t a, uint32_t b, uint32_t t) {
    uint32_t it = 256 - t;
    uint32_t rb = ((a & 0x00FF00FFu) * it + (b & 0x00FF00FFu) * t) >> 8;
    uint32_t ag = (((a >> 8) & 0x00FF00FFu) * it + ((b >> 8) & 0x00FF00FFu) * t) >> 8;
    return (rb & 0x00FF00FFu) | ((ag & 0x00FF00FFu) << 8);
}

inline void fill_scalar(uint32_t* d, uint32_t v, size_t n) { for (size_t i = 0; i < n; ++i) d[i] = v; }

inline void fill(uint32_t* d, uint32_t v, size_t n) {
#if defined(GIRA_SSE2)
    __m128i vv = _mm_set1_epi32(static_cast<int>(v));
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        _mm_storeu_si128(reinterpret_cast<__m128i*>(d + i), vv);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(d + i + 4), vv);
    }
    for (; i < n; ++i) d[i] = v;
#elif defined(GIRA_NEON)
    uint32x4_t vv = vdupq_n_u32(v);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { vst1q_u32(d + i, vv); vst1q_u32(d + i + 4, vv); }
    for (; i < n; ++i) d[i] = v;
#else
    fill_scalar(d, v, n);
#endif
}

// Mistura de uma cor constante (alfa a) sobre um trecho.
inline void blend_span(uint32_t* d, uint32_t src, uint32_t a, size_t n) {
    if (a >= 255) { fill(d, src | 0xFF000000u, n); return; }
    if (a == 0) return;
    size_t i = 0;
#if defined(GIRA_AVX2)
    if (n >= 16 && avx2::use()) i = avx2::blend_const(d, d, src, a, n);
#endif
#if defined(GIRA_SSE2)
    const __m128i zero = _mm_setzero_si128();
    const __m128i s16 = _mm_unpacklo_epi8(_mm_set1_epi32(static_cast<int>(src)), zero);
    const __m128i va = _mm_set1_epi16(static_cast<short>(a)), vi = _mm_set1_epi16(static_cast<short>(255 - a));
    const __m128i r128 = _mm_set1_epi16(128), opaque = _mm_set1_epi32(static_cast<int>(0xFF000000u));
    const __m128i sa = _mm_mullo_epi16(s16, va);
    for (; i + 4 <= n; i += 4) {
        __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(d + i));
        __m128i lo = _mm_unpacklo_epi8(px, zero), hi = _mm_unpackhi_epi8(px, zero);
        lo = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(lo, vi), sa), r128);
        hi = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(hi, vi), sa), r128);
        lo = _mm_srli_epi16(_mm_add_epi16(lo, _mm_srli_epi16(lo, 8)), 8);
        hi = _mm_srli_epi16(_mm_add_epi16(hi, _mm_srli_epi16(hi, 8)), 8);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(d + i), _mm_or_si128(_mm_packus_epi16(lo, hi), opaque));
    }
#elif defined(GIRA_NEON)
    const uint8x8_t va = vdup_n_u8(static_cast<uint8_t>(a)), vi = vdup_n_u8(static_cast<uint8_t>(255 - a));
    const uint8x8_t s8 = vreinterpret_u8_u32(vdup_n_u32(src));
    const uint16x8_t sa = vmull_u8(s8, va);
    const uint32x4_t opaque = vdupq_n_u32(0xFF000000u);
    for (; i + 4 <= n; i += 4) {
        uint8x16_t px = vld1q_u8(reinterpret_cast<const uint8_t*>(d + i));
        uint16x8_t lo = vmlal_u8(sa, vget_low_u8(px), vi);
        uint16x8_t hi = vmlal_u8(sa, vget_high_u8(px), vi);
        uint8x8_t rlo = vrshrn_n_u16(vrsraq_n_u16(lo, lo, 8), 8);
        uint8x8_t rhi = vrshrn_n_u16(vrsraq_n_u16(hi, hi, 8), 8);
        uint32x4_t out = vorrq_u32(vreinterpretq_u32_u8(vcombine_u8(rlo, rhi)), opaque);
        vst1q_u32(d + i, out);
    }
#endif
    for (; i < n; ++i) d[i] = blend(d[i], src, a);
}

// Mascara de cobertura (texto/icones): d = mistura(d, cor, m * alfa).
inline void blend_mask(uint32_t* d, const uint8_t* m, uint32_t src, uint32_t alpha, size_t n) {
    if (alpha == 0) return;
    const uint32_t solid = src | 0xFF000000u;
    size_t i = 0;
    if (alpha >= 255) {
        while (i < n) {
            if (i + 4 <= n) {
                uint32_t m4;
                memcpy(&m4, m + i, 4);
                if (m4 == 0) { i += 4; continue; }
                if (m4 == 0xFFFFFFFFu) { d[i] = solid; d[i + 1] = solid; d[i + 2] = solid; d[i + 3] = solid; i += 4; continue; }
            }
            uint32_t cov = m[i];
            if (cov) d[i] = cov >= 255 ? solid : blend(d[i], src, cov);
            ++i;
        }
        return;
    }
    while (i < n) {
        if (i + 4 <= n) {
            uint32_t m4;
            memcpy(&m4, m + i, 4);
            if (m4 == 0) { i += 4; continue; }
        }
        uint32_t cov = m[i];
        if (cov) {
            uint32_t t = cov * alpha + 128;
            uint32_t a = (t + (t >> 8)) >> 8;
            if (a) d[i] = a >= 255 ? solid : blend(d[i], src, a);
        }
        ++i;
    }
}

// d = mistura(s, cor constante, a): usado pelo material Mica (fundo pre-desfocado + tinta).
inline void blend_over(uint32_t* d, const uint32_t* s, uint32_t tint, uint32_t a, size_t n) {
    size_t i = 0;
#if defined(GIRA_AVX2)
    if (n >= 16 && avx2::use()) i = avx2::blend_const(d, s, tint, a, n);
#endif
#if defined(GIRA_SSE2)
    const __m128i zero = _mm_setzero_si128();
    const __m128i t16 = _mm_unpacklo_epi8(_mm_set1_epi32(static_cast<int>(tint)), zero);
    const __m128i va = _mm_set1_epi16(static_cast<short>(a)), vi = _mm_set1_epi16(static_cast<short>(255 - a));
    const __m128i ta = _mm_mullo_epi16(t16, va), r128 = _mm_set1_epi16(128);
    const __m128i opaque = _mm_set1_epi32(static_cast<int>(0xFF000000u));
    for (; i + 4 <= n; i += 4) {
        __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + i));
        __m128i lo = _mm_unpacklo_epi8(px, zero), hi = _mm_unpackhi_epi8(px, zero);
        lo = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(lo, vi), ta), r128);
        hi = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(hi, vi), ta), r128);
        lo = _mm_srli_epi16(_mm_add_epi16(lo, _mm_srli_epi16(lo, 8)), 8);
        hi = _mm_srli_epi16(_mm_add_epi16(hi, _mm_srli_epi16(hi, 8)), 8);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(d + i), _mm_or_si128(_mm_packus_epi16(lo, hi), opaque));
    }
#elif defined(GIRA_NEON)
    const uint8x8_t va = vdup_n_u8(static_cast<uint8_t>(a)), vi = vdup_n_u8(static_cast<uint8_t>(255 - a));
    const uint16x8_t ta = vmull_u8(vreinterpret_u8_u32(vdup_n_u32(tint)), va);
    const uint32x4_t opaque = vdupq_n_u32(0xFF000000u);
    for (; i + 4 <= n; i += 4) {
        uint8x16_t px = vld1q_u8(reinterpret_cast<const uint8_t*>(s + i));
        uint16x8_t lo = vmlal_u8(ta, vget_low_u8(px), vi), hi = vmlal_u8(ta, vget_high_u8(px), vi);
        uint8x8_t rlo = vrshrn_n_u16(vrsraq_n_u16(lo, lo, 8), 8), rhi = vrshrn_n_u16(vrsraq_n_u16(hi, hi, 8), 8);
        vst1q_u32(d + i, vorrq_u32(vreinterpretq_u32_u8(vcombine_u8(rlo, rhi)), opaque));
    }
#endif
    for (; i < n; ++i) d[i] = blend(s[i], tint, a);
}

// Primeiro indice em que a != b (ou n).
inline size_t first_diff(const uint32_t* a, const uint32_t* b, size_t n) {
    size_t i = 0;
#if defined(GIRA_AVX2)
    if (n >= 32 && avx2::use()) i = avx2::same_prefix(a, b, n);
#endif
#if defined(GIRA_SSE2)
    for (; i + 8 <= n; i += 8) {
        __m128i x0 = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i)));
        __m128i x1 = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + 4)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i + 4)));
        if (_mm_movemask_epi8(_mm_and_si128(x0, x1)) != 0xFFFF) break;
    }
#elif defined(GIRA_NEON) && defined(__aarch64__)
    for (; i + 8 <= n; i += 8) {
        uint32x4_t x0 = veorq_u32(vld1q_u32(a + i), vld1q_u32(b + i));
        uint32x4_t x1 = veorq_u32(vld1q_u32(a + i + 4), vld1q_u32(b + i + 4));
        if (vmaxvq_u32(vorrq_u32(x0, x1)) != 0) break;
    }
#endif
    while (i < n && a[i] == b[i]) ++i;
    return i;
}
// Fim (exclusivo) do trecho alterado, procurando de tras para frente ate 'first'.
inline size_t last_diff(const uint32_t* a, const uint32_t* b, size_t first, size_t n) {
    size_t last = n;
#if defined(GIRA_AVX2)
    if (n >= first + 32 && avx2::use()) last = avx2::same_suffix(a, b, first, n);
#endif
#if defined(GIRA_SSE2)
    while (last >= first + 8) {
        __m128i x0 = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + last - 8)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + last - 8)));
        __m128i x1 = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + last - 4)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + last - 4)));
        if (_mm_movemask_epi8(_mm_and_si128(x0, x1)) != 0xFFFF) break;
        last -= 8;
    }
#elif defined(GIRA_NEON) && defined(__aarch64__)
    while (last >= first + 8) {
        uint32x4_t x0 = veorq_u32(vld1q_u32(a + last - 8), vld1q_u32(b + last - 8));
        uint32x4_t x1 = veorq_u32(vld1q_u32(a + last - 4), vld1q_u32(b + last - 4));
        if (vmaxvq_u32(vorrq_u32(x0, x1)) != 0) break;
        last -= 8;
    }
#endif
    while (last > first && a[last - 1] == b[last - 1]) --last;
    return last;
}

// Escrita na VRAM somente com acessos naturalmente alinhados de 32/64 bits.
// Um acesso vetorial desalinhado gera Alignment Fault em memoria Device no
// ARM; aqui a VRAM e sempre escrita por ponteiros volateis de 32/64 bits.
// swap = framebuffer RGBX (troca R e B durante a copia).
inline void vram_copy(uint32_t* dst, const uint32_t* src, size_t px, bool swap) {
    uintptr_t addr = reinterpret_cast<uintptr_t>(dst);
    if (px && (addr & 7)) {
        uint32_t v = *src++;
        *reinterpret_cast<volatile uint32_t*>(addr) = swap ? swap_rb(v) : v;
        addr += 4;
        --px;
    }
    auto* d64 = reinterpret_cast<volatile uint64_t*>(addr);
    if (!swap) {
        while (px >= 2) {
            *d64++ = static_cast<uint64_t>(src[0]) | (static_cast<uint64_t>(src[1]) << 32);
            src += 2;
            px -= 2;
        }
        if (px) *reinterpret_cast<volatile uint32_t*>(d64) = *src;
    } else {
        while (px >= 2) {
            uint32_t lo = swap_rb(src[0]), hi = swap_rb(src[1]);
            *d64++ = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
            src += 2;
            px -= 2;
        }
        if (px) *reinterpret_cast<volatile uint32_t*>(d64) = swap_rb(*src);
    }
}

} // namespace pix

