// GiraOS Elite v2.2 — Executor standalone dos testes de desempenho v2.2.
// Compilar: g++ -std=c++20 -O1 -g -Wall -Wextra -Werror
//              -fsanitize=address,undefined -I. tests/run_perf_v22_tests.cpp
//              -o /tmp/run_perf_v22_tests
// Uso: ./run_perf_v22_tests   (exit 0 = tudo aprovado)
// So host, nao e codigo do kernel. Segue o padrao dos outros
// run_*_tests.cpp da arvore (ex.: tests/run_goose_tests.cpp).
#include <cstdio>

namespace {
int g_fail = 0, g_pass = 0;
}  // namespace

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (cond) {                                                          \
            ++g_pass;                                                        \
        } else {                                                             \
            ++g_fail;                                                        \
            printf("  [FALHA] %s (linha %d)\n", msg, __LINE__);             \
            fflush(nullptr);                                                 \
        }                                                                    \
    } while (0)

#include "perf_v22_tests.hpp"

int main() {
    printf("== Testes de desempenho v2.2 (CRC32 HW + sobrecarga particionada) ==\n");
    perf_test_v22::test_perf_v22();
    printf("perf_v22: %d verificacoes aprovadas, %d falhas\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
