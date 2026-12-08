/* Teste destrutivo 1 (PENDENTE QEMU/T-30): instrucao privilegiada HLT em Ring 3.
 * Marcador esperado no serial QEMU: [RING3-TEST-1] PASS: #GP trapped, kernel alive */
#include "../../kernel/abi/giraos_abi_v1.h"
void _start(void) {
#if defined(__x86_64__)
    __asm__ volatile("hlt");
#elif defined(__aarch64__)
    __asm__ volatile("msr sctlr_el1, xzr");
#endif
    for (;;) {}
}
