// Fase 1 — Rodada 2 (Test-1): Testes ponta a ponta de ProcessTable, ELF64 W^X,
// Ring 3 (x86_64), EL0 (ARM64), syscalls ABI v1 e contencao de faults com PMM real.
#include <cstdio>
#include <cstdint>
#include <cstring>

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

struct ConsoleCapture {
    uint32_t last_pid   = 0u;
    uint32_t last_fd    = 0u;
    size_t   call_count = 0u;
    size_t   len        = 0u;
    uint8_t  buf[proc::STDOUT_BUF_CAP]{};

    void reset() {
        last_pid   = 0u;
        last_fd    = 0u;
        call_count = 0u;
        len        = 0u;
        std::memset(buf, 0, sizeof(buf));
    }
};

void console_write_cb(void* ctx, uint32_t pid, uint32_t fd, const uint8_t* data, size_t len) {
    auto* cap = static_cast<ConsoleCapture*>(ctx);
    if (cap == nullptr) {
        return;
    }
    ++cap->call_count;
    cap->last_pid = pid;
    cap->last_fd  = fd;
    cap->len      = (len < sizeof(cap->buf)) ? len : sizeof(cap->buf);
    if (cap->len > 0u && data != nullptr) {
        std::memcpy(cap->buf, data, cap->len);
    }
}

uint64_t mock_clock_ms() {
    return 123456ULL;
}

uint64_t make_arm64_esr(uint32_t ec, bool wnr, uint32_t fsc) {
    uint64_t v = (static_cast<uint64_t>(ec) << pf::arm64_esr::EC_SHIFT)
               | (fsc & pf::arm64_esr::FSC_MASK);
    if (wnr) {
        v |= pf::arm64_esr::DABT_WNR_BIT;
    }
    return v;
}

void verify_process_layout(const proc::Process* p, const char* tag) {
    check(p != nullptr, tag);
    if (p == nullptr) {
        return;
    }

    // Invariante W^X
    size_t checked = 0u;
    size_t violations = 99u;
    check(p->vmm.verify_wx_invariant(&checked, &violations),
          "vmm.verify_wx_invariant() retorna true");
    check(checked >= 6u && violations == 0u,
          "verify_wx_invariant verificou paginas sem violacoes");

    // .text em 0x400000 -> RX + USER (sem WRITE)
    uint64_t text_pa = 0ULL;
    uint32_t text_perms = 0u;
    check(p->vmm.translate(0x400000ULL, &text_pa, &text_perms),
          ".text traduzivel no VMM");
    check(text_pa != 0ULL &&
          text_perms == (vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER),
          ".text mapeado exatamente como RX+USER");

    // .rodata em 0x401000 -> RO + USER (sem WRITE nem EXEC)
    uint64_t ro_pa = 0ULL;
    uint32_t ro_perms = 0u;
    check(p->vmm.translate(0x401000ULL, &ro_pa, &ro_perms),
          ".rodata traduzivel no VMM");
    check(ro_pa != 0ULL &&
          ro_perms == (vmm::PERM_READ | vmm::PERM_USER),
          ".rodata mapeado exatamente como RO+USER");

    // Pilha: 4 paginas RW + USER abaixo de user_stack_top
    const uint64_t stack_base = p->user_stack_top
        - static_cast<uint64_t>(proc::USER_STACK_PAGES) * vmm::PAGE_SIZE;
    bool all_stack_rw = true;
    for (size_t i = 0; i < proc::USER_STACK_PAGES; ++i) {
        uint64_t sp_pa = 0ULL;
        uint32_t sp_perms = 0u;
        const uint64_t va = stack_base + static_cast<uint64_t>(i) * vmm::PAGE_SIZE;
        if (!p->vmm.translate(va, &sp_pa, &sp_perms) ||
            sp_pa == 0ULL ||
            sp_perms != (vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER)) {
            all_stack_rw = false;
        }
    }
    check(all_stack_rw, "todas as paginas da pilha mapeadas como RW+USER");

    // Pagina abaixo da pilha -> PERM_GUARD (nao presente)
    const uint64_t expected_guard = stack_base - vmm::PAGE_SIZE;
    check(p->user_stack_guard == expected_guard,
          "user_stack_guard corresponde a pagina imediatamente abaixo da pilha");
    uint64_t guard_pa = 0xDEADBEEFULL;
    uint32_t guard_perms = 0u;
    const bool guard_present = p->vmm.translate(expected_guard, &guard_pa, &guard_perms);
    check(!guard_present && (guard_perms & vmm::PERM_GUARD) != 0u,
          "pagina abaixo da pilha e nao-presente com PERM_GUARD");
}

} // namespace

int main() {
    // Arena real de 2 MiB (512 frames de 4 KiB) para o PMM
    constexpr size_t ARENA_FRAMES = 512u;
    constexpr size_t ARENA_BYTES  = ARENA_FRAMES * pmm::PAGE_SIZE;
    alignas(4096) static uint8_t ram_arena[ARENA_BYTES];
    std::memset(ram_arena, 0xA5, sizeof(ram_arena));

    pmm::PhysicalMemoryManager pmm_mgr;
    check(pmm_mgr.init_raw(0x10000000ULL, ARENA_BYTES, ram_arena),
          "PMM inicializado com arena real de 2 MiB");
    const size_t initial_free = pmm_mgr.free_frames();
    check(pmm_mgr.used_frames() == 0u && initial_free > 400u,
          "PMM comencando com 0 frames usados");

    ConsoleCapture cap{};
    proc::ProcessTable table;
    table.init(&pmm_mgr, console_write_cb, &cap, mock_clock_ms);
    check(table.active_count() == 0u, "ProcessTable inicialmente vazia");

    // ------------------------------------------------------------------------
    // 1. Geracao e carga de ELF64 valido x86_64 e ARM64
    // ------------------------------------------------------------------------
    uint8_t elf_x86[16384]{};
    const size_t elf_x86_len = ring3_x86::build_minimal_x86_elf64(elf_x86, sizeof(elf_x86));
    check(elf_x86_len == ring3_x86::MINIMAL_ELF_TOTAL_SIZE && elf_x86_len > 0u,
          "build_minimal_x86_elf64 gerou ELF64 valido");

    uint8_t elf_arm[16384]{};
    const size_t elf_arm_len = el0_arm64::build_minimal_arm64_elf64(elf_arm, sizeof(elf_arm));
    check(elf_arm_len > 0x2000u, "build_minimal_arm64_elf64 gerou ELF64 valido");

    uint32_t pid_x86 = 0u;
    uint32_t pid_arm = 0u;
    check(table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &pid_x86) == proc::ProcErr::OK,
          "create_from_elf64 carrega ELF64 x86_64");
    check(table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &pid_arm) == proc::ProcErr::OK,
          "create_from_elf64 carrega ELF64 ARM64");
    check(pid_x86 != 0u && pid_arm != 0u && pid_x86 != pid_arm,
          "PIDs distintos atribuidos aos processos x86_64 e ARM64");
    check(table.active_count() == 2u, "active_count == 2");
    check(pmm_mgr.used_frames() > 0u, "PMM alocou frames para os dois processos");

    // ------------------------------------------------------------------------
    // 2. Verificacao W^X, .text RX+USER, .rodata RO+USER, pilha RW+USER, guard
    // ------------------------------------------------------------------------
    const proc::Process* p_x86 = table.get(pid_x86);
    const proc::Process* p_arm = table.get(pid_arm);
    verify_process_layout(p_x86, "layout x86_64 valido");
    verify_process_layout(p_arm, "layout ARM64 valido");

    if (p_x86 != nullptr) {
        check(p_x86->state == proc::State::READY && p_x86->arch == vmm::Arch::X86_64 &&
              p_x86->user_entry == 0x400000ULL && p_x86->kernel_stack_phys != 0ULL,
              "metadados do processo x86_64 corretos");
        ring3_x86::IretFrame iret{};
        check(ring3_x86::build_iret_frame(p_x86->user_entry, p_x86->user_stack_top, iret),
              "build_iret_frame aceita entry e stack do processo x86_64");
        check(iret.rip == 0x400000ULL && iret.cs == ring3_x86::SEL_USER_CS &&
              iret.ss == ring3_x86::SEL_USER_DS && iret.rflags == ring3_x86::USER_RFLAGS_SAFE,
              "IretFrame x86_64 com seletores Ring 3 e RFLAGS seguros");
    }

    if (p_arm != nullptr) {
        check(p_arm->state == proc::State::READY && p_arm->arch == vmm::Arch::ARM64 &&
              p_arm->user_entry == 0x400000ULL && p_arm->kernel_stack_phys != 0ULL,
              "metadados do processo ARM64 corretos");
        el0_arm64::El0TrapFrame tf{};
        check(el0_arm64::build_el0_frame(p_arm->user_entry, p_arm->user_stack_top, tf),
              "build_el0_frame aceita entry e stack do processo ARM64");
        check(tf.elr_el1 == 0x400000ULL && tf.sp_el0 == p_arm->user_stack_top &&
              el0_arm64::is_valid_el0_spsr(tf.spsr_el1),
              "El0TrapFrame ARM64 com SPSR EL0t valido");
        const uint64_t ttbr0 = el0_arm64::encode_ttbr0(p_arm->vmm.root_phys(), p_arm->asid);
        check(ttbr0 != 0ULL && (ttbr0 >> 48) == p_arm->asid,
              "encode_ttbr0 codifica root_phys e ASID do processo ARM64");
    }

    // ------------------------------------------------------------------------
    // 3. Rejeicao de ELF64 com segmento W+X (0 vazamento no PMM)
    // ------------------------------------------------------------------------
    {
        uint8_t bad_wx_x86[16384]{};
        std::memcpy(bad_wx_x86, elf_x86, elf_x86_len);
        // Program Header 0 fica em offset 64; p_flags fica em +4 (offset 68)
        bad_wx_x86[68] = static_cast<uint8_t>(elf_val::PF_R | elf_val::PF_W | elf_val::PF_X);

        const size_t used_before = pmm_mgr.used_frames();
        uint32_t bad_pid = 999u;
        const auto err = table.create_from_elf64(vmm::Arch::X86_64, bad_wx_x86, elf_x86_len, &bad_pid);
        check(err == proc::ProcErr::ERR_WX && bad_pid == 0u,
              "ELF64 x86_64 com segmento W+X rejeitado com ERR_WX");
        check(pmm_mgr.used_frames() == used_before,
              "0 vazamento de frames no PMM apos rejeicao W+X (x86_64)");

        uint8_t bad_wx_arm[16384]{};
        std::memcpy(bad_wx_arm, elf_arm, elf_arm_len);
        bad_wx_arm[68] = static_cast<uint8_t>(elf_val::PF_R | elf_val::PF_W | elf_val::PF_X);
        const auto err_arm = table.create_from_elf64(vmm::Arch::ARM64, bad_wx_arm, elf_arm_len, &bad_pid);
        check(err_arm == proc::ProcErr::ERR_WX && bad_pid == 0u,
              "ELF64 ARM64 com segmento W+X rejeitado com ERR_WX");
        check(pmm_mgr.used_frames() == used_before,
              "0 vazamento de frames no PMM apos rejeicao W+X (ARM64)");
    }

    // ------------------------------------------------------------------------
    // 4. Rejeicao de ELF64 com arquitetura errada (0 vazamento no PMM)
    // ------------------------------------------------------------------------
    {
        const size_t used_before = pmm_mgr.used_frames();
        uint32_t bad_pid = 999u;
        check(table.create_from_elf64(vmm::Arch::X86_64, elf_arm, elf_arm_len, &bad_pid) ==
              proc::ProcErr::ERR_INVALID_ELF && bad_pid == 0u,
              "ELF64 ARM64 rejeitado em Arch::X86_64");
        check(pmm_mgr.used_frames() == used_before,
              "0 vazamento no PMM apos rejeicao ARM64-em-x86_64");

        check(table.create_from_elf64(vmm::Arch::ARM64, elf_x86, elf_x86_len, &bad_pid) ==
              proc::ProcErr::ERR_INVALID_ELF && bad_pid == 0u,
              "ELF64 x86_64 rejeitado em Arch::ARM64");
        check(pmm_mgr.used_frames() == used_before,
              "0 vazamento no PMM apos rejeicao x86_64-em-ARM64");
    }

    // ------------------------------------------------------------------------
    // 5. GIRA_SYS_WRITE lendo string real do VMM -> callback + stdout_buf
    // ------------------------------------------------------------------------
    {
        cap.reset();
        const int64_t wr_x86 = table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 16ULL);
        check(wr_x86 == 16, "GIRA_SYS_WRITE x86_64 retorna 16 bytes");
        check(cap.call_count == 1u && cap.last_pid == pid_x86 && cap.last_fd == 1u &&
              cap.len == 16u && std::memcmp(cap.buf, "GiraOS Ring3 OK\n", 16u) == 0,
              "callback de console recebeu 'GiraOS Ring3 OK\\n' do processo x86_64");
        p_x86 = table.get(pid_x86);
        check(p_x86 != nullptr && p_x86->stdout_len == 16u &&
              std::memcmp(p_x86->stdout_buf, "GiraOS Ring3 OK\n", 16u) == 0,
              "stdout_buf x86_64 contem 'GiraOS Ring3 OK\\n'");

        // ARM64: simula extracao de argumentos via El0TrapFrame
        cap.reset();
        el0_arm64::El0TrapFrame svc_tf{};
        svc_tf.x[8] = GIRA_SYS_WRITE;
        svc_tf.x[0] = 1ULL;
        svc_tf.x[1] = 0x401000ULL;
        svc_tf.x[2] = 14ULL;
        const auto args = el0_arm64::extract_svc_args(svc_tf);
        const int64_t wr_arm = table.handle_syscall(pid_arm, args.nr, args.a0, args.a1, args.a2);
        el0_arm64::set_svc_return(svc_tf, wr_arm);
        check(wr_arm == 14 && svc_tf.x[0] == 14ULL, "GIRA_SYS_WRITE ARM64 retorna 14 bytes em x0");
        check(cap.call_count == 1u && cap.last_pid == pid_arm && cap.last_fd == 1u &&
              cap.len == 14u && std::memcmp(cap.buf, "GiraOS EL0 OK\n", 14u) == 0,
              "callback de console recebeu 'GiraOS EL0 OK\\n' do processo ARM64");
        p_arm = table.get(pid_arm);
        check(p_arm != nullptr && p_arm->stdout_len == 14u &&
              std::memcmp(p_arm->stdout_buf, "GiraOS EL0 OK\n", 14u) == 0,
              "stdout_buf ARM64 contem 'GiraOS EL0 OK\\n'");

        check(table.handle_syscall(pid_x86, GIRA_SYS_YIELD, 0ULL, 0ULL, 0ULL) == GIRA_OK,
              "GIRA_SYS_YIELD retorna GIRA_OK");
        check(table.handle_syscall(pid_x86, GIRA_SYS_CLOCK_MS, 0ULL, 0ULL, 0ULL) == 123456,
              "GIRA_SYS_CLOCK_MS retorna relogio mockado");
    }

    // ------------------------------------------------------------------------
    // 6. Testes negativos de GIRA_SYS_WRITE -> GIRA_EFAULT
    // ------------------------------------------------------------------------
    {
        cap.reset();
        check(table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 1ULL, 0x0ULL, 8ULL) == GIRA_EFAULT,
              "GIRA_SYS_WRITE com ponteiro nulo retorna GIRA_EFAULT");
        check(table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 1ULL, 0xFFFF800000001000ULL, 8ULL) == GIRA_EFAULT,
              "GIRA_SYS_WRITE com ponteiro de kernel retorna GIRA_EFAULT");
        check(table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 1ULL, 0x0000000000500000ULL, 8ULL) == GIRA_EFAULT,
              "GIRA_SYS_WRITE com ponteiro nao mapeado retorna GIRA_EFAULT");
        check(table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 1ULL, p_x86->user_stack_guard, 8ULL) == GIRA_EFAULT,
              "GIRA_SYS_WRITE apontando para GUARD_PAGE retorna GIRA_EFAULT");
        check(table.handle_syscall(pid_x86, GIRA_SYS_WRITE, 3ULL, 0x401000ULL, 8ULL) == GIRA_EINVAL,
              "GIRA_SYS_WRITE com fd invalido retorna GIRA_EINVAL");
        check(cap.call_count == 0u, "callback de console nao e chamado em GIRA_SYS_WRITE invalido");
    }

    // ------------------------------------------------------------------------
    // 7. GIRA_SYS_EXIT -> State::EXITED, exit_code == 0
    // ------------------------------------------------------------------------
    {
        check(table.handle_syscall(pid_x86, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
              "GIRA_SYS_EXIT x86_64 retorna GIRA_OK");
        p_x86 = table.get(pid_x86);
        check(p_x86 != nullptr && p_x86->state == proc::State::EXITED && p_x86->exit_code == 0,
              "processo x86_64 transiciona para State::EXITED com exit_code == 0");
        check(table.handle_syscall(pid_x86, GIRA_SYS_YIELD, 0ULL, 0ULL, 0ULL) == GIRA_EPERM,
              "syscall em processo EXITED retorna GIRA_EPERM");

        check(table.handle_syscall(pid_arm, GIRA_SYS_EXIT, 0ULL, 0ULL, 0ULL) == GIRA_OK,
              "GIRA_SYS_EXIT ARM64 retorna GIRA_OK");
        p_arm = table.get(pid_arm);
        check(p_arm != nullptr && p_arm->state == proc::State::EXITED && p_arm->exit_code == 0,
              "processo ARM64 transiciona para State::EXITED com exit_code == 0");
    }

    // ------------------------------------------------------------------------
    // 8. Isolamento de falha destrutiva em Ring 3 / EL0 -> State::KILLED sem panic
    // ------------------------------------------------------------------------
    uint32_t fault_pids[5]{};
    {
        pf::FaultStats fstats{};
        // Cria 4 processos para sofrerem falhas + 1 processo saudavel para provar isolamento
        check(table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &fault_pids[0]) == proc::ProcErr::OK,
              "criou processo para teste NULL_GUARD");
        check(table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &fault_pids[1]) == proc::ProcErr::OK,
              "criou processo para teste KERNEL_ADDR_FROM_USER");
        check(table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &fault_pids[2]) == proc::ProcErr::OK,
              "criou processo para teste GUARD_PAGE");
        check(table.create_from_elf64(vmm::Arch::ARM64, elf_arm, elf_arm_len, &fault_pids[3]) == proc::ProcErr::OK,
              "criou processo para teste WX_VIOLATION");
        check(table.create_from_elf64(vmm::Arch::X86_64, elf_x86, elf_x86_len, &fault_pids[4]) == proc::ProcErr::OK,
              "criou processo irmao saudavel");

        // 8a) NULL_GUARD (x86_64 Ring 3)
        {
            const auto ctx = pf::decode_x86_pf(0x0ULL, 0x400000ULL, pf::x86_pf_bits::USER, fault_pids[0]);
            const auto res = table.handle_user_fault(fault_pids[0], ctx, &fstats);
            const auto* p  = table.get(fault_pids[0]);
            check(res.action == pf::Action::KILL_USER_PROCESS &&
                  res.reason == pf::FaultReason::NULL_GUARD,
                  "NULL_GUARD em Ring 3 -> KILL_USER_PROCESS");
            check(p != nullptr && p->state == proc::State::KILLED &&
                  p->kill_reason == pf::FaultReason::NULL_GUARD,
                  "processo marcado State::KILLED com reason NULL_GUARD");
        }

        // 8b) KERNEL_ADDR_FROM_USER (ARM64 EL0 Data Abort)
        {
            const uint64_t esr = make_arm64_esr(pf::arm64_esr::EC_DABT_LOWER, false, 0x07u);
            const auto ctx = pf::decode_arm64_abort(0xFFFF800000001000ULL, 0x400000ULL, esr, fault_pids[1]);
            const auto res = table.handle_user_fault(fault_pids[1], ctx, &fstats);
            const auto* p  = table.get(fault_pids[1]);
            check(res.action == pf::Action::KILL_USER_PROCESS &&
                  res.reason == pf::FaultReason::KERNEL_ADDR_FROM_USER,
                  "KERNEL_ADDR_FROM_USER em EL0 -> KILL_USER_PROCESS");
            check(p != nullptr && p->state == proc::State::KILLED &&
                  p->kill_reason == pf::FaultReason::KERNEL_ADDR_FROM_USER,
                  "processo marcado State::KILLED com reason KERNEL_ADDR_FROM_USER");
        }

        // 8c) GUARD_PAGE da pilha (x86_64 Ring 3)
        {
            const auto* p_before = table.get(fault_pids[2]);
            const uint64_t guard_va = (p_before != nullptr) ? p_before->user_stack_guard : 0ULL;
            const auto ctx = pf::decode_x86_pf(guard_va + 64ULL, 0x400010ULL,
                                               pf::x86_pf_bits::USER | pf::x86_pf_bits::WRITE, fault_pids[2]);
            const auto res = table.handle_user_fault(fault_pids[2], ctx, &fstats);
            const auto* p  = table.get(fault_pids[2]);
            check(res.action == pf::Action::KILL_USER_PROCESS &&
                  res.reason == pf::FaultReason::GUARD_PAGE,
                  "acesso a GUARD_PAGE da pilha -> KILL_USER_PROCESS");
            check(p != nullptr && p->state == proc::State::KILLED &&
                  p->kill_reason == pf::FaultReason::GUARD_PAGE,
                  "processo marcado State::KILLED com reason GUARD_PAGE");
        }

        // 8d) WX_VIOLATION (ARM64 EL0 tentando executar pagina RW da pilha)
        {
            const auto* p_before = table.get(fault_pids[3]);
            const uint64_t stack_va = (p_before != nullptr) ? (p_before->user_stack_top - vmm::PAGE_SIZE) : 0ULL;
            const uint64_t esr = make_arm64_esr(pf::arm64_esr::EC_IABT_LOWER, false, 0x0Fu);
            const auto ctx = pf::decode_arm64_abort(stack_va, stack_va, esr, fault_pids[3]);
            const auto res = table.handle_user_fault(fault_pids[3], ctx, &fstats);
            const auto* p  = table.get(fault_pids[3]);
            check(res.action == pf::Action::KILL_USER_PROCESS &&
                  res.reason == pf::FaultReason::WX_VIOLATION &&
                  res.signal_or_errno == GIRA_EPERM,
                  "execucao na pilha em EL0 -> KILL_USER_PROCESS + WX_VIOLATION");
            check(p != nullptr && p->state == proc::State::KILLED &&
                  p->kill_reason == pf::FaultReason::WX_VIOLATION,
                  "processo marcado State::KILLED com reason WX_VIOLATION");
        }

        // Zero kernel panics e processo irmao intacto
        check(pf::FaultStats::load(fstats.kernel_panics) == 0ULL &&
              pf::FaultStats::load(fstats.user_kills) == 4ULL,
              "4 processos user encerrados com 0 kernel_panics");
        const auto* sibling = table.get(fault_pids[4]);
        check(sibling != nullptr && sibling->state == proc::State::READY,
              "processo irmao permanece READY apos falhas de outros processos");
        check(table.handle_syscall(fault_pids[4], GIRA_SYS_WRITE, 1ULL, 0x401000ULL, 16ULL) == 16,
              "processo irmao continua executando syscalls normalmente");
    }

    // ------------------------------------------------------------------------
    // 9. destroy_process em todos os processos -> pmm.used_frames() == 0
    // ------------------------------------------------------------------------
    check(table.destroy_process(pid_x86), "destroy_process(pid_x86) sucede");
    check(!table.destroy_process(pid_x86), "destroy_process repetido retorna false");
    check(table.destroy_process(pid_arm), "destroy_process(pid_arm) sucede");
    for (size_t i = 0; i < 5u; ++i) {
        check(table.destroy_process(fault_pids[i]), "destroy_process em processo de teste sucede");
    }
    check(table.active_count() == 0u, "active_count == 0 apos destruir todos os processos");
    check(pmm_mgr.used_frames() == 0u, "pmm.used_frames() == 0 (0 vazamento de frames!)");
    check(pmm_mgr.free_frames() == initial_free, "pmm.free_frames() restaurado ao valor inicial");
    check(pmm_mgr.double_free_rejects() == 0ULL, "0 double_free_rejects durante todo o ciclo");

    std::printf("[GiraOS Fase 1 Process + ELF64 Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
