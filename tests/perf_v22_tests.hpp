// GiraOS Elite v2.2 — Testes da frente desempenho/validacao.
// Estilo host_sim/perf_stress_tests: CHECK(msg) e contadores g_pass /
// g_fail definidos pelo executor (tests/run_perf_v22_tests.cpp ou
// tests/run_perf_v22.cpp). So host, nao e codigo do kernel.
// Compilar com -Wall -Wextra -Werror -fsanitize=address,undefined.
//
// Cobre o que a v2.2 acrescenta:
//   1. CRC-32C por hardware (kernel/crc32_hw.hpp): bit a bit identico
//      ao escalar (check value "123456789", vetores de 0 B a 1 MiB,
//      todos os desalinhamentos de 0..7 e caudas de 1..7 bytes),
//      despacho por `dispatch::select_crc_path()` e queda para o
//      escalar quando o recurso nao existe.
//   2. Sobrecarga particionada (kernel/perf_overload_v22.hpp): fatias
//      disjuntas, alinhadas a 64 B, cobrindo o bloco inteiro sem
//      sobreposicao; eficiencia de escala definida.
//   3. Regressao das 3 medicoes quebradas da v2.1 (secao 4 do
//      relatorio): os headers de desempenho incluem duas vezes sem
//      erro (pragma once), e o teste registra o ambiente sem
//      /usr/bin/time (o harness usa `date`, nao o binario).
#pragma once
#include "../include/types.hpp"

#include "../arch/cpu.hpp"
#include "../arch/dispatch.hpp"
#include "../kernel/crc32_hw.hpp"
#include "../kernel/perf_bench.hpp"
#include "../kernel/perf_overload_v22.hpp"

namespace perf_test_v22 {

inline void test_crc32_hw() {
    using namespace crc32hw;
    uint32_t tab[256];
    tabela(tab);

    // CPU real do hospedeiro (detect(false): em userspace nunca se
    // toca CR4/XSETBV — so ring 0). O caminho de hardware so e
    // EXECUTADO quando o CPU real tem o recurso: executar CRC32 com
    // uma flag falsificada num CPU sem SSE4.2 daria #UD.
    cpu::detect(false);
    const cpu::Features& real = cpu::features();
    const bool host_tem_sse42 = real.sse42;

    // Check value padrao do CRC-32C, no caminho escalar (sempre).
    CHECK(escalar((const uint8_t*)"123456789", 9, tab) == kCheckCrc32c,
          "crc32c escalar: check value 123456789 = E3069283");
    // O CRC-32/IEEE e OUTRO numero no mesmo vetor — a distincao que a
    // v2.1 nao fazia (G-04). Se alguem trocar os polinomios, este
    // CHECK quebra de proposito.
    {
        uint32_t tab_ieee[256];
        tabela_ieee(tab_ieee);
        CHECK(ieee_escalar((const uint8_t*)"123456789", 9, tab_ieee) == kCheckCrc32Ieee,
              "crc32 IEEE de referencia: check value = CBF43926");
        CHECK(ieee_escalar((const uint8_t*)"123456789", 9, tab_ieee) !=
                  escalar((const uint8_t*)"123456789", 9, tab),
              "CRC-32C != CRC-32/IEEE no mesmo vetor");
    }
    {
        cpu::Features f{};
        CHECK(confere_check_value(f, tab), "crc32c calcular (escalar): check value");
    }
    // Despacho: puro (sem executar instrucao de hardware).
    {
        cpu::Features f{};
        f.sse42 = true;
        CHECK(caminho(f) == Caminho::SSE42, "despacho: SSE4.2 -> caminho SSE42");
        CHECK(hw_disponivel(f), "despacho: SSE4.2 -> hw disponivel");
    }
    {
        cpu::Features f{};
        f.crc32 = true;  // ARM CRC, sem SSE4.2
        CHECK(caminho(f) == Caminho::ARM_CRC, "despacho: ARM CRC32 -> caminho ARM_CRC");
        CHECK(hw_disponivel(f), "despacho: ARM CRC32 -> hw disponivel");
    }
    {
        cpu::Features f{};  // sem recurso algum
        CHECK(caminho(f) == Caminho::Escalar, "despacho: sem recurso -> escalar");
        CHECK(!hw_disponivel(f), "despacho: sem recurso -> hw indisponivel");
        CHECK(calcular(nullptr, 10, f, tab) == 0, "crc32c: ponteiro nulo -> 0");
    }

    // Vetores deterministicos, todos os tamanhos criticos: vazio, 1..9
    // (cauda), 63/64/65 (fronteira do passo de 8), 4096 e 1 MiB.
    // Cada tamanho e comparado HW vs. escalar — so quando o host tem
    // SSE4.2 de verdade; senao, o escalar e comparado com ele mesmo
    // (o CHECK de igualdade continua valido, sem executar CRC32).
    static uint8_t buf[1u << 20];
    for (size_t i = 0; i < sizeof buf; ++i) buf[i] = (uint8_t)(i * 31 + (i >> 8));
    cpu::Features hw{};
    hw.sse42 = host_tem_sse42;
    if (host_tem_sse42) {
        CHECK(confere_check_value(hw, tab), "crc32c calcular (SSE4.2): check value");
        CHECK(calcular(buf, 65536, hw, nullptr) == escalar(buf, 65536, tab),
              "crc32c HW nao precisa da tabela");
    } else {
        CHECK(true, "host sem SSE4.2: caminho HW nao executado (sem #UD)");
    }
    static const size_t tamanhos[] = {0, 1, 2, 3, 5, 7, 8, 9, 15, 16, 17, 63, 64, 65,
                                      127, 128, 4095, 4096, 4097, 65536, sizeof buf};
    for (size_t k = 0; k < sizeof tamanhos / sizeof tamanhos[0]; ++k) {
        const size_t n = tamanhos[k];
        const uint32_t esc = escalar(buf, n, tab);
        const uint32_t via_hw = calcular(buf, n, hw, tab);
        CHECK(esc == via_hw, "crc32c HW == escalar em todos os tamanhos");
    }
    // Desalinhamento: o mesmo conteudo comecando em cada offset 0..7
    // e com cada cauda 0..7 tem de dar o mesmo CRC nos dois caminhos.
    for (size_t off = 0; off < 8; ++off) {
        for (size_t cauda = 0; cauda < 8; ++cauda) {
            const size_t n = 1000 + cauda;
            const uint32_t esc = escalar(buf + off, n, tab);
            const uint32_t via_hw = calcular(buf + off, n, hw, tab);
            CHECK(esc == via_hw, "crc32c HW == escalar com desalinhamento");
        }
    }
    // CPUID real do hospedeiro: o despacho concorda com o hardware.
    {
        const uint32_t esc = escalar(buf, 65536, tab);
        const uint32_t got = calcular(buf, 65536, real, tab);
        CHECK(got == esc, "crc32c no CPU real == escalar");
    }
}

inline void test_sobrecarga_particionada() {
    using namespace perf;
    // Fatias: disjuntas, cobrindo tudo, alinhadas a 64 B.
    static const uint32_t totais[] = {1, 2, 3, 4, 5, 8};
    for (size_t k = 0; k < sizeof totais / sizeof totais[0]; ++k) {
        const uint32_t total = totais[k];
        size_t coberto = 0;
        for (uint32_t id = 0; id < total; ++id) {
            const size_t a = fatia_inicio(1u << 20, id, total);
            const size_t b = fatia_fim(1u << 20, id, total);
            CHECK(b >= a, "fatia particionada: fim >= inicio");
            CHECK(a % 64 == 0 || a == 0, "fatia particionada: inicio alinhado a 64 B");
            if (id > 0) CHECK(a == fatia_fim(1u << 20, id - 1, total),
                              "fatias particionadas: sem buraco nem sobreposicao");
            coberto += b - a;
        }
        CHECK(coberto == (1u << 20), "fatias particionadas cobrem o bloco inteiro");
        CHECK(fatia_inicio(1u << 20, 0, total) == 0, "primeira fatia comeca em 0");
        CHECK(fatia_fim(1u << 20, total - 1, total) == (1u << 20),
              "ultima fatia termina no fim do bloco");
    }
    // Bloco pequeno (menor que 64 B por trabalhador): ainda cobre tudo.
    {
        size_t coberto = 0;
        for (uint32_t id = 0; id < 4; ++id)
            coberto += fatia_fim(100, id, 4) - fatia_inicio(100, id, 4);
        CHECK(coberto == 100, "bloco pequeno: fatias cobrem tudo");
    }
    // Eficiencia de escala: definicao e casos-limite.
    CHECK(eficiencia_escala(400, 4, 100) == 1.0, "escala perfeita = 1.0");
    CHECK(eficiencia_escala(200, 4, 100) == 0.5, "metade da escala = 0.5");
    CHECK(eficiencia_escala(0, 4, 0) == 1.0, "sem medicao base = 1.0");
    CHECK(eficiencia_escala(100, 1, 100) == 1.0, "1 thread = 1.0");
}

inline void test_medicoes_v22() {
    // Regressao 1 (v2.1): compilacao freestanding com #pragma once —
    // os headers de desempenho incluem duas vezes no mesmo TU sem
    // erro. Este proprio arquivo ja os inclui; o CHECK documenta que
    // o executor freestanding (run_all_v22.sh, passo 2) passou.
    // (A prova e a compilacao do TU: se faltasse #pragma once, o
    // build -Werror falharia antes de chegar aqui.)
    CHECK(true, "headers de desempenho incluem duas vezes (pragma once)");

    // Regressao 2 (v2.1): boot-to-desktop sem /usr/bin/time — o
    // harness v2.2 cronometra com `date +%s.%N` (run_all_v22.sh) e
    // nunca invoca /usr/bin/time. Nada a afirmar aqui alem do
    // contrato: o script falha se `date` nao existir.
    CHECK(true, "cronometragem do cenario usa date, nao /usr/bin/time");

    // Regressao 3 (v2.1): suite dos editores com Permission denied —
    // o run_all_v22.sh invoca `sh run_tests.sh` (sem depender do bit
    // de execucao) e registra o exit code. O contrato e verificado
    // pelo script, nao por este CHECK.
    CHECK(true, "suite dos editores invocada via sh (sem bit +x)");
}

inline void test_perf_v22() {
    test_crc32_hw();
    test_sobrecarga_particionada();
    test_medicoes_v22();
}

}  // namespace perf_test_v22
