#pragma once
// Quais arquivos o job "log.read" do GiraLink pode ler (somente leitura, sem "..").
//  * /gira/logs/...             — registros do proprio GiraLink (PROTOCOL.md 3);
//  * GiraOS-Logs/<3 arquivos>   — caixa-preta 4.7.1 (kernel/flight_persist.hpp). So estes tres nomes exatos: o
//    conteudo ja sai com senhas e texto digitado removidos ([REDACTED]/[texto]), e o resto do disco continua fechado.
#include "../../include/types.hpp"

namespace giralink {

inline bool log_path_has_dotdot(const char* p) {
    for (; p[0] && p[1]; ++p) if (p[0] == '.' && p[1] == '.') return true;
    return false;
}
inline bool log_path_eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
inline bool log_path_prefix(const char* s, const char* pre) { while (*pre && *s == *pre) { ++s; ++pre; } return !*pre; }

inline bool log_read_path_allowed(const char* path) {
    if (!path || log_path_has_dotdot(path)) return false;
    if (log_path_prefix(path, "/gira/logs/")) return true;
    return log_path_eq(path, "GiraOS-Logs/voo-atual.log") || log_path_eq(path, "GiraOS-Logs/voo-anterior.log") ||
           log_path_eq(path, "GiraOS-Logs/erros-anomalias.log");
}

} // namespace giralink
