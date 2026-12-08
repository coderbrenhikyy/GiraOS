// Bateria rapida (sem o simulador inteiro): telefonia, contatos e clima.
// g++ -std=c++20 -O1 -g -fno-exceptions -fno-rtti -Wall -Wextra -Werror -fsanitize=address,undefined tests/_telq.cpp arch/host/hal_host.cpp -o /tmp/telq
#include "../kernel/kernel.hpp"
#include "../ui/desktop.hpp"
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { if (cond) { ++g_pass; } else { ++g_fail; printf("  [FALHA] %s (linha %d)\n", msg, __LINE__); fflush(nullptr); } } while (0)
#include "telephony_tests.hpp"
#include "contacts_tests.hpp"
#include "clima_tests.hpp"
#include "apps26_tests.hpp"
#include "imaging26_tests.hpp"
#include "installer26_tests.hpp"
#include "diag26_tests.hpp"
#include "power26_tests.hpp"
#include "carga26_tests.hpp"
#include "clima_sms_shell_tests.hpp"
static bool ler(const char* p, kbuf& out) {
    int fd = open(p, O_RDONLY); if (fd < 0) return false;
    out.clear(); char t[65536]; long n;
    while ((n = read(fd, t, sizeof(t))) > 0) out.append(t, static_cast<size_t>(n));
    close(fd); return true;
}
int main(int argc, char** argv) {
    void* ar = aligned_alloc(4096, 768ULL << 20); kheap().init(ar, 768ULL << 20);
    const char* so = argc > 1 ? argv[1] : "";
    if (!*so || kstd::streq(so, "telefonia")) teltest::test_telephony();
    if (!*so || kstd::streq(so, "contatos")) contest::test_contacts();
    if (!*so || kstd::streq(so, "clima")) climatest::test_clima(ler, "tests/fixtures");
    if (!*so || kstd::streq(so, "apps")) apps26test::test_apps26();
    if (!*so || kstd::streq(so, "imagem")) img26test::test_imaging26();
    if (!*so || kstd::streq(so, "instalador")) inst26test::test_installer26();
    if (!*so || kstd::streq(so, "diag")) diag26test::test_diag26();
    if (!*so || kstd::streq(so, "energia")) power26test::test_power26();
    if (!*so || kstd::streq(so, "carga")) { cargatest::test_carga(); cargatest::test_carga_shell(); }
    if (!*so || kstd::streq(so, "terminal26")) climasmstest::test_clima_sms_shell();
    printf("OK %d FALHAS %d\n", g_pass, g_fail); return g_fail != 0;
}
