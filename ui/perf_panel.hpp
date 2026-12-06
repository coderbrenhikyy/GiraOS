// GiraOS Elite v2.1 — Painel de desempenho para o Shell (módulo
// desempenho-estresse, novo). Comando `perf` (ver ui/shell_perf.hpp e
// ui/shell.hpp.patch — [INTEGRACAO-M3 2026-12-06]).
// Escreve uma tabela em pt-BR num buffer fixo (sem alocação), para o
// Shell imprimir. Valor < 0 em quadro_ms/app_ms = sem medição ao vivo
// e imprime "n/d" (adaptação [INTEGRACAO-M3]).
#pragma once
#include "../include/types.hpp"  // [INTEGRACAO-M3/fusao] ver kernel/perf_profiler.hpp

#include "../kernel/perf_profiler.hpp"

namespace perf {

// Escreve "PERFIL  CPUs  RAM  GPU  RESOLUCAO  APPS" + orçamento.
// Devolve bytes escritos (sem o '\0').
inline size_t format_painel(char* out, size_t cap, Perfil p,
                            double quadro_ms, double app_ms, Gargalo g) {
    const PerfilHW& hw = perfil_hw(p);
    const Orcamento& o = orcamento(p);
    // snprintf não existe no freestanding do kernel; aqui usamos
    // escrita manual com inteiros para não depender de <cstdio>.
    // O harness host usa a versão com printf; esta é a versão do kernel.
    size_t n = 0;
    auto put = [&](const char* s) {
        while (*s && n + 1 < cap) out[n++] = *s++;
    };
    auto put_u = [&](uint32_t v) {
        char b[12];
        int i = 0;
        if (v == 0) b[i++] = '0';
        while (v > 0) {
            b[i++] = (char)('0' + (v % 10));
            v /= 10;
        }
        while (i > 0) {
            if (n + 1 < cap) out[n++] = b[--i];
            else --i;
        }
    };
    // [INTEGRACAO-M3] valor < 0 = sem medicao ao vivo: imprime "n/d"
    // em vez de 0 ms (que pareceria uma medicao instantanea).
    auto put_ms = [&](double v) {
        if (v < 0) put("n/d");
        else put_u((uint32_t)v);
    };
    put("Perfil: ");
    put(hw.nome);
    put(" (");
    put(hw.descricao);
    put(")\nCPUs: ");
    put_u(hw.cpus);
    put("  RAM: ");
    put_u(hw.ram_mib);
    put(" MiB  GPU: ");
    put(hw.gpu ? "VirtIO-GPU" : "nenhuma (GOP)");
    put("\nQuadro: ");
    put_ms(quadro_ms);
    put(" ms (orcamento ");
    put_u((uint32_t)o.quadro_ms);
    put(" ms)  App: ");
    put_ms(app_ms);
    put(" ms (orcamento ");
    put_u((uint32_t)o.app_abertura_ms);
    put(" ms)\nGargalo: ");
    put(gargalo_nome(g));
    put("\n");
    if (n < cap) out[n] = '\0';
    return n;
}

// [INTEGRACAO v2.2] Sobrecarga com deteccao ao vivo: resolucao real do
// framebuffer (BootInfo::fb) e GPU real (gpu::info(), preenchida pelo
// boot em hal::init). res_w/res_h == 0 = sem framebuffer conhecido
// (imprime "n/d"); gpu_nome == nullptr = cai para o valor nominal do
// perfil. A versao sem estes parametros continua existindo e delega
// para esta, para nao quebrar os testes antigos.
inline size_t format_painel(char* out, size_t cap, Perfil p,
                            double quadro_ms, double app_ms, Gargalo g,
                            uint32_t res_w, uint32_t res_h, const char* gpu_nome) {
    char base[512];
    size_t n = format_painel(base, sizeof base, p, quadro_ms, app_ms, g);
    // Copia ate o fim e insere a linha de deteccao antes do '\0'.
    size_t m = 0;
    auto put = [&](const char* s) {
        while (*s && m + 1 < cap) out[m++] = *s++;
    };
    auto put_u = [&](uint32_t v) {
        char b[12];
        int i = 0;
        if (v == 0) b[i++] = '0';
        while (v > 0) { b[i++] = (char)('0' + (v % 10)); v /= 10; }
        while (i > 0) { if (m + 1 < cap) out[m++] = b[--i]; else --i; }
    };
    for (size_t i = 0; i < n && m + 1 < cap; ++i) out[m++] = base[i];
    put("Resolucao: ");
    if (res_w > 0 && res_h > 0) { put_u(res_w); put("x"); put_u(res_h); }
    else put("n/d");
    put("  GPU: ");
    put(gpu_nome && gpu_nome[0] ? gpu_nome : "n/d (sem deteccao)");
    put("\n");
    if (m < cap) out[m] = '\0';
    return m;
}

}  // namespace perf
