// GiraOS Elite v2.2 — Leitura de cache ARM64 no boot (frente desempenho/validacao).
//
// NOVO na v2.2. Liga a leitura de topologia de cache ARM64 ja existente
// em `arch/cache.hpp` (`cache::detect_arm64()`: CTR_EL0 + CLIDR_EL1 /
// CCSIDR_EL1 com a flag GIRAOS_CACHE_ARM64_EL1) ao caminho de boot
// ARM64 (`arch/arm64/hal_arm64.cpp`, apos `cpu::detect(false)`).
//
// COMO INTEGRAR (coordenador v2.2 — este arquivo NAO se auto-instala):
//   1. Em `build.sh`, no passo ARM64, acrescentar o define do boot:
//        $CXX -target aarch64-unknown-windows -ffixed-x18 \
//            -DGIRAOS_CACHE_ARM64_EL1 $COMMON_FLAGS $LINK_FLAGS ...
//      Sem o define, `cache::detect()` le SO CTR_EL0 (seguro em EL0)
//      e a topologia sai incompleta — o relatorio registra isso como
//      "so CTR_EL0", nao como topologia completa.
//   2. Em `arch/arm64/hal_arm64.cpp`, no boot (apos a deteccao da CPU
//      e antes de `threads_start`), incluir e chamar:
//        #include "cache_el1_boot.hpp"
//        ...
//        giraos_cache_arm64_boot(g_boot_cache_report,
//                                sizeof(g_boot_cache_report));
//      `g_boot_cache_report` e um buffer estatico do HAL (ver abaixo).
//   3. O comando `sys` (ou o log de boot serial) imprime o buffer —
//      e o que o verificador QEMU (`tools/qemu_verify_v22.py`) procura
//      na serial: "Cache ARM64: L1d=... L2=... L3=...".
//
// SEGURANCA:
//   * CLIDR_EL1/CCSIDR_EL1/CSSELR_EL1 sao registradores EL1: ler em
//     EL0 (ex.: host_sim no Linux, ou UEFI sem EL1) gera excecao. Por
//     isso a leitura EL1 so existe quando GIRAOS_CACHE_ARM64_EL1 esta
//     definido — e o boot do GiraOS roda em EL1. Este header NAO define
//     a flag sozinho: se ela nao estiver definida, `detectar()` devolve
//     false e anota "EL1 nao ativo", sem tocar nos registradores.
//   * `static_assert` impede compilar este header fora de AArch64:
//     em x86_64/host ele nao e incluido (o boot x86 usa CPUID folha 4).
//   * Sem alocacao, sem std, sem escrita fora do buffer do chamador.
//
// ESTADO: NAO TESTADO EM HARDWARE FISICO, NAO TESTADO NO QEMU.
// Nao ha cross-compiler ARM64 nem QEMU neste ambiente (ver
// RELATORIO-DESEMPENHO-v2.2.md, secao 1). O codigo foi revisado por
// leitura contra `arch/cache.hpp` (decodificadores puros ja testados
// no host_sim com valores sinteticos de CCSIDR) e compila freestanding
// sob aarch64 apenas quando houver toolchain — aqui, a verificacao
// possivel foi a de sintaxe por leitura + testes do decodificador no
// host (tests/perf_v22_tests.hpp nao cobre ARM64 bare metal).
#pragma once

#if !defined(__aarch64__)
#error "cache_el1_boot.hpp: so para o boot ARM64 (AArch64, EL1)"
#endif

#include "../../include/types.hpp"
#include "../cache.hpp"
#include "../../kernel/cache_tune.hpp"

namespace giraos_arm64_boot {

// Buffer de relatorio do boot: o HAL o declara como estatico e o
// comando `sys`/log serial o imprime. Tamanho suficiente para a linha
// de topologia + a linha de sintonia (bloco de copia).
constexpr size_t kCacheBootReportBytes = 512;

// Le a topologia de cache ARM64 no boot e formata o relatorio.
// [cache-l1l2l3, Passo 8 / GAP-14] So RELATORIO, a partir da topologia
// JA detectada: quem detecta e aplica o tune e
// cache_tune::configure_from_detected(), chamado pelo HAL ANTES desta
// funcao. Antes, detectar() chamava cache::detect() + apply_to_tune()
// e o HAL chamava configure_from_detected() em seguida — a deteccao
// rodava DUAS vezes no boot. Sem topologia detectada, o relatorio diz
// isso em vez de inventar numeros.
// Devolve true quando a topologia completa foi lida (EL1 ativo e
// pelo menos um nivel decodificado); false quando so CTR_EL0 foi
// lido ou quando a flag EL1 nao estava definida — o buffer explica
// o motivo nos dois casos. Nunca escreve fora de `buf`.
inline bool detectar(char* buf, size_t cap) {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
#if !defined(GIRAOS_CACHE_ARM64_EL1)
    kstd::strcpy_safe(buf, "Cache ARM64: EL1 nao ativo (GIRAOS_CACHE_ARM64_EL1 ausente); "
                           "so CTR_EL0 seria lido — topologia incompleta, "
                           "definir a flag no passo ARM64 do build.sh",
                      cap);
    return false;
#else
    const cache::CacheTopology& t = cache::topology();
    if (!t.detected) {
        kstd::strcpy_safe(buf, "Cache ARM64: CTR_EL0/CLIDR_EL1/CCSIDR_EL1 nao "
                               "informaram nenhum nivel valido", cap);
        return false;
    }
    // Linha unica, estavel para o verificador QEMU procurar na serial.
    kstd::strcpy_safe(buf, "Cache ARM64: ", cap);
    kstd::strcat_safe(buf, cache::source_name(t.source), cap);
    kstd::strcat_safe(buf, " L1d=", cap);
    kstd::cat_u64(buf, cache::l1d_size(), cap);
    kstd::strcat_safe(buf, " L1i=", cap);
    kstd::cat_u64(buf, cache::l1i_size(), cap);
    kstd::strcat_safe(buf, " L2=", cap);
    kstd::cat_u64(buf, cache::l2_size(), cap);
    kstd::strcat_safe(buf, " L3=", cap);
    kstd::cat_u64(buf, cache::l3_size(), cap);
    kstd::strcat_safe(buf, " linha=", cap);
    kstd::cat_u64(buf, cache::cache_line_size(), cap);
    kstd::strcat_safe(buf, " B; bloco_copia=", cap);
    kstd::cat_u64(buf, cache_tune::memcpy_block_size(), cap);
    kstd::strcat_safe(buf, " B", cap);
    if (t.note[0]) {
        kstd::strcat_safe(buf, " [", cap);
        kstd::strcat_safe(buf, t.note, cap);
        kstd::strcat_safe(buf, "]", cap);
    }
    return true;
#endif
}

// Ponto de entrada do boot: chama `detectar()` e guarda o resultado
// para o log serial. Chamar DEPOIS de cache_tune::configure_from_detected()
// (o HAL faz isso): o relatorio reflete a topologia ja detectada e o
// tune ja aplicado; `ok` so diz se o relatorio esta completo.
inline bool giraos_cache_arm64_boot(char* buf, size_t cap) {
    return detectar(buf, cap);
}

}  // namespace giraos_arm64_boot
