// GiraOS Elite v2.1 — Ligação do painel de desempenho ao Shell
// (módulo desempenho-estresse, novo — [INTEGRACAO-M3 2026-12-06]).
//
// Este arquivo NÃO edita ui/shell.hpp: ele expõe as funções que o
// comando `perf` do Shell chama (ver ui/shell.hpp.patch). A saída vai
// por LineSink (uma linha por chamada), para que o Shell real use
// con_->line() e os testes usem um buffer em memória — o mesmo desenho
// do ui/shell_drivers.hpp da integração M1.
//
// O que o painel precisa do Shell, e de onde vem:
//   - perfil: derivado de CPU/RAM ao vivo (hal::cpu_count() e
//     BootInfo::total_ram_bytes, ambos já usados pelo Shell em cmd_cpus
//     e cmd_mem). GPU e resolução NÃO são detectadas aqui: o painel
//     mostra as do perfil nominal, e o cmd_perf avisa isso em texto.
//   - quadro_ms: SystemStats::frame_us / 1000 (custo médio de
//     render+present, já medido pelo laço principal). Sem stats, "n/d".
//   - app_ms: NÃO há medição ao vivo de abertura de app no Shell — o
//     painel mostra "n/d" e o cmd_perf remete a tests/run_perf.cpp.
//     Nenhum número é inventado: o que não é medido aparece como "n/d".
//   - gargalo: sem classificador ligado a medidas ao vivo no Shell —
//     o cmd_perf passa Gargalo::Nenhum. A classificação existe em
//     kernel/perf_profiler.hpp (classificar_gargalo) e fica como
//     pendência ligar as medidas reais (ver DECISOES.md).
//
// Freestanding: só os headers perf deste módulo.
#pragma once

#include "../kernel/perf_profiler.hpp"
#include "perf_panel.hpp"

namespace shellperf {

// Uma linha de saída do Shell. `tone`: 0 normal, 1 ok, 2 aviso, 3 erro.
struct LineSink {
    void* ctx = nullptr;
    void (*line)(void* ctx, const char* text, int tone) = nullptr;
    void out(const char* text, int tone = 0) const {
        if (line) line(ctx, text, tone);
    }
};

// Perfil por hardware ao vivo (CPU + RAM). Sem detecção de GPU aqui:
// um MAXIMO sem VirtIO-GPU continua "MAXIMO" no painel, e o cmd_perf
// avisa que GPU/resolução são do perfil nominal.
inline perf::Perfil perfil_detectado(uint32_t cpus, uint64_t ram_bytes) {
    if (cpus >= 4 && ram_bytes >= ((uint64_t)8 << 30)) return perf::Perfil::Maximo;
    if (cpus >= 2 && ram_bytes >= ((uint64_t)2 << 30)) return perf::Perfil::Medio;
    return perf::Perfil::Minimo;
}

// Nome de perfil aceito por `perf [perfil]`. Só minúsculas, sem acento.
inline bool perfil_por_nome(const char* nome, perf::Perfil& out) {
    if (!nome) return false;
    auto eq = [](const char* a, const char* b) {
        while (*a && *b) {
            if (*a != *b) return false;
            ++a;
            ++b;
        }
        return *a == *b;
    };
    if (eq(nome, "minimo")) { out = perf::Perfil::Minimo; return true; }
    if (eq(nome, "medio")) { out = perf::Perfil::Medio; return true; }
    if (eq(nome, "maximo")) { out = perf::Perfil::Maximo; return true; }
    if (eq(nome, "host")) { out = perf::Perfil::Host; return true; }
    return false;
}

// [INTEGRACAO v2.2] Medidas ao vivo que o Shell consegue ler de verdade:
//   - quadro_ms: SystemStats::frame_us / 1000 (custo medio render+present)
//   - cpu_pct: SystemStats::cpu_pct_x10 / 10 (ocupacao medida na janela de 1 s)
//   - mem_util_pct: -1 = sem medicao ao vivo (nao ha uso de memoria no
//     SystemStats; nao inventar: a regra de memoria nao e aplicada)
//   - fila_travada: false = sem sinal de travamento observavel no Shell
// GPU/IO por quadro NAO existem no SystemStats: as regras de GPU, disco e
// cache de classificar_gargalo() nao sao avaliadas aqui. O classificador
// ao vivo aplica SOMENTE as regras cujas entradas foram medidas, com os
// mesmos limiares de kernel/perf_profiler.hpp:
//   fila travada -> FilaEntrada; memoria >= 95% -> Memoria;
//   cpu_pct > 70% e quadro > 11 ms -> Cpu (o limiar original e
//   cpu_ms > 70% do quadro e > 11 ms; com cpu_ms ~= quadro*cpu_pct/100,
//   "cpu_ms > 70% do quadro" equivale a cpu_pct > 70).
// Sem entrada medida suficiente, devolve Nenhum — nunca um palpite.
struct Medidas {
    double quadro_ms = -1;
    double cpu_pct = -1;
    double mem_util_pct = -1;
    bool fila_travada = false;
};

inline perf::Gargalo classificar_ao_vivo(const Medidas& m) {
    if (m.fila_travada) return perf::Gargalo::FilaEntrada;
    if (m.mem_util_pct >= 95.0) return perf::Gargalo::Memoria;
    if (m.cpu_pct > 70.0 && m.quadro_ms > 11.0) return perf::Gargalo::Cpu;
    return perf::Gargalo::Nenhum;
}

// Imprime o painel linha a linha no sink (format_painel devolve o texto
// inteiro com '\n'; o Console do Shell só aceita uma linha por chamada).
// quadro_ms/app_ms < 0 mostram "n/d" (ver ui/perf_panel.hpp).
inline void imprimir_painel(const LineSink& sink, perf::Perfil p,
                            double quadro_ms, double app_ms,
                            perf::Gargalo g) {
    char buf[512];
    size_t n = perf::format_painel(buf, sizeof buf, p, quadro_ms, app_ms, g);
    size_t ini = 0;
    for (size_t i = 0; i <= n; ++i) {
        if (i == n || buf[i] == '\n') {
            char linha[160];
            size_t len = i - ini;
            if (len >= sizeof linha) len = sizeof linha - 1;
            for (size_t k = 0; k < len; ++k) linha[k] = buf[ini + k];
            linha[len] = '\0';
            if (len > 0) sink.out(linha);
            ini = i + 1;
        }
    }
}

// [INTEGRACAO v2.2] Painel com deteccao ao vivo (resolucao do framebuffer
// e nome da GPU detectada no boot). Mesma quebra por linhas do anterior.
inline void imprimir_painel(const LineSink& sink, perf::Perfil p,
                            double quadro_ms, double app_ms,
                            perf::Gargalo g, uint32_t res_w, uint32_t res_h,
                            const char* gpu_nome) {
    char buf[640];
    size_t n = perf::format_painel(buf, sizeof buf, p, quadro_ms, app_ms, g,
                                   res_w, res_h, gpu_nome);
    size_t ini = 0;
    for (size_t i = 0; i <= n; ++i) {
        if (i == n || buf[i] == '\n') {
            char linha[160];
            size_t len = i - ini;
            if (len >= sizeof linha) len = sizeof linha - 1;
            for (size_t k = 0; k < len; ++k) linha[k] = buf[ini + k];
            linha[len] = '\0';
            if (len > 0) sink.out(linha);
            ini = i + 1;
        }
    }
}

}  // namespace shellperf
