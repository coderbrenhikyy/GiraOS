/* GiraOS Elite — ABI v1 (lado kernel): shim fino sobre a fonte canonica.
 * Nao duplica guard nem numeros de syscall: tudo vem de include/giraos_abi_v1.h.
 * So restam aqui os simbolos exclusivos do kernel (limites de VA, pagina e errnos
 * estilo Linux); GIRA_OK nao e redefinido — ja vem da canonica com o mesmo valor 0. */
#ifndef GIRAOS_KERNEL_ABI_V1_H
#define GIRAOS_KERNEL_ABI_V1_H

#include <stdint.h> /* auto-suficiente como o header antigo: a canonica nao inclui <stdint.h> em C++. */
#include "../../include/giraos_abi_v1.h"

#define GIRAOS_ABI_VERSION     1u
#define GIRAOS_USER_VA_MIN     0x0000000000010000ULL /* 64 KiB null-guard */
#define GIRAOS_PAGE_SIZE       4096ULL

/* Errnos estilo Linux usados pelo kernel/dispatch (valores negativos distintos de GIRA_ERR_*). */
#define GIRA_EPERM    (-1)
#define GIRA_EINVAL   (-22)
#define GIRA_EFAULT   (-14)
#define GIRA_ENOEXEC  (-8)
#define GIRA_ENOMEM   (-12)

#endif /* GIRAOS_KERNEL_ABI_V1_H */
