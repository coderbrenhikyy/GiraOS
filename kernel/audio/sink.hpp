#pragma once
#include "../../include/types.hpp"
#include "../../arch/cache.hpp"  // [cache-l1l2l3] linha detectada para o passo do dc civac

// Saida de audio PCM 16 bits estereo. Implementada pelos drivers Intel HDA e
// AC'97 (DMA em anel) e pelo mixer PCM do simulador hospedeiro.
namespace audio {
class Sink {
public:
    virtual const char* name() const { return "nenhuma"; }
    virtual uint32_t rate() const { return 48000; }
    // Quadros que podem ser escritos agora sem sobrescrever o que a DMA ainda le.
    virtual uint32_t writable() { return 0; }
    virtual void write(const int16_t*, uint32_t) {}
    virtual void stop() {}
    virtual bool running() const { return false; }
    virtual uint64_t frames_played() const { return 0; }
};

inline void dma_flush(const void* p, size_t n) {
#if defined(__aarch64__)
    // [cache-l1l2l3, GAP-11] Passo = linha DETECTADA (CTR_EL0 via
    // cache_line_size), nao 64 fixo: passo menor que a linha ainda limpa
    // tudo (so mais devagar); passo maior que a linha deixaria linhas
    // sujas para tras. Em x86_64 o DMA e coerente e isto continua no-op.
    const uintptr_t line = cache::cache_line_size();
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1);
    uintptr_t e = reinterpret_cast<uintptr_t>(p) + n;
    for (; a < e; a += line) asm volatile("dc civac, %0" :: "r"(a) : "memory");
    asm volatile("dsb sy" ::: "memory");
#else
    (void)p; (void)n;
    asm volatile("" ::: "memory");
#endif
}
} // namespace audio

