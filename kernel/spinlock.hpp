#pragma once
#include "../include/types.hpp"

// GiraOS Elite v2.4 (T-02) — Primitivas de spinlock e controle de IRQ
// Extraido de kernel/kthread.hpp para uso como lock folha no KHeap e em
// drivers/subsistemas antes mesmo de kthread estar inicializado.
namespace gira {

struct Spinlock {
    uint32_t v = 0;

    constexpr Spinlock() = default;

    void lock() noexcept {
        while (__atomic_exchange_n(&v, 1u, __ATOMIC_ACQUIRE)) {
            while (__atomic_load_n(&v, __ATOMIC_RELAXED)) {
#if defined(__x86_64__) || defined(__i386__)
                asm volatile("pause");
#elif defined(__aarch64__) || defined(__arm__)
                asm volatile("yield");
#elif defined(__riscv)
                asm volatile(".insn i 0x0F, 0, x0, x0, 0x010");
#endif
            }
        }
    }

    bool try_lock() noexcept {
        return __atomic_exchange_n(&v, 1u, __ATOMIC_ACQUIRE) == 0u;
    }

    void unlock() noexcept {
        __atomic_store_n(&v, 0u, __ATOMIC_RELEASE);
    }

    bool is_locked() const noexcept {
        return __atomic_load_n(&v, __ATOMIC_RELAXED) != 0u;
    }
};

// Ganchos globais de IRQ e deteccao de contexto de ISR (registrados pela HAL/kthread).
// Antes do registro (boot inicial / simulador host), degradam de forma segura para no-op.
struct IrqHooks {
    uint64_t (*irq_save)() = nullptr;
    void     (*irq_restore)(uint64_t) = nullptr;
    bool     (*in_isr)() = nullptr;
    bool     smp_active = false;
};

inline constinit IrqHooks g_irq_hooks{};

inline IrqHooks& irq_hooks() noexcept { return g_irq_hooks; }

inline void register_irq_hooks(uint64_t (*save_fn)(),
                               void (*restore_fn)(uint64_t),
                               bool (*in_isr_fn)() = nullptr,
                               bool smp = false) noexcept {
    __atomic_store_n(&g_irq_hooks.irq_save, save_fn, __ATOMIC_RELEASE);
    __atomic_store_n(&g_irq_hooks.irq_restore, restore_fn, __ATOMIC_RELEASE);
    if (in_isr_fn) __atomic_store_n(&g_irq_hooks.in_isr, in_isr_fn, __ATOMIC_RELEASE);
    __atomic_store_n(&g_irq_hooks.smp_active, smp, __ATOMIC_RELEASE);
}

inline uint64_t irq_save_safe() noexcept {
    auto fn = __atomic_load_n(&g_irq_hooks.irq_save, __ATOMIC_ACQUIRE);
    return fn ? fn() : 0ULL;
}

inline void irq_restore_safe(uint64_t flags) noexcept {
    auto fn = __atomic_load_n(&g_irq_hooks.irq_restore, __ATOMIC_ACQUIRE);
    if (fn) fn(flags);
}

inline bool in_isr_context() noexcept {
    auto fn = __atomic_load_n(&g_irq_hooks.in_isr, __ATOMIC_ACQUIRE);
    return fn ? fn() : false;
}

// Guarda RAII de lock folha com salvamento/restauracao de IRQ.
// Ordem estrita: desliga IRQ -> adquire spinlock; solta spinlock -> restaura IRQ.
struct IrqSpinGuard {
    Spinlock& lk;
    uint64_t  flags;

    explicit IrqSpinGuard(Spinlock& l) noexcept
        : lk(l), flags(irq_save_safe()) {
        lk.lock();
    }
    ~IrqSpinGuard() noexcept {
        lk.unlock();
        irq_restore_safe(flags);
    }
    IrqSpinGuard(const IrqSpinGuard&) = delete;
    IrqSpinGuard& operator=(const IrqSpinGuard&) = delete;
};

} // namespace gira
