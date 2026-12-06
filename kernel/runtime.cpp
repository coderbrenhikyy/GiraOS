// GiraOS Elite 1.0 — intrinsecos de memoria exigidos pelo compilador.
// -ffreestanding implica -fno-builtin: os lacos abaixo nao sao reescritos
// como chamadas recursivas a memset/memcpy.
#include "../include/types.hpp"
#include "../arch/soc.hpp"

// Caminhos rapidos escolhidos em tempo de execucao (soc::configure):
//  * x86_64 com ERMS/FSRM: rep stosb / rep movsb (microcodigo de copia em linhas inteiras);
//  * ARM64: DC ZVA para zerar blocos grandes (tamanho do bloco lido de DCZID_EL0)
//    e pre-busca com distancia ajustada a classe do nucleo (LITTLE/MID/BIG).
extern "C" {
void* memset(void* dest, int val, size_t len) {
    auto* d = static_cast<uint8_t*>(dest);
    uint8_t v = static_cast<uint8_t>(val);
#if defined(__x86_64__)
    if (soc::tune().erms && len >= soc::tune().rep_min) {
        void* p = dest;
        size_t n = len;
        asm volatile("rep stosb" : "+D"(p), "+c"(n) : "a"(static_cast<uint32_t>(v)) : "memory");
        return dest;
    }
#elif defined(__aarch64__)
    uint32_t zva = soc::tune().zva;
    if (v == 0 && zva >= 16 && len >= 4096) {
        while (len && (reinterpret_cast<uintptr_t>(d) & (zva - 1))) { *d++ = 0; --len; }
        while (len >= zva) { asm volatile("dc zva, %0" : : "r"(d) : "memory"); d += zva; len -= zva; }
        while (len--) *d++ = 0;
        return dest;
    }
#endif
    while (len && (reinterpret_cast<uintptr_t>(d) & 7)) { *d++ = v; --len; }
    uint64_t v64 = static_cast<uint64_t>(v) * 0x0101010101010101ULL;
    auto* d64 = reinterpret_cast<uint64_t*>(d);
    while (len >= 32) { d64[0] = v64; d64[1] = v64; d64[2] = v64; d64[3] = v64; d64 += 4; len -= 32; }
    while (len >= 8) { *d64++ = v64; len -= 8; }
    d = reinterpret_cast<uint8_t*>(d64);
    while (len--) *d++ = v;
    return dest;
}

void* memcpy(void* dest, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dest);
    const auto* s = static_cast<const uint8_t*>(src);
#if defined(__x86_64__)
    if (soc::tune().erms && len >= soc::tune().rep_min) {
        void* pd = dest;
        const void* ps = src;
        size_t n = len;
        asm volatile("rep movsb" : "+D"(pd), "+S"(ps), "+c"(n) : : "memory");
        return dest;
    }
#endif
    uintptr_t da = reinterpret_cast<uintptr_t>(d), sa = reinterpret_cast<uintptr_t>(s);
    if (((da ^ sa) & 7) == 0) {
        // Mesmo desalinhamento: alinha e copia em blocos de 64 bits.
        while (len && (reinterpret_cast<uintptr_t>(d) & 7)) { *d++ = *s++; --len; }
        auto* d64 = reinterpret_cast<uint64_t*>(d);
        const auto* s64 = reinterpret_cast<const uint64_t*>(s);
        const size_t pf = soc::tune().prefetch / 8;
        while (len >= 32) {
            if (len >= 2048) __builtin_prefetch(s64 + pf, 0, 0);
            uint64_t a = s64[0], b = s64[1], c = s64[2], e = s64[3];
            d64[0] = a; d64[1] = b; d64[2] = c; d64[3] = e;
            d64 += 4; s64 += 4; len -= 32;
        }
        while (len >= 8) { *d64++ = *s64++; len -= 8; }
        d = reinterpret_cast<uint8_t*>(d64);
        s = reinterpret_cast<const uint8_t*>(s64);
    } else if (((da ^ sa) & 3) == 0) {
        // Caso tipico de VRAM com pitch impar: blocos de 32 bits alinhados
        // (nunca acessos desalinhados — seguro em memoria Device no ARM64).
        while (len && (reinterpret_cast<uintptr_t>(d) & 3)) { *d++ = *s++; --len; }
        auto* d32 = reinterpret_cast<uint32_t*>(d);
        const auto* s32 = reinterpret_cast<const uint32_t*>(s);
        while (len >= 4) { *d32++ = *s32++; len -= 4; }
        d = reinterpret_cast<uint8_t*>(d32);
        s = reinterpret_cast<const uint8_t*>(s32);
    }
    while (len--) *d++ = *s++;
    return dest;
}

void* memmove(void* dest, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dest);
    const auto* s = static_cast<const uint8_t*>(src);
    if (d == s || len == 0) return dest;
    if (d < s || d >= s + len) return memcpy(dest, src, len);
    d += len;
    s += len;
    // para tras em palavras de 64 bits quando o alinhamento relativo permite
    if (((reinterpret_cast<uintptr_t>(d) ^ reinterpret_cast<uintptr_t>(s)) & 7) == 0) {
        while (len && (reinterpret_cast<uintptr_t>(d) & 7)) { *--d = *--s; --len; }
        auto* d64 = reinterpret_cast<uint64_t*>(d);
        const auto* s64 = reinterpret_cast<const uint64_t*>(s);
        while (len >= 8) { *--d64 = *--s64; len -= 8; }
        d = reinterpret_cast<uint8_t*>(d64);
        s = reinterpret_cast<const uint8_t*>(s64);
    }
    while (len--) *--d = *--s;
    return dest;
}

int memcmp(const void* a, const void* b, size_t len) {
    const auto* p1 = static_cast<const uint8_t*>(a);
    const auto* p2 = static_cast<const uint8_t*>(b);
    for (size_t i = 0; i < len; ++i) {
        if (p1[i] != p2[i]) return static_cast<int>(p1[i]) - static_cast<int>(p2[i]);
    }
    return 0;
}

// Sonda de pilha do ABI Windows; desativada por -mno-stack-arg-probe, mas
// mantida para quadros grandes eventualmente gerados pelo compilador.
void __chkstk() {}

// O ABI MSVC (alvos *-windows) exige este simbolo quando ha ponto flutuante.
#if defined(_WIN32) || defined(__MINGW32__) || defined(_MSC_VER) || defined(__WINDOWS__) || defined(_WIN64)
int _fltused = 0;
#endif
}

