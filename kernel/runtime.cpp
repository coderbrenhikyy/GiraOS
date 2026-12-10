// GiraOS Elite 1.0 — intrinsecos de memoria exigidos pelo compilador.
// -ffreestanding implica -fno-builtin: os lacos abaixo nao sao reescritos
// como chamadas recursivas a memset/memcpy.
#include "../include/types.hpp"
#include "../arch/soc.hpp"
#include "../arch/cache.hpp"  // [cache-l1l2l3] linha detectada para o prefetch do memcpy

// Caminhos rapidos escolhidos em tempo de execucao (soc::configure):
//  * x86_64 com ERMS/FSRM: rep stosb / rep movsb (microcodigo de copia em linhas inteiras);
//  * ARM64: DC ZVA para zerar blocos grandes (tamanho do bloco lido de DCZID_EL0)
//    e pre-busca com distancia ajustada a classe do nucleo (LITTLE/MID/BIG).
extern "C" {
void* memset(void* dest, int val, size_t len) noexcept {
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

void* memcpy(void* dest, const void* src, size_t len) noexcept {
    auto* d = static_cast<uint8_t*>(dest);
    const auto* s = static_cast<const uint8_t*>(src);
#if defined(__x86_64__)
    if (soc::tune().erms && len >= soc::tune().rep_min) {
        // [cache-l1l2l3, Passo 8 / GAP-04, H-15] O prefetch do caminho
        // escalar (abaixo) era inalcancavel com ERMS: o rep movsb tomava
        // o caminho antes e o __builtin_prefetch nunca executava (deducao
        // da leitura do codigo, nao medicao no 5558 — o GiraOS nunca
        // executou la). Prefetcha as primeiras linhas ANTES do rep
        // movsb, na distancia derivada da cache (tune().prefetch) e em
        // passos da linha detectada. O microcodigo do rep movsb ja
        // pre-busca sozinho; este prefetch so adianta a primeira janela
        // de linhas.
        if (len >= 2048) {
            const size_t line = cache::cache_line_size();
            const size_t dist = soc::tune().prefetch;
            for (size_t off = 0; off < dist && off < len; off += line)
                __builtin_prefetch(s + off, 0, 0);
        }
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

void* memmove(void* dest, const void* src, size_t len) noexcept {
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

int memcmp(const void* a, const void* b, size_t len) noexcept {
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


// [T-24] Endurecimento de build: canario de pilha (-fstack-protector-strong).
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
extern "C" {
uintptr_t __stack_chk_guard = static_cast<uintptr_t>(0x595E9FBD94FDA766ULL);
volatile uint64_t g_stack_canary_trips = 0;

[[noreturn]] void __stack_chk_fail(void) {
    __atomic_fetch_add(&g_stack_canary_trips, 1ULL, __ATOMIC_RELAXED);
    __builtin_trap();
}
} // extern "C"

// [v2.5] Removido gira_hardening::init_canary_and_kaslr(): nunca era chamado
// e o "slide KASLR" que calculava nao era aplicado a nada (o kernel nao se
// realoca). Nos alvos PE (UEFI) o canario real e __security_cookie, semeado
// em efi_main(); nos ELF (RISC-V) __stack_chk_guard fica com o valor fixo
// acima, pois troca-lo com quadros vivos dispararia __stack_chk_fail.
#endif


// ---------------------------------------------------------------------------
// [v2.5] Simbolos de runtime exigidos pelo alvo *-windows (PE/COFF UEFI) e
// pelas divisoes de 128 bits geradas pelo compilador. Antes da v2.5 o link
// bare-metal falhava com: __security_cookie, __security_check_cookie,
// __divti3, __udivti3 e atexit indefinidos.
// So para os binarios freestanding: no host (testes) a libc ja os fornece.
// ---------------------------------------------------------------------------
#if !__STDC_HOSTED__
extern "C" {
#if defined(_WIN32) || defined(_WIN64) || defined(__WINDOWS__)
// Canario do -fstack-protector-strong no ABI MSVC. Semeado em efi_main()
// (ponto de entrada sem protetor) antes de qualquer quadro protegido.
uintptr_t __security_cookie = static_cast<uintptr_t>(0x2B992DDFA232ULL ^ 0x595E9FBD94FDA766ULL);
volatile uint64_t g_security_cookie_trips = 0;
#if defined(__i386__)
void __fastcall __security_check_cookie(uintptr_t cookie)
#else
void __security_check_cookie(uintptr_t cookie)
#endif
{
    if (cookie != __security_cookie) {
        __atomic_fetch_add(&g_security_cookie_trips, 1ULL, __ATOMIC_RELAXED);
        __builtin_trap();   // pilha corrompida: falha imediata, nunca retorna
    }
}
#endif

// O kernel nunca termina: destrutores estaticos registrados nunca rodam.
int atexit(void (*)(void)) { return 0; }
#if !(defined(_WIN32) || defined(_WIN64) || defined(__WINDOWS__))
// Alvos ELF (RISC-V/OpenSBI): equivalente Itanium do atexit.
int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
void* __dso_handle = nullptr;
#endif

#if defined(__SIZEOF_INT128__)
// Divisao 128/128 sem sinal por deslocamento-subtracao (sem compiler-rt).
static unsigned __int128 gira_udivmod128(unsigned __int128 n, unsigned __int128 d, unsigned __int128* rem) {
    if (d == 0) { __builtin_trap(); }
    if (d > n) { if (rem) *rem = n; return 0; }
    uint64_t nh = static_cast<uint64_t>(n >> 64), dh = static_cast<uint64_t>(d >> 64);
    if (!nh && !dh) {   // caminho rapido 64/64
        uint64_t a = static_cast<uint64_t>(n), b = static_cast<uint64_t>(d);
        if (rem) *rem = a % b;
        return a / b;
    }
    int shift = (dh ? __builtin_clzll(dh) : 64 + __builtin_clzll(static_cast<uint64_t>(d)))
              - (nh ? __builtin_clzll(nh) : 64 + __builtin_clzll(static_cast<uint64_t>(n)));
    d <<= shift;
    unsigned __int128 q = 0;
    for (int i = 0; i <= shift; ++i) {
        q <<= 1;
        if (n >= d) { n -= d; q |= 1; }
        d >>= 1;
    }
    if (rem) *rem = n;
    return q;
}
unsigned __int128 __udivti3(unsigned __int128 a, unsigned __int128 b) { return gira_udivmod128(a, b, nullptr); }
unsigned __int128 __umodti3(unsigned __int128 a, unsigned __int128 b) { unsigned __int128 r; gira_udivmod128(a, b, &r); return r; }
__int128 __divti3(__int128 a, __int128 b) {
    bool neg = (a < 0) != (b < 0);
    unsigned __int128 ua = a < 0 ? -static_cast<unsigned __int128>(a) : static_cast<unsigned __int128>(a);
    unsigned __int128 ub = b < 0 ? -static_cast<unsigned __int128>(b) : static_cast<unsigned __int128>(b);
    unsigned __int128 q = gira_udivmod128(ua, ub, nullptr);
    return neg ? -static_cast<__int128>(q) : static_cast<__int128>(q);
}
__int128 __modti3(__int128 a, __int128 b) {
    unsigned __int128 ua = a < 0 ? -static_cast<unsigned __int128>(a) : static_cast<unsigned __int128>(a);
    unsigned __int128 ub = b < 0 ? -static_cast<unsigned __int128>(b) : static_cast<unsigned __int128>(b);
    unsigned __int128 r; gira_udivmod128(ua, ub, &r);
    return a < 0 ? -static_cast<__int128>(r) : static_cast<__int128>(r);
}
#endif
} // extern "C"
#endif // !__STDC_HOSTED__

// [N2-LINK] Destrutores virtuais (net/giralink/*, arch/tv_cable.hpp,
// arch/radio_fm.hpp) fazem o compilador emitir o "deleting destructor",
// que referencia operator delete(void*) / operator delete(void*, size_t)
// mesmo que nenhum `delete` exista no codigo. Sem estas definicoes o link
// freestanding do BOOTX64.EFI falha (lld-link: undefined symbol
// ??3@YAXPEAX_K@Z). O kernel nunca libera objetos com `delete` (nao ha
// operator new global): qualquer chamada real e um bug, entao falha alto.
void operator delete(void*) noexcept { __builtin_trap(); }
void operator delete(void*, size_t) noexcept { __builtin_trap(); }
