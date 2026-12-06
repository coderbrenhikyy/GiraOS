// Runner standalone da suíte de testes da frente Drivers v2.2.
// Compilar (a partir da pasta tests/):
//   g++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined run_drivers_v22_tests.cpp -o /tmp/run_drivers_v22_tests
// Rodar com ASAN_OPTIONS=detect_leaks=0 (o LeakSanitizer falha sob
// ptrace neste sandbox; ASan+UBSan continuam ativos).
#include <cstdio>
#include <cstring>

static int g_checks = 0;
static int g_failures = 0;
static const char* g_current = "";

#define CHECK(cond, msg) do { \
    ++g_checks; \
    if (!(cond)) { ++g_failures; printf("  FAIL [%s]: %s\n", g_current, msg); } \
} while (0)

#define SECTION(name) do { g_current = name; printf("[%s]\n", name); } while (0)

#include "drivers_v22_tests.hpp"

int main() {
    printf("GiraOS Drivers v2.2 — suite de testes\n");
    SECTION("hash");
    drv22_t::test_hash_accel();
    SECTION("btusb");
    drv22_t::test_btusb();
    SECTION("ssp");
    drv22_t::test_ssp();
    SECTION("a2dp");
    drv22_t::test_a2dp();
    SECTION("hfp");
    drv22_t::test_hfp();
    SECTION("wifi");
    drv22_t::test_wifi_ath9k();
    SECTION("virtio-gpu");
    drv22_t::test_virtio_gpu_real();
    SECTION("compositor");
    drv22_t::test_compositor_4k8k();
    SECTION("shell/central");
    drv22_t::test_shell_central();
    printf("TOTAL: %d verificacoes, %d falhas\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
