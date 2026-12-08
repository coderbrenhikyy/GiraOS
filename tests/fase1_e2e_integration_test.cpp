// Fase 1 — Rodada 3 (Test-1): Suíte RED->GREEN de integração ponta-a-ponta da Fase 1.
// Valida todas as correcoes P0/P1 das Rodadas 1 e 2 + ciclo simultaneo x86_64 + ARM64.
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#include "kernel/pmm.hpp"
#include "kernel/vmm.hpp"
#include "kernel/page_fault.hpp"
#include "kernel/process.hpp"
#include "arch/x86_64/ring3_x86.hpp"
#include "arch/arm64/el0_arm64.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

void wr64_le(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFULL);
    }
}

struct ConsoleLog {
    size_t   calls = 0u;
    uint32_t last_pid = 0u;
    uint32_t last_fd  = 0u;
    size_t   last_len = 0u;
    uint8_t  last_buf[proc::STDOUT_BUF_CAP]{};
};

void on_console_write(void* ctx, uint32_t pid, uint32_t fd, const uint8_t* data, size_t len) {
    auto* log = static_cast<ConsoleLog*>(ctx);
    if (log == nullptr) {
        return;
    }
    ++log->calls;
    log->last_pid = pid;
    log->last_fd  = fd;
    log->last_len = (len < sizeof(log->last_buf)) ? len : sizeof(log->last_buf);
    if (log->last_len > 0u && data != nullptr) {
        std::memcpy(log->last_buf, data, log->last_len);
    }
}

// ============================================================================
// 1. PMM P0 overflow: BootInfo adversario proximo a UINT64_MAX
// ============================================================================
void test_1_pmm_p0_overflow() {
    BootInfo* binfo = new (std::nothrow) BootInfo{};
    check(binfo != nullptr, "[1] alocou BootInfo para teste adversario");
    if (binfo == nullptr) {
        return;
    }

    binfo->boot_stack_ptr = 0x100000ULL;
    binfo->region_count = 4u;
    // Regiao que da overflow em base + pages*4096 proximo a UINT64_MAX
    binfo->regions[0] = MemoryRegion{UINT64_MAX - 0xFFFULL, 10ULL, EfiMem::CONVENTIONAL, 1u};
    // Regiao alinhada em 0xFFFFFFFFFFFFF000 com 2 paginas (wraparound para 0x0)
    binfo->regions[1] = MemoryRegion{0xFFFFFFFFFFFFF000ULL, 2ULL, EfiMem::CONVENTIONAL, 1u};
    // Regiao com pages * PAGE_SIZE causando overflow de 64 bits
    binfo->regions[2] = MemoryRegion{0x200000ULL, (UINT64_MAX / pmm::PAGE_SIZE) + 1ULL,
                                     EfiMem::CONVENTIONAL, 1u};
    // Regiao 0..2MiB (deve ser excluida integralmente)
    binfo->regions[3] = MemoryRegion{0ULL, 512ULL, EfiMem::CONVENTIONAL, 1u};

    pmm::PhysicalMemoryManager mgr;
    check(!mgr.init_from_boot_info(*binfo),
          "[1] PMM rejeita BootInfo adversario com regioes perto de UINT64_MAX e 0..2MiB");
    check(!mgr.is_initialized() && mgr.alloc_frame() == 0ULL,
          "[1] PMM permanece nao inicializado e nunca aloca em 0x0");

    // Tambem testa init_raw com base proximo a UINT64_MAX (wraparound no alinhamento)
    check(!mgr.init_raw(UINT64_MAX - 100ULL, 8192u, nullptr),
          "[1] init_raw rejeita phys_base proximo a UINT64_MAX sem wraparound para 0x0");

    delete binfo;
}

// ============================================================================
// 2. VMM P0 VMM-05: ARM64 0xFFFF000000010000ULL -> ERR_NON_CANONICAL (zero aliasing)
// ============================================================================
void test_2_vmm_p0_arm64_canonical() {
    alignas(4096) static uint8_t arena[64u * pmm::PAGE_SIZE];
    pmm::PhysicalMemoryManager pmm_mgr;
    check(pmm_mgr.init_raw(0x20000000ULL, sizeof(arena), arena),
          "[2] PMM inicializado para teste VMM-05");

    vmm::VmmSpace space;
    check(space.init(vmm::Arch::ARM64, vmm::make_allocator(pmm_mgr)) == vmm::Status::OK,
          "[2] VmmSpace ARM64 inicializado");

    const uint64_t f_lo = pmm_mgr.alloc_frame(true);
    const uint64_t f_hi = pmm_mgr.alloc_frame(true);
    check(f_lo != 0ULL && f_hi != 0ULL, "[2] alocou frames para teste VMM-05");

    constexpr uint64_t VA_LO = 0x0000000000010000ULL;
    constexpr uint64_t VA_HI = 0xFFFF000000010000ULL;

    check(space.map_page(VA_LO, f_lo, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK,
          "[2] mapeia VA baixo canonico 0x0000000000010000 em ARM64");
    check(space.map_page(VA_HI, f_hi, vmm::PERM_READ | vmm::PERM_WRITE) == vmm::Status::ERR_NON_CANONICAL,
          "[2] ARM64 rejeita 0xFFFF000000010000 com ERR_NON_CANONICAL (VMM-05)");
    check(space.map_page(VA_HI, f_hi, vmm::PERM_READ | vmm::PERM_USER) == vmm::Status::ERR_NON_CANONICAL,
          "[2] ARM64 rejeita 0xFFFF000000010000 com PERM_USER como ERR_NON_CANONICAL");

    uint64_t out_pa = 0ULL;
    check(!space.translate(VA_HI, &out_pa),
          "[2] translate(0xFFFF000000010000) retorna false (zero aliasing com VA_LO)");
    check(space.translate(VA_LO, &out_pa) && out_pa == f_lo,
          "[2] translate(0x0000000000010000) permanece intacto apontando para f_lo");

    check(pmm_mgr.free_frame(f_hi), "[2] libera frame nao mapeado f_hi");
    space.destroy(true);
    check(pmm_mgr.used_frames() == 0u, "[2] 0 vazamento no PMM apos VMM-05");
}

// ============================================================================
// 3. VMM P1 VMM-06: pagina convertida para PERM_GUARD via protect_page devolve 100% dos frames
// ============================================================================
void test_3_vmm_p1_guard_protect_destroy() {
    alignas(4096) static uint8_t arena[64u * pmm::PAGE_SIZE];
    pmm::PhysicalMemoryManager pmm_mgr;
    check(pmm_mgr.init_raw(0x30000000ULL, sizeof(arena), arena),
          "[3] PMM inicializado para teste VMM-06");

    constexpr vmm::Arch archs[2] = {vmm::Arch::X86_64, vmm::Arch::ARM64};
    for (vmm::Arch arch : archs) {
        const size_t used_start = pmm_mgr.used_frames();
        vmm::VmmSpace space;
        check(space.init(arch, vmm::make_allocator(pmm_mgr)) == vmm::Status::OK,
              "[3] VmmSpace inicializado para VMM-06");

        const uint64_t frame_phys = pmm_mgr.alloc_frame(true);
        check(frame_phys != 0ULL, "[3] alocou frame de dados para VMM-06");

        constexpr uint64_t VA = 0x0000000000420000ULL;
        check(space.map_page(VA, frame_phys, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER) == vmm::Status::OK,
              "[3] mapeou pagina RW+USER antes de protect_page");

        check(space.protect_page(VA, vmm::PERM_GUARD | vmm::PERM_USER) == vmm::Status::OK,
              "[3] converteu pagina para PERM_GUARD via protect_page");

        uint32_t perms = 0u;
        const bool present = space.translate(VA, nullptr, &perms);
        check(!present && (perms & vmm::PERM_GUARD) != 0u,
              "[3] pagina convertida esta nao-presente com PERM_GUARD");

        space.destroy(true);
        check(pmm_mgr.used_frames() == used_start,
              "[3] destroy(true) devolveu 100% dos frames incluindo pagina convertida em PERM_GUARD (VMM-06)");
    }
}

// ============================================================================
// 4. Page Fault P0 PF-01: FixupTable::seal(), rejeicoes de fixup, ARM64 EC/FnV -> KERNEL_PANIC
// ============================================================================
void test_4_pf_p0_pf01() {
    pf::FixupTable table;
    const uint64_t copy_pc  = 0xFFFF800000100100ULL;
    const uint64_t fixup_pc = 0xFFFF800000100200ULL;

    check(!table.is_sealed(), "[4] FixupTable inicia destravada");
    check(table.register_fixup(copy_pc, fixup_pc), "[4] register_fixup antes de seal() sucede");
    table.seal();
    check(table.is_sealed(), "[4] FixupTable::is_sealed() == true apos seal()");
    check(!table.register_fixup(0xFFFF800000100300ULL, 0xFFFF800000100400ULL),
          "[4] register_fixup apos seal() e rejeitado");
    check(!table.register_fixup(copy_pc, 0xFFFF800000100999ULL),
          "[4] atualizacao de entrada apos seal() tambem e rejeitada");
    check(table.lookup(copy_pc) == fixup_pc,
          "[4] lookup() lock-free continua retornando fixup_pc apos seal()");

    pf::FaultStats stats{};

    // Controle positivo: kernel READ em endereco de usuario valido com fixup -> FIXUP_KERNEL_COPY
    {
        const auto ctx = pf::decode_x86_pf(0x0000000000401000ULL, copy_pc, 0ULL, 1u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::FIXUP_KERNEL_COPY && res.resume_pc == fixup_pc,
              "[4] kernel data fault em VA de usuario aplica FIXUP_KERNEL_COPY");
    }

    // PF-01a: FIXUP_KERNEL_COPY rejeitado para AccessType::EXEC
    {
        const auto ctx = pf::decode_x86_pf(0x0000000000401000ULL, copy_pc,
                                           pf::x86_pf_bits::INSTR_FETCH, 1u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::KERNEL_PANIC && res.resume_pc == 0ULL,
              "[4] FIXUP_KERNEL_COPY rejeitado para AccessType::EXEC -> KERNEL_PANIC");
    }

    // PF-01b: FIXUP_KERNEL_COPY rejeitado para is_guard_page == true
    {
        const auto ctx = pf::decode_x86_pf(0x0000000000401000ULL, copy_pc, 0ULL, 1u);
        const auto res = pf::handle_fault(ctx, &table, /*is_guard_page=*/true,
                                          false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::KERNEL_PANIC &&
              res.reason == pf::FaultReason::GUARD_PAGE && res.resume_pc == 0ULL,
              "[4] FIXUP_KERNEL_COPY rejeitado para is_guard_page -> KERNEL_PANIC");
    }

    // PF-01c: FIXUP_KERNEL_COPY rejeitado para fault_addr > GIRAOS_USER_VA_MAX
    {
        const auto ctx = pf::decode_x86_pf(0xFFFF800000500000ULL, copy_pc, 0ULL, 1u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::KERNEL_PANIC && res.resume_pc == 0ULL,
              "[4] FIXUP_KERNEL_COPY rejeitado para fault_addr > GIRAOS_USER_VA_MAX -> KERNEL_PANIC");
    }

    // PF-01d: ARM64 ESR_EL1 com EC desconhecido -> KERNEL_PANIC
    {
        const uint64_t esr_unknown_ec = (0x3FuLL << pf::arm64_esr::EC_SHIFT) | 0x07uLL;
        const auto ctx = pf::decode_arm64_abort(0x401000ULL, copy_pc, esr_unknown_ec, 2u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(ctx.reserved_bit && res.action == pf::Action::KERNEL_PANIC,
              "[4] ARM64 ESR_EL1 com EC desconhecido -> KERNEL_PANIC");
    }

    // PF-01e: ARM64 ESR_EL1 com FnV=1 (bit 10) -> KERNEL_PANIC
    {
        const uint64_t esr_fnv = (static_cast<uint64_t>(pf::arm64_esr::EC_DABT_LOWER) << pf::arm64_esr::EC_SHIFT)
                               | (1ULL << 10)
                               | 0x07ULL;
        const auto ctx = pf::decode_arm64_abort(0x401000ULL, 0x400000ULL, esr_fnv, 2u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(ctx.reserved_bit && res.action == pf::Action::KERNEL_PANIC,
              "[4] ARM64 ESR_EL1 com FnV=1 -> KERNEL_PANIC");
    }
}

// ============================================================================
// 5. Process P0: e_entry em .rodata, colisao com pilha, get_snapshot, GIRA_SYS_WRITE wraparound
// ============================================================================
void test_5_process_p0() {
    alignas(4096) static uint8_t arena[256u * pmm::PAGE_SIZE];
    pmm::PhysicalMemoryManager pmm_mgr;
    check(pmm_mgr.init_raw(0x40000000ULL, sizeof(arena), arena),
          "[5] PMM inicializado para testes Process P0");

    ConsoleLog clog{};
    proc::ProcessTable table;
    table.init(&pmm_mgr, on_console_write, &clog, nullptr);

    uint8_t base_elf[16384]{};
    const size_t base_len = ring3_x86::build_minimal_x86_elf64(base_elf, sizeof(base_elf));
    check(base_len > 0u, "[5] gerou ELF64 base x86_64");

    // 5a) e_entry apontando para segmento nao-executavel (.rodata em 0x401000) -> ERR_INVALID_ELF, 0 leak
    {
        uint8_t bad_entry[16384]{};
        std::memcpy(bad_entry, base_elf, base_len);
        // e_entry fica no offset 24 do Elf64_Ehdr
        wr64_le(bad_entry + 24u, ring3_x86::MINIMAL_ELF_RODATA_VADDR);

        const size_t used_before = pmm_mgr.used_frames();
        uint32_t pid = 77u;
        const auto err = table.create_from_elf64(vmm::Arch::X86_64, bad_entry, base_len, &pid);
        check(err == proc::ProcErr::ERR_INVALID_ELF && pid == 0u,
              "[5] ELF64 com e_entry em .rodata rejeitado com ERR_INVALID_ELF");
        check(pmm_mgr.used_frames() == used_before && pmm_mgr.peak_used_frames() == 0u,
              "[5] 0 vazamento e 0 alocacao no PMM ao rejeitar e_entry nao-executavel");
    }

    // 5b) ELF64 com segmento colidindo com a pilha de usuario -> rejeitado antes de alocar frames
    {
        uint8_t bad_stack[16384]{};
        std::memcpy(bad_stack, base_elf, base_len);
        // Program Header 1 (.rodata) fica em offset 64 + 56 = 120; p_vaddr em +16 (offset 136), p_paddr em +24 (144)
        const uint64_t stack_collide_va = proc::DEFAULT_USER_STACK_TOP - vmm::PAGE_SIZE;
        wr64_le(bad_stack + 120u + 16u, stack_collide_va);
        wr64_le(bad_stack + 120u + 24u, stack_collide_va);

        uint32_t pid = 88u;
        const auto err = table.create_from_elf64(vmm::Arch::X86_64, bad_stack, base_len, &pid);
        check(err == proc::ProcErr::ERR_INVALID_ELF && pid == 0u,
              "[5] ELF64 colidindo com pilha de usuario rejeitado com ERR_INVALID_ELF");
        check(pmm_mgr.used_frames() == 0u && pmm_mgr.peak_used_frames() == 0u,
              "[5] colisao com pilha rejeitada antes de alocar qualquer frame no PMM");
    }

    // 5c) get_snapshot(pid, snap) e GIRA_SYS_WRITE com wraparound a2 = UINT64_MAX
    {
        uint32_t pid = 0u;
        check(table.create_from_elf64(vmm::Arch::X86_64, base_elf, base_len, &pid) == proc::ProcErr::OK,
              "[5] criou processo valido para teste de snapshot e wraparound");

        // Wraparound em GIRA_SYS_WRITE (a2 = UINT64_MAX) -> GIRA_EFAULT
        const int64_t w_wrap = table.handle_syscall(pid, GIRA_SYS_WRITE, 1ULL,
                                                    ring3_x86::MINIMAL_ELF_RODATA_VADDR, UINT64_MAX);
        check(w_wrap == GIRA_EFAULT,
              "[5] GIRA_SYS_WRITE com wraparound a2 = UINT64_MAX retorna GIRA_EFAULT");

        // Escrita valida seguida de get_snapshot
        check(table.handle_syscall(pid, GIRA_SYS_WRITE, 1ULL,
                                   ring3_x86::MINIMAL_ELF_RODATA_VADDR, 16ULL) == 16,
              "[5] GIRA_SYS_WRITE valido apos wraparound sucede");

        proc::ProcessTable::ProcessSnapshot snap{};
        check(table.get_snapshot(pid, snap), "[5] get_snapshot(pid, snap) retorna true");
        check(snap.pid == pid && snap.state == proc::State::READY &&
              snap.arch == vmm::Arch::X86_64 && snap.user_entry == 0x400000ULL &&
              snap.stdout_len == 16u &&
              std::memcmp(snap.stdout_buf, "GiraOS Ring3 OK\n", 16u) == 0,
              "[5] ProcessSnapshot contem copia segura e fiel do estado e stdout_buf");

        check(table.destroy_process(pid), "[5] destroy_process limpa processo");
        proc::ProcessTable::ProcessSnapshot snap_gone{};
        check(!table.get_snapshot(pid, snap_gone), "[5] get_snapshot retorna false apos destroy");
        check(pmm_mgr.used_frames() == 0u, "[5] 0 vazamento no PMM");
    }
}

// ============================================================================
// 6. Ring 3 x86_64 & EL0 ARM64 P1
// ============================================================================
void test_6_ring3_el0_p1() {
    constexpr uint64_t RFLAGS_NT = 1ULL << 14;
    constexpr uint64_t RFLAGS_AC = 1ULL << 18;

    check((ring3_x86::compute_sfmask() & RFLAGS_NT) != 0ULL,
          "[6] compute_sfmask() inclui bit NT (1 << 14)");
    check((ring3_x86::sanitize_user_rflags(~0ULL) & RFLAGS_AC) == 0ULL,
          "[6] sanitize_user_rflags(~0ULL) zera bit AC (1 << 18)");

    check(!el0_arm64::is_valid_el0_spsr(el0_arm64::SPSR_IL_BIT),
          "[6] is_valid_el0_spsr(SPSR_IL_BIT) retorna false");

    el0_arm64::El0TrapFrame tf{};
    tf.x[8] = 0x100000001ULL; // bits altos setados nao podem sofrer aliasing com GIRA_SYS_WRITE (1)
    tf.x[0] = 1ULL;
    tf.x[1] = 0x401000ULL;
    tf.x[2] = 14ULL;
    const auto args = el0_arm64::extract_svc_args(tf);
    check(args.nr != static_cast<uint32_t>(GIRA_SYS_WRITE),
          "[6] extract_svc_args rejeita x8 = 0x100000001ULL sem aliasing com GIRA_SYS_WRITE");
}

// ============================================================================
// 7. Ciclo E2E: 2 processos simultaneos (x86_64 + ARM64) no mesmo PMM
// ============================================================================
void test_7_e2e_dual_arch_cycle() {
    alignas(4096) static uint8_t arena[512u * pmm::PAGE_SIZE];
    pmm::PhysicalMemoryManager pmm_mgr;
    check(pmm_mgr.init_raw(0x50000000ULL, sizeof(arena), arena),
          "[7] PMM compartilhado inicializado para ciclo E2E");
    const size_t init_free = pmm_mgr.free_frames();

    ConsoleLog clog{};
    proc::ProcessTable table;
    table.init(&pmm_mgr, on_console_write, &clog, nullptr);

    uint8_t elf_x86[16384]{};
    uint8_t elf_arm[16384]{};
    const size_t len_x86 = ring3_x86::build_minimal_x86_elf64(elf_x86, sizeof(elf_x86));
    const size_t len_arm = el0_arm64::build_minimal_arm64_elf64(elf_arm, sizeof(elf_arm));

    uint32_t pid_x86 = 0u;
    uint32_t pid_arm = 0u;
    check(table.create_from_elf64(vmm::Arch::X86_64, elf_x86, len_x86, &pid_x86) == proc::ProcErr::OK,
          "[7] criou processo x86_64 no PMM compartilhado");
    check(table.create_from_elf64(vmm::Arch::ARM64, elf_arm, len_arm, &pid_arm) == proc::ProcErr::OK,
          "[7] criou processo ARM64 simultaneamente no mesmo PMM");
    check(pid_x86 != 0u && pid_arm != 0u && pid_x86 != pid_arm && table.active_count() == 2u,
          "[7] 2 processos ativos simultaneamente com PIDs distintos");

    // Isolamento fisico de .rodata (0x401000) entre os 2 processos
    const proc::Process* p_x86 = table.get(pid_x86);
    const proc::Process* p_arm = table.get(pid_arm);
    uint64_t pa_x86 = 0ULL;
    uint64_t pa_arm = 0ULL;
    check(p_x86 != nullptr && p_arm != nullptr &&
          p_x86->vmm.translate(0x401000ULL, &pa_x86) &&
          p_arm->vmm.translate(0x401000ULL, &pa_arm) &&
          pa_x86 != pa_arm,
          "[7] .rodata de x86_64 e ARM64 mapeados em frames fisicos distintos (isolamento real)");

    // GIRA_SYS_WRITE + GIRA_SYS_EXIT em x86_64
    check(table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 16ULL) == 16,
          "[7] GIRA_SYS_WRITE x86_64 retornou 16");
    check(table.handle_syscall(pid_x86, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
          "[7] GIRA_SYS_EXIT x86_64 retornou GIRA_OK");

    // GIRA_SYS_WRITE + GIRA_SYS_EXIT em ARM64
    check(table.handle_syscall(pid_arm, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 14ULL) == 14,
          "[7] GIRA_SYS_WRITE ARM64 retornou 14");
    check(table.handle_syscall(pid_arm, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
          "[7] GIRA_SYS_EXIT ARM64 retornou GIRA_OK");

    // Verifica stdout_buf via get_snapshot
    proc::ProcessTable::ProcessSnapshot snap_x86{};
    proc::ProcessTable::ProcessSnapshot snap_arm{};
    check(table.get_snapshot(pid_x86, snap_x86) &&
          snap_x86.state == proc::State::EXITED && snap_x86.exit_code == 0 &&
          snap_x86.stdout_len == 16u &&
          std::memcmp(snap_x86.stdout_buf, "GiraOS Ring3 OK\n", 16u) == 0,
          "[7] snapshot x86_64 confirma EXITED(0) e stdout_buf == 'GiraOS Ring3 OK\\n'");
    check(table.get_snapshot(pid_arm, snap_arm) &&
          snap_arm.state == proc::State::EXITED && snap_arm.exit_code == 0 &&
          snap_arm.stdout_len == 14u &&
          std::memcmp(snap_arm.stdout_buf, "GiraOS EL0 OK\n", 14u) == 0,
          "[7] snapshot ARM64 confirma EXITED(0) e stdout_buf == 'GiraOS EL0 OK\\n'");

    // Destroi ambos e confirma 0 vazamento no PMM
    check(table.destroy_process(pid_x86), "[7] destroy_process(pid_x86) sucede");
    check(table.destroy_process(pid_arm), "[7] destroy_process(pid_arm) sucede");
    check(table.active_count() == 0u, "[7] active_count == 0");
    check(pmm_mgr.used_frames() == 0u, "[7] pmm.used_frames() == 0 (0 vazamento)");
    check(pmm_mgr.free_frames() == init_free && pmm_mgr.double_free_rejects() == 0ULL,
          "[7] pmm.free_frames() restaurado e 0 double_free_rejects");
}

} // namespace

int main() {
    test_1_pmm_p0_overflow();
    test_2_vmm_p0_arm64_canonical();
    test_3_vmm_p1_guard_protect_destroy();
    test_4_pf_p0_pf01();
    test_5_process_p0();
    test_6_ring3_el0_p1();
    test_7_e2e_dual_arch_cycle();

    std::printf("[GiraOS Fase 1 E2E Integration Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
