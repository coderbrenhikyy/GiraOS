#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — escalonador consciente de cache (kernel/cache_sched.hpp).
//
// NOVO na v2.1 (módulo cache-cpu). Política de afinidade DOCUMENTADA e
// implementada como funções puras — o escalonador (kernel/kthread.hpp) e
// o par::rows (kernel/parallel.hpp) passam a consultá-las; nada aqui
// migra threads sozinho, porque a migração pertence ao escalonador.
//
// [cache-l1l2l3] LIGADO: kthread::pick_locked() usa affinity_score()/
// same_l3_group() como DESEMPATE LIMITADO entre os dois primeiros do
// round-robin (nunca como passada absoluta, que mataria a justica do
// round-robin) e par::for_range() usa grain_for_parallel() (Passo 3).
// As funções abaixo continuam puras e testáveis no host.
//
// Política (a mesma documentada em arch/cache_topo.hpp):
//   1. L1d/L1i e, em geral, L2 são privados do núcleo (só as threads SMT
//      do mesmo núcleo os compartilham): prefira manter uma thread e os
//      dados que ela toca no mesmo núcleo; migrar para outro núcleo
//      perde L1/L2. Dois núcleos distintos nunca compartilham L1.
//   2. L3 é o domínio de compartilhamento entre núcleos: threads que
//      trocam dados ficam dentro do mesmo grupo L3 quando houver escolha
//      (grupo = ShareId a partir do APIC ID e de shared_logical).
//   3. Sem APIC ID ou sem L3 detectada, não há agrupamento: a escolha
//      degrada para "qualquer CPU livre", nunca para um grupo inventado.
//
// Contadores por CPU sem false sharing: use cache::CacheAligned<T> (uma
// instância por linha de 128 B) para Pool::rows_by em parallel.hpp e para
// as estatísticas por CPU em kthread.hpp — ver INTEGRACAO.md. [S-09]
// CacheAligned isola linhas de ate 128 B; linhas de 256 B (ex.: A64FX)
// precisam de alinhamento em tempo de execucao (cache_aligned_ptr).
//
// Freestanding: só "../arch/cache.hpp" e "../include/types.hpp".
#include "../arch/cache.hpp"

namespace cache_sched {

// Tamanho de fatia (grain) para par::rows / for_range, em linhas.
//   base = teto(n / workers) — cada worker pega ao menos uma fatia.
//   Arredonda para múltiplo de linhas-por-linha-de-cache, para que a
//   fatia de uma CPU não termine no meio da linha da próxima.
//   Quando a L2 foi detectada e o elemento é grande, limita a fatia a
//   L2/2 bytes, para o trabalho de um worker caber (em grande parte)
//   na L2 dele. O mínimo é 1 linha; nunca devolve 0.
inline int32_t grain_for_parallel(int32_t n, uint32_t workers, size_t elem_bytes) {
    if (n <= 0) return 1;
    if (workers <= 1) return n;
    int32_t grain = (n + static_cast<int32_t>(workers) - 1) / static_cast<int32_t>(workers);
    if (grain < 1) grain = 1;
    const uint32_t line = cache::cache_line_size();
    if (elem_bytes > 0 && elem_bytes < line) {
        const uint32_t rows_per_line = line / static_cast<uint32_t>(elem_bytes);
        if (rows_per_line > 1) {
            const uint32_t g = static_cast<uint32_t>(grain);
            grain = static_cast<int32_t>(cache::align_up(g, rows_per_line));
        }
    }
    const uint32_t l2 = cache::l2_size();
    if (l2 > 0 && elem_bytes > 0) {
        const uint32_t max_rows = (l2 / 2) / static_cast<uint32_t>(elem_bytes);
        if (max_rows >= 1 && static_cast<uint32_t>(grain) > max_rows)
            grain = static_cast<int32_t>(max_rows);
    }
    if (grain < 1) grain = 1;
    if (grain > n) grain = n;
    return grain;
}

// Pontuação de afinidade de um candidato (APIC ID) em relação ao núcleo
// atual: mesmo núcleo (SMT) = 100, mesmo grupo L3 = 50, outro grupo = 0.
// `l3_shared` é shared_logical(3) da topologia (0 = desconhecido: só o
// mesmo núcleo pontua).
inline int affinity_score(uint32_t current_apic, uint32_t candidate_apic, uint32_t l3_shared) {
    if (candidate_apic == current_apic) return 100;
    if (l3_shared > 1 && cache::same_l3_group(current_apic, candidate_apic, l3_shared)) return 50;
    return 0;
}

// Melhor candidato entre `apics[0..count)` para receber trabalho que
// troca dados com o núcleo atual. Devolve o ÍNDICE do melhor (o primeiro
// em caso de empate) ou -1 quando não há candidatos. Função pura: o
// escalonador decide o que fazer com o índice (migrar, acordar, enfileirar).
inline int prefer_cpu(uint32_t current_apic, const uint32_t* apics, uint32_t count,
                      uint32_t l3_shared) {
    if (!apics || count == 0) return -1;
    int best = 0;
    int best_score = affinity_score(current_apic, apics[0], l3_shared);
    for (uint32_t i = 1; i < count; ++i) {
        const int s = affinity_score(current_apic, apics[i], l3_shared);
        if (s > best_score) {
            best_score = s;
            best = static_cast<int>(i);
        }
    }
    return best;
}

// Contador por CPU sem false sharing: um valor por linha de cache.
// Uso: PerCpuCounter c; c.add(cpu, 1); c.total() soma todas as CPUs.
// O array tem 16 entradas (kt::MAX_CPUS na v2.0); fora disso, add() ignora.
struct PerCpuCounter {
    cache::CacheAligned<uint64_t> slots[16]{};
    void add(size_t cpu, uint64_t v) {
        if (cpu < 16) slots[cpu].value += v;
    }
    uint64_t get(size_t cpu) const { return cpu < 16 ? slots[cpu].value : 0; }
    uint64_t total() const {
        uint64_t t = 0;
        for (int i = 0; i < 16; ++i) t += slots[i].value;
        return t;
    }
    void reset() {
        for (int i = 0; i < 16; ++i) slots[i].value = 0;
    }
};

}  // namespace cache_sched
