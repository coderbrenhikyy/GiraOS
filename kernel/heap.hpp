#pragma once
#include "../include/types.hpp"

// GiraOS Elite 1.0 — KHeap: alocador geral com free (lista livre explicita,
// first-fit, divisao e coalescencia por boundary tags). Alinhamento de 16 bytes.
// Sustenta OmniFS dinamico, IDE, audio, GiraForge e GiraCompat.
class KHeap {
public:
    void init(void* base, size_t bytes) {
        uintptr_t b = (reinterpret_cast<uintptr_t>(base) + 15) & ~static_cast<uintptr_t>(15);
        size_t usable = (bytes - (b - reinterpret_cast<uintptr_t>(base))) & ~static_cast<size_t>(15);
        base_ = reinterpret_cast<uint8_t*>(b);
        end_ = base_ + usable;
        free_head_ = nullptr;
        used_ = peak_ = 0;
        allocs_ = 0;
        if (usable < 64) { base_ = end_ = nullptr; return; }
        Block* blk = reinterpret_cast<Block*>(base_);
        set_size(blk, usable, false);
        push_free(blk);
    }

    bool ready() const { return base_ != nullptr; }

    void* alloc(size_t n, bool zero = true) {
        if (!base_ || n == 0 || n > (1ULL << 40)) return nullptr;
        size_t need = (n + HDR + FTR + 15) & ~static_cast<size_t>(15);
        if (need < MIN_BLOCK) need = MIN_BLOCK;
        for (Block* b = free_head_; b; b = b->next) {
            size_t sz = size_of(b);
            if (sz < need) continue;
            remove_free(b);
            if (sz - need >= MIN_BLOCK) {
                Block* rest = reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(b) + need);
                set_size(rest, sz - need, false);
                push_free(rest);
                sz = need;
            }
            set_size(b, sz, true);
            used_ += sz;
            if (used_ > peak_) peak_ = used_;
            ++allocs_;
            void* p = reinterpret_cast<uint8_t*>(b) + HDR;
            if (zero) memset(p, 0, sz - HDR - FTR);
            return p;
        }
        return nullptr;
    }

    void free(void* p) {
        if (!p || !owns(p)) return;
        Block* b = reinterpret_cast<Block*>(static_cast<uint8_t*>(p) - HDR);
        if (!is_used(b)) return; // double free ignorado com seguranca
        size_t sz = size_of(b);
        used_ -= sz;
        --allocs_;
        // Coalesce com o proximo
        uint8_t* next_addr = reinterpret_cast<uint8_t*>(b) + sz;
        if (next_addr < end_) {
            Block* n = reinterpret_cast<Block*>(next_addr);
            if (!is_used(n)) { remove_free(n); sz += size_of(n); }
        }
        // Coalesce com o anterior (footer)
        if (reinterpret_cast<uint8_t*>(b) > base_) {
            uint64_t prev_sz = *reinterpret_cast<uint64_t*>(reinterpret_cast<uint8_t*>(b) - FTR) & ~1ULL;
            Block* pv = reinterpret_cast<Block*>(reinterpret_cast<uint8_t*>(b) - prev_sz);
            if (prev_sz && !is_used(pv)) { remove_free(pv); sz += prev_sz; b = pv; }
        }
        set_size(b, sz, false);
        push_free(b);
    }

    void* realloc(void* p, size_t n) {
        if (!p) return alloc(n);
        if (n == 0) { free(p); return nullptr; }
        size_t cur = usable_size(p);
        if (n <= cur) return p;
        void* q = alloc(n, false);
        if (!q) return nullptr;
        memcpy(q, p, cur);
        memset(static_cast<uint8_t*>(q) + cur, 0, usable_size(q) - cur);
        free(p);
        return q;
    }

    size_t usable_size(void* p) const {
        const Block* b = reinterpret_cast<const Block*>(static_cast<uint8_t*>(p) - HDR);
        return size_of(b) - HDR - FTR;
    }

    bool owns(const void* p) const { return p >= base_ && p < end_; }
    uint64_t used() const { return used_; }
    uint64_t peak() const { return peak_; }
    uint64_t capacity() const { return static_cast<uint64_t>(end_ - base_); }
    uint64_t live_allocs() const { return allocs_; }

    // Verificacao de integridade (testes): percorre todos os blocos.
    bool check() const {
        uint8_t* p = base_;
        uint64_t used = 0;
        while (p < end_) {
            const Block* b = reinterpret_cast<const Block*>(p);
            size_t sz = size_of(b);
            if (sz < MIN_BLOCK || p + sz > end_) return false;
            if ((*reinterpret_cast<const uint64_t*>(p + sz - FTR) & ~1ULL) != sz) return false;
            if (is_used(b)) used += sz;
            p += sz;
        }
        return used == used_;
    }

private:
    struct Block { uint64_t size_flags; uint64_t pad; Block* next; Block* prev; };
    static constexpr size_t HDR = 16, FTR = 8, MIN_BLOCK = 48;

    static size_t size_of(const Block* b) { return b->size_flags & ~1ULL; }
    static bool is_used(const Block* b) { return b->size_flags & 1ULL; }
    static void set_size(Block* b, size_t sz, bool used) {
        b->size_flags = sz | (used ? 1ULL : 0ULL);
        *reinterpret_cast<uint64_t*>(reinterpret_cast<uint8_t*>(b) + sz - FTR) = sz | (used ? 1ULL : 0ULL);
    }
    void push_free(Block* b) {
        b->prev = nullptr;
        b->next = free_head_;
        if (free_head_) free_head_->prev = b;
        free_head_ = b;
    }
    void remove_free(Block* b) {
        if (b->prev) b->prev->next = b->next; else free_head_ = b->next;
        if (b->next) b->next->prev = b->prev;
    }

    uint8_t* base_ = nullptr;
    uint8_t* end_ = nullptr;
    Block*   free_head_ = nullptr;
    uint64_t used_ = 0, peak_ = 0, allocs_ = 0;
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

    bool reserve(size_t n) {
        if (n <= cap) return true;
        size_t nc = cap ? cap : 8;
        while (nc < n) nc *= 2;
        T* nd = static_cast<T*>(g_kheap.realloc(data, nc * sizeof(T)));
        if (!nd) return false;
        data = nd;
        cap = nc;
        return true;
    }
    bool push(const T& v) {
        if (!reserve(size + 1)) return false;
        data[size++] = v;
        return true;
    }
    bool resize(size_t n) {
        if (!reserve(n)) return false;
        if (n > size) memset(static_cast<void*>(data + size), 0, (n - size) * sizeof(T));
        size = n;
        return true;
    }
    bool insert(size_t i, const T& v) {
        if (i > size || !reserve(size + 1)) return false;
        memmove(static_cast<void*>(data + i + 1), data + i, (size - i) * sizeof(T));
        data[i] = v;
        ++size;
        return true;
    }
    void erase(size_t i) {
        if (i >= size) return;
        memmove(static_cast<void*>(data + i), data + i + 1, (size - i - 1) * sizeof(T));
        --size;
    }
    T& operator[](size_t i) { return data[i]; }
    const T& operator[](size_t i) const { return data[i]; }
    T& back() { return data[size - 1]; }
    void clear() { size = 0; }
    void release() { g_kheap.free(data); data = nullptr; size = cap = 0; }
};

// Buffer de bytes crescente (texto/binario), sempre terminado em NUL.
struct kbuf {
    char*  data = nullptr;
    size_t size = 0;
    size_t cap = 0;

    bool reserve(size_t n) {
        if (n + 1 <= cap) return true;
        size_t nc = cap ? cap : 64;
        while (nc < n + 1) nc *= 2;
        char* nd = static_cast<char*>(g_kheap.realloc(data, nc));
        if (!nd) return false;
        data = nd;
        cap = nc;
        return true;
    }
    bool append(const void* p, size_t n) {
        if (!reserve(size + n)) return false;
        memcpy(data + size, p, n);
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
