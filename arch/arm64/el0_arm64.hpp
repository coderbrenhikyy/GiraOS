#ifndef GIRAOS_ARCH_ARM64_EL0_ARM64_HPP
#define GIRAOS_ARCH_ARM64_EL0_ARM64_HPP

// GiraOS Elite — suporte ARMv8-A EL0 (Fase 1, Rodada 2).
// Header 100% freestanding C++20: constantes SPSR/ESR/TTBR0, trap frame EL0,
// extracao de ABI de syscall AArch64, entrada bare-metal via ERET e gerador
// freestanding de executavel ELF64 minimo AArch64 (W^X).

#include <stdint.h>
#include <stddef.h>
#include "../../include/types.hpp"
#include "../../kernel/abi/giraos_abi_v1.h"
#include "../../kernel/user_access.hpp"

namespace el0_arm64 {

// ---------------------------------------------------------------------------
// 1. Constantes de hardware ARMv8-A EL0
// ---------------------------------------------------------------------------

// AArch64 EL0t: M[4:0] = 00000 (EL0t AArch64), DAIF[9:6] = 0000 (IRQs/FIQs habilitadas).
inline constexpr uint64_t SPSR_EL0T_SAFE     = 0x0ULL;
inline constexpr uint64_t SPSR_MODE_MASK     = 0x1FULL;        // M[4:0]
inline constexpr uint64_t SPSR_DAIF_MASK     = (0xFULL << 6);  // D, A, I, F [9:6]
inline constexpr uint64_t SPSR_IL_BIT        = (1ULL << 20);   // Illegal Execution State
inline constexpr uint64_t SPSR_SS_BIT        = (1ULL << 21);   // Software Step
inline constexpr uint64_t SPSR_NZCV_MASK     = 0xF0000000ULL;  // Flags condicionais [31:28]

// ESR_EL1 — Exception Syndrome Register
inline constexpr uint32_t ESR_EC_SHIFT       = 26u;
inline constexpr uint32_t ESR_EC_MASK        = 0x3Fu;
inline constexpr uint32_t ESR_EC_SVC64       = 0x15u;
inline constexpr uint32_t ESR_ISS_IMM16_MASK = 0xFFFFu;

// TTBR0_EL1 — Translation Table Base Register 0 (4 KiB granule, 48-bit PA, 16-bit ASID)
inline constexpr uint64_t TTBR0_PAGE_MASK    = 0xFFFULL;
inline constexpr uint64_t TTBR0_BADDR_MASK   = 0x0000FFFFFFFFF000ULL;

// Limpa bits privilegiados (M[4:0], DAIF, IL, SS e reservados), preservando apenas NZCV,
// garantindo retorno estrito em EL0t AArch64 com interrupcoes habilitadas.
inline constexpr uint64_t sanitize_spsr_el0(uint64_t spsr) noexcept {
    const uint64_t forbidden = SPSR_MODE_MASK | SPSR_DAIF_MASK | SPSR_IL_BIT | SPSR_SS_BIT;
    return (spsr & ~forbidden) & SPSR_NZCV_MASK;
}

// Verifica modo EL0t AArch64 (M[4:0] == 0) e DAIF == 0.
inline constexpr bool is_valid_el0_spsr(uint64_t spsr) noexcept {
    return (spsr & ~SPSR_NZCV_MASK) == 0ULL;
}

// Valida alinhamento de 4 KiB e bits [47:12] de root_phys; codifica ASID em [63:48].
// Retorna 0 se o endereco fisico for nulo, desalinhado ou exceder 48 bits.
inline constexpr uint64_t encode_ttbr0(uint64_t root_phys, uint16_t asid) noexcept {
    if (root_phys == 0ULL) return 0ULL;
    if ((root_phys & TTBR0_PAGE_MASK) != 0ULL) return 0ULL;
    if ((root_phys & ~TTBR0_BADDR_MASK) != 0ULL) return 0ULL;
    return (static_cast<uint64_t>(asid) << 48) | (root_phys & TTBR0_BADDR_MASK);
}

// Verifica se ESR_EL1 indica SVC #0 originado em AArch64 (EC == 0x15 e imm16 == 0).
inline constexpr bool is_svc0_from_el0(uint64_t esr_el1) noexcept {
    const uint32_t ec    = static_cast<uint32_t>((esr_el1 >> ESR_EC_SHIFT) & ESR_EC_MASK);
    const uint32_t imm16 = static_cast<uint32_t>(esr_el1 & ESR_ISS_IMM16_MASK);
    return ec == ESR_EC_SVC64 && imm16 == 0u;
}

// ---------------------------------------------------------------------------
// 2. Trap frame EL0 e ABI de syscalls ARM64
// ---------------------------------------------------------------------------

struct El0TrapFrame {
    uint64_t x[31]{};
    uint64_t sp_el0   = 0;
    uint64_t elr_el1  = 0;
    uint64_t spsr_el1 = 0;
};

struct SyscallArgs {
    uint32_t nr = 0;
    uint64_t a0 = 0;
    uint64_t a1 = 0;
    uint64_t a2 = 0;
};

// Monta um El0TrapFrame inicial validando:
// - entry_pc canonico de usuario e alinhado a 4 bytes (instrucao AArch64);
// - sp_el0 canonico de usuario e alinhado a 16 bytes (ABI AArch64);
// - spsr_el1 configurado com SPSR_EL0T_SAFE.
inline bool build_el0_frame(uint64_t entry_pc, uint64_t sp_el0, El0TrapFrame& out) noexcept {
    if (!user_access::is_canonical_user_addr(entry_pc)) return false;
    if ((entry_pc & 3ULL) != 0ULL) return false;
    if (!user_access::is_canonical_user_addr(sp_el0)) return false;
    if ((sp_el0 & 15ULL) != 0ULL) return false;

    for (size_t i = 0; i < 31u; ++i) {
        out.x[i] = 0ULL;
    }
    out.sp_el0   = sp_el0;
    out.elr_el1  = entry_pc;
    out.spsr_el1 = SPSR_EL0T_SAFE;
    return true;
}

// Extrai argumentos de syscall segundo a convencao Linux/GiraOS AArch64:
// x8 = nr, x0 = a0, x1 = a1, x2 = a2 (retorno entregue em x0).
inline constexpr SyscallArgs extract_svc_args(const El0TrapFrame& tf) noexcept {
    SyscallArgs args{};
    args.nr = (tf.x[8] > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(tf.x[8]);
    args.a0 = tf.x[0];
    args.a1 = tf.x[1];
    args.a2 = tf.x[2];
    return args;
}

// Grava o valor de retorno da syscall em x0 conforme a ABI AArch64.
inline constexpr void set_svc_return(El0TrapFrame& tf, int64_t ret) noexcept {
    tf.x[0] = static_cast<uint64_t>(ret);
}

// ---------------------------------------------------------------------------
// 3. Caminho bare-metal condicional (transicao EL1 -> EL0 via ERET)
// ---------------------------------------------------------------------------

#if defined(__aarch64__) && defined(GIRAOS_BARE_METAL)
[[noreturn]] inline void enter_el0_eret(uint64_t ttbr0_val, const El0TrapFrame& frame) noexcept {
    const uint64_t safe_spsr = sanitize_spsr_el0(frame.spsr_el1);
    const uint64_t sp_val    = frame.sp_el0;
    const uint64_t elr_val   = frame.elr_el1;
    asm volatile(
        // Keep asynchronous exceptions out of the address-space/return-state
        // transition. ERET restores the user DAIF policy from safe_spsr.
        "msr daifset, #0xf\n\t"
        "isb\n\t"
        "dsb ish\n\t"
        "msr ttbr0_el1, %0\n\t"
        "isb\n\t"
        "tlbi vmalle1is\n\t"
        "dsb ish\n\t"
        "isb\n\t"
        "msr sp_el0, %1\n\t"
        "msr elr_el1, %2\n\t"
        "msr spsr_el1, %3\n\t"
        "mov x0, xzr\n\t"
        "mov x1, xzr\n\t"
        "mov x2, xzr\n\t"
        "mov x3, xzr\n\t"
        "mov x4, xzr\n\t"
        "mov x5, xzr\n\t"
        "mov x6, xzr\n\t"
        "mov x7, xzr\n\t"
        "mov x8, xzr\n\t"
        "mov x9, xzr\n\t"
        "mov x10, xzr\n\t"
        "mov x11, xzr\n\t"
        "mov x12, xzr\n\t"
        "mov x13, xzr\n\t"
        "mov x14, xzr\n\t"
        "mov x15, xzr\n\t"
        "mov x16, xzr\n\t"
        "mov x17, xzr\n\t"
        "mov x18, xzr\n\t"
        "mov x19, xzr\n\t"
        "mov x20, xzr\n\t"
        "mov x21, xzr\n\t"
        "mov x22, xzr\n\t"
        "mov x23, xzr\n\t"
        "mov x24, xzr\n\t"
        "mov x25, xzr\n\t"
        "mov x26, xzr\n\t"
        "mov x27, xzr\n\t"
        "mov x28, xzr\n\t"
        "mov x29, xzr\n\t"
        "mov x30, xzr\n\t"
        "eret\n\t"
        :
        : "r"(ttbr0_val), "r"(sp_val), "r"(elr_val), "r"(safe_spsr)
        : "memory"
    );
    __builtin_unreachable();
}
#endif

// ---------------------------------------------------------------------------
// 4. Construtor freestanding de ELF64 minimo real para ARM64 (W^X)
// ---------------------------------------------------------------------------

namespace detail {

inline void put_u16_le(uint8_t* p, uint16_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void put_u32_le(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void put_u64_le(uint8_t* p, uint64_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFULL);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFULL);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFULL);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFULL);
    p[4] = static_cast<uint8_t>((v >> 32) & 0xFFULL);
    p[5] = static_cast<uint8_t>((v >> 40) & 0xFFULL);
    p[6] = static_cast<uint8_t>((v >> 48) & 0xFFULL);
    p[7] = static_cast<uint8_t>((v >> 56) & 0xFFULL);
}

} // namespace detail

// Constantes do ELF minimo ARM64 (namespace, para o gate testar o tamanho
// exato como no x86_64 — P2-2 hon.: antes eram `constexpr` locais dentro
// de build_minimal_arm64_elf64 e o check 2 so afirmava `> 0x2000`).
inline constexpr uint64_t MINIMAL_ELF_TEXT_VADDR   = 0x0000000000400000ULL;
inline constexpr uint64_t MINIMAL_ELF_RODATA_VADDR = 0x0000000000401000ULL;
inline constexpr size_t   MINIMAL_ELF_TEXT_OFF     = 0x1000u;
inline constexpr size_t   MINIMAL_ELF_RODATA_OFF   = 0x2000u;
inline constexpr size_t   MINIMAL_ELF_MSG_LEN      = 14u;  // "GiraOS EL0 OK\n"
inline constexpr size_t   MINIMAL_ELF_TOTAL_SIZE   = MINIMAL_ELF_RODATA_OFF + MINIMAL_ELF_MSG_LEN;

// Gera um binario ELF64 valido para AArch64 (EM_AARCH64) com 2 segmentos PT_LOAD W^X:
// - .text   em VA 0x400000 (PF_R | PF_X, offset 0x1000)
// - .rodata em VA 0x401000 (PF_R,        offset 0x2000) contendo "GiraOS EL0 OK\n"
// Retorna o tamanho total gravado em bytes, ou 0 se out_buf for nulo ou out_cap insuficiente.
inline size_t build_minimal_arm64_elf64(uint8_t* out_buf, size_t out_cap) noexcept {
    constexpr uint64_t TEXT_VA       = MINIMAL_ELF_TEXT_VADDR;
    constexpr uint64_t RODATA_VA     = MINIMAL_ELF_RODATA_VADDR;
    constexpr uint64_t PAGE_ALIGN    = 0x1000ULL;
    constexpr size_t   EHDR_SIZE     = 64u;
    constexpr size_t   PHDR_SIZE     = 56u;
    constexpr size_t   TEXT_OFFSET   = MINIMAL_ELF_TEXT_OFF;
    constexpr size_t   RODATA_OFFSET = MINIMAL_ELF_RODATA_OFF;

    constexpr uint16_t ET_EXEC       = 2u;
    constexpr uint16_t EM_AARCH64    = 183u;
    constexpr uint32_t EV_CURRENT    = 1u;
    constexpr uint32_t PT_LOAD       = 1u;
    constexpr uint32_t PF_X          = 1u;
    constexpr uint32_t PF_R          = 4u;

    static constexpr char MSG[] = "GiraOS EL0 OK\n";
    constexpr size_t MSG_LEN    = sizeof(MSG) - 1u; // 14 bytes
    static_assert(MSG_LEN == MINIMAL_ELF_MSG_LEN, "Comprimento esperado da mensagem EL0 e 14 bytes");

    // Opcodes AArch64 reais (32-bit little-endian), numeracao canonica ABI v1
    // (include/giraos_abi_v1.h: GIRA_SYS_EXIT == 1, GIRA_SYS_WRITE == 2).
    // MOVZ x8, #imm: 0xD2800000 | (imm << 5) | 8.
    //   mov  x8, #2               (GIRA_SYS_WRITE)  0xD2800000|(2<<5)|8 = 0xD2800048
    //   mov  x0, #1               (fd = 1)
    //   movz x1, #0x1000          (bits [15:0] de 0x401000)
    //   movk x1, #0x40, lsl #16   (bits [31:16] de 0x401000)
    //   mov  x2, #14              (len = 14)
    //   svc  #0
    //   mov  x8, #1               (GIRA_SYS_EXIT)   0xD2800000|(1<<5)|8 = 0xD2800028
    //   mov  x0, #0               (status = 0)
    //   svc  #0
    //   brk  #0                   (trava de seguranca)
    static_assert(GIRA_SYS_WRITE == 2, "GIRA_SYS_WRITE esperado == 2 (ABI v1)");
    static_assert(GIRA_SYS_EXIT  == 1, "GIRA_SYS_EXIT esperado == 1 (ABI v1)");

    static constexpr uint32_t CODE[] = {
        0xD2800048u, // mov  x8, #2  (GIRA_SYS_WRITE)  0xD2800000|(2<<5)|8
        0xD2800020u, // mov  x0, #1  (fd = 1)
        0xD2820001u, // movz x1, #0x1000
        0xF2A00801u, // movk x1, #0x40, lsl #16
        0xD28001C2u, // mov  x2, #14
        0xD4000001u, // svc  #0
        0xD2800028u, // mov  x8, #1  (GIRA_SYS_EXIT)   0xD2800000|(1<<5)|8
        0xD2800000u, // mov  x0, #0  (status = 0)
        0xD4000001u, // svc  #0
        0xD4200000u  // brk  #0
    };
    constexpr size_t CODE_BYTES = sizeof(CODE); // 40 bytes
    constexpr size_t TOTAL_SIZE = MINIMAL_ELF_TOTAL_SIZE;
    static_assert(TOTAL_SIZE == RODATA_OFFSET + MSG_LEN, "tamanho total do ELF ARM64");

    if (!out_buf || out_cap < TOTAL_SIZE) return 0u;

    for (size_t i = 0; i < TOTAL_SIZE; ++i) {
        out_buf[i] = 0u;
    }

    // Elf64_Ehdr (offset 0, 64 bytes)
    out_buf[0] = 0x7Fu;
    out_buf[1] = static_cast<uint8_t>('E');
    out_buf[2] = static_cast<uint8_t>('L');
    out_buf[3] = static_cast<uint8_t>('F');
    out_buf[4] = 2u; // ELFCLASS64
    out_buf[5] = 1u; // ELFDATA2LSB
    out_buf[6] = 1u; // EV_CURRENT
    out_buf[7] = 0u; // ELFOSABI_NONE
    out_buf[8] = 0u; // ABI version

    detail::put_u16_le(out_buf + 16u, ET_EXEC);
    detail::put_u16_le(out_buf + 18u, EM_AARCH64);
    detail::put_u32_le(out_buf + 20u, EV_CURRENT);
    detail::put_u64_le(out_buf + 24u, TEXT_VA);       // e_entry
    detail::put_u64_le(out_buf + 32u, EHDR_SIZE);     // e_phoff
    detail::put_u64_le(out_buf + 40u, 0ULL);          // e_shoff
    detail::put_u32_le(out_buf + 48u, 0u);            // e_flags
    detail::put_u16_le(out_buf + 52u, EHDR_SIZE);     // e_ehsize
    detail::put_u16_le(out_buf + 54u, PHDR_SIZE);     // e_phentsize
    detail::put_u16_le(out_buf + 56u, 2u);            // e_phnum
    detail::put_u16_le(out_buf + 58u, 0u);            // e_shentsize
    detail::put_u16_le(out_buf + 60u, 0u);            // e_shnum
    detail::put_u16_le(out_buf + 62u, 0u);            // e_shstrndx

    // Elf64_Phdr #0: .text (PF_R | PF_X)
    uint8_t* ph0 = out_buf + EHDR_SIZE;
    detail::put_u32_le(ph0 + 0u,  PT_LOAD);
    detail::put_u32_le(ph0 + 4u,  PF_R | PF_X);
    detail::put_u64_le(ph0 + 8u,  TEXT_OFFSET);
    detail::put_u64_le(ph0 + 16u, TEXT_VA);
    detail::put_u64_le(ph0 + 24u, TEXT_VA);
    detail::put_u64_le(ph0 + 32u, CODE_BYTES);
    detail::put_u64_le(ph0 + 40u, CODE_BYTES);
    detail::put_u64_le(ph0 + 48u, PAGE_ALIGN);

    // Elf64_Phdr #1: .rodata (PF_R)
    uint8_t* ph1 = out_buf + EHDR_SIZE + PHDR_SIZE;
    detail::put_u32_le(ph1 + 0u,  PT_LOAD);
    detail::put_u32_le(ph1 + 4u,  PF_R);
    detail::put_u64_le(ph1 + 8u,  RODATA_OFFSET);
    detail::put_u64_le(ph1 + 16u, RODATA_VA);
    detail::put_u64_le(ph1 + 24u, RODATA_VA);
    detail::put_u64_le(ph1 + 32u, MSG_LEN);
    detail::put_u64_le(ph1 + 40u, MSG_LEN);
    detail::put_u64_le(ph1 + 48u, PAGE_ALIGN);

    // Conteudo .text (offset 0x1000)
    constexpr size_t CODE_COUNT = sizeof(CODE) / sizeof(CODE[0]);
    for (size_t i = 0; i < CODE_COUNT; ++i) {
        detail::put_u32_le(out_buf + TEXT_OFFSET + i * 4u, CODE[i]);
    }

    // Conteudo .rodata (offset 0x2000)
    for (size_t i = 0; i < MSG_LEN; ++i) {
        out_buf[RODATA_OFFSET + i] = static_cast<uint8_t>(MSG[i]);
    }

    return TOTAL_SIZE;
}

} // namespace el0_arm64

#endif // GIRAOS_ARCH_ARM64_EL0_ARM64_HPP
