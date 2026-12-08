#ifndef GIRAOS_KERNEL_PROCESS_HPP
#define GIRAOS_KERNEL_PROCESS_HPP

// GiraOS Elite v4.4 - Gerenciador de Processos de Usuario (Phase 1, Round 2)
// Isolamento por espaco de enderecamento (VmmSpace), carga ELF64 W^X,
// copy_from_user seguro, despacho de syscalls ABI v1 e contencao de faults.
// Codigo 100% freestanding C++20 sem dependencias de libc/STL.

#include <stdint.h>
#include <stddef.h>

#include "abi/giraos_abi_v1.h"
#include "pmm.hpp"
#include "vmm.hpp"
#include "page_fault.hpp"
#include "elf_validate.hpp"
#include "user_access.hpp"
#include "spinlock.hpp"

namespace proc {

inline constexpr size_t   MAX_PROCS              = 16u;
inline constexpr uint64_t DEFAULT_USER_STACK_TOP = 0x000000007FFF0000ULL;
inline constexpr size_t   USER_STACK_PAGES       = 4u;
inline constexpr size_t   STDOUT_BUF_CAP         = 256u;

enum class State : uint8_t {
    UNUSED  = 0,
    READY   = 1,
    RUNNING = 2,
    EXITED  = 3,
    KILLED  = 4,
};

enum class ProcErr : int32_t {
    OK              = 0,
    ERR_FULL        = 1,
    ERR_INVALID_ELF = 2,
    ERR_WX          = 3,
    ERR_OOM         = 4,
    ERR_MAP         = 5,
    ERR_NOT_FOUND   = 6,
    ERR_BAD_STATE   = 7,
};

using ConsoleWriteFn = void (*)(void* ctx, uint32_t pid, uint32_t fd, const uint8_t* data, size_t len);
using ClockMsFn      = uint64_t (*)();

struct Process {
    uint32_t        pid               = 0u;
    uint16_t        asid              = 0u;
    State           state             = State::UNUSED;
    vmm::Arch       arch              = vmm::Arch::X86_64;
    vmm::VmmSpace   vmm{};
    uint64_t        user_entry        = 0ULL;
    uint64_t        user_stack_top    = 0ULL;
    uint64_t        user_stack_guard  = 0ULL;
    uint64_t        kernel_stack_phys = 0ULL;
    int64_t         exit_code         = 0;
    pf::FaultReason kill_reason       = pf::FaultReason::NOT_PRESENT;
    uint64_t        syscalls_handled  = 0ULL;
    uint8_t         stdout_buf[STDOUT_BUF_CAP]{};
    size_t          stdout_len        = 0u;

    constexpr Process() noexcept = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
};

class ProcessTable {
public:
    static constexpr size_t MAX_PROCS = proc::MAX_PROCS;

    constexpr ProcessTable() noexcept = default;
    ProcessTable(const ProcessTable&) = delete;
    ProcessTable& operator=(const ProcessTable&) = delete;

    void init(pmm::PhysicalMemoryManager* pmm,
              ConsoleWriteFn write_cb = nullptr,
              void* write_ctx = nullptr,
              uint64_t (*clock_ms)() = nullptr) noexcept {
        gira::IrqSpinGuard guard(lock_);

        for (size_t i = 0; i < MAX_PROCS; ++i) {
            if (procs_[i].state != State::UNUSED) {
                procs_[i].vmm.destroy(true);
                if (procs_[i].kernel_stack_phys != 0ULL && pmm_ != nullptr) {
                    static_cast<void>(pmm_->free_frame(procs_[i].kernel_stack_phys));
                }
                reset_slot_locked(procs_[i]);
            }
        }

        pmm_       = pmm;
        write_cb_  = write_cb;
        write_ctx_ = write_ctx;
        clock_ms_  = clock_ms;
        next_pid_  = 1u;
        next_asid_ = 1u;
    }

    ProcErr create_from_elf64(vmm::Arch arch,
                              const uint8_t* elf_img,
                              size_t elf_len,
                              uint32_t* out_pid) noexcept {
        gira::IrqSpinGuard guard(lock_);

        if (out_pid != nullptr) {
            *out_pid = 0u;
        }
        if (pmm_ == nullptr || !pmm_->is_initialized()) {
            return ProcErr::ERR_BAD_STATE;
        }

        // 1. Validacao ELF64 e casamento de arquitetura (EM_X86_64 vs EM_AARCH64)
        elf_val::Summary summary{};
        const elf_val::Err verr = elf_val::validate_elf64(elf_img, elf_len, summary);
        if (verr == elf_val::Err::WX_VIOLATION) {
            return ProcErr::ERR_WX;
        }
        if (verr != elf_val::Err::OK) {
            return ProcErr::ERR_INVALID_ELF;
        }

        const uint16_t expected_machine =
            (arch == vmm::Arch::X86_64) ? elf_val::EM_X86_64 : elf_val::EM_AARCH64;
        if (summary.machine != expected_machine) {
            return ProcErr::ERR_INVALID_ELF;
        }

        // [R2-Adv-1 P0/P1] Pre-validacao: e_entry deve pertencer a um PT_LOAD PF_X,
        // e nenhum segmento PT_LOAD pode colidir com a faixa da pilha [guard_va, stack_top).
        const uint64_t pre_stack_top = DEFAULT_USER_STACK_TOP;
        const uint64_t pre_stack_base = pre_stack_top - static_cast<uint64_t>(USER_STACK_PAGES) * vmm::PAGE_SIZE;
        const uint64_t pre_guard_va = pre_stack_base - vmm::PAGE_SIZE;
        bool entry_in_exec_seg = false;
        for (uint32_t i = 0; i < summary.load_count; ++i) {
            const elf_val::Segment& seg = summary.loads[i];
            if ((seg.flags & (elf_val::PF_R | elf_val::PF_W | elf_val::PF_X)) == 0u) {
                return ProcErr::ERR_INVALID_ELF;
            }
            const uint64_t seg_lo = seg.vaddr & ~vmm::PAGE_MASK;
            const uint64_t seg_hi = ((seg.vaddr + seg.memsz - 1ULL) | vmm::PAGE_MASK);
            if (!(seg_hi < pre_guard_va || seg_lo >= pre_stack_top)) {
                return ProcErr::ERR_INVALID_ELF;
            }
            if ((seg.flags & elf_val::PF_X) != 0u &&
                summary.entry >= seg.vaddr &&
                summary.entry < seg.vaddr + seg.memsz) {
                entry_in_exec_seg = true;
            }
        }
        if (!entry_in_exec_seg) {
            return ProcErr::ERR_INVALID_ELF;
        }

        // Reserva um slot livre na tabela de processos
        Process* slot = find_free_slot_locked();
        if (slot == nullptr) {
            return ProcErr::ERR_FULL;
        }
        reset_slot_locked(*slot);

        auto rollback = [&]() noexcept {
            slot->vmm.destroy(true);
            if (slot->kernel_stack_phys != 0ULL) {
                static_cast<void>(pmm_->free_frame(slot->kernel_stack_phys));
                slot->kernel_stack_phys = 0ULL;
            }
            reset_slot_locked(*slot);
        };

        // 2. Inicializa espaco virtual do processo
        const vmm::Status init_st = slot->vmm.init(arch, vmm::make_allocator(*pmm_));
        if (init_st != vmm::Status::OK) {
            reset_slot_locked(*slot);
            return map_vmm_err(init_st);
        }

        // 3. Mapeia cada segmento PT_LOAD pagina a pagina com W^X estrito
        for (uint32_t i = 0; i < summary.load_count; ++i) {
            const elf_val::Segment& seg = summary.loads[i];
            if ((seg.flags & elf_val::PF_W) != 0u && (seg.flags & elf_val::PF_X) != 0u) {
                rollback();
                return ProcErr::ERR_WX;
            }

            uint32_t perms = vmm::PERM_READ | vmm::PERM_USER;
            if ((seg.flags & elf_val::PF_X) != 0u) {
                perms = vmm::PERM_READ | vmm::PERM_EXEC | vmm::PERM_USER;
            } else if ((seg.flags & elf_val::PF_W) != 0u) {
                perms = vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER;
            }

            const uint64_t seg_start  = seg.vaddr;
            const uint64_t seg_end    = seg.vaddr + seg.memsz;
            const uint64_t file_end   = seg.vaddr + seg.filesz;
            const uint64_t first_page = seg_start & ~vmm::PAGE_MASK;
            const uint64_t last_page  = (seg_end - 1ULL) & ~vmm::PAGE_MASK;

            for (uint64_t page_va = first_page; ; page_va += vmm::PAGE_SIZE) {
                const uint64_t frame_phys = pmm_->alloc_frame(true);
                if (frame_phys == 0ULL) {
                    rollback();
                    return ProcErr::ERR_OOM;
                }

                auto* frame_virt = static_cast<uint8_t*>(pmm_->phys_to_virt(frame_phys));
                if (frame_virt == nullptr) {
                    static_cast<void>(pmm_->free_frame(frame_phys));
                    rollback();
                    return ProcErr::ERR_MAP;
                }

                const uint64_t page_end = page_va + vmm::PAGE_SIZE;
                const uint64_t copy_lo  = (page_va > seg_start) ? page_va : seg_start;
                const uint64_t copy_hi  = (page_end < file_end) ? page_end : file_end;
                if (copy_lo < copy_hi) {
                    const size_t dst_off = static_cast<size_t>(copy_lo - page_va);
                    const size_t src_off = static_cast<size_t>(seg.offset + (copy_lo - seg_start));
                    const size_t nbytes  = static_cast<size_t>(copy_hi - copy_lo);
                    for (size_t b = 0; b < nbytes; ++b) {
                        frame_virt[dst_off + b] = elf_img[src_off + b];
                    }
                }

                const vmm::Status map_st = slot->vmm.map_page(page_va, frame_phys, perms);
                if (map_st != vmm::Status::OK) {
                    static_cast<void>(pmm_->free_frame(frame_phys));
                    rollback();
                    return map_vmm_err(map_st);
                }

                if (page_va == last_page) {
                    break;
                }
            }
        }

        // 4. Mapeia pilha de usuario (4 paginas RW+USER) + 1 pagina de guarda abaixo
        constexpr uint64_t stack_top  = DEFAULT_USER_STACK_TOP;
        constexpr uint64_t stack_base = stack_top - static_cast<uint64_t>(USER_STACK_PAGES) * vmm::PAGE_SIZE;
        constexpr uint64_t guard_va   = stack_base - vmm::PAGE_SIZE;

        for (size_t sp = 0; sp < USER_STACK_PAGES; ++sp) {
            const uint64_t page_va    = stack_base + static_cast<uint64_t>(sp) * vmm::PAGE_SIZE;
            const uint64_t frame_phys = pmm_->alloc_frame(true);
            if (frame_phys == 0ULL) {
                rollback();
                return ProcErr::ERR_OOM;
            }

            const vmm::Status map_st = slot->vmm.map_page(
                page_va, frame_phys, vmm::PERM_READ | vmm::PERM_WRITE | vmm::PERM_USER);
            if (map_st != vmm::Status::OK) {
                static_cast<void>(pmm_->free_frame(frame_phys));
                rollback();
                return map_vmm_err(map_st);
            }
        }

        const vmm::Status guard_st = slot->vmm.map_page(
            guard_va, 0ULL, vmm::PERM_GUARD | vmm::PERM_USER);
        if (guard_st != vmm::Status::OK) {
            rollback();
            return map_vmm_err(guard_st);
        }

        // 5. Aloca 1 frame fisico para pilha de kernel / TSS.RSP0
        const uint64_t kstack_phys = pmm_->alloc_frame(true);
        if (kstack_phys == 0ULL) {
            rollback();
            return ProcErr::ERR_OOM;
        }
        slot->kernel_stack_phys = kstack_phys;

        // 6. Auditoria obrigatoria da invariante W^X
        size_t checked    = 0u;
        size_t violations = 0u;
        if (!slot->vmm.verify_wx_invariant(&checked, &violations) || violations != 0u) {
            rollback();
            return ProcErr::ERR_WX;
        }

        // 7. Commit do processo pronto para execucao
        slot->pid              = alloc_pid_locked();
        slot->asid             = alloc_asid_locked();
        slot->state            = State::READY;
        slot->arch             = arch;
        slot->user_entry       = summary.entry;
        slot->user_stack_top   = stack_top;
        slot->user_stack_guard = guard_va;
        slot->exit_code        = 0;
        slot->kill_reason      = pf::FaultReason::NOT_PRESENT;
        slot->syscalls_handled = 0ULL;
        slot->stdout_len       = 0u;

        if (out_pid != nullptr) {
            *out_pid = slot->pid;
        }
        return ProcErr::OK;
    }

    bool copy_from_user(uint32_t pid,
                        uint64_t user_va,
                        uint8_t* dst,
                        size_t len) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        const Process* p = find_by_pid_locked(pid);
        if (p == nullptr) {
            return false;
        }
        return copy_from_user_locked(*p, user_va, dst, len);
    }

    int64_t handle_syscall(uint32_t pid,
                           uint32_t nr,
                           uint64_t a0,
                           uint64_t a1,
                           uint64_t a2) noexcept {
        ConsoleWriteFn cb       = nullptr;
        void*          cb_ctx   = nullptr;
        ClockMsFn      clock_fn = nullptr;
        uint8_t        write_tmp[STDOUT_BUF_CAP]{};
        size_t         write_len = 0u;
        uint32_t       write_fd  = 0u;
        int64_t        ret       = GIRA_EINVAL;

        {
            gira::IrqSpinGuard guard(lock_);
            Process* p = find_by_pid_locked(pid);
            if (p == nullptr) {
                return GIRA_EINVAL;
            }
            if (p->state != State::READY && p->state != State::RUNNING) {
                return GIRA_EPERM;
            }

            ++p->syscalls_handled;

            switch (nr) {
                case GIRA_SYS_WRITE: {
                    if (a0 != 1ULL && a0 != 2ULL) {
                        return GIRA_EINVAL;
                    }
                    if (a2 == 0ULL) {
                        if (!user_access::validate_user_range(a1, 0u)) {
                            return GIRA_EFAULT;
                        }
                        return 0;
                    }
                    if (a2 > static_cast<uint64_t>(~static_cast<size_t>(0)) ||
                        !user_access::validate_user_range(a1, static_cast<size_t>(a2))) {
                        return GIRA_EFAULT;
                    }
                    const size_t to_write = (a2 > STDOUT_BUF_CAP)
                        ? STDOUT_BUF_CAP
                        : static_cast<size_t>(a2);
                    if (!copy_from_user_locked(*p, a1, write_tmp, to_write)) {
                        return GIRA_EFAULT;
                    }
                    for (size_t i = 0; i < to_write && p->stdout_len < STDOUT_BUF_CAP; ++i) {
                        p->stdout_buf[p->stdout_len++] = write_tmp[i];
                    }
                    cb        = write_cb_;
                    cb_ctx    = write_ctx_;
                    write_len = to_write;
                    write_fd  = static_cast<uint32_t>(a0);
                    ret       = static_cast<int64_t>(to_write);
                    break;
                }
                case GIRA_SYS_EXIT: {
                    p->state     = State::EXITED;
                    p->exit_code = static_cast<int64_t>(a0);
                    return GIRA_OK;
                }
                case GIRA_SYS_YIELD: {
                    return GIRA_OK;
                }
                case GIRA_SYS_CLOCK_MS: {
                    clock_fn = clock_ms_;
                    if (clock_fn == nullptr) {
                        return GIRA_EPERM;
                    }
                    break;
                }
                default:
                    return GIRA_EINVAL;
            }
        }

        if (nr == GIRA_SYS_WRITE) {
            if (cb != nullptr && write_len > 0u) {
                cb(cb_ctx, pid, write_fd, write_tmp, write_len);
            }
            return ret;
        }
        if (nr == GIRA_SYS_CLOCK_MS) {
            return static_cast<int64_t>(clock_fn());
        }
        return ret;
    }

    pf::FaultResult handle_user_fault(uint32_t pid,
                                      const pf::FaultContext& ctx,
                                      pf::FaultStats* stats = nullptr) noexcept {
        gira::IrqSpinGuard guard(lock_);

        pf::FaultStats* target_stats = (stats != nullptr) ? stats : &pf::g_stats;
        Process* p = find_by_pid_locked(pid);
        if (p == nullptr) {
            return pf::handle_fault(ctx, nullptr, false, false, nullptr, nullptr, target_stats);
        }

        bool is_guard = false;
        if (p->user_stack_guard != 0ULL &&
            ctx.fault_addr >= p->user_stack_guard &&
            ctx.fault_addr < p->user_stack_guard + vmm::PAGE_SIZE) {
            is_guard = true;
        }

        uint32_t pte_perms = 0u;
        const bool mapped = p->vmm.translate(ctx.fault_addr, nullptr, &pte_perms);
        if ((pte_perms & vmm::PERM_GUARD) != 0u) {
            is_guard = true;
        }

        bool pte_is_wx_exec_on_nx = false;
        if (ctx.access == pf::AccessType::EXEC && mapped && (pte_perms & vmm::PERM_EXEC) == 0u) {
            pte_is_wx_exec_on_nx = true;
        }

        pf::FaultContext eff_ctx = ctx;
        if (eff_ctx.pid == 0u) {
            eff_ctx.pid = p->pid;
        }

        const pf::FaultResult res = pf::handle_fault(
            eff_ctx,
            nullptr,
            is_guard,
            pte_is_wx_exec_on_nx,
            nullptr,
            nullptr,
            target_stats);

        if (res.action == pf::Action::KILL_USER_PROCESS) {
            p->state       = State::KILLED;
            p->kill_reason = res.reason;
        }
        return res;
    }

    bool destroy_process(uint32_t pid) noexcept {
        gira::IrqSpinGuard guard(lock_);
        Process* p = find_by_pid_locked(pid);
        if (p == nullptr) {
            return false;
        }

        p->vmm.destroy(true);
        if (p->kernel_stack_phys != 0ULL && pmm_ != nullptr) {
            static_cast<void>(pmm_->free_frame(p->kernel_stack_phys));
        }
        reset_slot_locked(*p);
        return true;
    }

    struct ProcessSnapshot {
        uint32_t        pid = 0;
        uint16_t        asid = 0;
        State           state = State::UNUSED;
        vmm::Arch       arch = vmm::Arch::X86_64;
        uint64_t        user_entry = 0;
        uint64_t        user_stack_top = 0;
        uint64_t        user_stack_guard = 0;
        int64_t         exit_code = 0;
        pf::FaultReason kill_reason = pf::FaultReason::NOT_PRESENT;
        uint64_t        syscalls_handled = 0;
        uint8_t         stdout_buf[STDOUT_BUF_CAP]{};
        size_t          stdout_len = 0;
    };

    bool get_snapshot(uint32_t pid, ProcessSnapshot& out) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        const Process* p = find_by_pid_locked(pid);
        if (p == nullptr) {
            return false;
        }
        out.pid              = p->pid;
        out.asid             = p->asid;
        out.state            = p->state;
        out.arch             = p->arch;
        out.user_entry       = p->user_entry;
        out.user_stack_top   = p->user_stack_top;
        out.user_stack_guard = p->user_stack_guard;
        out.exit_code        = p->exit_code;
        out.kill_reason      = p->kill_reason;
        out.syscalls_handled = p->syscalls_handled;
        out.stdout_len       = p->stdout_len;
        for (size_t i = 0; i < p->stdout_len && i < STDOUT_BUF_CAP; ++i) {
            out.stdout_buf[i] = p->stdout_buf[i];
        }
        return true;
    }

    bool verify_process_wx(uint32_t pid, size_t* out_checked = nullptr) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        const Process* p = find_by_pid_locked(pid);
        if (p == nullptr || p->state == State::UNUSED) {
            return false;
        }
        size_t checked = 0;
        size_t violations = 0;
        const bool ok = p->vmm.verify_wx_invariant(&checked, &violations);
        if (out_checked != nullptr) {
            *out_checked = checked;
        }
        return ok && checked > 0u && violations == 0u;
    }

    // Nota: uso restrito a contexto single-thread/testes; codigo SMP deve usar get_snapshot().
    const Process* get(uint32_t pid) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        return find_by_pid_locked(pid);
    }

    // [P-RING3-1, correcao P2-5] Dados de lancamento sob o lock da tabela —
    // substitui o get() test-only no caminho de producao do lancador.
    // Devolve entry/stack/guard/raiz do espaco do processo, sem expor o
    // ponteiro do slot (que o lancador nao deve dereferenciar sem lock).
    struct LaunchInfo {
        uint32_t  pid = 0;
        uint16_t  asid = 0;
        vmm::Arch arch = vmm::Arch::X86_64;
        uint64_t  user_entry = 0;
        uint64_t  user_stack_top = 0;
        uint64_t  user_stack_guard = 0;
        uint64_t  root_phys = 0;
    };

    bool get_launch_info(uint32_t pid, LaunchInfo& out) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        const Process* p = find_by_pid_locked(pid);
        if (p == nullptr) {
            return false;
        }
        out.pid              = p->pid;
        out.asid             = p->asid;
        out.arch             = p->arch;
        out.user_entry       = p->user_entry;
        out.user_stack_top   = p->user_stack_top;
        out.user_stack_guard = p->user_stack_guard;
        out.root_phys        = p->vmm.root_phys();
        return true;
    }

    // [P-RING3-1, correcao P1-3/P2-4] Marca o processo como morto por falta
    // (watchdog, sysret invalido) sem precisar fabricar um FaultContext.
    // Nao toca em processo ja EXITED/KILLED. Devolve false se nao havia
    // processo ou se ele ja estava terminado.
    bool mark_killed(uint32_t pid, pf::FaultReason reason) noexcept {
        gira::IrqSpinGuard guard(lock_);
        Process* p = find_by_pid_locked(pid);
        if (p == nullptr || p->state == State::EXITED || p->state == State::KILLED) {
            return false;
        }
        p->state       = State::KILLED;
        p->kill_reason = reason;
        return true;
    }

    // [P-RING3-1, correcao P0-1] Enumera as folhas do espaco do processo
    // (va, paddr, perms, pte bruto) para o espelho na raiz do kernel.
    // Devolve o numero de folhas visitadas (0 se o pid nao existe).
    template <typename Fn>
    size_t for_each_process_page(uint32_t pid, Fn&& fn) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        const Process* p = find_by_pid_locked(pid);
        if (p == nullptr) {
            return 0u;
        }
        return p->vmm.for_each_leaf(fn);
    }

    size_t active_count() const noexcept {
        gira::IrqSpinGuard guard(lock_);
        size_t count = 0u;
        for (size_t i = 0; i < MAX_PROCS; ++i) {
            if (procs_[i].state != State::UNUSED) {
                ++count;
            }
        }
        return count;
    }

private:
    static ProcErr map_vmm_err(vmm::Status st) noexcept {
        switch (st) {
            case vmm::Status::OK:
                return ProcErr::OK;
            case vmm::Status::ERR_OOM:
                return ProcErr::ERR_OOM;
            case vmm::Status::ERR_WX:
                return ProcErr::ERR_WX;
            default:
                return ProcErr::ERR_MAP;
        }
    }

    static void reset_slot_locked(Process& p) noexcept {
        p.pid               = 0u;
        p.asid              = 0u;
        p.state             = State::UNUSED;
        p.arch              = vmm::Arch::X86_64;
        p.user_entry        = 0ULL;
        p.user_stack_top    = 0ULL;
        p.user_stack_guard  = 0ULL;
        p.kernel_stack_phys = 0ULL;
        p.exit_code         = 0;
        p.kill_reason       = pf::FaultReason::NOT_PRESENT;
        p.syscalls_handled  = 0ULL;
        p.stdout_len        = 0u;
        for (size_t i = 0; i < STDOUT_BUF_CAP; ++i) {
            p.stdout_buf[i] = 0u;
        }
    }

    Process* find_free_slot_locked() noexcept {
        for (size_t i = 0; i < MAX_PROCS; ++i) {
            if (procs_[i].state == State::UNUSED) {
                return &procs_[i];
            }
        }
        return nullptr;
    }

    Process* find_by_pid_locked(uint32_t pid) noexcept {
        if (pid == 0u) {
            return nullptr;
        }
        for (size_t i = 0; i < MAX_PROCS; ++i) {
            if (procs_[i].state != State::UNUSED && procs_[i].pid == pid) {
                return &procs_[i];
            }
        }
        return nullptr;
    }

    const Process* find_by_pid_locked(uint32_t pid) const noexcept {
        if (pid == 0u) {
            return nullptr;
        }
        for (size_t i = 0; i < MAX_PROCS; ++i) {
            if (procs_[i].state != State::UNUSED && procs_[i].pid == pid) {
                return &procs_[i];
            }
        }
        return nullptr;
    }

    uint32_t alloc_pid_locked() noexcept {
        for (uint32_t tries = 0; tries < 0x10000u; ++tries) {
            uint32_t cand = next_pid_++;
            if (cand == 0u) {
                cand = next_pid_++;
            }
            if (find_by_pid_locked(cand) == nullptr) {
                return cand;
            }
        }
        return next_pid_++;
    }

    uint16_t alloc_asid_locked() noexcept {
        for (uint32_t tries = 0; tries < 0x10000u; ++tries) {
            uint16_t cand = next_asid_++;
            if (cand == 0u) {
                cand = next_asid_++;
            }
            bool used = false;
            for (size_t i = 0; i < MAX_PROCS; ++i) {
                if (procs_[i].state != State::UNUSED && procs_[i].asid == cand) {
                    used = true;
                    break;
                }
            }
            if (!used) {
                return cand;
            }
        }
        return 1u;
    }

    bool copy_from_user_locked(const Process& p,
                               uint64_t user_va,
                               uint8_t* dst,
                               size_t len) const noexcept {
        if (pmm_ == nullptr) {
            return false;
        }
        if (!user_access::validate_user_range(user_va, len)) {
            return false;
        }
        if (len == 0u) {
            return true;
        }
        if (dst == nullptr) {
            return false;
        }

        const uint64_t first_page = user_va & ~vmm::PAGE_MASK;
        const uint64_t last_page  = (user_va + static_cast<uint64_t>(len) - 1ULL) & ~vmm::PAGE_MASK;
        constexpr uint32_t REQ_PERMS = vmm::PERM_READ | vmm::PERM_USER;

        // Fase 1: valida traducao e permissoes em TODAS as paginas antes de copiar
        for (uint64_t page_va = first_page; ; page_va += vmm::PAGE_SIZE) {
            uint64_t paddr = 0ULL;
            uint32_t perms = 0u;
            if (!p.vmm.translate(page_va, &paddr, &perms)) {
                return false;
            }
            if ((perms & vmm::PERM_GUARD) != 0u || (perms & REQ_PERMS) != REQ_PERMS) {
                return false;
            }
            if (pmm_->phys_to_virt(paddr) == nullptr) {
                return false;
            }
            if (page_va == last_page) {
                break;
            }
        }

        // Fase 2: copia byte a byte usando pmm_->phys_to_virt
        size_t copied = 0u;
        while (copied < len) {
            const uint64_t cur_va   = user_va + static_cast<uint64_t>(copied);
            const size_t   page_off = static_cast<size_t>(cur_va & vmm::PAGE_MASK);
            const size_t   avail    = static_cast<size_t>(vmm::PAGE_SIZE) - page_off;
            const size_t   remain   = len - copied;
            const size_t   chunk    = (avail < remain) ? avail : remain;

            uint64_t paddr = 0ULL;
            if (!p.vmm.translate(cur_va, &paddr, nullptr)) {
                return false;
            }
            const auto* src = static_cast<const uint8_t*>(pmm_->phys_to_virt(paddr));
            if (src == nullptr) {
                return false;
            }
            for (size_t i = 0; i < chunk; ++i) {
                dst[copied + i] = src[i];
            }
            copied += chunk;
        }
        return true;
    }

    mutable gira::Spinlock      lock_{};
    pmm::PhysicalMemoryManager* pmm_       = nullptr;
    ConsoleWriteFn              write_cb_  = nullptr;
    void*                       write_ctx_ = nullptr;
    ClockMsFn                   clock_ms_  = nullptr;
    uint32_t                    next_pid_  = 1u;
    uint16_t                    next_asid_ = 1u;
    Process                     procs_[MAX_PROCS]{};
};

} // namespace proc

#endif // GIRAOS_KERNEL_PROCESS_HPP
