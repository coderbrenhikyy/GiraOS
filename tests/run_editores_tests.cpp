// Executor standalone dos testes do modulo Editores (video + foto).
// Compilar e rodar com ./run_tests.sh (na raiz do modulo).
#include <cstdio>
#include "editores_tests.hpp"

int main() {
    edtest::test_editores();
    if (edtest::failures() == 0) {
        printf("EDITORES-OK\n");
        return 0;
    }
    printf("EDITORES-FALHOU (%d falhas)\n", edtest::failures());
    return 1;
}
