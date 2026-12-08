#ifndef GIRAOS_KERNEL_PAGE_FAULT_HPP
#define GIRAOS_KERNEL_PAGE_FAULT_HPP

#include <stdint.h>
#include <stddef.h>

#include "../include/types.hpp"
#include "abi/giraos_abi_v1.h"
#include "user_access.hpp"
#include "spinlock.hpp"

namespace pf {

// Tipo de acesso de memoria que originou o page fault.
enum class AccessType : uint8_t {
    READ  = 0,
    WRITE = 1,
    EXEC  = 2,
};

// Classificacao independente de arquitetura da causa do page fault.
enum class FaultReason : uint8_t {
    NOT_PRESENT           = 0,
    PROTECTION            = 1,
    WX_VIOLATION          = 2,
    NULL_GUARD            = 3,
    KERNEL_ADDR_FROM_USER = 4,
    RESERVED_BIT          = 5,
    GUARD_PAGE            = 6,
    TIMEOUT               = 7, // P-RING3-1: watchdog do lancador (10 s sem EXIT)
};

// Acao decidida pelo tratador de page fault.
enum class Action : uint8_t {
    RESOLVED          = 0,
    FIXUP_KERNEL_COPY = 1,
    KILL_USER_PROCESS = 2,
    KERNEL_PANIC      = 3,
};

// Contexto decodificado de um page fault (x86_64 #PF ou ARM64 Data/Instruction Abort).
struct FaultContext {
    uint64_t   fault_addr   = 0; // CR2 em x86_64 / FAR_EL1 em ARM64
    uint64_t   rip_or_elr   = 0; // RIP em x86_64 / ELR_EL1 em ARM64
    uint64_t   raw_error    = 0; // Error code #PF em x86_64 / ESR_EL1 em ARM64
    AccessType access       = AccessType::READ;
    bool       from_user    = false;
    bool       present      = false;
    bool       reserved_bit = false;
    uint32_t   pid          = 0;
};

// Resultado do despacho e classificacao de um page fault.
struct FaultResult {
    Action      action          = Action::KERNEL_PANIC;
    FaultReason reason          = FaultReason::NOT_PRESENT;
    uint64_t    resume_pc       = 0;
    int32_t     signal_or_errno = GIRA_EFAULT;
};

// Contadores atomicos de telemetria para auditoria e observabilidade.
struct FaultStats {
    uint64_t total_faults         = 0;
    uint64_t user_kills           = 0;
    uint64_t wx_violations        = 0;
    uint64_t null_guards          = 0;
    uint64_t kernel_addr_attempts = 0;
    uint64_t fixups_applied       = 0;
    uint64_t kernel_panics        = 0;

    static inline void inc(uint64_t& counter) noexcept {
        __atomic_fetch_add(&counter, 1ULL, __ATOMIC_RELAXED);
    }

    static inline uint64_t load(const uint64_t& counter) noexcept {
        return __atomic_load_n(&counter, __ATOMIC_RELAXED);
    }

    inline void reset() noexcept {
        __atomic_store_n(&total_faults,         0ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&user_kills,           0ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&wx_violations,        0ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&null_guards,          0ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&kernel_addr_attempts, 0ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&fixups_applied,       0ULL, __ATOMIC_RELAXED);
        __atomic_store_n(&kernel_panics,        0ULL, __ATOMIC_RELAXED);
    }
};

// Instancia global de estatisticas de page fault.
inline constinit FaultStats g_stats{};

// Bits do error code de #PF em x86_64 (Intel SDM Vol. 3A, Sec. 4.7).
namespace x86_pf_bits {
    inline constexpr uint64_t PRESENT     = 1ULL << 0; // P: 0=not present, 1=protection
    inline constexpr uint64_t WRITE       = 1ULL << 1; // W/R: 0=read, 1=write
    inline constexpr uint64_t USER        = 1ULL << 2; // U/S: 0=supervisor, 1=user
    inline constexpr uint64_t RESERVED    = 1ULL << 3; // RSVD: 1=reserved bit violation
    inline constexpr uint64_t INSTR_FETCH = 1ULL << 4; // I/D: 1=instruction fetch
} // namespace x86_pf_bits

// Constantes de ESR_EL1 para aborts em ARM64 (ARMv8-A Architecture Reference Manual).
namespace arm64_esr {
    inline constexpr uint32_t EC_SHIFT         = 26u;
    inline constexpr uint32_t EC_MASK          = 0x3Fu;
    inline constexpr uint32_t EC_IABT_LOWER    = 0x20u; // Instruction Abort from EL0
    inline constexpr uint32_t EC_IABT_SAME     = 0x21u; // Instruction Abort from EL1
    inline constexpr uint32_t EC_DABT_LOWER    = 0x24u; // Data Abort from EL0
    inline constexpr uint32_t EC_DABT_SAME     = 0x25u; // Data Abort from EL1
    inline constexpr uint64_t DABT_WNR_BIT     = 1ULL << 6;
    inline constexpr uint32_t FSC_MASK         = 0x3Fu;
    inline constexpr uint32_t FSC_TRANS_MIN    = 0x04u; // Translation fault L0..L3
    inline constexpr uint32_t FSC_TRANS_MAX    = 0x07u;
    inline constexpr uint32_t FSC_PERM_MIN     = 0x0Cu; // Permission fault L0..L3
    inline constexpr uint32_t FSC_PERM_MAX     = 0x0Fu;
} // namespace arm64_esr

// Decodifica um #PF real de x86_64 a partir de CR2, RIP e error code.
inline constexpr FaultContext decode_x86_pf(uint64_t cr2,
                                            uint64_t rip,
                                            uint64_t err_code,
                                            uint32_t pid) noexcept {
    FaultContext ctx{};
    ctx.fault_addr   = cr2;
    ctx.rip_or_elr   = rip;
    ctx.raw_error    = err_code;
    ctx.present      = (err_code & x86_pf_bits::PRESENT) != 0ULL;
    ctx.from_user    = (err_code & x86_pf_bits::USER) != 0ULL;
    ctx.reserved_bit = (err_code & x86_pf_bits::RESERVED) != 0ULL;

    if ((err_code & x86_pf_bits::INSTR_FETCH) != 0ULL) {
        ctx.access = AccessType::EXEC;
    } else if ((err_code & x86_pf_bits::WRITE) != 0ULL) {
        ctx.access = AccessType::WRITE;
    } else {
        ctx.access = AccessType::READ;
    }

    ctx.pid = pid;
    return ctx;
}

// Decodifica um Instruction/Data Abort real de ARM64 a partir de FAR_EL1, ELR_EL1 e ESR_EL1.
inline constexpr FaultContext decode_arm64_abort(uint64_t far_el1,
                                                 uint64_t elr_el1,
                                                 uint64_t esr_el1,
                                                 uint32_t pid) noexcept {
    FaultContext ctx{};
    ctx.fault_addr   = far_el1;
    ctx.rip_or_elr   = elr_el1;
    ctx.raw_error    = esr_el1;
    ctx.reserved_bit = false;
    ctx.pid          = pid;

    const uint32_t ec  = static_cast<uint32_t>((esr_el1 >> arm64_esr::EC_SHIFT) & arm64_esr::EC_MASK);
    const uint32_t fsc = static_cast<uint32_t>(esr_el1 & arm64_esr::FSC_MASK);

    if (ec == arm64_esr::EC_IABT_LOWER) {
        ctx.from_user = true;
        ctx.access    = AccessType::EXEC;
    } else if (ec == arm64_esr::EC_IABT_SAME) {
        ctx.from_user = false;
        ctx.access    = AccessType::EXEC;
    } else if (ec == arm64_esr::EC_DABT_LOWER) {
        ctx.from_user = true;
        ctx.access    = ((esr_el1 & arm64_esr::DABT_WNR_BIT) != 0ULL)
                            ? AccessType::WRITE
                            : AccessType::READ;
    } else if (ec == arm64_esr::EC_DABT_SAME) {
        ctx.from_user = false;
        ctx.access    = ((esr_el1 & arm64_esr::DABT_WNR_BIT) != 0ULL)
                            ? AccessType::WRITE
                            : AccessType::READ;
    } else {
        ctx.from_user    = false;
        ctx.access       = AccessType::READ;
        ctx.reserved_bit = true; // EC desconhecido: fail-closed para KERNEL_PANIC
    }

    const bool fnv = ((esr_el1 & (1ULL << 10)) != 0ULL);
    if (fnv) {
        ctx.reserved_bit = true; // FAR_EL1 invalido
    }

    if (fsc >= arm64_esr::FSC_TRANS_MIN && fsc <= arm64_esr::FSC_TRANS_MAX) {
        ctx.present = false;
    } else if (fsc >= arm64_esr::FSC_PERM_MIN && fsc <= arm64_esr::FSC_PERM_MAX) {
        ctx.present = true;
    } else if ((fsc >= 0x08u && fsc <= 0x0Bu) || fsc == 0x21u || fsc == 0x11u) {
        // Access Flag / Alignment / Tag Check: nao acionar demand-paging de pagina ausente
        ctx.present = true;
    } else {
        // Address Size (0x00..0x03), External Abort (0x10, 0x14..0x17), TLB Conflict (0x30), etc.
        ctx.present      = false;
        ctx.reserved_bit = true;
    }

    return ctx;
}

// Entrada da tabela de fixup de excecao para copy_from_user / copy_to_user.
struct FixupEntry {
    uint64_t fault_pc = 0;
    uint64_t fixup_pc = 0;
};

// Tabela de fixup de capacidade fixa, segura para uso em contexto de excecao/SMP.
class FixupTable {
public:
    static constexpr size_t CAPACITY = 64u;

    constexpr FixupTable() noexcept = default;

    // Registra um ponto de recuperacao para um PC de copia kernel<->user (somente antes de seal()).
    // [P2] INVARIANTE DE ORDEM: nenhum codigo de producao registra fixup apos
    // kernel_init() selar a tabela (kernel/main.cpp: g_pf_fixups.seal()). Hoje
    // NAO EXISTE nenhum register_fixup() em producao: a tabela e selada vazia
    // e os unicos fixups em assembly (gira_msr_rd/wr_insn -> *_fault, em
    // arch/x86_64/kernel_x86.cpp) NAO passam por esta tabela — on_exception()
    // os resolve por comparacao direta de RIP. Logo nao ha fixup de assembly
    // registrado depois do seal() para reordenar (ver
    // tests/fase1_p1a_test.cpp, que prova isso por grep + comportamento).
    // Se um dia existir copy_from_user/copy_to_user com fixup, o registro TEM
    // de acontecer antes do seal() no boot — depois dele, isto aqui rejeita.
    [[nodiscard]] inline bool register_fixup(uint64_t fault_pc, uint64_t fixup_pc) noexcept {
        if (fault_pc == 0ULL || fixup_pc == 0ULL || fault_pc == fixup_pc) {
            return false;
        }
        gira::IrqSpinGuard guard(lock_);
        if (sealed_) {
            return false;
        }
        const size_t n = __atomic_load_n(&count_, __ATOMIC_RELAXED);
        for (size_t i = 0; i < n; ++i) {
            if (entries_[i].fault_pc == fault_pc) {
                __atomic_store_n(&entries_[i].fixup_pc, fixup_pc, __ATOMIC_RELEASE);
                return true;
            }
        }
        if (n >= CAPACITY) {
            return false;
        }
        entries_[n].fault_pc = fault_pc;
        entries_[n].fixup_pc = fixup_pc;
        __atomic_store_n(&count_, n + 1u, __ATOMIC_RELEASE);
        return true;
    }

    // Trava a tabela apos o boot para impedir mutacoes em runtime.
    inline void seal() noexcept {
        gira::IrqSpinGuard guard(lock_);
        sealed_ = true;
    }

    inline bool is_sealed() const noexcept {
        return __atomic_load_n(&sealed_, __ATOMIC_ACQUIRE);
    }

    // Busca lock-free (segura em #PF / Data Abort / NMI sem risco de auto-deadlock).
    inline uint64_t lookup(uint64_t pc) const noexcept {
        if (pc == 0ULL) {
            return 0ULL;
        }
        const size_t n = __atomic_load_n(&count_, __ATOMIC_ACQUIRE);
        for (size_t i = 0; i < n && i < CAPACITY; ++i) {
            if (entries_[i].fault_pc == pc) {
                return __atomic_load_n(&entries_[i].fixup_pc, __ATOMIC_ACQUIRE);
            }
        }
        return 0ULL;
    }

    // Limpa todas as entradas da tabela (uso exclusivo em testes/reset).
    inline void clear() noexcept {
        gira::IrqSpinGuard guard(lock_);
        __atomic_store_n(&count_, static_cast<size_t>(0u), __ATOMIC_RELEASE);
        for (size_t i = 0; i < CAPACITY; ++i) {
            entries_[i].fault_pc = 0ULL;
            entries_[i].fixup_pc = 0ULL;
        }
        sealed_ = false;
    }

    inline size_t size() const noexcept {
        return __atomic_load_n(&count_, __ATOMIC_ACQUIRE);
    }

private:
    mutable gira::Spinlock lock_{};
    FixupEntry             entries_[CAPACITY]{};
    size_t                 count_  = 0u;
    bool                   sealed_ = false;
};

// Callback opcional de demand-paging: retorna true se a pagina foi mapeada com sucesso.
using DemandPageCallback = bool (*)(const FaultContext& ctx, void* user_data);

// Classifica o page fault, atualiza telemetria atomica e decide a acao de seguranca.
inline FaultResult handle_fault(const FaultContext& ctx,
                                const FixupTable*   fixups,
                                bool                is_guard_page      = false,
                                bool                pte_is_wx_exec_on_nx = false,
                                DemandPageCallback  demand_pager       = nullptr,
                                void*               demand_pager_ctx   = nullptr,
                                FaultStats*         stats              = &g_stats) noexcept {
    if (stats != nullptr) {
        FaultStats::inc(stats->total_faults);
    }

    // Regra 1: bit reservado corrompido na tabela de paginas -> sempre KERNEL_PANIC.
    if (ctx.reserved_bit) {
        if (stats != nullptr) {
            FaultStats::inc(stats->kernel_panics);
        }
        return FaultResult{
            Action::KERNEL_PANIC,
            FaultReason::RESERVED_BIT,
            0ULL,
            GIRA_EFAULT,
        };
    }

    // Regra 2: falha ocorrida em modo kernel (Ring 0 / EL1).
    if (!ctx.from_user) {
        FaultReason kernel_reason =
            ctx.present ? FaultReason::PROTECTION : FaultReason::NOT_PRESENT;
        if (is_guard_page) {
            kernel_reason = FaultReason::GUARD_PAGE;
        } else if (ctx.access == AccessType::EXEC && (ctx.present || pte_is_wx_exec_on_nx)) {
            kernel_reason = FaultReason::WX_VIOLATION;
            if (stats != nullptr) {
                FaultStats::inc(stats->wx_violations);
            }
        }

        // Fixup so e permitido para acesso de dados em faixa de usuario (nunca EXEC, guard page ou kernel VA).
        if (fixups != nullptr &&
            ctx.access != AccessType::EXEC &&
            !is_guard_page &&
            ctx.fault_addr <= GIRAOS_USER_VA_MAX) {
            const uint64_t fixup_pc = fixups->lookup(ctx.rip_or_elr);
            if (fixup_pc != 0ULL) {
                if (stats != nullptr) {
                    FaultStats::inc(stats->fixups_applied);
                }
                return FaultResult{
                    Action::FIXUP_KERNEL_COPY,
                    kernel_reason,
                    fixup_pc,
                    GIRA_EFAULT,
                };
            }
        }

        if (stats != nullptr) {
            FaultStats::inc(stats->kernel_panics);
        }
        return FaultResult{
            Action::KERNEL_PANIC,
            kernel_reason,
            0ULL,
            GIRA_EFAULT,
        };
    }

    // Regra 3: falha ocorrida em modo usuario (Ring 3 / EL0).
    if (ctx.fault_addr < GIRAOS_USER_VA_MIN) {
        if (stats != nullptr) {
            FaultStats::inc(stats->null_guards);
            FaultStats::inc(stats->user_kills);
        }
        return FaultResult{
            Action::KILL_USER_PROCESS,
            FaultReason::NULL_GUARD,
            0ULL,
            GIRA_EFAULT,
        };
    }

    if (!user_access::is_canonical_user_addr(ctx.fault_addr)) {
        if (stats != nullptr) {
            FaultStats::inc(stats->kernel_addr_attempts);
            FaultStats::inc(stats->user_kills);
        }
        return FaultResult{
            Action::KILL_USER_PROCESS,
            FaultReason::KERNEL_ADDR_FROM_USER,
            0ULL,
            GIRA_EFAULT,
        };
    }

    if (is_guard_page) {
        if (stats != nullptr) {
            FaultStats::inc(stats->user_kills);
        }
        return FaultResult{
            Action::KILL_USER_PROCESS,
            FaultReason::GUARD_PAGE,
            0ULL,
            GIRA_EFAULT,
        };
    }

    if (ctx.access == AccessType::EXEC && (ctx.present || pte_is_wx_exec_on_nx)) {
        if (stats != nullptr) {
            FaultStats::inc(stats->wx_violations);
            FaultStats::inc(stats->user_kills);
        }
        return FaultResult{
            Action::KILL_USER_PROCESS,
            FaultReason::WX_VIOLATION,
            0ULL,
            GIRA_EPERM,
        };
    }

    if (ctx.present) {
        if (stats != nullptr) {
            FaultStats::inc(stats->user_kills);
        }
        return FaultResult{
            Action::KILL_USER_PROCESS,
            FaultReason::PROTECTION,
            0ULL,
            GIRA_EFAULT,
        };
    }

    // Pagina nao presente em espaco de usuario: tenta demand-paging opcional, nunca derruba o kernel.
    if (demand_pager != nullptr && demand_pager(ctx, demand_pager_ctx)) {
        return FaultResult{
            Action::RESOLVED,
            FaultReason::NOT_PRESENT,
            ctx.rip_or_elr,
            GIRA_OK,
        };
    }

    if (stats != nullptr) {
        FaultStats::inc(stats->user_kills);
    }
    return FaultResult{
        Action::KILL_USER_PROCESS,
        FaultReason::NOT_PRESENT,
        0ULL,
        GIRA_EFAULT,
    };
}

} // namespace pf

#endif // GIRAOS_KERNEL_PAGE_FAULT_HPP
