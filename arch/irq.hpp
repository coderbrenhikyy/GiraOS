#pragma once
// Despacho unificado de interrupcoes de dispositivos (v1.8).
// Suporta MSI/MSI-X/IOAPIC (vetores 0x40..0xCF em x86_64) e GIC SPI (32..255 em ARM64),
// permitindo E/S orientada a interrupcoes com HLT/WFI real em vez de polling puro.
#include "../include/types.hpp"

namespace irq {

using HandlerFn = void (*)(void* ctx);

struct Slot {
    HandlerFn fn = nullptr;
    void*     ctx = nullptr;
    uint64_t  count = 0;
    char      name[24] = "";
};

class Dispatcher {
public:
    static constexpr uint32_t MAX_VECTORS = 256;

    bool register_handler(uint32_t vec, HandlerFn fn, void* ctx, const char* name = "") {
        if (vec >= MAX_VECTORS || !fn) return false;
        slots_[vec].ctx = ctx;
        kstd::strcpy_safe(slots_[vec].name, name ? name : "", sizeof(slots_[vec].name));
        __atomic_store_n(&slots_[vec].fn, fn, __ATOMIC_RELEASE);
        return true;
    }

    void unregister_handler(uint32_t vec) {
        if (vec >= MAX_VECTORS) return;
        __atomic_store_n(&slots_[vec].fn, static_cast<HandlerFn>(nullptr), __ATOMIC_RELEASE);
        slots_[vec].ctx = nullptr;
    }

    bool dispatch(uint32_t vec) {
        if (vec >= MAX_VECTORS) return false;
        HandlerFn fn = __atomic_load_n(&slots_[vec].fn, __ATOMIC_ACQUIRE);
        if (!fn) return false;
        __atomic_add_fetch(&slots_[vec].count, 1ULL, __ATOMIC_RELAXED);
        __atomic_add_fetch(&total_device_irqs_, 1ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&wake_flag_, 1u, __ATOMIC_RELEASE);
        fn(slots_[vec].ctx);
        return true;
    }

    bool consume_wake() {
        return __atomic_exchange_n(&wake_flag_, 0u, __ATOMIC_ACQ_REL) != 0;
    }

    uint64_t total_device_irqs() const { return __atomic_load_n(&total_device_irqs_, __ATOMIC_RELAXED); }
    uint64_t vector_count(uint32_t vec) const {
        return vec < MAX_VECTORS ? __atomic_load_n(&slots_[vec].count, __ATOMIC_RELAXED) : 0;
    }

    // Aloca proximo vetor MSI livre na faixa 0x50..0xBF (x86_64 LAPIC)
    uint8_t alloc_msi_vector() {
        uint32_t v = __atomic_fetch_add(&next_msi_, 1u, __ATOMIC_ACQ_REL);
        if (v < 0x50u || v > 0xBFu) return 0;
        return static_cast<uint8_t>(v);
    }

    void reset() {
        for (uint32_t i = 0; i < MAX_VECTORS; ++i) slots_[i] = Slot{};
        total_device_irqs_ = 0;
        wake_flag_ = 0;
        next_msi_ = 0x50u;
    }

private:
    Slot     slots_[MAX_VECTORS]{};
    uint64_t total_device_irqs_ = 0;
    uint32_t wake_flag_ = 0;
    uint32_t next_msi_ = 0x50u;
};

inline Dispatcher& dispatcher() {
    static Dispatcher d;
    return d;
}

} // namespace irq

