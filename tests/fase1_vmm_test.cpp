// GiraOS Elite - Fase 1, Rodada 1: Testes RED->GREEN de VMM (x86_64 e ARM64) + W^X
// Compilacao:
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti
//       -fsanitize=address,undefined -fno-sanitize-recover=undefined
//       -I. tests/fase1_vmm_test.cpp -o build/host/fase1_vmm_test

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

struct TlbInvalidationProbe {
    size_t calls = 0;
    uint64_t last_vaddr = 0;
};

void record_tlb_invalidation(void* ctx, uint64_t vaddr) {
    auto* probe = static_cast<TlbInvalidationProbe*>(ctx);
    ++probe->calls;
    probe->last_vaddr = vaddr;
}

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

// Caminha manualmente na tabela de paginas de 4 niveis usando phys_to_virt do PMM
// para inspecionar/corromper o PTE folha bruto em testes RED->GREEN.
uint64_t* locate_raw_leaf_pte(pmm::PhysicalMemoryManager& pmm_mgr,
                              const vmm::VmmSpace& space,
                              uint64_t vaddr) {
    const uint64_t mask = (space.arch() == vmm::Arch::X86_64)
        ? vmm::X86_ADDR_MASK
        : vmm::A64_ADDR_MASK;
    uint64_t cur_phys = space.root_phys();
    if (cur_phys == 0ULL) {
        return nullptr;
    }
    for (uint8_t level = 0; level < 3u; ++level) {
        auto* tbl = static_cast<uint64_t*>(pmm_mgr.phys_to_virt(cur_phys));
        if (tbl == nullptr) {
            return nullptr;
        }
        const uint64_t entry = tbl[vmm::detail::level_index(vaddr, level)];
        if (space.arch() == vmm::Arch::X86_64) {
            if ((entry & vmm::X86_P) == 0ULL) {
                return nullptr;
            }
        } else {
            if ((entry & (vmm::A64_VALID | vmm::A64_TABLE_OR_PAGE)) !=
                (vmm::A64_VALID | vmm::A64_TABLE_OR_PAGE)) {
                return nullptr;
            }
        }
        cur_phys = entry & mask;
    }
    auto* leaf_tbl = static_cast<uint64_t*>(pmm_mgr.phys_to_virt(cur_phys));
    if (leaf_tbl == nullptr) {
        return nullptr;
    }
    return &leaf_tbl[vmm::detail::level_index(vaddr, 3u)];
}

// ============================================================================
// Testes x86_64
// ============================================================================

bool test_x86_process_isolation_and_translate() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t initial_free = fix.pmm_mgr.free_frames();
    CHECK(initial_free > 64);

    auto alloc = vmm::make_allocator(fix.pmm_mgr);
    vmm::VmmSpace space_a;
    vmm::VmmSpace space_b;

    CHECK(space_a.init(vmm::Arch::X86_64, alloc) == vmm::Status::OK);
    CHECK(space_b.init(vmm::Arch::X86_64, alloc) == vmm::Status::OK);
    CHECK(space_a.root_phys() != 0ULL);
    CHECK(space_b.root_phys() != 0ULL);
    CHECK(space_a.root_phys() != space_b.root_phys());
    CHECK(space_a.cr3_value() == (space_a.root_phys() & vmm::X86_ADDR_MASK));
    CHECK(space_b.cr3_value() == (space_b.root_phys() & vmm::X86_ADDR_MASK));
    CHECK(space_a.cr3_value() != space_b.cr3_value());

    const uint64_t shared_va = 0x0000004000000000ULL;
    const uint64_t frame_a = fix.pmm_mgr.alloc_frame(true);
    const uint64_t frame_b = fix.pmm_mgr.alloc_frame(true);
    CHECK(frame_a != 0ULL && frame_b != 0ULL && frame_a != frame_b);

    // Grava padroes distintos nos frames fisicos de A e B
    std::memset(fix.pmm_mgr.phys_to_virt(frame_a), 0xA1, pmm::PAGE_SIZE);
    std::memset(fix.pmm_mgr.phys_to_virt(frame_b), 0xB2, pmm::PAGE_SIZE);

    CHECK(space_a.map_page(shared_va, frame_a,
                           vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space_b.map_page(shared_va, frame_b,
                           vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);

    // Traducao 4 niveis com offset intra-pagina
    constexpr uint64_t kOff = 0x345ULL;
    uint64_t pa_a = 0, pa_b = 0;
    uint32_t perms_a = 0, perms_b = 0;
    uint64_t pte_a = 0, pte_b = 0;

    CHECK(space_a.translate(shared_va + kOff, &pa_a, &perms_a, &pte_a));
    CHECK(space_b.translate(shared_va + kOff, &pa_b, &perms_b, &pte_b));

    CHECK(pa_a == (frame_a | kOff));
    CHECK(pa_b == (frame_b | kOff));
    CHECK(pa_a != pa_b);
    CHECK(perms_a == (vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER));
    CHECK(perms_b == (vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER));

    // Confirma isolamento real dos conteudos fisicos
    auto* ptr_a = static_cast<uint8_t*>(fix.pmm_mgr.phys_to_virt(pa_a & ~vmm::PAGE_MASK));
    auto* ptr_b = static_cast<uint8_t*>(fix.pmm_mgr.phys_to_virt(pa_b & ~vmm::PAGE_MASK));
    CHECK(ptr_a[kOff] == 0xA1);
    CHECK(ptr_b[kOff] == 0xB2);

    // Verifica destruicao devolvendo 100% dos frames (tabelas + dados)
    space_a.destroy(true);
    space_b.destroy(true);
    CHECK(space_a.root_phys() == 0ULL);
    CHECK(space_b.root_phys() == 0ULL);
    CHECK(space_a.mapped_pages() == 0u);
    CHECK(space_a.table_frames() == 0u);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

bool test_x86_hw_pte_bits_and_guard() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::X86_64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    const uint64_t va_u_rw  = 0x0000000010000000ULL;
    const uint64_t va_u_rx  = 0x0000000010001000ULL;
    const uint64_t va_u_ro  = 0x0000000010002000ULL;
    const uint64_t va_u_grd = 0x0000000010003000ULL;
    const uint64_t va_k_rw  = 0xFFFF800000100000ULL;
    const uint64_t va_k_rx  = 0xFFFF800000101000ULL;

    const uint64_t f1 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f2 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f3 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f4 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f5 = fix.pmm_mgr.alloc_frame(true);
    CHECK(f1 && f2 && f3 && f4 && f5);

    CHECK(space.map_page(va_u_rw,  f1, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_u_rx,  f2, vmm::PERM_READ | vmm::PERM_EXEC  | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_u_ro,  f3, vmm::PERM_READ | vmm::PERM_USER)                   == vmm::Status::OK);
    CHECK(space.map_page(va_u_grd, 0,  vmm::PERM_GUARD | vmm::PERM_USER)                  == vmm::Status::OK);
    CHECK(space.map_page(va_k_rw,  f4, vmm::PERM_READ | vmm::PERM_WRITE)                  == vmm::Status::OK);
    CHECK(space.map_page(va_k_rx,  f5, vmm::PERM_READ | vmm::PERM_EXEC)                   == vmm::Status::OK);

    uint64_t pa = 0, pte = 0;
    uint32_t perms = 0;

    // User RW: P=1, RW=1, US=1, NX=1
    CHECK(space.translate(va_u_rw, &pa, &perms, &pte));
    CHECK(pa == f1);
    CHECK((pte & vmm::X86_P)  != 0ULL);
    CHECK((pte & vmm::X86_RW) != 0ULL);
    CHECK((pte & vmm::X86_US) != 0ULL);
    CHECK((pte & vmm::X86_NX) != 0ULL);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER));

    // User RX: P=1, RW=0, US=1, NX=0
    CHECK(space.translate(va_u_rx, &pa, &perms, &pte));
    CHECK(pa == f2);
    CHECK((pte & vmm::X86_P)  != 0ULL);
    CHECK((pte & vmm::X86_RW) == 0ULL);
    CHECK((pte & vmm::X86_US) != 0ULL);
    CHECK((pte & vmm::X86_NX) == 0ULL);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER));

    // User RO: P=1, RW=0, US=1, NX=1
    CHECK(space.translate(va_u_ro, &pa, &perms, &pte));
    CHECK(pa == f3);
    CHECK((pte & vmm::X86_P)  != 0ULL);
    CHECK((pte & vmm::X86_RW) == 0ULL);
    CHECK((pte & vmm::X86_US) != 0ULL);
    CHECK((pte & vmm::X86_NX) != 0ULL);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_USER));

    // User Guard: P=0, SW_GUARD=1, NX=1, translate retorna false
    CHECK(!space.translate(va_u_grd, &pa, &perms, &pte));
    CHECK((pte & vmm::X86_P)        == 0ULL);
    CHECK((pte & vmm::X86_SW_GUARD) != 0ULL);
    CHECK((pte & vmm::X86_NX)       != 0ULL);
    CHECK(perms == (vmm::PERM_GUARD | vmm::PERM_USER));

    // Kernel RW: P=1, RW=1, US=0, NX=1
    CHECK(space.translate(va_k_rw, &pa, &perms, &pte));
    CHECK(pa == f4);
    CHECK((pte & vmm::X86_P)  != 0ULL);
    CHECK((pte & vmm::X86_RW) != 0ULL);
    CHECK((pte & vmm::X86_US) == 0ULL);
    CHECK((pte & vmm::X86_NX) != 0ULL);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_WRITE));

    // Kernel RX: P=1, RW=0, US=0, NX=0
    CHECK(space.translate(va_k_rx, &pa, &perms, &pte));
    CHECK(pa == f5);
    CHECK((pte & vmm::X86_P)  != 0ULL);
    CHECK((pte & vmm::X86_RW) == 0ULL);
    CHECK((pte & vmm::X86_US) == 0ULL);
    CHECK((pte & vmm::X86_NX) == 0ULL);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_EXEC));

    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

bool test_x86_wx_reject_remap_canonical_protect_unmap() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    TlbInvalidationProbe tlb_probe{};
    auto allocator = vmm::make_allocator(fix.pmm_mgr);
    allocator.ctx = &tlb_probe;
    allocator.invalidate_tlb = record_tlb_invalidation;
    CHECK(space.init(vmm::Arch::X86_64, allocator) == vmm::Status::OK);

    const uint64_t va = 0x0000000020000000ULL;
    const uint64_t f1 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f2 = fix.pmm_mgr.alloc_frame(true);
    CHECK(f1 != 0ULL && f2 != 0ULL);

    // Rejeicao de W+X em map_page (user e kernel)
    CHECK(space.map_page(va, f1, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_EXEC | vmm::PERM_USER) ==
          vmm::Status::ERR_WX);
    CHECK(space.map_page(0xFFFF800000200000ULL, f1, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_EXEC) ==
          vmm::Status::ERR_WX);

    // Rejeicao de enderecos nao-canonicos e kernel com PERM_USER
    CHECK(space.map_page(0x0000800000000000ULL, f1, vmm::PERM_READ) == vmm::Status::ERR_NON_CANONICAL);
    CHECK(space.map_page(0x123456789ABC0000ULL, f1, vmm::PERM_READ) == vmm::Status::ERR_NON_CANONICAL);
    CHECK(space.map_page(0xFFFF800000200000ULL, f1, vmm::PERM_READ | vmm::PERM_USER) ==
          vmm::Status::ERR_NON_CANONICAL);
    CHECK(space.map_page(0x0000000000000000ULL, f1, vmm::PERM_READ | vmm::PERM_USER) ==
          vmm::Status::ERR_NON_CANONICAL);

    // Rejeicao de desalinhamento
    CHECK(space.map_page(va + 1ULL, f1, vmm::PERM_READ | vmm::PERM_USER) == vmm::Status::ERR_UNALIGNED);
    CHECK(space.map_page(va, f1 + 0x10ULL, vmm::PERM_READ | vmm::PERM_USER) == vmm::Status::ERR_UNALIGNED);

    // Mapeamento valido (RW)
    CHECK(space.map_page(va, f1, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.mapped_pages() == 1u);

    // Rejeicao de remapeamento
    const size_t tables_before = space.table_frames();
    CHECK(space.map_page(va, f2, vmm::PERM_READ | vmm::PERM_USER) == vmm::Status::ERR_ALREADY_MAPPED);
    CHECK(space.table_frames() == tables_before);
    CHECK(space.mapped_pages() == 1u);

    // Rejeicao de W+X em protect_page (mantem PTE intacto)
    CHECK(space.protect_page(va, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_EXEC | vmm::PERM_USER) ==
          vmm::Status::ERR_WX);
    uint64_t pa = 0, pte = 0;
    uint32_t perms = 0;
    CHECK(space.translate(va, &pa, &perms, &pte));
    CHECK(pa == f1);
    CHECK((pte & vmm::X86_RW) != 0ULL);
    CHECK((pte & vmm::X86_NX) != 0ULL);

    // Transicao valida RW -> RX via protect_page (W^X respeitado)
    CHECK(space.protect_page(va, vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.translate(va, &pa, &perms, &pte));
    CHECK(pa == f1);
    CHECK((pte & vmm::X86_RW) == 0ULL);
    CHECK((pte & vmm::X86_NX) == 0ULL);
    CHECK((pte & vmm::X86_US) != 0ULL);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER));

    // unmap_page e verificacao de retorno + segunda chamada ERR_NOT_MAPPED
    uint64_t unmapped_pa = 0;
    const size_t invalidations_before_unmap = tlb_probe.calls;
    CHECK(space.unmap_page(va, &unmapped_pa) == vmm::Status::OK);
    CHECK(unmapped_pa == f1);
    CHECK(tlb_probe.calls == invalidations_before_unmap + 1u);
    CHECK(tlb_probe.last_vaddr == va);
    CHECK(space.mapped_pages() == 0u);
    CHECK(!space.translate(va, &pa));
    CHECK(space.unmap_page(va, &unmapped_pa) == vmm::Status::ERR_NOT_MAPPED);

    // Devolve frames nao mais mapeados ao PMM e destroi espaco
    CHECK(fix.pmm_mgr.free_frame(f1));
    CHECK(fix.pmm_mgr.free_frame(f2));
    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

bool test_x86_verify_wx_invariant_red_green() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::X86_64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    const uint64_t va_code = 0x0000000030000000ULL;
    const uint64_t va_data = 0x0000000030001000ULL;
    const uint64_t f_code = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f_data = fix.pmm_mgr.alloc_frame(true);
    CHECK(f_code && f_data);

    CHECK(space.map_page(va_code, f_code, vmm::PERM_READ | vmm::PERM_EXEC  | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_data, f_data, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);

    size_t checked = 0, violations = 0;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 2u);
    CHECK(violations == 0u);

    // RED: injeta propositalmente RW+Exec (RW=1, NX=0) no PTE bruto de va_data
    uint64_t* raw_pte = locate_raw_leaf_pte(fix.pmm_mgr, space, va_data);
    CHECK(raw_pte != nullptr);
    const uint64_t saved_pte = *raw_pte;
    *raw_pte = (*raw_pte | vmm::X86_RW) & ~vmm::X86_NX;

    CHECK(!space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 2u);
    CHECK(violations == 1u);

    // GREEN: restaura PTE valido (ou via protect_page) e confirma 0 violacoes
    *raw_pte = saved_pte;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 2u);
    CHECK(violations == 0u);

    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

bool test_x86_oom_intermediate_tables_zero_leak() {
    HostPmmFixture fix;
    CHECK(fix.init(64));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::X86_64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    // Drena o PMM deixando exatamente 0, 1 e 2 frames livres (insuficientes para PDPT+PD+PT = 3 frames)
    uint64_t drained[64] = {};
    size_t drained_cnt = 0;
    while (fix.pmm_mgr.free_frames() > 2u) {
        const uint64_t f = fix.pmm_mgr.alloc_frame(false);
        CHECK(f != 0ULL);
        drained[drained_cnt++] = f;
    }

    const uint64_t target_va = 0x0000008000000000ULL; // novo slot PML4
    const uint64_t dummy_pa  = fix.phys_base + 0x10000ULL;

    // Caso 1: 2 frames livres -> aloca PDPT e PD, falha no PT -> rollback de 2 tabelas
    {
        CHECK(fix.pmm_mgr.free_frames() == 2u);
        const size_t used_before = fix.pmm_mgr.used_frames();
        const size_t tbl_before  = space.table_frames();
        CHECK(space.map_page(target_va, dummy_pa, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) ==
              vmm::Status::ERR_OOM);
        CHECK(fix.pmm_mgr.free_frames() == 2u);
        CHECK(fix.pmm_mgr.used_frames() == used_before);
        CHECK(space.table_frames() == tbl_before);
        CHECK(space.mapped_pages() == 0u);
    }

    // Caso 2: 1 frame livre -> aloca PDPT, falha no PD -> rollback de 1 tabela
    {
        const uint64_t extra = fix.pmm_mgr.alloc_frame(false);
        CHECK(extra != 0ULL);
        drained[drained_cnt++] = extra;
        CHECK(fix.pmm_mgr.free_frames() == 1u);
        const size_t used_before = fix.pmm_mgr.used_frames();
        const size_t tbl_before  = space.table_frames();
        CHECK(space.map_page(target_va, dummy_pa, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) ==
              vmm::Status::ERR_OOM);
        CHECK(fix.pmm_mgr.free_frames() == 1u);
        CHECK(fix.pmm_mgr.used_frames() == used_before);
        CHECK(space.table_frames() == tbl_before);
    }

    // Caso 3: 0 frames livres -> falha imediatamente no PDPT
    {
        const uint64_t extra = fix.pmm_mgr.alloc_frame(false);
        CHECK(extra != 0ULL);
        drained[drained_cnt++] = extra;
        CHECK(fix.pmm_mgr.free_frames() == 0u);
        const size_t used_before = fix.pmm_mgr.used_frames();
        CHECK(space.map_page(target_va, dummy_pa, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) ==
              vmm::Status::ERR_OOM);
        CHECK(fix.pmm_mgr.free_frames() == 0u);
        CHECK(fix.pmm_mgr.used_frames() == used_before);
    }

    // Devolve frames drenados e garante 100% de recuperacao
    for (size_t i = 0; i < drained_cnt; ++i) {
        CHECK(fix.pmm_mgr.free_frame(drained[i]));
    }
    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

// ============================================================================
// Testes ARM64
// ============================================================================

bool test_arm64_process_isolation_and_translate() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    auto alloc = vmm::make_allocator(fix.pmm_mgr);
    vmm::VmmSpace space_a;
    vmm::VmmSpace space_b;

    CHECK(space_a.init(vmm::Arch::ARM64, alloc) == vmm::Status::OK);
    CHECK(space_b.init(vmm::Arch::ARM64, alloc) == vmm::Status::OK);
    CHECK(space_a.root_phys() != space_b.root_phys());
    CHECK(space_a.ttbr0_value(7u) == ((7ULL << 48) | (space_a.root_phys() & vmm::A64_ADDR_MASK)));
    CHECK(space_b.ttbr0_value(8u) == ((8ULL << 48) | (space_b.root_phys() & vmm::A64_ADDR_MASK)));

    const uint64_t shared_va = 0x0000004000000000ULL;
    const uint64_t frame_a = fix.pmm_mgr.alloc_frame(true);
    const uint64_t frame_b = fix.pmm_mgr.alloc_frame(true);
    CHECK(frame_a != 0ULL && frame_b != 0ULL && frame_a != frame_b);

    CHECK(space_a.map_page(shared_va, frame_a,
                           vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space_b.map_page(shared_va, frame_b,
                           vmm::PERM_READ | vmm::PERM_EXEC  | vmm::PERM_USER) == vmm::Status::OK);

    constexpr uint64_t kOff = 0x789ULL;
    uint64_t pa_a = 0, pa_b = 0;
    uint32_t perms_a = 0, perms_b = 0;

    CHECK(space_a.translate(shared_va + kOff, &pa_a, &perms_a));
    CHECK(space_b.translate(shared_va + kOff, &pa_b, &perms_b));
    CHECK(pa_a == (frame_a | kOff));
    CHECK(pa_b == (frame_b | kOff));
    CHECK(perms_a == (vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER));
    CHECK(perms_b == (vmm::PERM_READ | vmm::PERM_EXEC  | vmm::PERM_USER));

    space_a.destroy(true);
    space_b.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

bool test_arm64_hw_pte_bits_and_wx_reject() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::ARM64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    const uint64_t va_u_rw = 0x0000000010000000ULL;
    const uint64_t va_u_rx = 0x0000000010001000ULL;
    const uint64_t va_u_ro = 0x0000000010002000ULL;
    const uint64_t va_k_rw = 0x0000000000100000ULL; // EL1 na faixa TTBR0 (sem PERM_USER)
    const uint64_t va_k_rx = 0x0000000000101000ULL;
    const uint64_t va_ttbr1 = 0xFFFF000000100000ULL; // TTBR1 deve ser rejeitado em VmmSpace TTBR0 (VMM-05)

    const uint64_t f1 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f2 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f3 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f4 = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f5 = fix.pmm_mgr.alloc_frame(true);
    CHECK(f1 && f2 && f3 && f4 && f5);

    // Rejeicoes W+X e canonico/kernel com PERM_USER
    CHECK(space.map_page(va_u_rw, f1, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_EXEC | vmm::PERM_USER) ==
          vmm::Status::ERR_WX);
    CHECK(space.map_page(va_k_rw, f4, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_EXEC) ==
          vmm::Status::ERR_WX);
    CHECK(space.map_page(0x0001000000000000ULL, f1, vmm::PERM_READ) == vmm::Status::ERR_NON_CANONICAL);
    CHECK(space.map_page(va_ttbr1, f4, vmm::PERM_READ | vmm::PERM_WRITE) == vmm::Status::ERR_NON_CANONICAL);
    CHECK(space.map_page(va_ttbr1, f4, vmm::PERM_READ | vmm::PERM_USER) == vmm::Status::ERR_NON_CANONICAL);

    CHECK(space.map_page(va_u_rw, f1, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_u_rx, f2, vmm::PERM_READ | vmm::PERM_EXEC  | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_u_ro, f3, vmm::PERM_READ | vmm::PERM_USER)                   == vmm::Status::OK);
    CHECK(space.map_page(va_k_rw, f4, vmm::PERM_READ | vmm::PERM_WRITE)                  == vmm::Status::OK);
    CHECK(space.map_page(va_k_rx, f5, vmm::PERM_READ | vmm::PERM_EXEC)                   == vmm::Status::OK);

    // Rejeicao de remapeamento e protect_page W+X
    CHECK(space.map_page(va_u_rw, f2, vmm::PERM_READ | vmm::PERM_USER) == vmm::Status::ERR_ALREADY_MAPPED);
    CHECK(space.protect_page(va_u_rw, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_EXEC | vmm::PERM_USER) ==
          vmm::Status::ERR_WX);

    uint64_t pa = 0, pte = 0;
    uint32_t perms = 0;

    // User RW: VALID, TABLE_OR_PAGE, AF, PXN=1, UXN=1, AP=EL0_RW
    CHECK(space.translate(va_u_rw, &pa, &perms, &pte));
    CHECK(pa == f1);
    CHECK((pte & vmm::A64_VALID)         != 0ULL);
    CHECK((pte & vmm::A64_TABLE_OR_PAGE) != 0ULL);
    CHECK((pte & vmm::A64_AF)            != 0ULL);
    CHECK((pte & vmm::A64_PXN)           != 0ULL);
    CHECK((pte & vmm::A64_UXN)           != 0ULL);
    CHECK((pte & vmm::A64_AP_MASK)       == vmm::A64_AP_EL0_RW);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER));

    // User RX: VALID, TABLE_OR_PAGE, AF, PXN=1 (obrigatorio em User!), UXN=0, AP=EL0_RO
    CHECK(space.translate(va_u_rx, &pa, &perms, &pte));
    CHECK(pa == f2);
    CHECK((pte & vmm::A64_VALID)         != 0ULL);
    CHECK((pte & vmm::A64_TABLE_OR_PAGE) != 0ULL);
    CHECK((pte & vmm::A64_AF)            != 0ULL);
    CHECK((pte & vmm::A64_PXN)           != 0ULL);
    CHECK((pte & vmm::A64_UXN)           == 0ULL);
    CHECK((pte & vmm::A64_AP_MASK)       == vmm::A64_AP_EL0_RO);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER));

    // User RO: VALID, TABLE_OR_PAGE, AF, PXN=1, UXN=1, AP=EL0_RO
    CHECK(space.translate(va_u_ro, &pa, &perms, &pte));
    CHECK(pa == f3);
    CHECK((pte & vmm::A64_VALID)         != 0ULL);
    CHECK((pte & vmm::A64_TABLE_OR_PAGE) != 0ULL);
    CHECK((pte & vmm::A64_AF)            != 0ULL);
    CHECK((pte & vmm::A64_PXN)           != 0ULL);
    CHECK((pte & vmm::A64_UXN)           != 0ULL);
    CHECK((pte & vmm::A64_AP_MASK)       == vmm::A64_AP_EL0_RO);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_USER));

    // Kernel RW: VALID, TABLE_OR_PAGE, AF, PXN=1, UXN=1, AP=00 (EL1 RW)
    CHECK(space.translate(va_k_rw, &pa, &perms, &pte));
    CHECK(pa == f4);
    CHECK((pte & vmm::A64_VALID)         != 0ULL);
    CHECK((pte & vmm::A64_TABLE_OR_PAGE) != 0ULL);
    CHECK((pte & vmm::A64_AF)            != 0ULL);
    CHECK((pte & vmm::A64_PXN)           != 0ULL);
    CHECK((pte & vmm::A64_UXN)           != 0ULL);
    CHECK((pte & vmm::A64_AP_MASK)       == 0ULL);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_WRITE));

    // Kernel RX: VALID, TABLE_OR_PAGE, AF, PXN=0, UXN=1, AP=EL1_RO
    CHECK(space.translate(va_k_rx, &pa, &perms, &pte));
    CHECK(pa == f5);
    CHECK((pte & vmm::A64_VALID)         != 0ULL);
    CHECK((pte & vmm::A64_TABLE_OR_PAGE) != 0ULL);
    CHECK((pte & vmm::A64_AF)            != 0ULL);
    CHECK((pte & vmm::A64_PXN)           == 0ULL);
    CHECK((pte & vmm::A64_UXN)           != 0ULL);
    CHECK((pte & vmm::A64_AP_MASK)       == vmm::A64_AP_EL1_RO);
    CHECK(perms == (vmm::PERM_READ | vmm::PERM_EXEC));

    // protect_page valido: User RW -> User RX
    CHECK(space.protect_page(va_u_rw, vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.translate(va_u_rw, &pa, &perms, &pte));
    CHECK((pte & vmm::A64_PXN)     != 0ULL);
    CHECK((pte & vmm::A64_UXN)     == 0ULL);
    CHECK((pte & vmm::A64_AP_MASK) == vmm::A64_AP_EL0_RO);

    // unmap_page
    uint64_t unmapped_pa = 0;
    CHECK(space.unmap_page(va_u_ro, &unmapped_pa) == vmm::Status::OK);
    CHECK(unmapped_pa == f3);
    CHECK(!space.translate(va_u_ro, &pa));
    CHECK(space.unmap_page(va_u_ro, &unmapped_pa) == vmm::Status::ERR_NOT_MAPPED);
    CHECK(fix.pmm_mgr.free_frame(f3));

    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

bool test_arm64_verify_wx_and_pxn_red_green() {
    HostPmmFixture fix;
    CHECK(fix.init(256));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::ARM64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    const uint64_t va_rw = 0x0000000050000000ULL;
    const uint64_t va_rx = 0x0000000050001000ULL;
    const uint64_t f_rw = fix.pmm_mgr.alloc_frame(true);
    const uint64_t f_rx = fix.pmm_mgr.alloc_frame(true);
    CHECK(f_rw && f_rx);

    CHECK(space.map_page(va_rw, f_rw, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK);
    CHECK(space.map_page(va_rx, f_rx, vmm::PERM_READ | vmm::PERM_EXEC  | vmm::PERM_USER) == vmm::Status::OK);

    size_t checked = 0, violations = 0;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 2u);
    CHECK(violations == 0u);

    // RED 1: injeta RWX em va_rw limpando A64_UXN enquanto AP = EL0_RW
    uint64_t* raw_rw = locate_raw_leaf_pte(fix.pmm_mgr, space, va_rw);
    CHECK(raw_rw != nullptr);
    const uint64_t saved_rw = *raw_rw;
    *raw_rw &= ~vmm::A64_UXN;
    CHECK(!space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 2u);
    CHECK(violations == 1u);

    // GREEN 1: restaura
    *raw_rw = saved_rw;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(violations == 0u);

    // RED 2: remove A64_PXN de pagina User RX (violacao SMEP/PXN!)
    uint64_t* raw_rx = locate_raw_leaf_pte(fix.pmm_mgr, space, va_rx);
    CHECK(raw_rx != nullptr);
    const uint64_t saved_rx = *raw_rx;
    *raw_rx &= ~vmm::A64_PXN;
    CHECK(!space.verify_wx_invariant(&checked, &violations));
    CHECK(checked == 2u);
    CHECK(violations == 1u);

    // GREEN 2: restaura
    *raw_rx = saved_rx;
    CHECK(space.verify_wx_invariant(&checked, &violations));
    CHECK(violations == 0u);

    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

bool test_arm64_oom_intermediate_tables_zero_leak() {
    HostPmmFixture fix;
    CHECK(fix.init(64));
    const size_t initial_free = fix.pmm_mgr.free_frames();

    vmm::VmmSpace space;
    CHECK(space.init(vmm::Arch::ARM64, vmm::make_allocator(fix.pmm_mgr)) == vmm::Status::OK);

    uint64_t drained[64] = {};
    size_t drained_cnt = 0;
    while (fix.pmm_mgr.free_frames() > 2u) {
        const uint64_t f = fix.pmm_mgr.alloc_frame(false);
        CHECK(f != 0ULL);
        drained[drained_cnt++] = f;
    }

    const uint64_t target_va = 0x0000008000000000ULL;
    const uint64_t dummy_pa  = fix.phys_base + 0x10000ULL;

    // 2 frames livres -> aloca L1 e L2, falha em L3 -> rollback completo (0 vazamento)
    {
        CHECK(fix.pmm_mgr.free_frames() == 2u);
        const size_t used_before = fix.pmm_mgr.used_frames();
        const size_t tbl_before  = space.table_frames();
        CHECK(space.map_page(target_va, dummy_pa, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) ==
              vmm::Status::ERR_OOM);
        CHECK(fix.pmm_mgr.free_frames() == 2u);
        CHECK(fix.pmm_mgr.used_frames() == used_before);
        CHECK(space.table_frames() == tbl_before);
        CHECK(space.mapped_pages() == 0u);
    }

    for (size_t i = 0; i < drained_cnt; ++i) {
        CHECK(fix.pmm_mgr.free_frame(drained[i]));
    }
    space.destroy(true);
    CHECK(fix.pmm_mgr.used_frames() == 0u);
    CHECK(fix.pmm_mgr.free_frames() == initial_free);
    return true;
}

} // namespace

int main() {
    std::printf("=== GiraOS Fase 1 VMM (x86_64 & ARM64 + W^X) Host Tests ===\n");

    RUN_TEST(test_x86_process_isolation_and_translate);
    RUN_TEST(test_x86_hw_pte_bits_and_guard);
    RUN_TEST(test_x86_wx_reject_remap_canonical_protect_unmap);
    RUN_TEST(test_x86_verify_wx_invariant_red_green);
    RUN_TEST(test_x86_oom_intermediate_tables_zero_leak);

    RUN_TEST(test_arm64_process_isolation_and_translate);
    RUN_TEST(test_arm64_hw_pte_bits_and_wx_reject);
    RUN_TEST(test_arm64_verify_wx_and_pxn_red_green);
    RUN_TEST(test_arm64_oom_intermediate_tables_zero_leak);

    std::printf("=== Resultado: %d/%d passaram (%d falhas) ===\n",
                g_tests_passed, g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? 0 : 1;
}
