// GiraOS Elite - Fase 1, Rodada 2 (P1/P2, parte B): Testes de rebase_virt (PMM,
// transicao higher-half) e poda de tabelas intermediarias vazias em unmap_page
// (VMM-07), x86_64 e ARM64.
// Compilacao:
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti
//       -fsanitize=address,undefined -fno-sanitize-recover=undefined
//       -I. tests/fase1_p1b_test.cpp -o build/host/fase1_p1b_test

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "kernel/pmm.hpp"
#include "kernel/vmm.hpp"

namespace {

int g_tests_run = 0;
int g_tests_passed = 0;
int g_tests_failed = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__,     \
                         #cond);                                                 \
            return false;                                                        \
        }                                                                        \
    } while (0)

#define RUN_TEST(fn)                                                             \
    do {                                                                         \
        ++g_tests_run;                                                           \
        if (fn()) {                                                              \
            ++g_tests_passed;                                                    \
            std::printf("[PASS] %s\n", #fn);                                     \
        } else {                                                                 \
            ++g_tests_failed;                                                    \
            std::printf("[FAIL] %s\n", #fn);                                     \
        }                                                                        \
    } while (0)

struct HostPmmFixture {
    void* arena = nullptr;
    size_t arena_bytes = 0;
    uint64_t phys_base = 0x10000000ULL; // 256 MiB fisico simulado
    pmm::PhysicalMemoryManager pmm_mgr{};

    bool init(size_t total_frames) {
        arena_bytes = total_frames * pmm::PAGE_SIZE;
        arena = std::aligned_alloc(pmm::PAGE_SIZE, arena_bytes);
        if (arena == nullptr) {
            return false;
        }
        std::memset(arena, 0xAA, arena_bytes);
        return pmm_mgr.init_raw(phys_base, arena_bytes, arena);
    }

    ~HostPmmFixture() {
        if (arena != nullptr) {
            std::free(arena);
            arena = nullptr;
        }
    }

    HostPmmFixture() = default;
    HostPmmFixture(const HostPmmFixture&) = delete;
    HostPmmFixture& operator=(const HostPmmFixture&) = delete;
};

// ============================================================================
// rebase_virt(): transicao higher-half do PMM
// ============================================================================

// Cenario higher-half simulado em host: a mesma RAM fisica (conteudo da arena)
// passa a ser acessada por outra base virtual (arena2 = copia byte a byte da
// arena1, como o kernel faria ao remapear as mesmas paginas fisicas no
// higher-half e remover o identity map). Sem rebase_virt(), o PMM continuaria
// apontando para a base antiga.
bool test_rebase_virt_higher_half_transition() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t free0 = fix.pmm_mgr.free_frames();

    // Aloca um frame e grava padrao via mapeamento atual (identity-map simulado)
    const uint64_t f1 = fix.pmm_mgr.alloc_frame(true);
    CHECK(f1 != 0ULL);
    uint8_t* v1 = static_cast<uint8_t*>(fix.pmm_mgr.phys_to_virt(f1));
    CHECK(v1 != nullptr);
    std::memset(v1, 0x5A, pmm::PAGE_SIZE);

    // Simula o remapeamento: copia integral da arena para uma segunda regiao
    // virtual (mesmo conteudo fisico, nova base virtual).
    void* arena2 = std::aligned_alloc(pmm::PAGE_SIZE, fix.arena_bytes);
    CHECK(arena2 != nullptr);
    std::memcpy(arena2, fix.arena, fix.arena_bytes);

    // Antes do rebase, o PMM ainda resolve para a base antiga.
    CHECK(fix.pmm_mgr.phys_to_virt(f1) == v1);
    CHECK(fix.pmm_mgr.virt_to_phys(arena2) == 0ULL);

    // Transicao higher-half: aponta o PMM para a nova base virtual.
    CHECK(fix.pmm_mgr.rebase_virt(arena2));

    // Apos o rebase, traducao, escrita e alocacao usam a nova base.
    uint8_t* v2 = static_cast<uint8_t*>(fix.pmm_mgr.phys_to_virt(f1));
    CHECK(v2 != nullptr);
    CHECK(v2 == static_cast<uint8_t*>(arena2) +
                   static_cast<size_t>(f1 - fix.phys_base));
    CHECK(v2[0] == 0x5A); // conteudo fisico preservado pelo remapeamento
    CHECK(fix.pmm_mgr.virt_to_phys(v2) == f1);
    CHECK(fix.pmm_mgr.virt_to_phys(v1) == 0ULL); // base antiga fora do mapa

    // Escrita via nova base e visivel no frame; alloc zero_via_virt usa nova base.
    std::memset(v2, 0x3C, pmm::PAGE_SIZE);
    const uint64_t f2 = fix.pmm_mgr.alloc_frame(true);
    CHECK(f2 != 0ULL);
    const uint8_t* v2b = static_cast<const uint8_t*>(fix.pmm_mgr.phys_to_virt(f2));
    CHECK(v2b != nullptr);
    for (size_t i = 0; i < pmm::PAGE_SIZE; ++i) {
        CHECK(v2b[i] == 0);
    }
    // O frame f2 zerado foi escrito na arena2 (nova base), nao na arena1:
    // arena2 tem zeros, arena1 mantem o padrao 0xAA do init.
    const size_t off2 = static_cast<size_t>(f2 - fix.phys_base);
    CHECK(static_cast<uint8_t*>(arena2)[off2] == 0);
    CHECK(static_cast<uint8_t*>(fix.arena)[off2] == 0xAA);

    // Liberacao apos rebase funciona e restaura contagem (metadados na nova base).
    CHECK(fix.pmm_mgr.free_frame(f1));
    CHECK(fix.pmm_mgr.free_frame(f2));
    CHECK(fix.pmm_mgr.free_frames() == free0);
    CHECK(fix.pmm_mgr.used_frames() == 0u);

    std::free(arena2);
    return true;
}

bool test_rebase_virt_rejects_invalid_args_and_preserves_state() {
    // Rebase antes de init: rejeitado.
    {
        pmm::PhysicalMemoryManager mgr;
        alignas(4096) static uint8_t buf[8192];
        CHECK(!mgr.rebase_virt(buf));
        CHECK(!mgr.is_initialized());
    }

    HostPmmFixture fix;
    CHECK(fix.init(64));
    const size_t free0 = fix.pmm_mgr.free_frames();
    const uint64_t f1 = fix.pmm_mgr.alloc_frame(true);
    CHECK(f1 != 0ULL);
    uint8_t* v1 = static_cast<uint8_t*>(fix.pmm_mgr.phys_to_virt(f1));
    CHECK(v1 != nullptr);
    std::memset(v1, 0x77, pmm::PAGE_SIZE);

    // nullptr rejeitado.
    CHECK(!fix.pmm_mgr.rebase_virt(nullptr));
    // Base desalinhada rejeitada.
    CHECK(!fix.pmm_mgr.rebase_virt(static_cast<uint8_t*>(fix.arena) + 1));
    CHECK(!fix.pmm_mgr.rebase_virt(static_cast<uint8_t*>(fix.arena) + 0x1001));
    // Base com wraparound de uintptr_t rejeitada (span nao cabe).
    const uintptr_t near_top = ~static_cast<uintptr_t>(0) - 0x0FFFULL;
    CHECK(!fix.pmm_mgr.rebase_virt(reinterpret_cast<void*>(near_top & ~0xFFFULL)));

    // Estado preservado apos todas as rejeicoes: traducao e alocacao intactas.
    CHECK(fix.pmm_mgr.phys_to_virt(f1) == v1);
    CHECK(fix.pmm_mgr.virt_to_phys(v1) == f1);
    CHECK(static_cast<uint8_t*>(fix.pmm_mgr.phys_to_virt(f1))[0] == 0x77);
    CHECK(fix.pmm_mgr.free_frames() == free0 - 1u);
    CHECK(fix.pmm_mgr.free_frame(f1));
    CHECK(fix.pmm_mgr.free_frames() == free0);

    // Rebase para a MESMA base e no-op valido.
    CHECK(fix.pmm_mgr.rebase_virt(fix.arena));
    CHECK(fix.pmm_mgr.phys_to_virt(f1) ==
          static_cast<uint8_t*>(fix.arena) + static_cast<size_t>(f1 - fix.phys_base));
    return true;
}

bool test_rebase_virt_inline_backed_rejected() {
    // PMM com metadados inline (init_raw sem virt_base): nao ha mapeamento
    // virtual a rebasar; rebase deve ser rejeitado, sem corromper o estado.
    pmm::PhysicalMemoryManager mgr;
    CHECK(mgr.init_raw(0x20000000ULL, 64 * pmm::PAGE_SIZE, nullptr));
    CHECK(mgr.phys_to_virt(0x20000000ULL) == nullptr);
    const uint64_t f1 = mgr.alloc_frame();
    CHECK(f1 != 0ULL);
    alignas(4096) static uint8_t buf[4096];
    CHECK(!mgr.rebase_virt(buf));
    CHECK(mgr.ref_count(f1) == 1u);
    CHECK(mgr.free_frame(f1));
    return true;
}

// ============================================================================
// VMM-07: poda de tabelas intermediarias vazias em unmap_page()
// ============================================================================

bool test_vmm07_x86_prune_empty_tables_on_unmap() {
    HostPmmFixture fix;
    CHECK(fix.init(512));
    const size_t free0 = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::X86_64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);
    CHECK(space.table_frames() == 1u); // so a raiz

    // 3 paginas em 3 PTs distintos sob o mesmo PD.
    const uint64_t vas[3] = {0x40000000ULL, 0x40200000ULL, 0x40400000ULL};
    uint64_t frames[3] = {};
    for (int i = 0; i < 3; ++i) {
        frames[i] = fix.pmm_mgr.alloc_frame(true);
        CHECK(frames[i] != 0ULL);
        CHECK(space.map_page(vas[i], frames[i],
                             vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    }
    CHECK(space.table_frames() == 6u); // raiz + PDPT + PD + 3 PTs
    CHECK(space.mapped_pages() == 3u);

    // Unmap em massa: cada PT esvaziado e podado; o PD e o PDPT esvaziam em
    // cascata e tambem sao podados; resta so a raiz.
    for (int i = 0; i < 3; ++i) {
        uint64_t pa = 0;
        CHECK(space.unmap_page(vas[i], &pa) == vmm::Status::OK);
        CHECK(pa == frames[i]);
        CHECK(fix.pmm_mgr.free_frame(frames[i]));
    }
    CHECK(space.mapped_pages() == 0u);
    CHECK(space.table_frames() == 1u); // so a raiz sobrevive
    // free0 foi capturado antes de space.init(): a raiz (1 frame) segue alocada.
    CHECK(fix.pmm_mgr.free_frames() == free0 - 1u);
    CHECK(fix.pmm_mgr.used_frames() == 1u);

    // W^X preservado apos poda (nenhuma pagina restante, 0 violacoes).
    size_t checked = 0, violations = 0;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 0u);
    CHECK(violations == 0u);

    space.destroy(true);
    CHECK(fix.pmm_mgr.free_frames() == free0);
    return true;
}

bool test_vmm07_x86_partial_prune_keeps_neighbors() {
    HostPmmFixture fix;
    CHECK(fix.init(512));
    const size_t free0 = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::X86_64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    // Duas paginas no MESMO PT + uma pagina em outro PT sob o mesmo PD.
    const uint64_t va_a = 0x40000000ULL; // PT 0x200, slot 0
    const uint64_t va_b = 0x40001000ULL; // PT 0x200, slot 1 (vizinha de va_a)
    const uint64_t va_c = 0x40200000ULL; // PT 0x201 (outro PT)
    const uint64_t fa = fix.pmm_mgr.alloc_frame(true);
    const uint64_t fb = fix.pmm_mgr.alloc_frame(true);
    const uint64_t fc = fix.pmm_mgr.alloc_frame(true);
    CHECK(fa && fb && fc);
    CHECK(space.map_page(va_a, fa, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_b, fb, vmm::PERM_READ | vmm::PERM_EXEC  | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_c, fc, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.table_frames() == 5u); // raiz + PDPT + PD + 2 PTs

    // Unmap de va_c: so o PT 0x201 e podado; PT 0x200 permanece (va_a/va_b vivas).
    uint64_t pa = 0;
    CHECK(space.unmap_page(va_c, &pa) == vmm::Status::OK);
    CHECK(pa == fc);
    CHECK(space.table_frames() == 4u);
    CHECK(space.mapped_pages() == 2u);

    // Vizinhas intactas: traducao, permissoes e W^X.
    uint64_t got = 0;
    uint32_t perms = 0;
    CHECK(space.translate(va_a, &got, &perms));
    CHECK(got == fa);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER));
    CHECK(space.translate(va_b, &got, &perms));
    CHECK(got == fb);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER));
    CHECK(!space.translate(va_c, &got));
    size_t checked = 0, violations = 0;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 2u);
    CHECK(violations == 0u);

    // Unmap de va_a: PT 0x200 ainda tem va_b -> nenhuma poda.
    CHECK(space.unmap_page(va_a, &pa) == vmm::Status::OK);
    CHECK(pa == fa);
    CHECK(space.table_frames() == 4u);
    CHECK(space.translate(va_b, &got, &perms));
    CHECK(got == fb);

    // Unmap de va_b: PT 0x200 esvazia -> podado; PD e PDPT esvaziam -> podados.
    CHECK(space.unmap_page(va_b, &pa) == vmm::Status::OK);
    CHECK(pa == fb);
    CHECK(space.table_frames() == 1u);
    CHECK(space.mapped_pages() == 0u);

    CHECK(fix.pmm_mgr.free_frame(fa));
    CHECK(fix.pmm_mgr.free_frame(fb));
    CHECK(fix.pmm_mgr.free_frame(fc));
    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == free0);
    return true;
}

bool test_vmm07_x86_prune_guard_and_remap_after_prune() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t free0 = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::X86_64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    // Pagina guarda ocupa folha (P=0, SW_GUARD): unmap deve podar o PT vazio.
    const uint64_t va_g = 0x50000000ULL;
    CHECK(space.map_page(va_g, 0, vmm::PERM_GUARD | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.table_frames() == 4u); // raiz + PDPT + PD + PT
    CHECK(space.mapped_pages() == 1u);
    CHECK(space.unmap_page(va_g) == vmm::Status::OK);
    CHECK(space.table_frames() == 1u);
    CHECK(space.mapped_pages() == 0u);

    // Remapear no MESMO VA apos a poda: tabelas sao recriadas do zero.
    const uint64_t f1 = fix.pmm_mgr.alloc_frame(true);
    CHECK(f1 != 0ULL);
    CHECK(space.map_page(va_g, f1, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.table_frames() == 4u);
    uint64_t got = 0;
    CHECK(space.translate(va_g, &got));
    CHECK(got == f1);
    CHECK(space.unmap_page(va_g) == vmm::Status::OK);
    CHECK(space.table_frames() == 1u);
    CHECK(fix.pmm_mgr.free_frame(f1));

    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == free0);
    return true;
}

bool test_vmm07_arm64_prune_empty_tables_on_unmap() {
    HostPmmFixture fix;
    CHECK(fix.init(512));
    const size_t free0 = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::ARM64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);
    CHECK(space.table_frames() == 1u);

    // 2 paginas em 2 L3 distintos sob o mesmo L2 (0x40000000 e 0x40200000).
    const uint64_t vas[2] = {0x40000000ULL, 0x40200000ULL};
    uint64_t frames[2] = {};
    for (int i = 0; i < 2; ++i) {
        frames[i] = fix.pmm_mgr.alloc_frame(true);
        CHECK(frames[i] != 0ULL);
        CHECK(space.map_page(vas[i], frames[i],
                             vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    }
    CHECK(space.table_frames() == 5u); // raiz + L1 + L2 + 2 L3

    for (int i = 0; i < 2; ++i) {
        uint64_t pa = 0;
        CHECK(space.unmap_page(vas[i], &pa) == vmm::Status::OK);
        CHECK(pa == frames[i]);
        CHECK(fix.pmm_mgr.free_frame(frames[i]));
    }
    CHECK(space.mapped_pages() == 0u);
    CHECK(space.table_frames() == 1u);
    // free0 foi capturado antes de space.init(): a raiz (1 frame) segue alocada.
    CHECK(fix.pmm_mgr.free_frames() == free0 - 1u);
    CHECK(fix.pmm_mgr.used_frames() == 1u);

    size_t checked = 0, violations = 0;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 0u);
    CHECK(violations == 0u);

    space.destroy(true);
    CHECK(fix.pmm_mgr.free_frames() == free0);
    return true;
}

bool test_vmm07_mass_unmap_returns_all_table_frames() {
    // Estresse da VMM-07: 600 paginas em varios PTs, unmap em massa devolve
    // 100% dos frames de tabelas (exceto a raiz) ao PMM.
    HostPmmFixture fix;
    CHECK(fix.init(2048));
    const size_t free0 = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::X86_64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    constexpr size_t NPAGES = 600;
    constexpr uint64_t VA_BASE = 0x0000004000000000ULL;
    uint64_t datas[NPAGES] = {};
    for (size_t i = 0; i < NPAGES; ++i) {
        datas[i] = fix.pmm_mgr.alloc_frame(false);
        CHECK(datas[i] != 0ULL);
        CHECK(space.map_page(VA_BASE + i * pmm::PAGE_SIZE, datas[i],
                             vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    }
    CHECK(space.mapped_pages() == NPAGES);
    const size_t tables_at_peak = space.table_frames();
    // 600 paginas = 2 PTs (512 + 88) sob 1 PD: raiz + PDPT + PD + 2 PTs = 5
    CHECK(tables_at_peak == 5u);
    const size_t free_at_peak = fix.pmm_mgr.free_frames();

    for (size_t i = 0; i < NPAGES; ++i) {
        uint64_t pa = 0;
        CHECK(space.unmap_page(VA_BASE + i * pmm::PAGE_SIZE, &pa) == vmm::Status::OK);
        CHECK(pa == datas[i]);
    }
    CHECK(space.mapped_pages() == 0u);
    CHECK(space.table_frames() == 1u);
    // Todos os frames de tabelas (4) voltaram; so os frames de dados seguem alocados.
    CHECK(fix.pmm_mgr.free_frames() == free_at_peak + (tables_at_peak - 1u));

    // Re-mapeia tudo no mesmo espaco apos a poda total: prova que a arvore
    // foi reconstruida corretamente e nao ha dangling.
    for (size_t i = 0; i < NPAGES; ++i) {
        CHECK(space.map_page(VA_BASE + i * pmm::PAGE_SIZE, datas[i],
                             vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    }
    CHECK(space.table_frames() == tables_at_peak);
    uint64_t got = 0;
    CHECK(space.translate(VA_BASE + 599 * pmm::PAGE_SIZE, &got));
    CHECK(got == datas[599]);
    size_t checked = 0, violations = 0;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == NPAGES);
    CHECK(violations == 0u);

    for (size_t i = 0; i < NPAGES; ++i) {
        CHECK(space.unmap_page(VA_BASE + i * pmm::PAGE_SIZE) == vmm::Status::OK);
        CHECK(fix.pmm_mgr.free_frame(datas[i]));
    }
    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == free0);
    return true;
}

} // namespace

int main() {
    std::printf("=== GiraOS Fase 1 R2-P1B: rebase_virt + VMM-07 poda em unmap ===\n");

    RUN_TEST(test_rebase_virt_higher_half_transition);
    RUN_TEST(test_rebase_virt_rejects_invalid_args_and_preserves_state);
    RUN_TEST(test_rebase_virt_inline_backed_rejected);

    RUN_TEST(test_vmm07_x86_prune_empty_tables_on_unmap);
    RUN_TEST(test_vmm07_x86_partial_prune_keeps_neighbors);
    RUN_TEST(test_vmm07_x86_prune_guard_and_remap_after_prune);
    RUN_TEST(test_vmm07_arm64_prune_empty_tables_on_unmap);
    RUN_TEST(test_vmm07_mass_unmap_returns_all_table_frames);

    std::printf("=== Resultado: %d/%d passaram (%d falhas) ===\n",
                g_tests_passed, g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? 0 : 1;
}
