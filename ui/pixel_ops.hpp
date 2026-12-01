#pragma once
// Operacoes de pixel do compositor (formato interno 0xAARRGGBB / 0xFFRRGGBB).
// Caminhos vetoriais por arquitetura:
//   x86_64 : SSE2 (sempre presente no x86-64), AVX2 quando a CPU suporta
//            (despacho em tempo de execucao via cpu::features()).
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
    for (size_t i = 0; i < n; ++i) {
        uint32_t cov = m[i];
        if (!cov) continue;
        uint32_t a = alpha >= 255 ? cov : (cov * alpha + 127) / 255;
        d[i] = a >= 255 ? (src | 0xFF000000u) : blend(d[i], src, a);
    }
}

// d = mistura(s, cor constante, a): usado pelo material Mica (fundo pre-desfocado + tinta).
inline void blend_over(uint32_t* d, const uint32_t* s, uint32_t tint, uint32_t a, size_t n) {
    size_t i = 0;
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
#if defined(GIRA_SSE2)
    while (last >= first + 8) {
        __m128i x0 = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + last - 8)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + last - 8)));
        __m128i x1 = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + last - 4)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + last - 4)));
        if (_mm_movemask_epi8(_mm_and_si128(x0, x1)) != 0xFFFF) break;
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
    while (px >= 2) {
        uint32_t lo = src[0], hi = src[1];
        if (swap) { lo = swap_rb(lo); hi = swap_rb(hi); }
        *d64++ = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
        src += 2;
        px -= 2;
    }
    if (px) *reinterpret_cast<volatile uint32_t*>(d64) = swap ? swap_rb(*src) : *src;
}

} // namespace pix
