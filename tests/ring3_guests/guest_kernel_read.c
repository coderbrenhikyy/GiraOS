/* Teste destrutivo 2 (PENDENTE QEMU/T-30): leitura de endereco kernel em Ring 3.
 * Marcador esperado no serial QEMU: [RING3-TEST-2] PASS: #PF kernel-read trapped, kernel alive */
#include "../../kernel/abi/giraos_abi_v1.h"
void _start(void) {
    volatile uint64_t* kptr = (volatile uint64_t*)0xFFFF800000001000ULL;
    (void)*kptr;
    for (;;) {}
}
