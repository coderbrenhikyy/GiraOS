#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — testes do módulo cache-cpu (cache_topo + cpu +
// dispatch + cache_alloc + cache_sched + cache_tune).
//
// No estilo do host_sim: CHECK(cond, msg) e printf são fornecidos por
// quem inclui este arquivo (tests/host_sim.cpp ou run_cache_cpu_tests.cpp
// na raiz deste módulo).
//
// Regras destes testes:
//   - NENHUM valor esperado fixo de tamanho de cache do hospedeiro: a
//     máquina de teste varia. Valores fixos só aparecem para tabelas
//     SINTÉTICAS (CPUID falso), onde o teste é o autor dos valores.
//   - A detecção real só é validada quando há CPUID; sem ele, SKIP
//     documentado, nunca falha por dado ausente.
//   - O coração da suíte é o CPUID FALSO injetado: tabelas sintéticas
//     de Intel Haswell, AMD Zen 3 e de um CPU antigo (folha 2) exercitam
//     detect() e decode_fake() sem CPU real, e um cruzamento com o
//     CPUID direto do hospedeiro prova que decode_fake() == detect().
#include "../arch/cache.hpp"
#include "../arch/cpu.hpp"
#include "../arch/dispatch.hpp"
#include "../kernel/cache_alloc.hpp"
#include "../kernel/cache_sched.hpp"
#include "../kernel/cache_tune.hpp"

namespace cc_t {

// Empacota 4 caracteres little-endian (como o CPUID devolve o vendor).
inline uint32_t pack4(const char* s) {
    return static_cast<uint32_t>(static_cast<uint8_t>(s[0])) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[3])) << 24);
}

// Uma sub-folha determinística (folha 4 / 0x8000001D) a partir de valores
// legíveis. `edx_extra` permite testar EDX bit 0 (WBINVD) sem inclusiva.
inline cpu::FakeLeaf leaf4(uint32_t sub, uint32_t type, uint32_t level, uint32_t ways,
                           uint32_t line, uint32_t sets, uint32_t shared_logical,
                           uint32_t shared_cores, bool inclusive, uint32_t edx_extra = 0) {
    uint32_t a = type | (level << 5) | (1u << 8);
    if (shared_logical > 0) a |= (shared_logical - 1) << 14;
    if (shared_cores > 0) a |= (shared_cores - 1) << 26;
    const uint32_t b = (line - 1) | ((ways - 1) << 22);
    const uint32_t c = sets - 1;
    const uint32_t d = (inclusive ? (1u << 1) : 0u) | edx_extra;
    return cpu::FakeLeaf{0, sub, a, b, c, d};
}

// Empacota uma brand string de até 48 caracteres nas folhas 0x80000002-4.
inline void pack_brand(const char* s, cpu::FakeLeaf* t, size_t& n) {
    char buf[48]{};
    for (int i = 0; i < 48 && s[i]; ++i) buf[i] = s[i];
    for (int leaf = 0; leaf < 3; ++leaf) {
        uint32_t regs[4]{};
        for (int r = 0; r < 4; ++r) {
            const char* p = buf + leaf * 16 + r * 4;
            regs[r] = pack4(p);
        }
        t[n++] = cpu::FakeLeaf{0x80000002u + static_cast<uint32_t>(leaf), 0,
                               regs[0], regs[1], regs[2], regs[3]};
    }
}

// Fonte falsa de CPUID para cache::set_fake_cpuid(), lendo da tabela
// global g_table (instalada por cada teste antes de chamar detect()).
inline const cpu::FakeLeaf* g_table = nullptr;
inline size_t g_n = 0;
inline bool fake_cpuid_fn(uint32_t leaf, uint32_t sub, cache::CpuidRegs& out) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    if (!cpu::find_fake_leaf(g_table, g_n, leaf, sub, a, b, c, d)) return false;
    out.eax = a; out.ebx = b; out.ecx = c; out.edx = d;
    return true;
}
inline void install_fake(const cpu::FakeLeaf* t, size_t n) {
    g_table = t; g_n = n;
    cache::set_fake_cpuid(fake_cpuid_fn);
}

// ------------------------- tabelas sintéticas -------------------------
// Intel Core i7-4770 (Haswell): família 6, modelo 0x3C, stepping 3.
// Folha 1 EAX real: 0x000306C3. L1d/L1i 32 KiB, L2 256 KiB, L3 8 MiB / 8 lógicos.
inline size_t build_intel_haswell(cpu::FakeLeaf* t) {
    size_t n = 0;
    t[n++] = cpu::FakeLeaf{0, 0, 0xD, pack4("Genu"), pack4("ntel"), pack4("ineI")};
    uint32_t ecx1 = (1u << 0) | (1u << 1) | (1u << 9) | (1u << 12) | (1u << 19) | (1u << 20) |
                    (1u << 21) | (1u << 22) | (1u << 23) | (1u << 25) | (1u << 26) | (1u << 27) |
                    (1u << 28) | (1u << 30);
    uint32_t edx1 = (1u << 9) | (1u << 12) | (1u << 16) | (1u << 17) | (1u << 26) | (1u << 28);
    t[n++] = cpu::FakeLeaf{1, 0, 0x000306C3u, (8u << 16) | (8u << 8), ecx1, edx1};
    const uint32_t ebx7 = (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 9) |
                          (1u << 16) | (1u << 18) | (1u << 19) | (1u << 20) | (1u << 29);
    t[n++] = cpu::FakeLeaf{7, 0, 0, ebx7, 0, (1u << 4)};
    t[n++] = cpu::FakeLeaf{0xD, 1, 1, 0, 0, 0};
    t[n++] = cpu::FakeLeaf{0x80000000u, 0, 0x80000008u, 0, 0, 0};
    t[n++] = cpu::FakeLeaf{0x80000001u, 0, 0, 0, (1u << 5) | (1u << 8), (1u << 20) | (1u << 26)};
    t[n++] = cpu::FakeLeaf{0x80000007u, 0, 0, 0, 0, (1u << 8)};
    pack_brand("Intel(R) Core(TM) i7-4770 CPU @ 3.40GHz", t, n);
    cpu::FakeLeaf l4[4];
    l4[0] = leaf4(0, 1, 1, 8, 64, 64, 2, 1, true);
    l4[1] = leaf4(1, 2, 1, 8, 64, 64, 2, 1, true);
    l4[2] = leaf4(2, 3, 2, 8, 64, 512, 2, 1, true);
    l4[3] = leaf4(3, 3, 3, 16, 64, 8192, 8, 8, true);
    for (int i = 0; i < 4; ++i) {
        l4[i].leaf = 4;
        t[n++] = l4[i];
    }
    t[n++] = cpu::FakeLeaf{4, 4, 0, 0, 0, 0};  // tipo 0 = fim da lista
    return n;
}

// AMD Ryzen 9 5950X (Zen 3): família 25, modelo 0x21, stepping 0.
// Folha 0x8000001D: L1d/L1i 32 KiB, L2 512 KiB, L3 32 MiB / 8 lógicos,
// L3 vítima (EDX = 1, bit 0): NÃO inclusiva.
inline size_t build_amd_zen3(cpu::FakeLeaf* t) {
    size_t n = 0;
    t[n++] = cpu::FakeLeaf{0, 0, 0xD, pack4("Auth"), pack4("cAMD"), pack4("enti")};
    const uint32_t eax1 = (0xAu << 20) | (0x2u << 16) | (0xFu << 8) | (0x1u << 4) | 0u;
    uint32_t ecx1 = (1u << 0) | (1u << 1) | (1u << 9) | (1u << 12) | (1u << 19) | (1u << 20) |
                    (1u << 21) | (1u << 22) | (1u << 23) | (1u << 25) | (1u << 26) | (1u << 27) |
                    (1u << 28) | (1u << 30);
    uint32_t edx1 = (1u << 9) | (1u << 12) | (1u << 16) | (1u << 17) | (1u << 26) | (1u << 28);
    t[n++] = cpu::FakeLeaf{1, 0, eax1, (16u << 16) | (8u << 8), ecx1, edx1};
    t[n++] = cpu::FakeLeaf{7, 0, 0, (1u << 3) | (1u << 5) | (1u << 8) | (1u << 9) | (1u << 18) | (1u << 29), 0, (1u << 4)};
    t[n++] = cpu::FakeLeaf{0x80000000u, 0, 0x80000022u, 0, 0, 0};
    t[n++] = cpu::FakeLeaf{0x80000001u, 0, 0, 0,
                           (1u << 5) | (1u << 6) | (1u << 8) | (1u << 22),
                           (1u << 20) | (1u << 26)};
    t[n++] = cpu::FakeLeaf{0x80000007u, 0, 0, 0, 0, (1u << 8)};
    t[n++] = cpu::FakeLeaf{0x80000022u, 0, 1, 0, 0, 0};
    pack_brand("AMD Ryzen 9 5950X 16-Core Processor", t, n);
    cpu::FakeLeaf l4[4];
    l4[0] = leaf4(0, 1, 1, 8, 64, 64, 2, 0, true);
    l4[1] = leaf4(1, 2, 1, 8, 64, 64, 2, 0, true);
    l4[2] = leaf4(2, 3, 2, 8, 64, 1024, 2, 0, true);
    l4[3] = leaf4(3, 3, 3, 16, 64, 32768, 8, 0, false, 1u);  // EDX=1, vítima
    for (int i = 0; i < 4; ++i) {
        l4[i].leaf = 0x8000001Du;
        t[n++] = l4[i];
    }
    t[n++] = cpu::FakeLeaf{0x8000001Du, 4, 0, 0, 0, 0};
    return n;
}

// CPU antigo sem folha 4 nem 0x8000001D: só folha 2 (L1d 32 KiB,
// L2 2 MiB, L3 16 MiB), fabricante "CentaurHauls", Core 2 (fam. 6, mod. 0x0F).
inline size_t build_old_leaf2(cpu::FakeLeaf* t) {
    size_t n = 0;
    t[n++] = cpu::FakeLeaf{0, 0, 2, pack4("Cent"), pack4("auls"), pack4("aurH")};
    t[n++] = cpu::FakeLeaf{1, 0, (6u << 8) | (0xFu << 4), (4u << 16) | (8u << 8), 0,
                           (1u << 9) | (1u << 26)};
    t[n++] = cpu::FakeLeaf{2, 0, 0x4D452C01u, 0, 0, 0};
    t[n++] = cpu::FakeLeaf{0x80000000u, 0, 0x80000000u, 0, 0, 0};
    return n;
}

}  // namespace cc_t

void test_cache_cpu() {
    using namespace cc_t;
    printf("-- Cache L1/L2/L3 + CPU Intel/AMD (CPUID falso injetado, CCSIDR, despacho, tune)\n");

    // ============================================================ 1. Intel Haswell (falso)
    {
        cpu::FakeLeaf t[32]{};
        const size_t n = build_intel_haswell(t);
        cpu::Features f{};
        CHECK(cpu::decode_fake(t, n, f), "cpu falso: tabela Haswell decodifica");
        CHECK(f.vendor == cpu::Vendor::INTEL && kstd::streq(f.vendor_str, "GenuineIntel"),
              "cpu falso: Haswell e GenuineIntel");
        CHECK(f.family == 6 && f.model == 0x3C && f.stepping == 3,
              "cpu falso: Haswell familia 6, modelo 0x3C, stepping 3");
        CHECK(kstd::streq(f.generation, "Haswell"), "cpu falso: Haswell na matriz de geracoes");
        CHECK(kstd::contains(f.brand, "i7-4770"), "cpu falso: brand string Haswell lida");
        CHECK(f.sse2 && f.sse41 && f.sse42 && f.popcnt && f.aes && f.pclmul && f.fma && f.avx && f.avx2,
              "cpu falso: Haswell tem SSE2/SSE4.1/SSE4.2/POPCNT/AES/FMA/AVX/AVX2");
        CHECK(f.bmi1 && f.bmi2 && f.erms && f.fsrm && f.rdseed && f.sha && f.smep && f.smap && f.adx,
              "cpu falso: Haswell tem BMI1/BMI2/ERMS/FSRM/RDSEED/SHA/SMEP/SMAP/ADX");
        CHECK(f.xsaveopt && f.lzcnt && f.prefetchw && f.nx && f.page1gb && f.tsc_invariant,
              "cpu falso: Haswell tem XSAVEOPT/LZCNT/PREFETCHW/NX/1GiB/TSC invariante");
        CHECK(f.apic && f.x2apic && f.mtrr && f.pat && f.pse36 && f.htt,
              "cpu falso: Haswell tem APIC/x2APIC/MTRR/PAT/PSE36/HTT");
        CHECK(f.cache_line == 64 && f.logical_cpus == 8,
              "cpu falso: Haswell linha de cache 64 B, 8 CPUs logicas");
        CHECK(!f.avx512f, "cpu falso: AVX512F usavel sempre falso, mesmo com o bit de hardware");
        CHECK(!f.avx512f_hw, "cpu falso: sem XCR0 com ZMM, avx512f_hw e falso");
        CHECK(cpu::is_intel(f) && !cpu::is_amd(f), "cpu falso: is_intel() true, is_amd() false");
        CHECK(kstd::contains(f.summary, "GenuineIntel") && kstd::contains(f.summary, "Haswell"),
              "cpu falso: resumo inclui fabricante e geracao");

        // AVX512F-HW com XCR0 simulado com opmask/ZMM (0xE7): detectado,
        // mas continua NÃO usável.
        cpu::Features f512{};
        CHECK(cpu::decode_fake(t, n, f512, 0xE7), "cpu falso: tabela Haswell decodifica com XCR0 0xE7");
        CHECK(f512.avx512f_hw && !f512.avx512f,
              "cpu falso: AVX512F-HW detectado com XCR0 0xE7, mas usavel continua falso");
        CHECK(!dispatch::can_use_avx512(f512), "despacho: can_use_avx512() e sempre falso");

        // A mesma tabela alimenta cache::detect() via CPUID falso injetado.
        install_fake(t, n);
        cache::detect();
        const cache::CacheTopology& top = cache::topology();
        CHECK(top.detected && top.source == cache::Source::LEAF4,
              "cache falso: Haswell detectado pela folha 4 (Intel)");
        CHECK(kstd::streq(top.vendor, "GenuineIntel"), "cache falso: vendor GenuineIntel na topologia");
        CHECK(cache::l1d_size() == 32u * 1024u && cache::l1i_size() == 32u * 1024u,
              "cache falso: Haswell L1d/L1i 32 KiB");
        CHECK(cache::l2_size() == 256u * 1024u, "cache falso: Haswell L2 256 KiB");
        CHECK(cache::l3_size() == 8u * 1024u * 1024u, "cache falso: Haswell L3 8 MiB");
        CHECK(cache::cache_line_size() == 64, "cache falso: Haswell linha 64 B");
        CHECK(cache::shared_logical(3) == 8 && cache::shared_cores(3) == 8,
              "cache falso: Haswell L3 compartilhada por 8 logicos e 8 nucleos (folha 4)");
        CHECK(cache::largest_level() == 3, "cache falso: Haswell maior nivel e L3");
        cache::clear_fake_cpuid();
    }

    // ============================================================ 2. AMD Zen 3 (falso)
    {
        cpu::FakeLeaf t[32]{};
        const size_t n = build_amd_zen3(t);
        cpu::Features f{};
        CHECK(cpu::decode_fake(t, n, f), "cpu falso: tabela Zen 3 decodifica");
        CHECK(f.vendor == cpu::Vendor::AMD && kstd::streq(f.vendor_str, "AuthenticAMD"),
              "cpu falso: Zen 3 e AuthenticAMD");
        CHECK(f.family == 25 && f.model == 0x21 && f.stepping == 0,
              "cpu falso: Zen 3 familia 25, modelo 0x21, stepping 0");
        CHECK(kstd::streq(f.generation, "Zen 3"), "cpu falso: Zen 3 na matriz de geracoes");
        CHECK(kstd::contains(f.brand, "5950X"), "cpu falso: brand string Zen 3 lida");
        CHECK(f.sse4a && f.topoext && f.perfmon && f.lzcnt && f.prefetchw,
              "cpu falso: Zen 3 tem SSE4a/topologia estendida/PerfMonV2/LZCNT/PREFETCHW");
        CHECK(f.nx && f.page1gb && f.tsc_invariant, "cpu falso: Zen 3 tem NX/1GiB/TSC invariante");
        CHECK(!f.xop && !f.fma4 && !f.tbm, "cpu falso: Zen 3 nao tem XOP/FMA4/TBM (so Zen 1/Bulldozer)");
        CHECK(cpu::is_amd(f) && !cpu::is_intel(f), "cpu falso: is_amd() true, is_intel() false");

        install_fake(t, n);
        cache::detect();
        const cache::CacheTopology& top = cache::topology();
        CHECK(top.detected && top.source == cache::Source::AMD_8000001D,
              "cache falso: Zen 3 detectado pela folha 0x8000001D (AMD)");
        CHECK(cache::l1d_size() == 32u * 1024u && cache::l2_size() == 512u * 1024u,
              "cache falso: Zen 3 L1d 32 KiB, L2 512 KiB");
        CHECK(cache::l3_size() == 32u * 1024u * 1024u, "cache falso: Zen 3 L3 32 MiB");
        CHECK(cache::shared_logical(3) == 8, "cache falso: Zen 3 L3 compartilhada por 8 logicos");
        CHECK(cache::shared_cores(3) == 0,
              "cache falso: AMD nao informa shared_cores (campo reservado) — 0, nao 1");
        const cache::CacheLevel* l3 = cache::find(3, cache::Type::UNIFIED);
        CHECK(l3 && !l3->inclusive,
              "cache falso: L3 Zen e vitima (EDX bit 0) — EDX bit 0 NAO significa inclusiva");
        cache::clear_fake_cpuid();
    }

    // ============================================================ 3. CPU antigo: folha 2 + outro fabricante
    {
        cpu::FakeLeaf t[8]{};
        const size_t n = build_old_leaf2(t);
        cpu::Features f{};
        CHECK(cpu::decode_fake(t, n, f), "cpu falso: tabela antiga decodifica");
        CHECK(f.vendor == cpu::Vendor::OTHER && kstd::streq(f.vendor_str, "CentaurHauls"),
              "cpu falso: fabricante desconhecido vira OTHER, sem presumir Intel/AMD");
        CHECK(f.family == 6 && f.model == 0x0F, "cpu falso: Core 2 familia 6, modelo 0x0F");
        // A matriz de gerações é por FABRICANTE: um CPU que se diz
        // "CentaurHauls" não é classificado como "Core 2" — Centaur não
        // tem matriz, então a resposta honesta é "desconhecido". O nome
        // "Core 2" para (Intel, 6, 0x0F) é testado direto na seção 4.
        CHECK(kstd::streq(f.generation, "desconhecido"),
              "cpu falso: fabricante sem matriz (Centaur) => geracao desconhecida, nunca presumida");
        CHECK(f.sse2 && !f.avx && !f.avx2 && !f.aes,
              "cpu falso: CPU antigo tem SSE2 mas nao AVX/AVX2/AES-NI (fallback escalar)");
        CHECK(!cpu::decode_fake(nullptr, 0, f) && !cpu::decode_fake(t, 0, f),
              "cpu falso: tabela vazia/nula nao decodifica");

        install_fake(t, n);
        cache::detect();
        const cache::CacheTopology& top = cache::topology();
        CHECK(top.detected && top.source == cache::Source::LEAF2,
              "cache falso: CPU antigo detectado pela folha 2 (fallback)");
        CHECK(cache::l1d_size() == 32u * 1024u && cache::l2_size() == 2u * 1024u * 1024u &&
                  cache::l3_size() == 16u * 1024u * 1024u,
              "cache falso: folha 2 da L1d 32 KiB, L2 2 MiB, L3 16 MiB");
        CHECK(cache::shared_cores(3) == 0, "cache falso: folha 2 nao informa shared_cores");
        cache::clear_fake_cpuid();

        // Fonte falsa sem nenhuma folha: nada é detectado, nada é inventado.
        cpu::FakeLeaf empty[1]{};
        install_fake(empty, 0);
        cache::detect();
        CHECK(!cache::topology().detected && cache::cache_line_size() == 64,
              "cache falso: sem folhas, topologia nao detectada e linha padrao 64 B");
        cache::clear_fake_cpuid();
    }

    // ============================================================ 4. Matriz de gerações (tabela, sem host)
    {
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 15, 0), "Pentium 4 (NetBurst)"),
              "geracao: Intel familia 15 = Pentium 4 (NetBurst)");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x0F), "Core 2"),
              "geracao: Intel 0x0F = Core 2");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x1A), "Nehalem"),
              "geracao: Intel 0x1A = Nehalem");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x2A), "Sandy Bridge"),
              "geracao: Intel 0x2A = Sandy Bridge");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x3A), "Ivy Bridge"),
              "geracao: Intel 0x3A = Ivy Bridge");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x7D), "Ice Lake"),
              "geracao: Intel 0x7D = Ice Lake");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x8C), "Tiger Lake"),
              "geracao: Intel 0x8C = Tiger Lake");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x8F), "Sapphire Rapids"),
              "geracao: Intel 0x8F = Sapphire Rapids");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xAA), "Meteor Lake"),
              "geracao: Intel 0xAA = Meteor Lake");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xBD), "Lunar Lake"),
              "geracao: Intel 0xBD = Lunar Lake");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xC5), "Arrow Lake"),
              "geracao: Intel 0xC5 = Arrow Lake");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xFF), "desconhecido"),
              "geracao: Intel modelo fora da tabela = desconhecido");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 15, 0), "Athlon 64 / Opteron (K8)"),
              "geracao: AMD familia 15 = Athlon 64 (K8)");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 16, 0), "Phenom (K10)"),
              "geracao: AMD familia 16 = Phenom (K10)");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 20, 0), "Bobcat"),
              "geracao: AMD familia 20 = Bobcat");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 21, 0x02), "Bulldozer"),
              "geracao: AMD familia 21 modelo 0x02 = Bulldozer");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 21, 0x12), "Piledriver"),
              "geracao: AMD familia 21 modelo 0x12 = Piledriver");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 22, 0), "Jaguar / Puma"),
              "geracao: AMD familia 22 = Jaguar / Puma");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 23, 0x01), "Zen"),
              "geracao: AMD familia 23 modelo 0x01 = Zen");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 23, 0x18), "Zen+"),
              "geracao: AMD familia 23 modelo 0x18 = Zen+");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 23, 0x31), "Zen 2"),
              "geracao: AMD familia 23 modelo 0x31 = Zen 2");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x01), "Zen 3"),
              "geracao: AMD familia 25 modelo 0x01 = Zen 3 (Milan)");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x10), "Zen 4"),
              "geracao: AMD familia 25 modelo 0x10 = Zen 4 (Genoa)");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x21), "Zen 3"),
              "geracao: AMD familia 25 modelo 0x21 = Zen 3 (Vermeer, 5950X)");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x50), "Zen 3"),
              "geracao: AMD familia 25 modelo 0x50 = Zen 3 (Cezanne)");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x30), "desconhecido"),
              "geracao: AMD familia 25 modelo 0x30 sem produto conhecido = desconhecido");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x44), "Zen 3+"),
              "geracao: AMD familia 25 modelo 0x44 = Zen 3+");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 26, 17), "Zen 5"),
              "geracao: AMD familia 26 modelo 17 = Zen 5");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 26, 0x30), "desconhecido"),
              "geracao: AMD familia 26 modelo 0x30 fora da tabela = desconhecido");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 99, 0), "desconhecido"),
              "geracao: AMD familia 99 fora da tabela = desconhecido");
        CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::UNKNOWN, 6, 0x3C), "desconhecido"),
              "geracao: fabricante desconhecido = desconhecido");
    }

    // ============================================================ 5. ARM64: CTR / CLIDR / CCSIDR (puro)
    {
        uint32_t dmin = 0, imin = 0;
        CHECK(cache::parse_ctr(0x40004u, dmin, imin) && dmin == 64 && imin == 64,
              "arm64: CTR com DminLine/IminLine 4 => linhas de 64 B");
        CHECK(cache::parse_ctr((3u << 16) | 3u, dmin, imin) && dmin == 32 && imin == 32,
              "arm64: CTR com DminLine/IminLine 3 => linhas de 32 B");
        CHECK(!cache::parse_ctr((7u << 16) | 4u, dmin, imin),
              "arm64: CTR com DminLine 7 (> 128 B) e invalido");
        uint8_t ctype[4]{};
        const uint64_t clidr = 3u | (4u << 3) | (4u << 6);  // L1 separado, L2/L3 unificados (Ctype1 = bits [2:0])
        CHECK(cache::parse_clidr(clidr, ctype) && ctype[1] == 3 && ctype[2] == 4 && ctype[3] == 4,
              "arm64: CLIDR le L1 separado, L2 e L3 unificados");
        CHECK(!cache::parse_clidr(0, ctype), "arm64: CLIDR zerado nao tem nenhum nivel");
        // CCSIDR de uma L1d Cortex-A76: 64 KiB, 4 vias, linha 64 B, 256 conjuntos.
        const uint32_t ccsidr_l1d = 2u | (3u << 3) | (255u << 13);
        cache::CacheLevel lv{};
        CHECK(cache::parse_ccsidr(ccsidr_l1d, 1, cache::Type::DATA, lv) && lv.valid &&
                  lv.size_bytes == 64u * 1024u && lv.ways == 4 && lv.line_size == 64 && lv.sets == 256,
              "arm64: CCSIDR L1d 64 KiB, 4 vias, linha 64 B, 256 conjuntos");
        CHECK(!cache::parse_ccsidr(0, 1, cache::Type::DATA, lv),
              "arm64: CCSIDR zerado e rejeitado");
        CHECK(!cache::parse_ccsidr(ccsidr_l1d, 4, cache::Type::DATA, lv),
              "arm64: CCSIDR com nivel 4 e rejeitado (so L1..L3)");
        // Topologia completa sintética, na ordem L1i, L1d, L2, L3 (CLIDR
        // separado em L1: instrução primeiro, depois dados).
        const uint32_t ccsidr_l1i = 2u | (7u << 3) | (63u << 13);    // L1i 32 KiB, 8 vias
        const uint32_t ccsidr_l2 = 2u | (7u << 3) | (1023u << 13);  // L2 512 KiB, 8 vias
        const uint32_t ccsidr_l3 = 2u | (15u << 3) | (2047u << 13); // L3 2 MiB, 16 vias
        const uint32_t ccs[4] = {ccsidr_l1i, ccsidr_l1d, ccsidr_l2, ccsidr_l3};
        cache::CacheTopology t{};
        CHECK(cache::decode_arm64_topology(0x40004u, clidr, ccs, 4, t) && t.detected &&
                  t.source == cache::Source::ARM64_CCSIDR,
              "arm64: decode_arm64_topology monta L1i/L1d/L2/L3 com fonte CCSIDR");
        // Confere pelos níveis da topologia LOCAL (não a global).
        bool ok_l1d = false, ok_l2 = false, ok_l3 = false;
        for (uint32_t i = 0; i < t.count; ++i) {
            if (t.levels[i].level == 1 && t.levels[i].type == cache::Type::DATA)
                ok_l1d = t.levels[i].size_bytes == 64u * 1024u;
            if (t.levels[i].level == 2) ok_l2 = t.levels[i].size_bytes == 512u * 1024u;
            if (t.levels[i].level == 3) ok_l3 = t.levels[i].size_bytes == 2u * 1024u * 1024u;
        }
        CHECK(ok_l1d && ok_l2 && ok_l3, "arm64: topologia local tem L1d 64 KiB, L2 512 KiB, L3 2 MiB");
        CHECK(t.line_hint == 64, "arm64: CTR da pista de linha 64 B na topologia");
        cache::CacheTopology t0{};
        CHECK(!cache::decode_arm64_topology(0x40004u, 0, ccs, 4, t0) && !t0.detected,
              "arm64: CLIDR zerado nao monta topologia (nada inventado)");
    }

    // ============================================================ 6. Despacho por recursos
    {
        cpu::Features none{};
        CHECK(dispatch::best_simd_path(none) == dispatch::SimdPath::SCALAR,
              "despacho: sem recursos, o melhor caminho SIMD e escalar");
        CHECK(dispatch::select_memcpy_path(none, 4096) == dispatch::MemcpyPath::SCALAR,
              "despacho: sem SSE2, memcpy e escalar");
        CHECK(dispatch::select_aes_path(none) == dispatch::AesPath::SCALAR &&
                  dispatch::select_sha_path(none) == dispatch::ShaPath::SCALAR,
              "despacho: sem AES/SHA, criptografia e escalar");
        CHECK(!dispatch::can_use_avx512(none), "despacho: AVX-512 nunca usavel (nem sem recursos)");
        cpu::Features sse{};
        sse.sse2 = true;
        CHECK(dispatch::best_simd_path(sse) == dispatch::SimdPath::SSE2, "despacho: SSE2 sozinho => SSE2");
        sse.sse41 = true;
        CHECK(dispatch::best_simd_path(sse) == dispatch::SimdPath::SSE41, "despacho: SSE4.1 => SSE4.1");
        sse.avx = true;
        CHECK(dispatch::best_simd_path(sse) == dispatch::SimdPath::AVX, "despacho: AVX => AVX");
        sse.avx2 = true;
        CHECK(dispatch::best_simd_path(sse) == dispatch::SimdPath::AVX2, "despacho: AVX2 => AVX2");
        // AVX2 sem AVX ativo não conta (XCR0 sem AVX): cai para SSE4.1.
        cpu::Features noavx{};
        noavx.sse2 = true; noavx.sse41 = true; noavx.avx2 = true;
        CHECK(dispatch::best_simd_path(noavx) == dispatch::SimdPath::SSE41,
              "despacho: AVX2 com AVX inativo nao e usado (cai para SSE4.1)");
        // ERMS só acima de rep_min.
        cpu::Features erms{};
        erms.sse2 = true; erms.avx2 = true; erms.avx = true; erms.erms = true;
        CHECK(dispatch::select_memcpy_path(erms, 4096, 512) == dispatch::MemcpyPath::ERMS,
              "despacho: ERMS acima de rep_min vence AVX2 em memcpy grande");
        CHECK(dispatch::select_memcpy_path(erms, 100, 512) == dispatch::MemcpyPath::AVX2,
              "despacho: abaixo de rep_min, memcpy usa AVX2, nao ERMS");
        cpu::Features aes{};
        aes.aes = true;
        CHECK(dispatch::select_aes_path(aes) == dispatch::AesPath::AES_NI, "despacho: AES-NI quando a flag existe");
        cpu::Features arm{};
        arm.arm_aes = true; arm.arm_sha2 = true; arm.crc32 = true;
        CHECK(dispatch::select_aes_path(arm) == dispatch::AesPath::ARM_AES, "despacho: ARM AES quando a flag existe");
        CHECK(dispatch::select_sha_path(arm) == dispatch::ShaPath::ARM_SHA2, "despacho: ARM SHA2 quando a flag existe");
        CHECK(dispatch::select_crc_path(arm) == dispatch::CrcPath::ARM_CRC32, "despacho: ARM CRC32 quando a flag existe");
        cpu::Features sha{};
        sha.sha = true; sha.sse42 = true;
        CHECK(dispatch::select_sha_path(sha) == dispatch::ShaPath::SHA_NI, "despacho: SHA-NI quando a flag existe");
        CHECK(dispatch::select_crc_path(sha) == dispatch::CrcPath::SSE42_CRC32, "despacho: SSE4.2 traz CRC32");
        char buf[256];
        CHECK(dispatch::format_dispatch(buf, sizeof(buf), erms) &&
                  kstd::contains(buf, "ERMS") && kstd::contains(buf, "AVX512F desativado"),
              "despacho: relatorio em pt-BR traz o caminho e a trava do AVX-512");
    }

    // ============================================================ 7. Alocador consciente de cache
    {
        // Sem topologia detectada (linha 64 B padrão): bloco de 32 KiB.
        {
            cpu::FakeLeaf empty[1]{};
            install_fake(empty, 0);
            cache::detect();
        }
        CHECK(cache::l2_size() == 0, "alocador: sem deteccao, L2 e 0");
        cache::clear_fake_cpuid();
        CHECK(cache_alloc::memcpy_block_size() == 32768,
              "alocador: sem L2 detectada, bloco de memcpy e 32 KiB");
        // Arena sobre um buffer estático.
        alignas(128) static uint8_t raw[4096];
        for (size_t i = 0; i < sizeof(raw); ++i) raw[i] = 0;
        cache_alloc::Arena ar{};
        ar.init(raw, sizeof(raw));
        void* p1 = ar.alloc(100);
        void* p2 = ar.alloc(100);
        CHECK(p1 != nullptr && p2 != nullptr && p1 != p2,
              "alocador: Arena devolve dois blocos distintos");
        CHECK(cache::is_cache_aligned(p1) && cache::is_cache_aligned(p2),
              "alocador: blocos da Arena sao alinhados a linha de cache");
        CHECK(reinterpret_cast<uintptr_t>(p2) - reinterpret_cast<uintptr_t>(p1) == 128,
              "alocador: dois blocos de 100 B ocupam 128 B cada (arredondados a linha)");
        CHECK(ar.used_bytes() == 256, "alocador: Arena soma 256 B usados apos dois blocos de 100 B");
        CHECK(ar.alloc(sizeof(raw)) == nullptr, "alocador: Arena devolve nullptr quando nao cabe");
        CHECK(ar.alloc(0) == nullptr, "alocador: Arena devolve nullptr para tamanho 0");
        ar.reset();
        CHECK(ar.used_bytes() == 0 && ar.alloc(64) != nullptr, "alocador: reset() devolve tudo");
        // Slots por CPU: um por linha, sem false sharing.
        alignas(128) static uint8_t slots_raw[2048];
        cache_alloc::PerCpuSlot<uint64_t, 16> slots{};
        slots.init(slots_raw, sizeof(slots_raw));
        CHECK(slots.ready() && slots.stride == 64, "alocador: PerCpuSlot tem stride de 64 B (linha padrao)");
        const size_t needed = cache_alloc::PerCpuSlot<uint64_t, 16>::needed_bytes();
        CHECK(needed == 1024, "alocador: 16 slots de uint64_t precisam de 1024 B");
        uint64_t* s0 = slots.get(0);
        uint64_t* s1 = slots.get(1);
        CHECK(s0 && s1 && reinterpret_cast<uintptr_t>(s1) - reinterpret_cast<uintptr_t>(s0) == 64,
              "alocador: slots de CPUs vizinhas ficam em linhas de cache distintas");
        CHECK(slots.get(16) == nullptr, "alocador: slot fora do intervalo e nullptr");
        *s0 = 42; *s1 = 7;
        CHECK(*slots.get(0) == 42 && *slots.get(1) == 7, "alocador: slots guardam valores independentes");
    }

    // ============================================================ 8. Escalonador consciente de cache
    {
        CHECK(cache::log2_ceil_u32(1) == 0 && cache::log2_ceil_u32(2) == 1 &&
                  cache::log2_ceil_u32(3) == 2 && cache::log2_ceil_u32(4) == 2 &&
                  cache::log2_ceil_u32(5) == 3 && cache::log2_ceil_u32(8) == 3,
              "escalonador: log2_ceil (1->0, 3->2, 5->3, 8->3)");
        CHECK(cache::share_group_id(7, 8) == 0 && cache::share_group_id(8, 8) == 1 &&
                  cache::share_group_id(15, 8) == 1 && cache::share_group_id(16, 8) == 2,
              "escalonador: ShareId = APIC ID >> log2(shared_logical)");
        CHECK(cache::share_group_id(5, 1) == 5 && cache::share_group_id(5, 0) == 5,
              "escalonador: sem compartilhamento, cada nucleo e seu proprio grupo");
        CHECK(cache::same_l3_group(0, 7, 8) && !cache::same_l3_group(0, 8, 8),
              "escalonador: APIC 0 e 7 dividem L3 (8 logicos); 0 e 8 nao");
        CHECK(cache::same_l3_group(3, 3, 1) && !cache::same_l3_group(3, 4, 1),
              "escalonador: com 1 logico por L3, so o mesmo nucleo compartilha");
        // Grain: 1000 linhas, 4 workers, elemento de 8 B => base 250,
        // arredondado para multiplo de 8 linhas (64 B / 8 B) = 256.
        CHECK(cache_sched::grain_for_parallel(1000, 4, 8) == 256,
              "escalonador: grain 1000/4 com elem 8 B e 256 linhas (multiplo da linha)");
        CHECK(cache_sched::grain_for_parallel(10, 4, 8) == 8,
              "escalonador: grain 10/4 arredonda para 8 linhas");
        CHECK(cache_sched::grain_for_parallel(0, 4, 8) == 1 &&
                  cache_sched::grain_for_parallel(100, 1, 8) == 100,
              "escalonador: grain minimo 1; com 1 worker, grain = n");
        // Preferência: mesmo núcleo > mesmo grupo L3 > outro grupo.
        const uint32_t cands[3] = {8, 0, 9};
        CHECK(cache_sched::prefer_cpu(0, cands, 3, 8) == 1,
              "escalonador: prefer_cpu escolhe o mesmo nucleo (APIC 0)");
        const uint32_t cands2[2] = {9, 8};
        CHECK(cache_sched::prefer_cpu(0, cands2, 2, 8) == 0,
              "escalonador: empate (nenhum no grupo L3 do nucleo 0) => primeiro candidato");
        CHECK(cache_sched::prefer_cpu(0, nullptr, 0, 8) == -1,
              "escalonador: sem candidatos, prefer_cpu devolve -1");
        // Contador por CPU: slots em linhas distintas, soma correta.
        cache_sched::PerCpuCounter cnt{};
        CHECK(sizeof(cnt.slots[0]) == 64 && alignof(cache_sched::PerCpuCounter) == 64,
              "escalonador: PerCpuCounter tem slots de 64 B, sem false sharing");
        cnt.add(0, 5); cnt.add(3, 7); cnt.add(3, 1);
        CHECK(cnt.get(0) == 5 && cnt.get(3) == 8 && cnt.total() == 13,
              "escalonador: PerCpuCounter soma por CPU e total");
        cnt.reset();
        CHECK(cnt.total() == 0, "escalonador: PerCpuCounter reset zera tudo");
    }

    // ============================================================ 9. soc::tune() a partir da cache
    {
        CHECK(cache_tune::prefetch_for_line(32) == 128 &&
                  cache_tune::prefetch_for_line(64) == 256 &&
                  cache_tune::prefetch_for_line(128) == 512,
              "tune: prefetch = 4 linhas (32->128, 64->256, 128->512)");
        CHECK(cache_tune::prefetch_for_line(16) == 128 && cache_tune::prefetch_for_line(256) == 512,
              "tune: prefetch limitado a [128, 512]");
        CHECK(cache_tune::rep_min_for(true, 0) == 64 &&
                  cache_tune::rep_min_for(false, 1024 * 1024) == 256 &&
                  cache_tune::rep_min_for(false, 0) == 512,
              "tune: rep_min 64 com FSRM, 256 com L2 grande, 512 nos demais");
        // Com a topologia falsa do Haswell (L2 256 KiB, linha 64 B):
        cpu::FakeLeaf t[32]{};
        const size_t n = build_intel_haswell(t);
        install_fake(t, n);
        cache_tune::configure_from_detected(soc::CoreClass::MID, false, false, 0);
        CHECK(soc::tune().prefetch == 256 && soc::tune().rep_min == 512,
              "tune: Haswell (L2 256 KiB) => prefetch 256 B, rep_min 512");
        CHECK(cache_tune::memcpy_block_size() == 65536,
              "tune: Haswell (L2 256 KiB) => bloco de memcpy 64 KiB (L2/4)");
        char buf[256];
        CHECK(cache_tune::format_tune(buf, sizeof(buf)) && kstd::contains(buf, "L1d") &&
                  kstd::contains(buf, "prefetch 256"),
              "tune: relatorio em pt-BR traz L1d e prefetch");
        // Com a topologia falsa do Zen 3 (L2 512 KiB): rep_min cai para 256.
        cpu::FakeLeaf tz[32]{};
        const size_t nz = build_amd_zen3(tz);
        install_fake(tz, nz);
        cache_tune::configure_from_detected(soc::CoreClass::BIG, false, false, 0);
        CHECK(soc::tune().prefetch == 256 && soc::tune().rep_min == 256,
              "tune: Zen 3 (L2 512 KiB) => prefetch 256 B, rep_min 256");
        // Sem detecção: padrão seguro (prefetch 256, rep_min 512).
        cpu::FakeLeaf empty[1]{};
        install_fake(empty, 0);
        cache_tune::configure_from_detected(soc::CoreClass::UNKNOWN, false, false, 0);
        CHECK(soc::tune().prefetch == 256 && soc::tune().rep_min == 512,
              "tune: sem deteccao, prefetch 256 B e rep_min 512 (padrao seguro)");
        CHECK(cache_tune::format_tune(buf, sizeof(buf)) && kstd::contains(buf, "nao detectados"),
              "tune: sem deteccao, o relatorio diz que nao ha dados");
        cache::clear_fake_cpuid();
    }

    // ============================================================ 10. Detecção real + cruzamento com CPUID direto
#if defined(__x86_64__)
    {
        cache::clear_fake_cpuid();
        cpu::detect(false);  // hospedeiro: nunca tenta CR4/XSETBV (só ring 0)
        const cpu::Features& f = cpu::features();
        printf("  CPU do hospedeiro: %s | %s | %s\n", f.vendor_str, f.brand, f.summary);
        CHECK(f.vendor_str[0] != 0 && (f.vendor == cpu::Vendor::INTEL || f.vendor == cpu::Vendor::AMD ||
                                        f.vendor == cpu::Vendor::OTHER),
              "cpu real: vendor string lida da folha 0");
        CHECK(f.stepping <= 15, "cpu real: stepping em 0..15");
        CHECK(kstd::strlen(f.brand) > 0, "cpu real: brand string nao vazia");
        CHECK(kstd::streq(cpu::generation_name(f), f.generation),
              "cpu real: generation[] coerente com a matriz");
        CHECK(!f.avx512f, "cpu real: AVX512F usavel sempre desativado");
        if (f.avx2) CHECK(f.avx, "cpu real: AVX2 implica AVX");
        if (f.sse42) CHECK(f.sse41, "cpu real: SSE4.2 implica SSE4.1");

        // Cruzamento 1: decode_fake() com uma tabela montada a partir do
        // CPUID DIRETO do hospedeiro tem de devolver os MESMOS campos
        // que cpu::detect() acabou de preencher.
        cpu::FakeLeaf rt[24]{};
        size_t rn = 0;
        {
            uint32_t a, b, c, d;
            cpu::cpuid(0, 0, a, b, c, d);
            rt[rn++] = cpu::FakeLeaf{0, 0, a, b, c, d};
            cpu::cpuid(1, 0, a, b, c, d);
            rt[rn++] = cpu::FakeLeaf{1, 0, a, b, c, d};
            if (f.max_leaf >= 7) {
                cpu::cpuid(7, 0, a, b, c, d);
                rt[rn++] = cpu::FakeLeaf{7, 0, a, b, c, d};
            }
            if (f.max_leaf >= 0xD) {
                cpu::cpuid(0xD, 1, a, b, c, d);
                rt[rn++] = cpu::FakeLeaf{0xD, 1, a, b, c, d};
            }
            cpu::cpuid(0x80000000, 0, a, b, c, d);
            rt[rn++] = cpu::FakeLeaf{0x80000000u, 0, a, b, c, d};
            if (f.max_ext_leaf >= 0x80000001) {
                cpu::cpuid(0x80000001, 0, a, b, c, d);
                rt[rn++] = cpu::FakeLeaf{0x80000001u, 0, a, b, c, d};
            }
            if (f.max_ext_leaf >= 0x80000004) {
                for (uint32_t leaf = 0x80000002; leaf <= 0x80000004; ++leaf) {
                    cpu::cpuid(leaf, 0, a, b, c, d);
                    rt[rn++] = cpu::FakeLeaf{leaf, 0, a, b, c, d};
                }
            }
            if (f.max_ext_leaf >= 0x80000007) {
                cpu::cpuid(0x80000007, 0, a, b, c, d);
                rt[rn++] = cpu::FakeLeaf{0x80000007u, 0, a, b, c, d};
            }
            if (f.max_ext_leaf >= 0x80000022) {
                cpu::cpuid(0x80000022, 0, a, b, c, d);
                rt[rn++] = cpu::FakeLeaf{0x80000022u, 0, a, b, c, d};
            }
        }
        cpu::Features fr{};
        uint32_t lo = 0, hi = 0;
        asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        CHECK(cpu::decode_fake(rt, rn, fr, (static_cast<uint64_t>(hi) << 32) | lo),
              "cpu real: decode_fake() com a tabela do CPUID direto decodifica");
        CHECK(fr.vendor == f.vendor && kstd::streq(fr.vendor_str, f.vendor_str) &&
                  fr.family == f.family && fr.model == f.model && fr.stepping == f.stepping,
              "cpu real: decode_fake() == detect() em vendor/familia/modelo/stepping");
        // Modelo efetivo pela regra correta (família BASE 6 ou 0xF usa o
        // modelo estendido): no hospedeiro AMD, família 26 e modelo 17.
        {
            uint32_t a, b, c, d;
            cpu::cpuid(1, 0, a, b, c, d);
            const uint32_t bf = (a >> 8) & 0xF, bm = (a >> 4) & 0xF;
            const uint32_t ef = (a >> 20) & 0xFF, em = (a >> 16) & 0xF;
            const uint32_t fam = bf == 0xF ? bf + ef : bf;
            const uint32_t mod = (bf == 6 || bf == 0xF) ? ((em << 4) | bm) : bm;
            CHECK(f.family == fam && f.model == mod && f.stepping == (a & 0xF),
                  "cpu real: familia/modelo/stepping iguais ao CPUID direto (modelo estendido pela familia BASE)");
        }
        CHECK(kstd::streq(fr.brand, f.brand) && kstd::streq(fr.generation, f.generation),
              "cpu real: decode_fake() == detect() em brand e geracao");
        CHECK(fr.sse2 == f.sse2 && fr.avx == f.avx && fr.avx2 == f.avx2 && fr.aes == f.aes &&
                  fr.sha == f.sha && fr.bmi1 == f.bmi1 && fr.bmi2 == f.bmi2 && fr.erms == f.erms &&
                  fr.fsrm == f.fsrm && fr.lzcnt == f.lzcnt && fr.topoext == f.topoext,
              "cpu real: decode_fake() == detect() nas flags principais");
        CHECK(fr.avx512f == f.avx512f && fr.avx512f_hw == f.avx512f_hw,
              "cpu real: decode_fake() == detect() no AVX512F (usavel e HW)");

        // Cruzamento 2: cache::detect() com CPUID falso montado a partir
        // do CPUID DIRETO tem de devolver a MESMA topologia que o detect()
        // real. As folhas 4 / 0x8000001D são lidas aqui com cache::cpuid().
        {
            cache::detect();  // real
            const uint32_t real_l1d = cache::l1d_size();
            const uint32_t real_l2 = cache::l2_size();
            const uint32_t real_l3 = cache::l3_size();
            const uint32_t real_line = cache::cache_line_size();
            const bool real_detected = cache::topology().detected;
            const cache::Source real_src = cache::topology().source;
            cpu::FakeLeaf ct[24]{};
            size_t cn = 0;
            uint32_t a, b, c, d;
            cache::cpuid(0, 0, a, b, c, d);
            ct[cn++] = cpu::FakeLeaf{0, 0, a, b, c, d};
            cache::cpuid(0x80000000, 0, a, b, c, d);
            ct[cn++] = cpu::FakeLeaf{0x80000000u, 0, a, b, c, d};
            // Copia as sub-folhas determinísticas até o tipo 0 (máx. 8).
            const uint32_t leaf = (f.vendor == cpu::Vendor::AMD) ? 0x8000001Du : 4u;
            for (uint32_t sub = 0; sub < 8; ++sub) {
                cache::cpuid(leaf, sub, a, b, c, d);
                ct[cn++] = cpu::FakeLeaf{leaf, sub, a, b, c, d};
                if ((a & 0x1F) == 0) break;
            }
            install_fake(ct, cn);
            cache::detect();
            CHECK(cache::topology().detected == real_detected &&
                      cache::topology().source == real_src,
                  "cache real: detect() com CPUID falso == detect() real (fonte e deteccao)");
            CHECK(cache::l1d_size() == real_l1d && cache::l2_size() == real_l2 &&
                      cache::l3_size() == real_l3 && cache::cache_line_size() == real_line,
                  "cache real: detect() com CPUID falso == detect() real (L1d/L2/L3/linha)");
            cache::clear_fake_cpuid();
            cache::detect();  // restaura a topologia real para o resto da suíte
        }

        // Invariantes da topologia REAL deste hospedeiro (sem valores fixos).
        if (cache::topology().detected) {
            CHECK(cache::l1d_size() > 0 && cache::l2_size() > 0, "cache real: L1d e L2 detectadas no host");
            CHECK(cache::l3_size() >= cache::l2_size() || cache::l3_size() == 0,
                  "cache real: L3 maior ou igual a L2 (quando presente)");
            char buf[1024];
            CHECK(cache::format_cache(buf, sizeof(buf)) && kstd::contains(buf, "L1"),
                  "cache real: relatorio em pt-BR traz os niveis");
            printf("%s", buf);
        } else {
            printf("  [SKIP] cache real: CPUID nao informou niveis neste host\n");
        }
    }
#else
    printf("  [SKIP] deteccao real de CPU/cache: hospedeiro sem x86_64 (validar em x86_64/QEMU)\n");
#endif

    cache::clear_fake_cpuid();
    printf("-- fim dos testes cache-cpu\n");
}
