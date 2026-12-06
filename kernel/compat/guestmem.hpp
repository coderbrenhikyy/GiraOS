#pragma once
#include "../heap.hpp"

// GiraCompat — memoria do convidado: regioes [base, base+size) do espaco de
// enderecos virtual do binario traduzidas para buffers do KHeap. Todo acesso e
// verificado (falha de pagina vira erro controlado, nunca corrompe o kernel).
namespace compat {

class GuestMem {
public:
    struct Region { uint64_t base, size; uint8_t* host; char name[16]; };

    uint8_t* map(uint64_t base, uint64_t size, const char* name) {
        if (size == 0 || size > (1ULL << 31) || base + size < base) return nullptr;   // regiao que da a volta no espaco de enderecos
        for (size_t i = 0; i < regions_.size; ++i) {
            Region& r = regions_[i];
            if (base < r.base + r.size && r.base < base + size) {
                // sobreposicao: estende a regiao existente se for contigua no fim
                if (base >= r.base && base + size <= r.base + r.size) return r.host + (base - r.base);
                return nullptr;
            }
        }
        uint8_t* h = static_cast<uint8_t*>(kmalloc(size));
        if (!h) return nullptr;
        Region r{base, size, h, {0}};
        kstd::strcpy_safe(r.name, name, sizeof(r.name));
        regions_.push(r);
        last_ = nullptr; // o vetor pode ter sido realocado
        return h;
    }

    uint8_t* host(uint64_t addr, uint64_t len) {
        if (last_ && addr >= last_->base && addr + len <= last_->base + last_->size && addr + len >= addr) return last_->host + (addr - last_->base);
        for (size_t i = 0; i < regions_.size; ++i) {
            Region& r = regions_[i];
            if (addr >= r.base && addr + len <= r.base + r.size && addr + len >= addr) { last_ = &r; return r.host + (addr - r.base); }
        }
        fault_ = true;
        fault_addr_ = addr;
        return nullptr;
    }

    template <typename T> T rd(uint64_t a) {
        uint8_t* p = host(a, sizeof(T));
        if (!p) return 0;
        T v;
        memcpy(&v, p, sizeof(T));
        return v;
    }
    template <typename T> void wr(uint64_t a, T v) {
        uint8_t* p = host(a, sizeof(T));
        if (p) memcpy(p, &v, sizeof(T));
    }

    bool copy_in(uint64_t a, const void* src, uint64_t n) { uint8_t* p = host(a, n); if (!p) return false; memcpy(p, src, n); return true; }

    // Le uma string C do convidado (limitada).
    bool read_str(uint64_t a, char* out, size_t cap) {
        size_t i = 0;
        for (; i + 1 < cap; ++i) {
            uint8_t* p = host(a + i, 1);
            if (!p) { out[i] = 0; return false; }
            out[i] = static_cast<char>(*p);
            if (!*p) return true;
        }
        out[i] = 0;
        return true;
    }

    bool fault() const { return fault_; }
    uint64_t fault_addr() const { return fault_addr_; }
    void clear_fault() { fault_ = false; }
    size_t region_count() const { return regions_.size; }
    const Region& region(size_t i) const { return regions_[i]; }

    void release() {
        for (size_t i = 0; i < regions_.size; ++i) kfree(regions_[i].host);
        regions_.release();
        last_ = nullptr;
    }

private:
    kvec<Region> regions_{};
    Region* last_ = nullptr;
    bool fault_ = false;
    uint64_t fault_addr_ = 0;
};
} // namespace compat

