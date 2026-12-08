#include <cstdio>
#include "marco3_v30_tests.hpp"

int main() {
    auto st = marco3_tests::run_all();
    std::printf("[Marco 3 v3.0] %d verificacoes aprovadas, %d falhas\n", st.pass, st.fail);
    return st.fail == 0 ? 0 : 1;
}
