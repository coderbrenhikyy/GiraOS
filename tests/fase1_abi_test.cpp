// GiraOS Elite - Fase 2 (ARCH-01): Teste de regressao da unificacao da ABI v1.
// Os dois headers (include/ canonico e kernel/abi/ shim) divergiam e colidiam
// no mesmo include-guard GIRAOS_ABI_V1_H: EXIT=1/WRITE=2 no publico, EXIT=0/
// WRITE=1 no interno. Apos a unificacao, ambos os headers incluidos juntos,
// em qualquer ordem, devem expor a numeracao publica canonica.
// Compilacao (ordem normal):
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti
//       -fsanitize=address,undefined -fno-sanitize-recover=undefined
//       -I. tests/fase1_abi_test.cpp -o /tmp/fase1_abi_test && /tmp/fase1_abi_test
// Ordem reversa (segundo TU): mesmo comando com -DABI_TEST_REVERSE_ORDER
// e saida /tmp/fase1_abi_test_rev.

#include <cstdint>
#include <cstdio>

#ifdef ABI_TEST_REVERSE_ORDER
#include "kernel/abi/giraos_abi_v1.h"
#include "include/giraos_abi_v1.h"
#else
#include "include/giraos_abi_v1.h"
#include "kernel/abi/giraos_abi_v1.h"
#endif

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

} // namespace

// Verificacao em tempo de compilacao: um TU que inclui AMBOS os headers nao
// pode mais ver a numeracao interna antiga (EXIT=0, WRITE=1).
static_assert(GIRA_SYS_EXIT == 1, "ABI v1 canonica: GIRA_SYS_EXIT == 1");
static_assert(GIRA_SYS_WRITE == 2, "ABI v1 canonica: GIRA_SYS_WRITE == 2");
static_assert(GIRA_SYS_READ == 3, "ABI v1 canonica: GIRA_SYS_READ == 3");
static_assert(GIRA_SYS_OPEN == 4, "ABI v1 canonica: GIRA_SYS_OPEN == 4");
static_assert(GIRA_SYS_CLOSE == 5, "ABI v1 canonica: GIRA_SYS_CLOSE == 5");
static_assert(GIRA_SYS_TIME_MS == 6, "ABI v1 canonica: GIRA_SYS_TIME_MS == 6");
static_assert(GIRA_SYS_MAP == 7, "ABI v1 canonica: GIRA_SYS_MAP == 7");
static_assert(GIRA_SYS_IPC_SEND == 8, "ABI v1 canonica: GIRA_SYS_IPC_SEND == 8");
static_assert(GIRA_SYS_IPC_RECV == 9, "ABI v1 canonica: GIRA_SYS_IPC_RECV == 9");
// Syscalls antes so no header interno, renumeradas sem colidir com a publica.
static_assert(GIRA_SYS_YIELD == 10, "ABI v1 canonica: GIRA_SYS_YIELD == 10");
static_assert(GIRA_SYS_PLEDGE == 11, "ABI v1 canonica: GIRA_SYS_PLEDGE == 11");
static_assert(GIRA_SYS_CLOCK_MS == GIRA_SYS_TIME_MS,
              "ABI v1 canonica: CLOCK_MS e alias de TIME_MS (um so relogio)");
static_assert(GIRA_SYS_WRITE != GIRA_SYS_YIELD,
              "ABI v1: WRITE e YIELD nao podem mais ter o mesmo numero (colisao 2)");

int main() {
#ifdef ABI_TEST_REVERSE_ORDER
    std::printf("[GiraOS Fase 2 ABI v1 Suite - ordem reversa] shim primeiro, canonico depois\n");
#else
    std::printf("[GiraOS Fase 2 ABI v1 Suite] canonico primeiro, shim depois\n");
#endif

    check(GIRA_SYS_EXIT == 1, "GIRA_SYS_EXIT == 1 (numeracao publica canonica)");
    check(GIRA_SYS_WRITE == 2, "GIRA_SYS_WRITE == 2 (numeracao publica canonica)");
    check(GIRA_SYS_READ == 3 && GIRA_SYS_OPEN == 4 && GIRA_SYS_CLOSE == 5,
          "READ==3 OPEN==4 CLOSE==5");
    check(GIRA_SYS_TIME_MS == 6 && GIRA_SYS_MAP == 7 &&
              GIRA_SYS_IPC_SEND == 8 && GIRA_SYS_IPC_RECV == 9,
          "TIME_MS==6 MAP==7 IPC_SEND==8 IPC_RECV==9");
    check(GIRA_SYS_YIELD == 10 && GIRA_SYS_PLEDGE == 11,
          "YIELD==10 PLEDGE==11 (sem colidir com WRITE==2 / OPEN==4)");
    check(GIRA_SYS_CLOCK_MS == 6 && GIRA_SYS_CLOCK_MS == GIRA_SYS_TIME_MS,
          "CLOCK_MS == TIME_MS == 6 (alias de relogio unico)");
    check(GIRA_SYS_MAX == 11, "GIRA_SYS_MAX == 11");
    check(GIRA_OK == 0, "GIRA_OK == 0 (canonica, nao redefinido pelo shim)");
    check(GIRA_ERR_PERM == -1 && GIRA_ERR_INVAL == -2 && GIRA_ERR_FAULT == -3 &&
              GIRA_ERR_NOSYS == -4 && GIRA_ERR_NOMEM == -5,
          "GIRA_ERR_* publicos preservados");
    // Simbolos exclusivos do kernel sobrevivem no shim.
    check(GIRAOS_ABI_VERSION == 1u, "GIRAOS_ABI_VERSION == 1 (shim)");
    check(GIRAOS_USER_VA_MIN == 0x0000000000010000ULL,
          "GIRAOS_USER_VA_MIN == 64 KiB null-guard (shim)");
    check(GIRAOS_USER_VA_MAX == 0x00007FFFFFFFFFFFULL,
          "GIRAOS_USER_VA_MAX canonico preservado");
    check(GIRAOS_PAGE_SIZE == 4096ULL, "GIRAOS_PAGE_SIZE == 4096 (shim)");
    check(GIRA_EPERM == -1 && GIRA_EINVAL == -22 && GIRA_EFAULT == -14 &&
              GIRA_ENOEXEC == -8 && GIRA_ENOMEM == -12,
          "GIRA_E* estilo Linux preservados no shim");

    std::printf("[GiraOS Fase 2 ABI v1 Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
