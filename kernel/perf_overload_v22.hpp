// GiraOS Elite v2.2 — Teste maximo particionado (frente desempenho/validacao).
//
// NOVO na v2.2. Corrige o gargalo G-07 da v2.1: o `cpu_spin()` de
// `kernel/perf_overload.hpp` fazia N trabalhadores girarem hash + ACES
// sobre O MESMO bloco e O MESMO vetor de pixels. Resultado medido na
// v2.1: 4 threads fizeram so 1,55x o trabalho de 1 (1584 -> 2458 ops
// em 5 s) — as threads disputavam as mesmas linhas de cache. E um
// artefato do harness, mas prova por que o `par::rows` do GiraOS
// particiona por linhas: sem particao, o paralelismo evapora.
//
// Aqui cada trabalhador recebe uma FATIA PRIVADA e disjunta do bloco e
// das linhas de pixels (fatia = [id * n/N, (id+1) * n/N), alinhada a
// 64 bytes, o tamanho de linha da L1d). O teste maximo v2.2 roda os
// DOIS modos — compartilhado (legado, para comparacao) e particionado
// (novo) — e reporta os dois numeros; o veredito usa o particionado,
// que e o que um SO real faz.
//
// Freestanding: so "../include/types.hpp" e "perf_bench.hpp" /
// "perf_profiler.hpp" (ja freestanding). Sem std::thread aqui: as
// threads vivem no harness host (tests/run_perf_v22.cpp), como na v2.1.
#pragma once
#include "../include/types.hpp"

#include "perf_bench.hpp"
#include "perf_profiler.hpp"

namespace perf {

// Limites de fatia: multiplo de 64 B (linha de cache), nunca 0.
inline size_t fatia_inicio(size_t n, uint32_t id, uint32_t total) {
    if (total == 0) return 0;
    size_t base = (n / total) & ~(size_t)63;
    if (base == 0) base = n / total;  // bloco pequeno: sem alinhamento
    return base * id < n ? base * id : n;
}
inline size_t fatia_fim(size_t n, uint32_t id, uint32_t total) {
    if (total == 0) return n;
    size_t fim = fatia_inicio(n, id + 1, total);
    if (id + 1 >= total) fim = n;
    return fim > n ? n : fim;
}

// Carga de CPU particionada: gira hash + ACES so sobre a fatia deste
// trabalhador. `ops` = operacoes concluidas (uma = uma passada na
// fatia inteira). Sem alocacao dentro do laco quente. O hash final sai
// por `hash_final` (o harness soma num sink volatil): sem isso o
// compilador poderia eliminar o laco — e somar o hash em `ops`
// corromperia a contagem, por isso ele tem saida propria.
inline uint64_t cpu_spin_particionado(uint32_t id, uint32_t total,
                                      const uint8_t* bloco, size_t n,
                                      float* px, size_t npix,
                                      volatile bool* parar,
                                      uint64_t* hash_final) {
    const size_t b0 = fatia_inicio(n, id, total);
    const size_t b1 = fatia_fim(n, id, total);
    const size_t p0 = fatia_inicio(npix, id, total);
    const size_t p1 = fatia_fim(npix, id, total);
    uint64_t ops = 0;
    uint64_t h = 1469598103934665603ull ^ (0x9E3779B97F4A7C15ull * (id + 1));
    while (!*parar) {
        if (b1 > b0) h = fnv1a(bloco + b0, b1 - b0, h);
        for (size_t i = p0; i < p1; ++i) px[i] = aces_fit(px[i]);
        ++ops;
    }
    if (hash_final) *hash_final = h;
    return ops;
}

// Eficiencia de escala: ops(N) / (N * ops(1)). 1,0 = escala perfeita;
// a v2.1 media ~0,39 com 4 threads no modo compartilhado.
inline double eficiencia_escala(uint64_t ops_n, uint32_t n, uint64_t ops_1) {
    if (n <= 1 || ops_1 == 0) return 1.0;
    return (double)ops_n / ((double)n * (double)ops_1);
}

}  // namespace perf
