#include "../kernel/slot_pool.hpp"

extern "C" {
    int pthread_create(unsigned long*, const void*, void*(*)(void*), void*);
    int pthread_join(unsigned long, void**);
    int printf(const char*, ...);
    int puts(const char*);
}

static gira::SlotPool<48> g_pool;
static volatile int g_in_use[48];
static volatile uint64_t g_dup_errors = 0;
static volatile uint64_t g_alloc_ok = 0;
static volatile uint64_t g_alloc_full = 0;

static void* worker(void*) {
    for (int i = 0; i < 50000; ++i) {
        int s = g_pool.alloc();
        if (s < 0) {
            __atomic_fetch_add(&g_alloc_full, 1ULL, __ATOMIC_RELAXED);
            continue;
        }
        int prev = __atomic_exchange_n(&g_in_use[s], 1, __ATOMIC_ACQ_REL);
        if (prev != 0) {
            __atomic_fetch_add(&g_dup_errors, 1ULL, __ATOMIC_RELAXED);
        }
        __atomic_fetch_add(&g_alloc_ok, 1ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&g_in_use[s], 0, __ATOMIC_RELEASE);
        g_pool.free(s);
    }
    return nullptr;
}

int main() {
    g_pool.reset();
    for (int i = 0; i < 48; ++i) __atomic_store_n(&g_in_use[i], 0, __ATOMIC_RELAXED);

    // 1. Teste de esgotamento deterministico
    int held[48];
    for (int i = 0; i < 48; ++i) {
        held[i] = g_pool.alloc();
        if (held[i] < 0) { puts("FAIL: slot < 0 antes de encher"); return 1; }
    }
    if (g_pool.alloc() != -1) { puts("FAIL: alocou alem de 48"); return 1; }
    if (g_pool.exhausted() != 1) { puts("FAIL: contador exhausted != 1"); return 1; }
    if (g_pool.free_count() != 0) { puts("FAIL: free_count != 0"); return 1; }
    for (int i = 0; i < 48; ++i) g_pool.free(held[i]);
    if (g_pool.free_count() != 48) { puts("FAIL: vazamento apos liberar"); return 1; }

    // 2. Estresse SMP com 8 threads x 50.000 ciclos
    constexpr int NT = 8;
    unsigned long ths[NT];
    for (int i = 0; i < NT; ++i) pthread_create(&ths[i], nullptr, worker, nullptr);
    for (int i = 0; i < NT; ++i) pthread_join(ths[i], nullptr);

    if (__atomic_load_n(&g_dup_errors, __ATOMIC_ACQUIRE) != 0) {
        printf("FAIL: %llu slots duplicados!\n", (unsigned long long)g_dup_errors);
        return 1;
    }
    if (g_pool.free_count() != g_pool.capacity()) {
        printf("FAIL: vazamento: livres=%d/%d\n", g_pool.free_count(), g_pool.capacity());
        return 1;
    }
    printf("PASS: SlotPool SMP ok (allocs=%llu, full=%llu, exhausted=%llu, livres=%d/%d)\n",
           (unsigned long long)g_alloc_ok,
           (unsigned long long)g_alloc_full,
           (unsigned long long)g_pool.exhausted(),
           g_pool.free_count(), g_pool.capacity());
    return 0;
}
