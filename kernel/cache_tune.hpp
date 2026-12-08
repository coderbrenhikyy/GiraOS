#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — ligação da topologia de cache ao soc::tune()
// (kernel/cache_tune.hpp).
//
// É ESTE arquivo que cumpre o pedido do inventário ("arch/cache_topo.hpp
// alimentando soc::tune()"). A ordem de chamada no boot é:
//   1. soc::configure(core, erms, fsrm, zva) — como hoje, pela classe do
//      núcleo (LITTLE/MID/BIG) e pelos recursos detectados;
//   2. cache::detect() — topologia L1/L2/L3 (CPUID ou ARM64);
//   3. cache_tune::apply_to_tune() — sobrescreve SÓ prefetch e rep_min
//      com valores derivados da cache detectada (o resto do Tune —
//      erms/fsrm/zva/core — continua sendo o de soc::configure()).
//
// Regras de derivação (documentadas e testadas):
//   prefetch = 4 linhas de cache, limitado a [128, 512] bytes.
//     Linha 64 B -> 256 B (o padrão MID de hoje, preservado).
//     Linha 32 B -> 128 B (o padrão LITTLE de hoje, preservado).
//     Linha 128 B -> 512 B (o máximo de hoje, para núcleos BIG).
//     Sem detecção (linha 64 B padrão) -> 256 B. Nada muda no escuro.
//   rep_min = 64 com FSRM, 256 com L2 >= 512 KiB, 512 nos demais casos.
//     (Antes: 64 com FSRM, 512 sem. A L2 grande é o único caso novo.)
//   memcpy_block_size() = L2/4, limitado a [4 KiB, 64 KiB]; 32 KiB sem L2.
//
// Freestanding: "../arch/cache.hpp", "../arch/soc.hpp", "../arch/cpu.hpp".
#include "../arch/cache.hpp"
#include "../arch/cpu.hpp"
#include "../arch/soc.hpp"

namespace cache_tune {

// Distância de prefetch derivada da linha de cache (pura, testável).
inline uint32_t prefetch_for_line(uint32_t line_bytes) {
    uint32_t p = line_bytes * 4;
    if (p < 128) p = 128;
    if (p > 512) p = 512;
    return p;
}

// Tamanho mínimo para rep movsb/stosb valer a pena (puro, testável).
inline uint32_t rep_min_for(bool fsrm, uint32_t l2_bytes) {
    if (fsrm) return 64;
    if (l2_bytes >= 512u * 1024u) return 256;
    return 512;
}

// Aplica a topologia detectada ao Tune global. Só toca em prefetch e
// rep_min; erms/fsrm/zva/core ficam como soc::configure() deixou.
// Também grava a linha de base (cache_prefetch/cache_rep_min) para que
// power::set_profile() e driver_mgr apliquem perfis como DELTAS sobre
// ela, em vez de sobrescrevê-la com constantes (GAP-03).
inline void apply_to_tune() {
    soc::Tune& t = soc::tune();
    t.prefetch = prefetch_for_line(cache::cache_line_size());
    t.rep_min = rep_min_for(t.fsrm, cache::l2_size());
    t.cache_prefetch = t.prefetch;
    t.cache_rep_min = t.rep_min;
    t.cache_tuned = true;
}

// Atalho para o boot: configure() (classe do núcleo) + detect() +
// apply_to_tune(), nesta ordem. Chamar uma vez, depois de cpu::detect().
// [H-10] So x86_64/ARM64/host usam este atalho (hal_x86/hal_arm64/
// hal_host). ARMv7 e RISC-V chamam soc::configure() direto (hal_arm32/
// hal_riscv64) e NAO tem base de cache: la cache_tuned fica falso e
// valem os legados de power::set_profile(). Nao foi ligado la porque
// cache::detect() nessas arquiteturas nao tem fonte de topologia (so
// o padrao de 64 B), e uma "base" inventada seria menos honesta que
// admitir que nao ha base.
inline void configure_from_detected(soc::CoreClass core, bool erms, bool fsrm, uint32_t zva) {
    soc::configure(core, erms, fsrm, zva);
    cache::detect();
    apply_to_tune();
}

// Tamanho de bloco para cópias grandes (o mesmo de cache_alloc —
// duplicado aqui de propósito, para quem só inclui este header).
inline uint32_t memcpy_block_size() {
    const uint32_t l2 = cache::l2_size();
    if (l2 == 0) return 32768;
    uint32_t b = l2 / 4;
    if (b < 4096) b = 4096;
    if (b > 65536) b = 65536;
    return b;
}

// Linha de relatório em pt-BR para `sys`: ex.:
//   "Cache: L1d 48 KiB, L2 1 MiB, L3 32 MiB, linha 64 B, prefetch 256 B"
inline bool format_tune(char* buf, size_t cap) {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    const soc::Tune& t = soc::tune();
    kstd::strcat_safe(buf, "Cache: ", cap);
    if (!cache::topology().detected) {
        kstd::strcat_safe(buf, "nao detectados, prefetch ", cap);
        char tmp[32];
        tmp[0] = '\0';
        kstd::cat_u64(tmp, t.prefetch, sizeof(tmp));
        kstd::strcat_safe(buf, tmp, cap);
        kstd::strcat_safe(buf, " B (padrao)", cap);
        return true;
    }
    char tmp[32];
    tmp[0] = '\0';
    kstd::strcat_safe(buf, "L1d ", cap);
    cache::format_size(tmp, sizeof(tmp), cache::l1d_size());
    kstd::strcat_safe(buf, tmp, cap);
    kstd::strcat_safe(buf, ", L2 ", cap);
    cache::format_size(tmp, sizeof(tmp), cache::l2_size());
    kstd::strcat_safe(buf, tmp, cap);
    kstd::strcat_safe(buf, ", L3 ", cap);
    cache::format_size(tmp, sizeof(tmp), cache::l3_size());
    kstd::strcat_safe(buf, tmp, cap);
    kstd::strcat_safe(buf, ", linha ", cap);
    tmp[0] = '\0';
    kstd::cat_u64(tmp, cache::cache_line_size(), sizeof(tmp));
    kstd::strcat_safe(buf, tmp, cap);
    kstd::strcat_safe(buf, " B, prefetch ", cap);
    tmp[0] = '\0';
    kstd::cat_u64(tmp, t.prefetch, sizeof(tmp));
    kstd::strcat_safe(buf, tmp, cap);
    kstd::strcat_safe(buf, " B", cap);
    return true;
}

}  // namespace cache_tune
