#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — alocador consciente de cache (kernel/cache_alloc.hpp).
//
// NOVO na v2.1 (módulo cache-cpu). Não substitui o KHeap: é uma camada
// fina sobre um bloco já reservado (memória estática, kmalloc ou pilha
// do boot), que devolve ponteiros alinhados à linha de cache detectada
// e com cada alocação arredondada para múltiplo da linha — assim o fim
// de um buffer nunca cai na mesma linha que o começo do próximo.
//
// Regras:
//   * Alinhamento = cache::cache_line_size() (64 B quando nada foi
//     detectado; nunca 0). Sem detecção, o comportamento é o padrão
//     seguro de sempre (alignas(64)).
//   * Arena::alloc() devolve nullptr quando não cabe — nunca invade o
//     bloco nem devolve ponteiro parcial. O chamador guarda o ponteiro
//     original do bloco (não o devolvido) para liberar.
//   * PerCpuSlot<T, N>: um slot por CPU, cada um numa linha de cache
//     distinta (stride = cache_aligned_size(sizeof(T))), sem false
//     sharing entre CPUs. O stride é calculado com a linha DETECTADA
//     quando o slot é construído; se a linha for 128 B, o stride é 128.
//   * Coerência de DMA continua sendo obrigação do chamador
//     (flush/invalidate onde o barramento não é coerente).
//
// Freestanding: só "../arch/cache.hpp" e "../include/types.hpp".
#include "../arch/cache.hpp"

namespace cache_alloc {

// Tamanho de bloco recomendado para cópias grandes (memcpy/compositor):
// L2/4, limitado a [4 KiB, 64 KiB]; 32 KiB quando a L2 não foi detectada.
// Um bloco maior que a L2 expulsa os dados que acabaram de ser lidos.
inline uint32_t memcpy_block_size() {
    const uint32_t l2 = cache::l2_size();
    if (l2 == 0) return 32768;
    uint32_t b = l2 / 4;
    if (b < 4096) b = 4096;
    if (b > 65536) b = 65536;
    return b;
}

// Arena de bump sobre um bloco do chamador. Sem heap próprio, sem
// free individual: reset() devolve tudo de uma vez (padrão por frame /
// por job, como o compositor e o par::rows já fazem com buffers).
struct Arena {
    uint8_t* base = nullptr;
    size_t   cap = 0;
    size_t   used = 0;

    void init(void* block, size_t block_size) {
        base = static_cast<uint8_t*>(block);
        cap = block_size;
        used = 0;
    }
    void reset() { used = 0; }
    size_t used_bytes() const { return used; }
    size_t free_bytes() const { return cap > used ? cap - used : 0; }
    // Aloca `size` bytes alinhados à linha de cache, ou nullptr.
    void* alloc(size_t size) {
        if (!base || size == 0) return nullptr;
        const size_t line = cache::cache_line_size();
        const size_t aligned_used = cache::align_up(used, line);
        const size_t need = cache::align_up(size, line);
        if (aligned_used < used || need < size) return nullptr;
        if (aligned_used > cap || need > cap - aligned_used) return nullptr;
        void* p = base + aligned_used;
        used = aligned_used + need;
        return p;
    }
    // Aloca com alinhamento explícito (potência de 2); devolve nullptr
    // quando o alinhamento não é potência de 2 ou não cabe.
    void* alloc_aligned(size_t size, size_t align) {
        if (!base || size == 0 || align == 0 || (align & (align - 1)) != 0) return nullptr;
        const size_t aligned_used = cache::align_up(used, align);
        if (aligned_used < used || aligned_used > cap || size > cap - aligned_used) return nullptr;
        void* p = base + aligned_used;
        used = aligned_used + size;
        return p;
    }
};

// Um slot por CPU, cada um numa linha de cache distinta. N é o nº máximo
// de CPUs (kt::MAX_CPUS = 16 na v2.0; 16 aqui para não depender de
// kthread.hpp neste header). O stride é fixado na construção, a partir
// da linha detectada naquele momento.
template <typename T, size_t N = 16>
struct PerCpuSlot {
    size_t stride = 0;   // bytes por slot (múltiplo da linha de cache)
    uint8_t* storage = nullptr;
    size_t storage_bytes = 0;

    void init(void* block, size_t block_size) {
        stride = cache::cache_aligned_size(sizeof(T));
        if (stride == 0) stride = 64;
        storage = static_cast<uint8_t*>(block);
        storage_bytes = block_size;
    }
    bool ready() const { return storage != nullptr && stride >= sizeof(T); }
    // Slot da CPU `cpu` (0..N-1), ou nullptr fora do intervalo / sem bloco.
    T* get(size_t cpu) {
        if (!ready() || cpu >= N) return nullptr;
        if (stride != 0 && cpu > (~static_cast<size_t>(0)) / stride) return nullptr;
        const size_t off = cpu * stride;
        if (off > storage_bytes || sizeof(T) > storage_bytes - off) return nullptr;
        return reinterpret_cast<T*>(storage + off);
    }
    const T* get(size_t cpu) const {
        if (!ready() || cpu >= N) return nullptr;
        if (stride != 0 && cpu > (~static_cast<size_t>(0)) / stride) return nullptr;
        const size_t off = cpu * stride;
        if (off > storage_bytes || sizeof(T) > storage_bytes - off) return nullptr;
        return reinterpret_cast<const T*>(storage + off);
    }
    // Bytes necessários para N slots (para o chamador reservar o bloco).
    static size_t needed_bytes() { return N * cache::cache_aligned_size(sizeof(T)); }
};

}  // namespace cache_alloc
