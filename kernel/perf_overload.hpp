// GiraOS Elite v2.1 — Teste máximo: sobrecarga simultânea (módulo
// desempenho-estresse, novo).
//
// O que faltava: nenhum módulo testava tudo ao mesmo tempo. Cada suíte
// roda um subsistema por vez, com a máquina livre — o que esconde
// exatamente os defeitos que o usuário sente: app abrindo enquanto o
// vídeo exporta, rede + disco + compositor disputando a mesma CPU.
//
// Este header define a carga e o critério de sobrevivência. A execução
// (threads, relógio, RSS) vive no harness host (run_perf.cpp), porque
// o kernel não tem std::thread — o desenho é o mesmo do
// `par::rows`/kthread: N trabalhadores, parada cooperativa, sem
// alocação dentro do laço quente.
//
// Regras de segurança do teste (para o teste não virar o defeito):
//  - arena limitada por perfil (MINIMO 128 MiB, MEDIO 512 MiB,
//    MAXIMO 1 GiB); ultrapassar o teto aborta a carga, não o host;
//  - duração limitada (padrão 5 s por fase, 30 s no máximo);
//  - 1 CPU no MINIMO (taskset), para o teste medir contenção real;
//  - nenhuma escrita fora do diretório de evidências do módulo.
#pragma once
#include "../include/types.hpp"  // [INTEGRACAO-M3/fusao] ver perf_profiler.hpp

#include "perf_bench.hpp"
#include "perf_profiler.hpp"

namespace perf {

struct Carga {
    uint32_t threads_cpu = 1;    // trabalhadores de CPU (hash + ACES)
    uint32_t threads_io = 0;     // trabalhadores de disco (export/import)
    uint32_t threads_rede = 0;   // trabalhadores de rede (simulada: buffer)
    uint64_t arena_mib = 128;    // teto de memória da carga
    uint32_t duracao_ms = 5000;  // duração da fase
    uint32_t apps_abertos = 1;   // apps simulados abertos ao mesmo tempo
    uint32_t largura = 640;      // quadro do compositor durante a carga
    uint32_t altura = 480;
};

inline Carga carga_por_perfil(Perfil p) {
    switch (p) {
        case Perfil::Minimo:
            return Carga{1, 1, 0, 128, 5000, 3, 640, 480};
        case Perfil::Medio:
            return Carga{2, 1, 1, 512, 5000, 6, 1366, 768};
        case Perfil::Maximo:
            return Carga{4, 2, 1, 1024, 5000, 12, 1920, 1080};
        default:
            return Carga{4, 2, 1, 1024, 5000, 12, 1920, 1080};
    }
}

// Carga de CPU pura: gira hash + ACES sobre um bloco, sem alocação,
// até `parar` ficar verdadeiro. Devolve operações concluídas.
inline uint64_t cpu_spin(const uint8_t* bloco, size_t n, float* px,
                         size_t npix, volatile bool* parar) {
    uint64_t ops = 0;
    uint64_t h = 1469598103934665603ull;
    while (!*parar) {
        h = fnv1a(bloco, n, h);
        for (size_t i = 0; i < npix; ++i) px[i] = aces_fit(px[i]);
        ++ops;
    }
    return ops;
}

struct ResultadoSobrecarga {
    double latencia_base_ms = 0;       // abertura de app sem carga
    double latencia_sob_carga_ms = 0;  // abertura de app com carga
    double degradacao_x = 0;           // sob_carga / base
    uint64_t pico_rss_kib = 0;         // pico de RSS do processo
    uint64_t rss_base_kib = 0;         // RSS antes da carga (o harness
                                       // já segura vetores grandes; o
                                       // teto vale para o DELTA, não
                                       // para o RSS absoluto)
    uint64_t ops_cpu = 0;              // operações de CPU concluídas
    uint64_t bytes_io = 0;             // bytes lidos+escritos
    uint32_t timeouts = 0;             // fases que estouraram o teto
    bool sobreviveu = false;           // sem crash, sem OOM, sem deadlock
    Gargalo gargalo = Gargalo::Nenhum;
};

// Critério de aprovação do teste máximo (por perfil):
//  - sobreviveu == true (sem crash/OOM/deadlock);
//  - degradação da abertura de app <= 5x no MINIMO, <= 3x nos demais;
//  - pico de RSS <= arena do perfil + 64 MiB de folga do harness.
inline bool aprova_sobrecarga(const ResultadoSobrecarga& r, Perfil p) {
    double teto = (p == Perfil::Minimo) ? 5.0 : 3.0;
    if (!r.sobreviveu) return false;
    if (r.degradacao_x > teto) return false;
    uint64_t delta = r.pico_rss_kib > r.rss_base_kib
                       ? r.pico_rss_kib - r.rss_base_kib
                       : 0;
    uint64_t teto_rss = (carga_por_perfil(p).arena_mib + 64) * 1024;
    if (delta > teto_rss) return false;
    return true;
}

// Abertura de app simulada: aloca o working set do app, toca todas
// as páginas (para medir falta de página real, não só reserva) e
// parseia um catálogo (soma de bytes). Devolve ms. O harness mede.
inline double abrir_app_simulado(uint8_t* ws, size_t n, const uint8_t* cat,
                                 size_t cat_n, RelogioNs agora) {
    uint64_t t0 = agora();
    uint64_t soma = 0;
    // 4 passadas sobre o working set: 1 passada (~0,5 ms) é ruído
    // puro e não mostra contenção; 4 passadas deixam a abertura na
    // casa dos 2-5 ms, onde a sobrecarga aparece. Continua sendo um
    // proxy (toque de working set), não um lançamento real de app.
    for (int passada = 0; passada < 4; ++passada)
        for (size_t i = 0; i < n; i += 4096) ws[i] = (uint8_t)(i >> 12);
    for (size_t i = 0; i < cat_n; ++i) soma += cat[i];
    // Evita que o compilador elimine o laço: usa a soma no buffer.
    ws[0] ^= (uint8_t)(soma & 0xFF);
    uint64_t t1 = agora();
    return (double)(t1 - t0) / 1e6;
}

}  // namespace perf
