// Executor standalone das suites do modulo goose-instalador (so host,
// nao e codigo do kernel). Imita o framework do host_sim: define
// CHECK/printf antes de incluir os arquivos de testes. Compilar com:
//   g++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined
//       -I . -o /tmp/run_goose_tests_v21 run_goose_tests.cpp
//   ASAN_OPTIONS=detect_leaks=0 /tmp/run_goose_tests_v21
// (detect_leaks=0: o LeakSanitizer nao funciona sob ptrace neste sandbox;
// o codigo testado nao aloca no heap.)
// Os headers do modulo incluem "../include/types.hpp" e
// "../../kernel/crypto/sha2.hpp" (installer_v21.hpp). Os symlinks
// include/ e kernel/ deste diretorio apontam para ../../v1.13/include e
// ../../v1.13/kernel SO para a verificacao standalone resolver os
// #includes. NAO copiar os symlinks para a v2.1: la include/ e kernel/
// reais ja existem ao lado de ui/.
extern "C" {
int printf(const char*, ...);
int fflush(void*);
}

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

#include "tests/goose_tests.hpp"
#include "tests/goose_glue_tests.hpp"

int main() {
    test_goose();
    test_goose_glue();
    printf("   %d verificacoes aprovadas, %d falhas\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
