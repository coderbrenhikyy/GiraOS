#pragma once
#include "../include/types.hpp"
#include "spinlock.hpp"

// GiraOS Elite 1.0 — KHeap: alocador geral com free (lista livre explicita,
// first-fit, divisao e coalescencia por boundary tags). Alinhamento de 16 bytes.
// Sustenta OmniFS dinamico, IDE, audio, GiraForge e GiraCompat.
//
// No simulador com AddressSanitizer a arena inteira fica "envenenada": so os bytes
// pedidos de cada bloco vivo ficam acessiveis. Assim um estouro de 1 byte para o
// cabecalho do vizinho, a leitura de um bloco ja liberado ou o uso da folga do
// arredondamento viram erro do ASan na hora (sem isso a arena unica escondia tudo).
// O kernel UEFI nao muda: as anotacoes so existem com -fsanitize=address.
#if defined(__SANITIZE_ADDRESS__)
#define KHEAP_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define KHEAP_ASAN 1
#endif
#endif
#if KHEAP_ASAN
extern "C" int printf(const char*, ...);
extern "C" void __sanitizer_print_stack_trace();
extern "C" void __asan_poison_memory_region(void const volatile* addr, size_t size);
extern "C" void __asan_unpoison_memory_region(void const volatile* addr, size_t size);
#define KHEAP_NOASAN __attribute__((no_sanitize_address))
#else
#define KHEAP_NOASAN
#endif

class KHeap {
    struct Block;
public:
    KHEAP_NOASAN void init(void* base, size_t bytes) {
        gira::IrqSpinGuard guard(lock_);
#if KHEAP_ASAN
        // reiniciar o heap (o simulador usa um heap provisorio antes do kernel_init):
        // a quarentena guarda blocos da arena antiga e precisa ser descartada
        if (base_) __asan_unpoison_memory_region(base_, static_cast<size_t>(end_ - base_));
        qn_ = qhead_ = 0;
        qbytes_ = 0;
#endif
        for (int i = 0; i < NBINS; ++i) bins_[i] = nullptr;
        bin_mask_ = 0;
        used_ = peak_ = 0;
        allocs_ = 0;
        uintptr_t b = (reinterpret_cast<uintptr_t>(base) + 15) & ~static_cast<uintptr_t>(15);
        size_t pad = static_cast<size_t>(b - reinterpret_cast<uintptr_t>(base));
        if (!base || bytes <= pad || bytes - pad < 64) { base_ = end_ = nullptr; return; }
        size_t usable = (bytes - pad) & ~static_cast<size_t>(15);
        if (usable < 64) { base_ = end_ = nullptr; return; }
        base_ = reinterpret_cast<uint8_t*>(b);
        end_ = base_ + usable;
        Block* blk = reinterpret_cast<Block*>(base_);
        set_size(blk, usable, false);
        push_free(blk);
#if KHEAP_ASAN
        __asan_poison_memory_region(base_, usable);
#endif
    }

    bool ready() const { return base_ != nullptr; }

    // [T-02] Alocacao sincronizada por lock folha (IRQ-safe + SMP-safe).
    // Proibido chamar a partir de contexto de ISR (registra violacao e retorna nullptr).
    KHEAP_NOASAN void* alloc(size_t n, bool zero = true) {
        if (gira::in_isr_context()) {
            __atomic_fetch_add(&isr_violations_, 1ULL, __ATOMIC_RELAXED);
            return nullptr;
        }
        gira::IrqSpinGuard guard(lock_);
        return alloc_locked(n, zero);
    }
    KHEAP_NOASAN void* alloc_once(size_t n, bool zero) {
        if (gira::in_isr_context()) {
            __atomic_fetch_add(&isr_violations_, 1ULL, __ATOMIC_RELAXED);
            return nullptr;
        }
        gira::IrqSpinGuard guard(lock_);
        return alloc_once_locked(n, zero);
    }
    KHEAP_NOASAN void* alloc_locked(size_t n, bool zero = true) {
        void* p = alloc_once_locked(n, zero);
#if KHEAP_ASAN
        if (!p && qn_) { flush_quarantine(); p = alloc_once_locked(n, zero); }
#endif
        return p;
    }
    KHEAP_NOASAN void* alloc_once_locked(size_t n, bool zero) {
        if (!base_ || n == 0 || static_cast<uint64_t>(n) > MAX_ALLOC) return nullptr;
        size_t need = (n + HDR + FTR + 15) & ~static_cast<size_t>(15);
        if (need < MIN_BLOCK) need = MIN_BLOCK;
        Block* b = find_free(need);
        if (!b) return nullptr;
        size_t sz = size_of(b);
        remove_free(b);
        if (sz - need >= MIN_BLOCK) {
            Block* rest = reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(b) + need);
            set_size(rest, sz - need, false);
            push_free(rest);
            sz = need;
        }
        set_size(b, sz, true);
        b->pad = n | LIVE;                            // tamanho pedido (realloc e ASan) + bloco vivo
        used_ += sz;
        if (used_ > peak_) peak_ = used_;
        ++allocs_;
        void* p = reinterpret_cast<uint8_t*>(b) + HDR;
#if KHEAP_ASAN
        __asan_unpoison_memory_region(p, n);          // so os bytes pedidos ficam acessiveis
        if (zero) memset(p, 0, n);
#else
        if (zero) memset(p, 0, sz - HDR - FTR);
#endif
        return p;
    }

    KHEAP_NOASAN void free(void* p) {
        if (!p) return;
        if (gira::in_isr_context()) {
            __atomic_fetch_add(&isr_violations_, 1ULL, __ATOMIC_RELAXED);
            return;
        }
        gira::IrqSpinGuard guard(lock_);
        free_locked(p);
    }
    KHEAP_NOASAN void free_locked(void* p) {
        if (!p || !owns(p)) return;
        Block* b = reinterpret_cast<Block*>(static_cast<uint8_t*>(p) - HDR);
        if (!block_ok(b)) return;   // [SEGURANCA-v2.2] P-04: cabecalho sem assinatura (interior/corrompido): ignora
        if (!is_used(b)) return; // double free ignorado com seguranca
#if KHEAP_ASAN
        // quarentena: o bloco fica envenenado por um tempo antes de voltar ao uso, para que
        // um acesso tardio (uso depois de liberar) caia em memoria envenenada; liberar duas
        // vezes vira erro do ASan com a pilha de quem chamou
        if (!(b->pad & LIVE) || (b->pad & QBIT)) { report_bad_free(p); return; }
        __asan_poison_memory_region(b, size_of(b));
        if (!qon_) { b->pad = 0; release_block(b); return; }
        b->pad |= QBIT;
        if (qn_ == QUAR) release_oldest();
        quar_[(qhead_ + qn_) % QUAR] = b;
        ++qn_;
        qbytes_ += size_of(b);
        size_t qmax = static_cast<size_t>(end_ - base_) / 16;       // teto proporcional a arena (e no maximo 64 MB)
        if (qmax > QUAR_BYTES) qmax = QUAR_BYTES;
        while (qbytes_ > qmax && qn_) release_oldest();
        return;
    }
    KHEAP_NOASAN void release_block(Block* b) {
        size_t sz = size_of(b);
        __asan_poison_memory_region(b, sz);
#else
        release_block(b);
    }
    KHEAP_NOASAN void release_block(Block* b) {
        size_t sz = size_of(b);
#endif
        used_ -= sz;
        --allocs_;
        // [GIRA-29] Coalesce com o proximo — valida block_ok(n) e limites ANTES de remove_free(n)
        uint8_t* next_addr = reinterpret_cast<uint8_t*>(b) + sz;
        if (next_addr < end_) {
            Block* n = reinterpret_cast<Block*>(next_addr);
            if (!block_ok(n) || next_addr + size_of(n) > end_) {
                __atomic_fetch_add(&corruption_detected_, 1ULL, __ATOMIC_RELAXED);
            } else if (!is_used(n)) {
                remove_free(n);
                sz += size_of(n);
            }
        }
        // Coalesce com o anterior (footer) — valida limites, alinhamento e MAGIC antes de unlink
        if (reinterpret_cast<uint8_t*>(b) > base_) {
            uint8_t* b_addr = reinterpret_cast<uint8_t*>(b);
            uint64_t ftr = *reinterpret_cast<uint64_t*>(b_addr - FTR);
            uint64_t prev_sz = ftr & SIZE_FIELD & ~1ULL;
            if (prev_sz >= MIN_BLOCK && (prev_sz & 15ULL) == 0ULL &&
                static_cast<size_t>(b_addr - base_) >= prev_sz) {
                Block* pv = reinterpret_cast<Block*>(b_addr - prev_sz);
                if (block_ok(pv) && size_of(pv) == prev_sz && !is_used(pv)) {
                    remove_free(pv);
                    sz += prev_sz;
                    b = pv;
                }
            }
        }
        set_size(b, sz, false);
        push_free(b);
    }

    KHEAP_NOASAN void* realloc(void* p, size_t n) {
        if (gira::in_isr_context()) {
            __atomic_fetch_add(&isr_violations_, 1ULL, __ATOMIC_RELAXED);
            return nullptr;
        }
        gira::IrqSpinGuard guard(lock_);
        if (!p) return alloc_locked(n);
        if (n == 0) { free_locked(p); return nullptr; }
        if (static_cast<uint64_t>(n) > MAX_ALLOC) return nullptr;
// [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-02: realloc() aceitava qualquer ponteiro (pilha, estatico, bloco ja
        // liberado) e lia o "cabecalho" 16 bytes antes dele como se fosse um
        // bloco do heap: ressuscitava blocos liberados (UAF) e copiava um
        // tamanho arbitrario. Agora so aceita blocos vivos deste heap.
        // [SEGURANCA-v2.2 2026-12-06] P-04: A-02 nao bastava para ponteiros
        // INTERIORES de um bloco vivo (p+8, p+16...): o "cabecalho" lido 16
        // bytes antes era lixo do proprio payload, mas is_used() podia dar
        // verdadeiro por acaso e o realloc copiava um tamanho arbitrario.
        // Agora o cabecalho carrega uma assinatura (MAGIC) espelhada no
        // rodape, e block_ok() exige alinhamento de 16, tamanho sao e
        // cabecalho == rodape antes de aceitar o ponteiro.
        if (!owns(p)) return nullptr;
        {
            const Block* b0 = reinterpret_cast<const Block*>(static_cast<uint8_t*>(p) - HDR);
            if (!block_ok(b0)) return nullptr;         // interior, corrompido ou fora da arena
            if (!is_used(b0)) return nullptr;   // bloco livre (double-free via realloc)
#if KHEAP_ASAN
            if (!(b0->pad & LIVE) || (b0->pad & QBIT)) return nullptr;  // em quarentena
#endif
        }
        size_t cur = usable_size_locked(p);
        Block* b = reinterpret_cast<Block*>(static_cast<uint8_t*>(p) - HDR);
        if (n <= cur) return p;
        size_t cur_sz = size_of(b);
        size_t room = cur_sz - HDR - FTR;
        if (n <= room) {
#if KHEAP_ASAN
            __asan_unpoison_memory_region(static_cast<uint8_t*>(p) + cur, n - cur);
            memset(static_cast<uint8_t*>(p) + cur, 0, n - cur);
            b->pad = n | LIVE;
#endif
            return p;
        }
        // Expansao no lugar: absorve o bloco vizinho direito se estiver livre (evita memcpy).
        size_t need = (n + HDR + FTR + 15) & ~static_cast<size_t>(15);
        if (need < MIN_BLOCK) need = MIN_BLOCK;
        uint8_t* next_addr = reinterpret_cast<uint8_t*>(b) + cur_sz;
        if (next_addr < end_) {
            Block* nb = reinterpret_cast<Block*>(next_addr);
            // [GIRA-29] Valida block_ok(nb) antes de tentar expandir/desvincular o bloco seguinte
            if (!block_ok(nb) || next_addr + size_of(nb) > end_) {
                __atomic_fetch_add(&corruption_detected_, 1ULL, __ATOMIC_RELAXED);
                return nullptr;
            }
            if (!is_used(nb)) {
                size_t total_sz = cur_sz + size_of(nb);
                if (total_sz >= need) {
                    remove_free(nb);
                    if (total_sz - need >= MIN_BLOCK) {
                        Block* rest = reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(b) + need);
                        set_size(rest, total_sz - need, false);
                        push_free(rest);
                        total_sz = need;
                    }
                    set_size(b, total_sz, true);
                    b->pad = n | LIVE;
                    used_ += (total_sz - cur_sz);
                    if (used_ > peak_) peak_ = used_;
#if KHEAP_ASAN
                    __asan_unpoison_memory_region(static_cast<uint8_t*>(p) + cur, n - cur);
                    memset(static_cast<uint8_t*>(p) + cur, 0, n - cur);
#else
                    memset(static_cast<uint8_t*>(p) + cur, 0, (total_sz - HDR - FTR) - cur);
#endif
                    return p;
                }
            }
        }
        void* q = alloc_locked(n, false);
        if (!q) return nullptr;
        memcpy(q, p, cur);
        memset(static_cast<uint8_t*>(q) + cur, 0, usable_size_locked(q) - cur);
        free_locked(p);
        return q;
    }

    // Bytes utilizaveis do bloco (com ASan: exatamente os pedidos).
    KHEAP_NOASAN size_t usable_size(void* p) const {
        gira::IrqSpinGuard guard(lock_);
        return usable_size_locked(p);
    }
    KHEAP_NOASAN size_t usable_size_locked(void* p) const {
        if (!p || !owns(p)) return 0;   // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-02: sem owns() lia cabecalho alheio
        const Block* b = reinterpret_cast<const Block*>(static_cast<uint8_t*>(p) - HDR);
        if (!block_ok(b) || !is_used(b)) return 0;   // [SEGURANCA-v2.2] P-04: cabecalho sem assinatura
#if KHEAP_ASAN
        return b->pad & SIZE_MASK;
#else
        return size_of(b) - HDR - FTR;
#endif
    }

    // Testes da semantica do alocador (reuso imediato, coalescencia): sem quarentena.
    // No kernel real nao ha quarentena e isto nao faz nada.
    void set_quarantine(bool on) {
        gira::IrqSpinGuard guard(lock_);
#if KHEAP_ASAN
        if (!on) flush_quarantine();
        qon_ = on;
#else
        (void)on;
#endif
    }
    bool owns(const void* p) const { return p >= base_ && p < end_; }
    // bytes em uso pelos programas (a quarentena do ASan conta como livre)
    uint64_t used() const {
        gira::IrqSpinGuard guard(lock_);
#if KHEAP_ASAN
        return used_ - qbytes_;
#else
        return used_;
#endif
    }
    uint64_t peak() const { gira::IrqSpinGuard guard(lock_); return peak_; }
    uint64_t capacity() const { return static_cast<uint64_t>(end_ - base_); }
    uint64_t live_allocs() const { gira::IrqSpinGuard guard(lock_); return allocs_; }
    uint64_t isr_violations() const { return __atomic_load_n(&isr_violations_, __ATOMIC_RELAXED); }
    uint64_t corruption_detected() const { return __atomic_load_n(&corruption_detected_, __ATOMIC_RELAXED); }

    // Verificacao de integridade (testes): percorre todos os blocos.
    KHEAP_NOASAN bool check() const {
        gira::IrqSpinGuard guard(lock_);
        uint8_t* p = base_;
        uint64_t used = 0;
        while (p < end_) {
            const Block* b = reinterpret_cast<const Block*>(p);
            if (!block_ok(b)) return false;   // [SEGURANCA-v2.2] P-04: assinatura/alinhamento/tamanho/rodape
            size_t sz = size_of(b);
            if (is_used(b)) used += sz;
            p += sz;
        }
        return used == used_;
    }

private:
    struct Block { uint64_t size_flags; uint64_t pad; Block* next; Block* prev; };
    // campo 'pad' do cabecalho: tamanho pedido + marcas (vivo / em quarentena, so com ASan)
    static constexpr uint64_t QBIT = 1ULL << 63, LIVE = 1ULL << 62, SIZE_MASK = (1ULL << 48) - 1;
    // [SEGURANCA-v2.2 2026-12-06] P-04: assinatura estrutural de bloco. Os
    // bits 48..63 de size_flags (e do rodape, que espelha size_flags)
    // carregam MAGIC; os bits 0..47 carregam o tamanho (+ bit 0 = vivo).
    // Tamanhos de bloco sao multiplos de 16 e a arena tem < 2^48 bytes, logo
    // a assinatura nao rouba nenhum bit util. Um ponteiro interior (p+8,
    // p+16...) ou um cabecalho corrompido quase nunca apresenta a assinatura
    // no cabecalho E no rodape ao mesmo tempo, com tamanho sao e alinhamento.
    static constexpr uint64_t MAGIC = 0x6B48ULL << 48;   // "kH"
    static constexpr uint64_t SIZE_FIELD = (1ULL << 48) - 1;
    static constexpr uint64_t MAX_ALLOC = 1ULL << 40;
    static constexpr size_t HDR = 16, FTR = 8, MIN_BLOCK = 48;
    static constexpr int NBINS = 32;

    KHEAP_NOASAN static size_t size_of(const Block* b) { return static_cast<size_t>(b->size_flags & SIZE_FIELD & ~1ULL); }
    KHEAP_NOASAN static bool is_used(const Block* b) { return b->size_flags & 1ULL; }
    // Valida a estrutura de um bloco apontado por 'b': endereco alinhado e
    // dentro da arena, assinatura presente, tamanho multiplo de 16 dentro
    // dos limites e rodape identico ao cabecalho. Nao diz se o bloco esta
    // vivo (ver is_used()) nem se esta em quarentena (ver pad, com ASan).
    KHEAP_NOASAN bool block_ok(const Block* b) const {
        if (!b || !base_) return false;
        uintptr_t a = reinterpret_cast<uintptr_t>(b);
        uintptr_t lo = reinterpret_cast<uintptr_t>(base_), hi = reinterpret_cast<uintptr_t>(end_);
        if ((a & 15) || a < lo || a + MIN_BLOCK > hi) return false;
        if ((b->size_flags & ~SIZE_FIELD) != MAGIC) return false;
        size_t sz = size_of(b);
        if (sz < MIN_BLOCK || (sz & 15) || a + sz > hi) return false;
        if (*reinterpret_cast<const uint64_t*>(a + sz - FTR) != b->size_flags) return false;
        return true;
    }
    KHEAP_NOASAN static void set_size(Block* b, size_t sz, bool used) {
        b->size_flags = (sz & SIZE_FIELD) | (used ? 1ULL : 0ULL) | MAGIC;
        *reinterpret_cast<uint64_t*>(reinterpret_cast<uint8_t*>(b) + sz - FTR) = b->size_flags;
    }
    KHEAP_NOASAN static int bin_for(size_t sz) {
        // Bins 0..15: tamanhos exatos de 48 a 288 em passo de 16 bytes (O(1) exact-fit).
        if (sz <= 288) {
            int b = static_cast<int>((sz - MIN_BLOCK) >> 4);
            return b < 0 ? 0 : b;
        }
        // Bins 16..31: faixas logaritmicas em potencia de 2 (304..511 -> 16, 512..1023 -> 17, ..., >=8 MiB -> 31).
        int msb = 63 - __builtin_clzll(static_cast<unsigned long long>(sz));
        int b = 16 + (msb - 8);
        return b > 31 ? 31 : (b < 16 ? 16 : b);
    }
    KHEAP_NOASAN void push_free(Block* b) {
        int bi = bin_for(size_of(b));
        b->prev = nullptr;
        b->next = bins_[bi];
        if (bins_[bi]) bins_[bi]->prev = b;
        bins_[bi] = b;
        bin_mask_ |= (1u << bi);
    }
    KHEAP_NOASAN void remove_free(Block* b) {
        int bi = bin_for(size_of(b));
        if (b->prev) b->prev->next = b->next;
        else bins_[bi] = b->next;
        if (b->next) b->next->prev = b->prev;
        if (!bins_[bi]) bin_mask_ &= ~(1u << bi);
    }
    KHEAP_NOASAN Block* find_free(size_t need) const {
        int bi = bin_for(need);
        if (bi < 16) {
            // Exact-fit ou qualquer bin maior >= bi (todos tem sz >= need).
            uint32_t m = bin_mask_ & (~0u << bi);
            if (!m) return nullptr;
            return bins_[__builtin_ctz(m)];
        }
        // Primeiro tenta o bin da mesma potencia de 2 (first-fit dentro do bin).
        if (bin_mask_ & (1u << bi)) {
            for (Block* b = bins_[bi]; b; b = b->next) {
                if (size_of(b) >= need) return b;
            }
        }
        // Qualquer bin estritamente maior tem bloco garantidamente >= need em O(1).
        if (bi < 31) {
            uint32_t m = bin_mask_ & (~0u << (bi + 1));
            if (m) return bins_[__builtin_ctz(m)];
        }
        return nullptr;
    }

    uint8_t* base_ = nullptr;
    uint8_t* end_ = nullptr;
    Block*   bins_[NBINS] = {};
    uint32_t bin_mask_ = 0;
    alignas(64) mutable gira::Spinlock lock_{};
    uint64_t used_ = 0, peak_ = 0, allocs_ = 0;
    uint64_t isr_violations_ = 0;
    uint64_t corruption_detected_ = 0;
#if KHEAP_ASAN
    static constexpr int QUAR = 512;
    static constexpr size_t QUAR_BYTES = 64u << 20;
    Block*   quar_[QUAR] = {};
    int      qhead_ = 0, qn_ = 0;
    bool     qon_ = true;
    size_t   qbytes_ = 0;
    KHEAP_NOASAN void release_oldest() {
        Block* b = quar_[qhead_];
        qhead_ = (qhead_ + 1) % QUAR;
        --qn_;
        qbytes_ -= size_of(b);
        b->pad = 0;                                       // nao esta mais vivo: liberar de novo e erro
        release_block(b);
    }
    KHEAP_NOASAN void flush_quarantine() { while (qn_) release_oldest(); }
    // liberar duas vezes (ou um ponteiro que nao veio do alloc): erro com a pilha de quem chamou
    static void report_bad_free(void* p) {
        printf("KHeap: liberacao invalida ou dupla de %p\n", p);
        __sanitizer_print_stack_trace();
        __builtin_trap();
    }
#endif
};

inline constinit KHeap g_kheap{};
inline KHeap& kheap() { return g_kheap; }
inline void* kmalloc(size_t n) { return g_kheap.alloc(n); }
inline void  kfree(void* p) { g_kheap.free(p); }

// Vetor dinamico para tipos trivialmente copiaveis (sem destrutor: seguro em
// objetos globais do kernel, que nunca registram atexit). Liberar com release().
template <typename T>
struct kvec {
    T*     data = nullptr;
    size_t size = 0;
    size_t cap = 0;

    static constexpr size_t MAX_CAP_BYTES = sizeof(size_t) >= 8 ? static_cast<size_t>(1ULL << 36) : static_cast<size_t>(1U << 30);
    static constexpr size_t MAX_ELEMS = MAX_CAP_BYTES / sizeof(T);

    bool reserve(size_t n) {
        if (n <= cap) return true;
        if (n > MAX_ELEMS) return false;
        size_t nc = cap ? cap : 8;
        while (nc < n) {
            if (nc > MAX_ELEMS / 2) { nc = n; break; }
            nc *= 2;
        }
        T* nd = static_cast<T*>(g_kheap.realloc(data, nc * sizeof(T)));
        if (!nd) return false;
        data = nd;
        cap = nc;
        return true;
    }
    bool push(const T& v) {
        // v pode apontar para dentro deste vetor (ex.: push(data[i])): copia antes de
        // realocar, senao a copia leria o buffer antigo, ja liberado
        T tmp = v;
        if (size >= MAX_ELEMS || !reserve(size + 1)) return false;
        data[size++] = tmp;
        return true;
    }
    bool resize(size_t n) {
        if (!reserve(n)) return false;
        if (n > size) memset(static_cast<void*>(data + size), 0, (n - size) * sizeof(T));
        size = n;
        return true;
    }
    bool insert(size_t i, const T& v) {
        if (i > size || size >= MAX_ELEMS) return false;
        T tmp = v; // copia antes de reserve()/memmove para evitar UAF se v vier de data[]
        if (!reserve(size + 1)) return false;
        memmove(static_cast<void*>(data + i + 1), data + i, (size - i) * sizeof(T));
        data[i] = tmp;
        ++size;
        return true;
    }
    void erase(size_t i) {
        if (i >= size) return;
        memmove(static_cast<void*>(data + i), data + i + 1, (size - i - 1) * sizeof(T));
        --size;
    }
    // [SEGURANCA-v2.2 2026-12-06] P-05: decisao — GUARDA fail-fast, nao
    // invariante apenas documentada. operator[]/back() sem limite liam
    // memoria fora do vetor em silencio (o mesmo defeito de S-04 em outro
    // lugar). O custo da guarda e uma comparacao por acesso, com o desvio
    // quase sempre previsto; em troca, um acesso fora do limite para o
    // programa na hora (mesma politica de KHeap::report_bad_free) em vez
    // de corromper memoria. Quem precisa de falha recuperavel usa at()
    // (nullptr fora do limite) ou try_back().
    T& operator[](size_t i) { if (i >= size) __builtin_trap(); return data[i]; }
    const T& operator[](size_t i) const { if (i >= size) __builtin_trap(); return data[i]; }
    T& back() { if (size == 0) __builtin_trap(); return data[size - 1]; }
    const T& back() const { if (size == 0) __builtin_trap(); return data[size - 1]; }
    T* at(size_t i) { return i < size ? data + i : nullptr; }
    const T* at(size_t i) const { return i < size ? data + i : nullptr; }
    T* try_back() { return size ? data + size - 1 : nullptr; }
    const T* try_back() const { return size ? data + size - 1 : nullptr; }
    bool empty() const { return size == 0; }
    void clear() { size = 0; }
    void release() { g_kheap.free(data); data = nullptr; size = cap = 0; }
};

// Buffer de bytes crescente (texto/binario), sempre terminado em NUL.
struct kbuf {
    char*  data = nullptr;
    size_t size = 0;
    size_t cap = 0;

    static constexpr size_t MAX_BYTES = sizeof(size_t) >= 8 ? static_cast<size_t>(1ULL << 36) : static_cast<size_t>(1U << 30);

    bool reserve(size_t n) {
        if (n >= MAX_BYTES) return false;
        if (n + 1 <= cap) return true;
        size_t need = n + 1;
        size_t nc = cap ? cap : 64;
        while (nc < need) {
            if (nc > MAX_BYTES / 2) { nc = need; break; }
            nc *= 2;
        }
        char* nd = static_cast<char*>(g_kheap.realloc(data, nc));
        if (!nd) return false;
        data = nd;
        cap = nc;
        return true;
    }
    bool append(const void* p, size_t n) {
        if (n > MAX_BYTES || size > MAX_BYTES - n) return false;
        const char* src = static_cast<const char*>(p);
        if (data && src >= data && src < data + cap) {      // pedaco de si mesmo: reancora apos realocar
            size_t off = static_cast<size_t>(src - data);
            if (!reserve(size + n)) return false;
            src = data + off;
        } else if (!reserve(size + n)) return false;
        memmove(data + size, src, n);
        size += n;
        data[size] = '\0';
        return true;
    }
    bool append(const char* s) { return append(s, kstd::strlen(s)); }
    bool push(char c) { return append(&c, 1); }
    bool append_u64(uint64_t v) { char t[24]; kstd::u64_to_str(v, t); return append(t); }
    bool append_i64(int64_t v) { char t[24]; kstd::i64_to_str(v, t); return append(t); }
    const char* c_str() const { return data ? data : ""; }
    void clear() { size = 0; if (data) data[0] = '\0'; }
    void release() { g_kheap.free(data); data = nullptr; size = cap = 0; }
};

