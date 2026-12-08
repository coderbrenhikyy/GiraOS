#include <cstdio>
#include "marco2_multinode_tests.hpp"

int main() {
    auto st = marco2_tests::run_all();
    std::printf("[Marco 2 Multi-No] %d verificacoes aprovadas, %d falhas\n", st.pass, st.fail);
    return st.fail == 0 ? 0 : 1;
}
