#include "../kernel/heap.hpp"
extern "C" {
    int pthread_create(unsigned long*, const void*, void*(*)(void*), void*);
    int pthread_join(unsigned long, void**);
    int puts(const char*);
}
static KHeap h;
#ifndef NT
#define NT 2
#endif
static void* worker(void*) {
    void* p[16];
    for (int it = 0; it < 20000; ++it) {
        for (int i = 0; i < 16; ++i) {
            p[i] = h.alloc(32 + ((it + i) % 7) * 16, false);
            if (p[i]) *(volatile char*)p[i] = 1;
        }
        for (int i = 0; i < 16; ++i) if (p[i]) h.free(p[i]);
    }
    return nullptr;
}
static char arena[2 << 20] __attribute__((aligned(16)));
int main() {
    h.init(arena, sizeof arena);
    unsigned long t[NT];
    for (int i = 0; i < NT; ++i) pthread_create(&t[i], 0, worker, 0);
    for (int i = 0; i < NT; ++i) pthread_join(t[i], 0);
    puts("terminou sem crash");
    return 0;
}
