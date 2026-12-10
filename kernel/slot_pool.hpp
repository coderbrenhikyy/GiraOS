#pragma once
#include "../include/types.hpp"

// GiraOS Elite v2.4 (T-03) — Alocador atomico lock-free de bitmap de slots de pilha
// Compartilhado entre arch/x86_64/kernel_x86.cpp, arch/arm64/kernel_arm64.cpp e testes SMP.
namespace gira {

template <int NSLOTS = 48>
struct SlotPool {
    static_assert(NSLOTS > 0 && NSLOTS <= 64, "NSLOTS deve caber em uint64_t");

    uint64_t used_mask = 0;
    uint64_t exhausted_count = 0;

    constexpr SlotPool() = default;

    void reset() noexcept {
        __atomic_store_n(&used_mask, 0ULL, __ATOMIC_RELEASE);
        __atomic_store_n(&exhausted_count, 0ULL, __ATOMIC_RELEASE);
    }

    int alloc() noexcept {
        static constexpr uint64_t FULL_MASK =
            (NSLOTS == 64) ? ~0ULL : ((1ULL << NSLOTS) - 1ULL);
        uint64_t cur = __atomic_load_n(&used_mask, __ATOMIC_ACQUIRE);
        for (;;) {
            uint64_t avail = (~cur) & FULL_MASK;
            if (!avail) {
                __atomic_fetch_add(&exhausted_count, 1ULL, __ATOMIC_RELAXED);
                return -1;
            }
            int idx = __builtin_ctzll(avail);
            uint64_t next = cur | (1ULL << idx);
            if (__atomic_compare_exchange_n(&used_mask, &cur, next, true,
                                            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                return idx;
            }
        }
    }

    bool free(int idx) noexcept {
        if (idx < 0 || idx >= NSLOTS) return false;
        uint64_t bit = 1ULL << idx;
        uint64_t prev = __atomic_fetch_and(&used_mask, ~bit, __ATOMIC_ACQ_REL);
        return (prev & bit) != 0ULL;
    }

    int used_count() const noexcept {
        uint64_t m = __atomic_load_n(&used_mask, __ATOMIC_ACQUIRE);
        m = m - ((m >> 1) & 0x5555555555555555ULL);
        m = (m & 0x3333333333333333ULL) + ((m >> 2) & 0x3333333333333333ULL);
        m = (m + (m >> 4)) & 0x0F0F0F0F0F0F0F0FULL;
        return static_cast<int>((m * 0x0101010101010101ULL) >> 56);
    }

    int free_count() const noexcept {
        return NSLOTS - used_count();
    }

    uint64_t exhausted() const noexcept {
        return __atomic_load_n(&exhausted_count, __ATOMIC_RELAXED);
    }

    static constexpr int capacity() noexcept { return NSLOTS; }
};

} // namespace gira
