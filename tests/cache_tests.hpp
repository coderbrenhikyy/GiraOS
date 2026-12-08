// Testes da topologia de caches (arch/cache.hpp), no estilo do host_sim:
// CHECK(cond, msg) e printf são fornecidos por quem inclui este arquivo
// (tests/host_sim.cpp, ou run_cache_tests.cpp aqui em impl-cache).
//
// Regras destes testes:
//   - NENHUM valor esperado fixo de tamanho de cache: a máquina de teste
//     varia (host, QEMU, bare metal). Só invariantes.
//   - A decodificação pura (parse_leaf4 / parse_leaf2_descriptor) é
//     testada com registradores sintéticos de valores conhecidos.
//   - A detecção real só é validada quando há CPUID; sem CPUID (ARM64
//     sem CLIDR, bare metal sem folha) o teste degrada para SKIP
//     documentado e NUNCA falha por dado ausente.
#include "../arch/cache.hpp"

namespace cache_t {
// Registradores sintéticos de uma folha determinística: L1d de 32 KiB,
// 8 vias, linha de 64 B, 64 conjuntos, inclusiva, compartilhada por
// 2 processadores lógicos (EAX[25:14] = 1) e 1 núcleo (EAX[31:26] = 0).
//   EAX: tipo 1 | nível 1<<5 | auto-init (bit 8) | inclusiva via EDX bit 1
//   EBX: (64-1) | (1-1)<<12 | (8-1)<<22 ; ECX: 64-1 ; EDX: bit 1.
constexpr uint32_t SYN_A = (1u) | (1u << 5) | (1u << 8) | (1u << 14);
constexpr uint32_t SYN_B = (64u - 1) | ((8u - 1) << 22);
constexpr uint32_t SYN_C = 64u - 1;
constexpr uint32_t SYN_D = (1u << 1);

bool is_pow2_u32(uint32_t v) { return v != 0 && (v & (v - 1)) == 0; }
}  // namespace cache_t

void test_cache() {
    using namespace cache_t;
    printf("-- Caches L1/L2/L3 (deteccao CPUID, alinhamento, prefetch, relatorio)\n");

    // ---- decodificação pura: folha determinística sintética ----
    {
        cache::CacheLevel lv{};
        CHECK(cache::parse_leaf4(SYN_A, SYN_B, SYN_C, SYN_D, lv),
              "cache: parse_leaf4 aceita sub-folha valida (L1d sintetica)");
        CHECK(lv.valid && lv.type == cache::Type::DATA && lv.level == 1,
              "cache: parse_leaf4 le tipo dados e nivel 1");
        CHECK(lv.size_bytes == 32u * 1024u && lv.ways == 8 && lv.line_size == 64 &&
                  lv.sets == 64 && lv.partitions == 1,
              "cache: parse_leaf4 calcula 32 KiB = 8 vias x 1 particao x 64 B x 64 conjuntos");
        CHECK(lv.size_bytes == lv.ways * lv.partitions * lv.line_size * lv.sets,
              "cache: parse_leaf4 mantem tamanho = vias x particoes x linha x conjuntos");
        CHECK(lv.shared_logical == 2 && lv.shared_cores == 0,
              "cache: parse_leaf4 nao preenche shared_cores (so quem chama, com o bit Intel, o faz)");
        CHECK(lv.inclusive && lv.self_initializing && !lv.fully_associative,
              "cache: parse_leaf4 le inclusiva (EDX bit 1), auto-init (EAX bit 8) e nao-associativa");
    }
    {
        cache::CacheLevel lv{};
        CHECK(!cache::parse_leaf4(0, 0, 0, 0, lv) && !lv.valid,
              "cache: parse_leaf4 rejeita tipo 0 (fim da lista de sub-folhas)");
        CHECK(!cache::parse_leaf4((4u << 5) | 1u, SYN_B, SYN_C, SYN_D, lv),
              "cache: parse_leaf4 rejeita nivel 4 (so existem L1..L3)");
        CHECK(!cache::parse_leaf4((1u) | (1u << 5), 0, 0, 0, lv),
              "cache: parse_leaf4 rejeita EBX/ECX zerados (tamanho 0)");
        // EDX bit 0 sozinho NÃO é inclusiva (é WBINVD não garantido).
        cache::CacheLevel lv2{};
        CHECK(cache::parse_leaf4(SYN_A, SYN_B, SYN_C, 1u, lv2) && !lv2.inclusive,
              "cache: EDX bit 0 nao significa inclusiva (bit 1 sim)");
    }

    // ---- decodificação pura: descritores da folha 2 ----
    {
        cache::CacheLevel lv{};
        CHECK(cache::parse_leaf2_descriptor(0x2C, lv) && lv.type == cache::Type::DATA &&
                  lv.level == 1 && lv.size_bytes == 32u * 1024u && lv.ways == 8 && lv.line_size == 64,
              "cache: folha 2: descritor 0x2C = L1d 32 KiB, 8 vias, linha 64 B");
        cache::CacheLevel l2{};
        CHECK(cache::parse_leaf2_descriptor(0x45, l2) && l2.level == 2 &&
                  l2.size_bytes == 2u * 1024u * 1024u && l2.ways == 4,
              "cache: folha 2: descritor 0x45 = L2 2 MiB, 4 vias");
        cache::CacheLevel l3{};
        CHECK(cache::parse_leaf2_descriptor(0x4D, l3) && l3.level == 3 &&
                  l3.size_bytes == 16u * 1024u * 1024u && l3.ways == 16,
              "cache: folha 2: descritor 0x4D = L3 16 MiB, 16 vias");
        cache::CacheLevel bad{};
        CHECK(!cache::parse_leaf2_descriptor(0x00, bad) &&
                  !cache::parse_leaf2_descriptor(0xFF, bad) &&
                  !cache::parse_leaf2_descriptor(0xFE, bad) &&
                  !cache::parse_leaf2_descriptor(0x51, bad),
              "cache: folha 2: 0x00/0xFF/desconhecido/TLB sao ignorados, nunca viram nivel");
        CHECK(l2.sets == l2.size_bytes / (l2.ways * l2.line_size) && l2.partitions == 1,
              "cache: folha 2: conjuntos derivados do tamanho anunciado");
    }

    // ---- formatação de tamanho (pura, sem hardware) ----
    {
        char b[32];
        CHECK(cache::format_size(b, sizeof(b), 512) && kstd::streq(b, "512 B"),
              "cache: format_size 512 B");
        CHECK(cache::format_size(b, sizeof(b), 48 * 1024) && kstd::streq(b, "48 KiB"),
              "cache: format_size 48 KiB");
        CHECK(cache::format_size(b, sizeof(b), 32u * 1024u * 1024u) && kstd::streq(b, "32 MiB"),
              "cache: format_size 32 MiB");
        CHECK(!cache::format_size(nullptr, 0, 64), "cache: format_size recusa buffer nulo");
    }

    // ---- alinhamento e alocador consciente de cache (sem hardware) ----
    {
        CHECK(cache::align_up(1, 64) == 64 && cache::align_up(64, 64) == 64 &&
                  cache::align_up(65, 64) == 128 && cache::align_up(0, 64) == 0,
              "cache: align_up arredonda para multiplo da linha");
        CHECK(cache::align_down(65, 64) == 64 && cache::align_down(63, 64) == 0,
              "cache: align_down trunca para multiplo da linha");
        CHECK(cache::is_power_of_two(64) && !cache::is_power_of_two(48) &&
                  !cache::is_power_of_two(0),
              "cache: is_power_of_two (64 sim, 48 e 0 nao)");
        // CacheAligned<T>: uma instância por linha de 128 B, sem false sharing.
        // [S-09] Antes era 64 B e o teste afirmava 64 B; com linha de 128 B
        // dois slots de 64 B dividiriam a linha.
        CHECK(sizeof(cache::CacheAligned<uint64_t>) % 128 == 0 &&
                  alignof(cache::CacheAligned<uint64_t>) == 128,
              "cache: CacheAligned<uint64_t> tem tamanho multiplo de 128 e alinhamento 128");
        cache::CacheAligned<uint64_t> arr[3];
        const uintptr_t a0 = reinterpret_cast<uintptr_t>(&arr[0]);
        const uintptr_t a1 = reinterpret_cast<uintptr_t>(&arr[1]);
        const uintptr_t a2 = reinterpret_cast<uintptr_t>(&arr[2]);
        CHECK(a0 % 128 == 0 && a1 % 128 == 0 && a2 % 128 == 0 && a1 - a0 == 128 && a2 - a1 == 128,
              "cache: tres CacheAligned seguidos ocupam tres linhas de 128 B distintas");
        CHECK(cache::cache_aligned_size(1) == 64 && cache::cache_aligned_size(65) == 128,
              "cache: cache_aligned_size arredonda para a linha (padrao 64 B sem deteccao)");
        // cache_aligned_ptr dentro de um buffer bruto.
        alignas(128) static uint8_t raw[512];
        for (size_t i = 0; i < sizeof(raw); ++i) raw[i] = 0;
        void* p = cache::cache_aligned_ptr(raw, sizeof(raw), 100);
        CHECK(p != nullptr && cache::is_cache_aligned(p) &&
                  reinterpret_cast<uintptr_t>(p) >= reinterpret_cast<uintptr_t>(raw) &&
                  reinterpret_cast<uintptr_t>(p) + 100 <=
                      reinterpret_cast<uintptr_t>(raw) + sizeof(raw),
              "cache: cache_aligned_ptr devolve ponteiro alinhado com 100 B livres dentro do buffer");
        CHECK(cache::cache_aligned_ptr(raw, sizeof(raw), sizeof(raw) + 1) == nullptr &&
                  cache::cache_aligned_ptr(raw, 32, 100) == nullptr &&
                  cache::cache_aligned_ptr(nullptr, 512, 100) == nullptr,
              "cache: cache_aligned_ptr devolve nullptr quando nao cabe");
        // Prefetch não falha (endereço válido; endereço nulo é ignorado).
        uint8_t buf[128];
        cache::prefetch0(buf);
        cache::prefetch_write(buf + 64);
        cache::prefetch0(nullptr);
        CHECK(true, "cache: prefetch0/prefetch_write executam sem falhar");
        // [cache-l1l2l3, Passo 7, H-07] icache_sync: o contador prova que
        // a funcao REAL roda no caminho de teste (um stub vazio nao
        // incrementaria nada); o buffer intacto prova que ela nao
        // corrompe memoria. O teste NAO prova o efeito do flush no
        // hardware: no host x86 sao clflush por linha + mfence (icache
        // coerente por arquitetura) e o efeito so seria observavel em
        // ARM64 nao-coerente ou QEMU.
        alignas(64) static uint8_t code_buf[256];
        for (size_t i = 0; i < sizeof(code_buf); ++i) code_buf[i] = static_cast<uint8_t>(i);
        const uint64_t ic0 = cache::icache_sync_count();
        cache::icache_sync(code_buf, sizeof(code_buf));
        cache::icache_sync(nullptr, 0);
        cache::icache_sync(code_buf, 0);
        CHECK(cache::icache_sync_count() == ic0 + 3,
              "cache: icache_sync executa no caminho real (contador +3, detecta stub vazio)");
        bool intact = true;
        for (size_t i = 0; i < sizeof(code_buf); ++i) intact = intact && code_buf[i] == static_cast<uint8_t>(i);
        CHECK(intact, "cache: icache_sync executa sem falhar nem modificar o buffer");
    }

    // ---- detecção real: só quando há CPUID; sem ele, SKIP ----
    if (!cache::cpuid_available()) {
        cache::detect();
        const cache::CacheTopology& t = cache::topology();
        printf("  [SKIP] cache: sem CPUID nesta arquitetura (fonte: %s) — topologia nao detectada, "
               "nada a validar; ver CTR_EL0/CLIDR_EL1 no ARM64\n",
               cache::source_name(t.source));
        CHECK(!t.detected, "cache: sem CPUID a topologia fica nao detectada (nunca inventada)");
        char buf[512];
        CHECK(cache::format_cache(buf, sizeof(buf)) && kstd::contains(buf, "nao detectados"),
              "cache: sem CPUID o relatorio diz que nao ha dados, sem inventar niveis");
        return;
    }

    cache::detect();
    const cache::CacheTopology& t = cache::topology();
    if (!t.detected) {
        // CPUID existe mas nenhuma folha informou caches (ex.: QEMU com
        // CPU genérica, ou folha 4 zerada sem folha AMD). Não é falha do
        // código: é dado ausente — degrada para SKIP documentado.
        printf("  [SKIP] cache: CPUID presente mas nenhuma folha informou niveis "
               "(fonte tentada: %s) — invariantes nao aplicaveis\n",
               cache::source_name(t.source));
        char buf[512];
        CHECK(cache::format_cache(buf, sizeof(buf)) && kstd::contains(buf, "nao detectados"),
              "cache: sem niveis informados o relatorio diz que nao ha dados");
        CHECK(cache::cache_line_size() == 64 && cache::l1d_size() == 0 && cache::l3_size() == 0,
              "cache: sem deteccao os helpers devolvem o padrao seguro (linha 64 B, tamanhos 0)");
        return;
    }

    // Invariantes sobre a topologia REAL desta máquina (sem valores fixos).
    CHECK(t.count >= 1 && t.count <= cache::MAX_LEVELS,
          "cache: ao menos um nivel detectado e no maximo 4 (L1d, L1i, L2, L3)");
    CHECK(t.source == cache::Source::LEAF4 || t.source == cache::Source::AMD_8000001D ||
              t.source == cache::Source::LEAF2,
          "cache: fonte da deteccao e uma folha CPUID conhecida");
    uint32_t prev_level_max = 0;
    uint8_t prev_level = 0;
    cache::Type prev_type = cache::Type::NONE;
    bool saw_l1d = false, saw_l2 = false, saw_l3 = false;
    for (uint32_t i = 0; i < t.count; ++i) {
        const cache::CacheLevel& lv = t.levels[i];
        CHECK(lv.valid && lv.level >= 1 && lv.level <= 3, "cache: nivel valido entre L1 e L3");
        // L1d e L1i têm o mesmo nível 1: a ordem é não-decrescente por
        // nível e o par (nível, tipo) não se repete.
        CHECK(lv.level >= prev_level && !(lv.level == prev_level && lv.type == prev_type),
              "cache: niveis em ordem nao decrescente, sem par (nivel, tipo) repetido");
        CHECK(lv.line_size >= 32 && lv.line_size <= 128 && is_pow2_u32(lv.line_size),
              "cache: linha de cada nivel entre 32 e 128 B e potencia de 2");
        CHECK(lv.size_bytes > 0 && lv.ways >= 1 && lv.sets >= 1 && lv.partitions >= 1,
              "cache: tamanho > 0, vias >= 1, conjuntos >= 1, particoes >= 1");
        CHECK(lv.size_bytes == lv.ways * lv.partitions * lv.line_size * lv.sets,
              "cache: tamanho = vias x particoes x linha x conjuntos em todos os niveis");
        CHECK(lv.shared_logical >= 1, "cache: ao menos 1 processador logico compartilha cada nivel");
        if (lv.level == 1 && lv.type == cache::Type::DATA) saw_l1d = true;
        if (lv.level == 2) saw_l2 = true;
        if (lv.level == 3) saw_l3 = true;
        // Tamanho não decresce com o nível: ao subir de nível, o tamanho
        // é maior ou igual ao maior tamanho do nível anterior
        // (L1 <= L2 <= L3 quando presentes; L1d e L1i não se comparam).
        if (lv.level > prev_level && prev_level != 0)
            CHECK(lv.size_bytes >= prev_level_max, "cache: tamanho nao decresce com o nivel (L1 <= L2 <= L3)");
        if (lv.level > prev_level) { prev_level_max = lv.size_bytes; prev_level = lv.level; }
        else if (lv.size_bytes > prev_level_max) prev_level_max = lv.size_bytes;
        prev_type = lv.type;
    }
    // Hierarquia mínima esperada num x86_64 real: L1d e L2 quase sempre existem.
    CHECK(saw_l1d, "cache: L1 de dados detectada neste host x86_64");
    CHECK(saw_l2, "cache: L2 detectada neste host x86_64");
    if (saw_l3)
        CHECK(cache::l3_size() >= cache::l2_size(), "cache: L3 presente e maior ou igual a L2");
    else
        printf("  [SKIP] cache: sem L3 informada por este host (invariante L3 nao aplicavel)\n");

    // Helpers coerentes com a topologia detectada.
    CHECK(cache::cache_line_size() >= 32 && cache::cache_line_size() <= 128 &&
              is_pow2_u32(cache::cache_line_size()),
          "cache: linha detectada entre 32 e 128 B e potencia de 2");
    const cache::CacheLevel* l1d = cache::find(1, cache::Type::DATA);
    CHECK(l1d && cache::cache_line_size() == l1d->line_size,
          "cache: cache_line_size e a linha da L1d detectada");
    CHECK(cache::l1d_size() > 0 && cache::l2_size() > 0,
          "cache: l1d_size() e l2_size() batem com a topologia");
    CHECK(cache::has_level(1) && cache::has_level(2),
          "cache: has_level confirma L1 e L2");
    CHECK(cache::largest_level() >= 2, "cache: maior nivel detectado e ao menos L2");
    CHECK(cache::shared_logical(1) >= 1 && cache::shared_logical(2) >= 1,
          "cache: shared_logical >= 1 nos niveis presentes");
    if (saw_l3)
        CHECK(cache::shared_logical(3) >= 1, "cache: shared_logical(3) >= 1 com L3 presente");
    else
        CHECK(cache::shared_logical(3) == 0, "cache: shared_logical(3) e 0 sem L3");
    // shared_cores só existe na folha 4 da Intel; na AMD/folha 2 é 0
    // (desconhecido) — e o teste aceita os dois, sem afirmar o que não foi lido.
    if (t.source == cache::Source::LEAF4)
        CHECK(cache::shared_cores(3) >= 1 || !saw_l3,
              "cache: folha 4 Intel informa shared_cores da L3");
    else
        CHECK(cache::shared_cores(1) == 0,
              "cache: fora da folha 4 Intel, shared_cores e 0 (desconhecido, nao 1)");

    // Relatório em pt-BR sobre a topologia REAL.
    {
        char buf[1024];
        CHECK(cache::format_cache(buf, sizeof(buf)), "cache: format_cache escreve o relatorio");
        CHECK(kstd::contains(buf, "L1") && kstd::contains(buf, "KiB") &&
                  kstd::contains(buf, "vias") && kstd::contains(buf, "Linha de cache"),
              "cache: relatorio em pt-BR traz niveis, tamanhos, vias e linha");
        printf("%s", buf);
        // Truncamento seguro: buffer minúsculo não estoura nem deixa sem NUL.
        char tiny[16];
        CHECK(cache::format_cache(tiny, sizeof(tiny)) && tiny[sizeof(tiny) - 1] == '\0',
              "cache: format_cache com buffer de 16 B termina em NUL sem estourar");
    }

    // detect() é idempotente: segunda chamada devolve a mesma topologia.
    {
        const uint32_t n0 = t.count;
        const uint32_t l1 = cache::l1d_size();
        cache::detect();
        CHECK(cache::topology().count == n0 && cache::l1d_size() == l1,
              "cache: segunda chamada a detect() devolve a mesma topologia");
    }
}
