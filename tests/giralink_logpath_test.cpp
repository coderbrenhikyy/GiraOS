// Quais caminhos o log.read do GiraLink aceita (net/giralink/log_paths.hpp).
#include <cstdio>
#include "../net/giralink/log_paths.hpp"
static int p = 0, f = 0;
#define CHECK(c, m) do { if (c) ++p; else { ++f; std::printf("[FAIL] %s (linha %d)\n", m, __LINE__); } } while (0)
int main() {
    using giralink::log_read_path_allowed;
    CHECK(log_read_path_allowed("/gira/logs/gira-link-audit.log"), "log de auditoria do GiraLink");
    CHECK(log_read_path_allowed("GiraOS-Logs/voo-atual.log"), "voo-atual.log");
    CHECK(log_read_path_allowed("GiraOS-Logs/voo-anterior.log"), "voo-anterior.log");
    CHECK(log_read_path_allowed("GiraOS-Logs/erros-anomalias.log"), "erros-anomalias.log");
    CHECK(!log_read_path_allowed("GiraOS-Logs/outro.log"), "outro arquivo da pasta e recusado");
    CHECK(!log_read_path_allowed("GiraOS-Logs/voo-atual.log.bak"), "nome com sufixo e recusado");
    CHECK(!log_read_path_allowed("GiraOS-Logs/../gira/identity.key"), "'..' e recusado");
    CHECK(!log_read_path_allowed("/gira/logs/../identity.key"), "'..' sob /gira/logs e recusado");
    CHECK(!log_read_path_allowed("/gira/identity.key"), "fora de /gira/logs e recusado");
    CHECK(!log_read_path_allowed("/etc/passwd") && !log_read_path_allowed("") && !log_read_path_allowed(nullptr), "lixo e recusado");
    std::printf("[giralink_logpath] PASS=%d FAIL=%d\n", p, f);
    return f ? 1 : 0;
}
