#pragma once
#include "../include/boot_info.hpp"
#include "../arch/hal.hpp"

// Gerenciador de memoria fisica v0.4: arena bump alinhada, escolhida com
// subtracao real de intervalos (imagem, pilha, VRAM, DTB, ACPI, 0-2 MiB).
class MemoryManager {
public:
    static constexpr size_t PAGE_SIZE      = 4096;
    static constexpr size_t MAX_HEAP_BYTES = 1024ULL * 1024 * 1024;

    struct StressResult {
        bool     ok = false;
        bool     skipped = false;
        uint64_t bytes_tested = 0;
        uint64_t write_mbps = 0;
        uint64_t copy_mbps = 0;
        uint64_t fail_addr = 0;
    };

    void init(const BootInfo& info) {
        total_bytes_  = info.total_ram_bytes;
        usable_bytes_ = info.usable_ram_bytes;
        heap_base_ = nullptr;
        heap_cap_ = heap_offset_ = peak_ = 0;

        uint64_t sp = info.boot_stack_ptr;
        if (sp == 0) {
            uint64_t marker = 0;
            sp = reinterpret_cast<uint64_t>(&marker);
        }
        Range excl[] = {
            {0, 0x200000ULL},
            {info.kernel_image_base, info.kernel_image_base + info.kernel_image_size + 0x10000ULL},
            {sp > 0x40000ULL ? sp - 0x40000ULL : 0, sp + 0x40000ULL},
            {info.fb.base_addr, info.fb.base_addr + info.fb.size_bytes},
            {info.dtb_addr, info.dtb_addr ? info.dtb_addr + 0x100000ULL : 0},
            {info.acpi_rsdp & ~0xFFFULL, info.acpi_rsdp ? (info.acpi_rsdp & ~0xFFFULL) + 0x1000ULL : 0},
            {reinterpret_cast<uint64_t>(&info), reinterpret_cast<uint64_t>(&info) + sizeof(BootInfo)},
        };

        uint64_t best_base = 0, best_bytes = 0;
        const uint32_t rcount = info.region_count > MAX_MEM_REGIONS
            ? static_cast<uint32_t>(MAX_MEM_REGIONS)
            : info.region_count;
        for (uint32_t i = 0; i < rcount; ++i) {
            if (!info.regions[i].usable) continue;
            const uint64_t rbase = info.regions[i].base;
            const uint64_t rpages = info.regions[i].pages;
            if (rpages == 0 || rpages > (~uint64_t{0} - rbase) / PAGE_SIZE) continue;
            // Subtrai todas as exclusoes, gerando ate MAX_PIECES pedacos livres.
            constexpr int MAX_PIECES = 16;
            Range pieces[MAX_PIECES];
            int n = 1;
            pieces[0] = {rbase, rbase + rpages * PAGE_SIZE};
            for (const Range& ex : excl) {
                if (ex.end <= ex.start) continue;
                int m = n;
                for (int p = 0; p < m; ++p) {
                    Range& pc = pieces[p];
                    if (ex.end <= pc.start || ex.start >= pc.end) continue;
                    Range left  = {pc.start, ex.start};
                    Range right = {ex.end, pc.end};
                    bool has_l = ex.start > pc.start, has_r = ex.end < pc.end;
                    if (has_l) pc = left; else if (has_r) pc = right; else pc = {0, 0};
                    if (has_l && has_r && n < MAX_PIECES) pieces[n++] = right;
                }
            }
            for (int p = 0; p < n; ++p) {
                uint64_t s = (pieces[p].start + 4095ULL) & ~4095ULL;
                if (pieces[p].end > s && pieces[p].end - s > best_bytes) {
                    best_bytes = pieces[p].end - s;
                    best_base = s;
                }
            }
        }

        if (best_base != 0 && best_bytes >= 4ULL * 1024 * 1024) {
            heap_cap_  = (best_bytes > MAX_HEAP_BYTES) ? MAX_HEAP_BYTES : best_bytes;
            heap_base_ = reinterpret_cast<uint8_t*>(best_base);
            // v0.4: sem memset de 64 MiB no boot — cada alocacao zera so o que usa.
        }
    }

    // Arena direta (usada pelo simulador hospedeiro e testes).
    void init_raw(void* base, size_t bytes, uint64_t total, uint64_t usable) {
        total_bytes_ = total;
        usable_bytes_ = usable;
        heap_base_ = static_cast<uint8_t*>(base);
        heap_cap_ = bytes;
        heap_offset_ = peak_ = 0;
    }

    void* alloc(size_t size, size_t align = 64, bool zero = true) {
        if (!heap_base_ || size == 0) return nullptr;
        if (align == 0 || (align & (align - 1)) != 0) align = 64; // exige potencia de 2
        if (heap_offset_ > ~static_cast<size_t>(0) - (align - 1)) return nullptr;
        size_t aligned = (heap_offset_ + (align - 1)) & ~(align - 1);
        if (aligned > heap_cap_ || size > heap_cap_ - aligned) return nullptr;
        void* ptr = heap_base_ + aligned;
        heap_offset_ = aligned + size;
        if (heap_offset_ > peak_) peak_ = heap_offset_;
        if (zero) memset(ptr, 0, size);
        return ptr;
    }

    // Marcas para liberar alocacoes temporarias em bloco (LIFO).
    size_t mark() const { return heap_offset_; }
    void   release_to(size_t m) { if (m <= heap_offset_) heap_offset_ = m; }

    // Teste de estresse: padroes walking-ones, endereco-no-endereco e
    // inverso em 1 MiB de rascunho, mais medicao de largura de banda.
    StressResult run_stress_test() {
        StressResult r;
        constexpr size_t TEST_BYTES = 1024 * 1024;
        constexpr size_t BW_BYTES   = 4 * 1024 * 1024;
        size_t m = mark();
        auto* buf = static_cast<uint64_t*>(alloc(TEST_BYTES, 64, false));
        if (!buf) { r.skipped = true; return r; }
        constexpr size_t words = TEST_BYTES / 8;
        r.ok = true;

        for (size_t i = 0; i < 64 && r.ok; ++i) { // walking ones
            volatile uint64_t* p = buf + i;
            *p = 1ULL << i;
            if (*p != (1ULL << i)) { r.ok = false; r.fail_addr = reinterpret_cast<uint64_t>(p); }
        }
        for (size_t i = 0; i < words; ++i) buf[i] = reinterpret_cast<uint64_t>(&buf[i]) ^ 0xA5A5A5A5A5A5A5A5ULL;
        for (size_t i = 0; i < words && r.ok; ++i) {
            if (buf[i] != (reinterpret_cast<uint64_t>(&buf[i]) ^ 0xA5A5A5A5A5A5A5A5ULL)) { r.ok = false; r.fail_addr = reinterpret_cast<uint64_t>(&buf[i]); }
        }
        for (size_t i = 0; i < words; ++i) buf[i] = ~buf[i];
        for (size_t i = 0; i < words && r.ok; ++i) {
            if (buf[i] != ~(reinterpret_cast<uint64_t>(&buf[i]) ^ 0xA5A5A5A5A5A5A5A5ULL)) { r.ok = false; r.fail_addr = reinterpret_cast<uint64_t>(&buf[i]); }
        }
        r.bytes_tested = TEST_BYTES;
        release_to(m);

        // Largura de banda (memset e memcpy de 4 MiB)
        auto* a = static_cast<uint8_t*>(alloc(BW_BYTES, 64, false));
        auto* b = static_cast<uint8_t*>(alloc(BW_BYTES, 64, false));
        if (a && b) {
            uint64_t f = hal::ticks_per_second();
            uint64_t t0 = hal::read_ticks();
            memset(a, 0x5A, BW_BYTES);
            uint64_t t1 = hal::read_ticks();
            memcpy(b, a, BW_BYTES);
            uint64_t t2 = hal::read_ticks();
            if (t1 > t0) r.write_mbps = (BW_BYTES * f / (t1 - t0)) >> 20;
            if (t2 > t1) r.copy_mbps  = (BW_BYTES * f / (t2 - t1)) >> 20;
            if (b[BW_BYTES - 1] != 0x5A || b[0] != 0x5A) r.ok = false;
        }
        release_to(m);
        return r;
    }

    uint64_t total_mb() const    { return total_bytes_ >> 20; }
    uint64_t usable_mb() const   { return usable_bytes_ >> 20; }
    uint64_t heap_used() const   { return heap_offset_; }   // bytes RESERVADOS (inclui a arena do KHeap)
    // Bytes realmente em uso: o reservado menos o que o KHeap ainda tem livre
    // dentro da arena dele. Era o bug do indicador de RAM da v1.1, que mostrava
    // a arena inteira do KHeap como "em uso" logo apos o boot.
    uint64_t in_use(uint64_t kheap_capacity, uint64_t kheap_used) const {
        uint64_t idle = kheap_capacity > kheap_used ? kheap_capacity - kheap_used : 0;
        return heap_offset_ > idle ? heap_offset_ - idle : 0;
    }
    uint64_t heap_peak() const   { return peak_; }
    uint64_t heap_cap() const    { return heap_cap_; }
    uint64_t heap_base() const   { return reinterpret_cast<uint64_t>(heap_base_); }

private:
    struct Range { uint64_t start, end; };
    uint64_t total_bytes_  = 0;
    uint64_t usable_bytes_ = 0;
    uint8_t* heap_base_    = nullptr;
    size_t   heap_cap_     = 0;
    size_t   heap_offset_  = 0;
    size_t   peak_         = 0;
};

