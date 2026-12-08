/* Teste destrutivo 3 (PENDENTE QEMU/T-30): binario linkado com segmento W+X (deve ser rejeitado pelo loader).
 * Marcador esperado no serial QEMU: [RING3-TEST-3] PASS: ELF W+X rejected before exec */
#include "../../kernel/abi/giraos_abi_v1.h"
void _start(void) { for (;;) {} }
