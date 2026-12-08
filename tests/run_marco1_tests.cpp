#include <cstdio>
#include "marco1_tests.hpp"

int main() {
    auto st = marco1_tests::run_all();
    std::printf("[Marco 1] %d verificacoes aprovadas, %d falhas\n", st.pass, st.fail);
    return st.fail == 0 ? 0 : 1;
}
