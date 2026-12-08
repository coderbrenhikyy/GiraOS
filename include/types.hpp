#pragma once
// GiraOS Elite 1.0 — tipos primitivos freestanding e utilitarios seguros.
// size_t vem de sizeof (portavel: PE/UEFI e simulador hospedeiro).

// [T-23] Usa tipos exatos do compilador (__UINT64_TYPE__/__INT64_TYPE__) para
// evitar colisao com glibc (<stdint.h>/<stdlib.h>) em builds hospedeiro LP64.
using uint8_t   = __UINT8_TYPE__;
using uint16_t  = __UINT16_TYPE__;
using uint32_t  = __UINT32_TYPE__;
using uint64_t  = __UINT64_TYPE__;
using int8_t    = __INT8_TYPE__;
using int16_t   = __INT16_TYPE__;
using int32_t   = __INT32_TYPE__;
using int64_t   = __INT64_TYPE__;
using size_t    = __SIZE_TYPE__;
using uintptr_t = __UINTPTR_TYPE__;

static_assert(sizeof(uint64_t) == 8 && sizeof(uint32_t) == 4 && sizeof(uint16_t) == 2, "tipos");
static_assert(sizeof(void*) == 8 || sizeof(void*) == 4, "GiraOS Elite suporta arquiteturas de 32 e 64 bits");

namespace kstd {
inline void umul128(uint64_t a, uint64_t b, uint64_t& hi, uint64_t& lo) {
#if defined(__SIZEOF_INT128__)
    unsigned __int128 p = static_cast<unsigned __int128>(a) * b;
    lo = static_cast<uint64_t>(p);
    hi = static_cast<uint64_t>(p >> 64);
#else
    uint64_t a0 = a & 0xFFFFFFFFULL, a1 = a >> 32;
    uint64_t b0 = b & 0xFFFFFFFFULL, b1 = b >> 32;
    uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFULL) + (p10 & 0xFFFFFFFFULL);
    lo = (p00 & 0xFFFFFFFFULL) | (mid << 32);
    hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
#endif
}
inline void imul128(int64_t a, int64_t b, int64_t& hi, uint64_t& lo) {
#if defined(__SIZEOF_INT128__)
    __int128 p = static_cast<__int128>(a) * b;
    lo = static_cast<uint64_t>(p);
    hi = static_cast<int64_t>(p >> 64);
#else
    bool neg = (a < 0) != (b < 0);
    uint64_t ua = a < 0 ? (~static_cast<uint64_t>(a) + 1ULL) : static_cast<uint64_t>(a);
    uint64_t ub = b < 0 ? (~static_cast<uint64_t>(b) + 1ULL) : static_cast<uint64_t>(b);
    uint64_t uhi = 0, ulo = 0;
    umul128(ua, ub, uhi, ulo);
    if (neg) {
        ulo = ~ulo + 1ULL;
        uhi = ~uhi + (ulo == 0 ? 1ULL : 0ULL);
    }
    lo = ulo;
    hi = static_cast<int64_t>(uhi);
#endif
}
} // namespace kstd

extern "C" {
void* memset(void* dest, int val, size_t len) noexcept;
inline void secure_zero(void* dst, size_t n) {
    if (!dst || n == 0) return;
    volatile uint8_t* vp = static_cast<volatile uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) vp[i] = 0;
    asm volatile("" ::: "memory");
}

void* memcpy(void* dest, const void* src, size_t len) noexcept;
void* memmove(void* dest, const void* src, size_t len) noexcept;
int   memcmp(const void* a, const void* b, size_t len) noexcept;
}

namespace kstd {
inline size_t strlen(const char* s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

inline int strcmp(const char* a, const char* b) {
    if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
    while (*a && *a == *b) { ++a; ++b; }
    return static_cast<int>(static_cast<uint8_t>(*a)) - static_cast<int>(static_cast<uint8_t>(*b));
}

inline bool streq(const char* a, const char* b) { return strcmp(a, b) == 0; }

inline bool starts_with(const char* s, const char* prefix) {
    if (!s || !prefix) return false;
    while (*prefix) { if (*s++ != *prefix++) return false; }
    return true;
}
inline bool ends_with(const char* s, const char* suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    if (b > a) return false;
    for (size_t i = 0; i < b; ++i) if (s[a - b + i] != suffix[i]) return false;
    return true;
}

// s contem sub? (busca simples, sem alocar)
inline bool contains(const char* s, const char* sub) {
    if (!s || !sub) return false;
    if (!*sub) return true;
    for (; *s; ++s) {
        const char* a = s;
        const char* b = sub;
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (!*b) return true;
    }
    return false;
}

inline char to_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

// Comparacao sem diferenciar maiusculas (ordenacao do explorador).
inline int strcasecmp(const char* a, const char* b) {
    while (*a && to_lower(*a) == to_lower(*b)) { ++a; ++b; }
    return static_cast<int>(static_cast<uint8_t>(to_lower(*a))) -
           static_cast<int>(static_cast<uint8_t>(to_lower(*b)));
}

inline void strcpy_safe(char* dst, const char* src, size_t max_len) {
    if (!dst || max_len == 0) return;
    size_t i = 0;
    if (src) {
        for (; i + 1 < max_len && src[i]; ++i) dst[i] = src[i];
    }
    dst[i] = '\0';
}

inline void strcat_safe(char* dst, const char* src, size_t max_len) {
    if (!dst || !src || max_len == 0) return;
    size_t cur = strlen(dst);
    if (cur + 1 >= max_len) return;
    strcpy_safe(dst + cur, src, max_len - cur);
}

inline void u64_to_str(uint64_t val, char* buf) {
    if (val == 0) { buf[0] = '0'; buf[1] = '\0'; return; }
    char tmp[24];
    int i = 0;
    while (val > 0) {
        tmp[i++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    int j = 0;
    while (i > 0) buf[j++] = tmp[--i];
    buf[j] = '\0';
}

inline void i64_to_str(int64_t val, char* buf) {
    if (val < 0) {
        buf[0] = '-';
        u64_to_str(static_cast<uint64_t>(-(val + 1)) + 1, buf + 1);
    } else {
        u64_to_str(static_cast<uint64_t>(val), buf);
    }
}

inline void u64_to_hex(uint64_t val, char* buf, int min_digits = 1) {
    static constexpr char HEX[] = "0123456789ABCDEF";
    char tmp[17];
    int i = 0;
    do { tmp[i++] = HEX[val & 0xF]; val >>= 4; } while (val && i < 16);
    while (i < min_digits && i < 16) tmp[i++] = '0';
    buf[0] = '0'; buf[1] = 'x';
    int j = 2;
    while (i > 0) buf[j++] = tmp[--i];
    buf[j] = '\0';
}

// Concatena numero com zeros a esquerda (ex.: "07").
inline void cat_u64_pad(char* dst, uint64_t v, int width, size_t max_len) {
    char tmp[24];
    u64_to_str(v, tmp);
    int len = static_cast<int>(strlen(tmp));
    for (int i = len; i < width; ++i) strcat_safe(dst, "0", max_len);
    strcat_safe(dst, tmp, max_len);
}

inline void cat_u64(char* dst, uint64_t v, size_t max_len) {
    char tmp[24];
    u64_to_str(v, tmp);
    strcat_safe(dst, tmp, max_len);
}
inline void cat_i64(char* dst, int64_t v, size_t max_len) {
    if (v < 0) { strcat_safe(dst, "-", max_len); cat_u64(dst, static_cast<uint64_t>(-(v + 1)) + 1, max_len); }
    else cat_u64(dst, static_cast<uint64_t>(v), max_len);
}

// Converte texto decimal (com sinal opcional). Retorna false se invalido.
inline bool parse_i64(const char* s, int64_t& out) {
    if (!s || !*s) return false;
    bool neg = false;
    if (*s == '-' || *s == '+') { neg = (*s == '-'); ++s; }
    if (!*s) return false;
    int64_t v = 0;
    while (*s) {
        if (*s < '0' || *s > '9') return false;
        v = v * 10 + (*s - '0');
        if (v > 1000000000000LL) return false;
        ++s;
    }
    out = neg ? -v : v;
    return true;
}

inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline int32_t min_i32(int32_t a, int32_t b) { return (a < b) ? a : b; }
inline int32_t max_i32(int32_t a, int32_t b) { return (a > b) ? a : b; }
inline uint64_t min_u64(uint64_t a, uint64_t b) { return (a < b) ? a : b; }
inline uint64_t max_u64(uint64_t a, uint64_t b) { return (a > b) ? a : b; }

// Quantidade de pontos de codigo UTF-8 (ignora bytes de continuacao).
inline size_t utf8_len(const char* s) {
    size_t n = 0;
    for (; s && *s; ++s) {
        if ((static_cast<uint8_t>(*s) & 0xC0) != 0x80) ++n;
    }
    return n;
}

// Decodifica um ponto de codigo UTF-8 e avanca o ponteiro. Sequencias
// invalidas viram U+FFFD sem nunca ler alem do terminador.
inline uint32_t utf8_next(const char*& s) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(s);
    uint8_t c = p[0];
    if (c < 0x80) { s += 1; return c; }
    int extra = 0;
    uint32_t cp = 0;
    uint32_t min_cp = 0;
    if ((c & 0xE0) == 0xC0)      { extra = 1; cp = c & 0x1F; min_cp = 0x80; }
    else if ((c & 0xF0) == 0xE0) { extra = 2; cp = c & 0x0F; min_cp = 0x800; }
    else if ((c & 0xF8) == 0xF0) { extra = 3; cp = c & 0x07; min_cp = 0x10000; }
    else { s += 1; return 0xFFFD; }
    for (int i = 1; i <= extra; ++i) {
        if ((p[i] & 0xC0) != 0x80) { s += i; return 0xFFFD; }
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    s += extra + 1;
    // [T-14] Rejeita sobrelongos, surrogates UTF-16 (U+D800..U+DFFF) e > U+10FFFF.
    if (cp < min_cp || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) return 0xFFFD;
    return cp;
}

// [T-14] Codifica ponto de codigo em UTF-8 (1 a 4 bytes). Retorna 0 se invalido.
inline int utf8_encode(uint32_t cp, char* out) {
    if ((cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) return 0;
    if (cp < 0x80) { out[0] = static_cast<char>(cp); return 1; }
    if (cp < 0x800) {
        out[0] = static_cast<char>(0xC0 | (cp >> 6));
        out[1] = static_cast<char>(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = static_cast<char>(0xE0 | (cp >> 12));
        out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out[2] = static_cast<char>(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = static_cast<char>(0xF0 | (cp >> 18));
    out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[3] = static_cast<char>(0x80 | (cp & 0x3F));
    return 4;
}
} // namespace kstd

