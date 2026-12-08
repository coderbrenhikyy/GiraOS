#ifndef GIRAOS_ARCH_X86_64_RING3_X86_HPP
#define GIRAOS_ARCH_X86_64_RING3_X86_HPP
// GiraOS Elite — suporte arquitetural x86_64 para Ring 3 (GDT/SYSCALL/SYSRET/iretq/ELF64).
// Codigo 100% freestanding C++20, sem dependencias de libc/STL.

#include <stdint.h>
#include <stddef.h>
#include "../../include/types.hpp"
#include "../../kernel/abi/giraos_abi_v1.h"
#include "../../kernel/user_access.hpp"

namespace ring3_x86 {

// ------------------------------------------------------------------ 1. Seletores GDT (Ring 0 / Ring 3)
// Layout compativel com iretq e SYSCALL/SYSRET (Intel SDM Vol. 2B):
//   idx 0 (0x00): Null
//   idx 1 (0x08): Kernel CS (64-bit, DPL=0)
//   idx 2 (0x10): Kernel DS (DPL=0)
//   idx 3 (0x18): User DS   (DPL=3 -> seletor 0x1B)
//   idx 4 (0x20): User CS   (64-bit, DPL=3 -> seletor 0x23)
//   idx 5 (0x28): TSS 64-bit (descritor de sistema de 16 bytes, ocupa idx 5 e 6)
inline constexpr uint16_t SEL_KERNEL_CS = 0x08u;
inline constexpr uint16_t SEL_KERNEL_DS = 0x10u;
inline constexpr uint16_t SEL_USER_DS   = 0x1Bu; // indice 3, TI=0, RPL=3
inline constexpr uint16_t SEL_USER_CS   = 0x23u; // indice 4, TI=0, RPL=3
inline constexpr uint16_t SEL_TSS       = 0x28u; // indice 5, TI=0, RPL=0

inline constexpr uint16_t STAR_SYSRET_BASE = 0x0010u;

// Descritor GDT 64-bit de codigo Ring 3:
//   Limit=0xFFFFF, Base=0, P=1, DPL=3, S=1, E=1, R=1 (access=0xFA), G=1, D=0, L=1 (flags=0xA).
inline constexpr uint64_t make_user_code_desc() noexcept {
    constexpr uint64_t limit_lo = 0x0000FFFFULL;
    constexpr uint64_t access   = (1ULL << 47)   // P = 1
                                | (3ULL << 45)   // DPL = 3
                                | (1ULL << 44)   // S = 1 (codigo/dados)
                                | (1ULL << 43)   // E = 1 (executavel)
                                | (1ULL << 41);  // R = 1 (legivel)
    constexpr uint64_t limit_hi = 0x0FULL << 48;
    constexpr uint64_t flags    = (1ULL << 55)   // G = 1 (granularidade 4 KiB)
                                | (1ULL << 53);  // L = 1 (modo 64-bit; D=0 obrigatorio)
    return limit_lo | access | limit_hi | flags;
}

// Descritor GDT 64-bit de dados Ring 3:
//   Limit=0xFFFFF, Base=0, P=1, DPL=3, S=1, E=0, W=1 (access=0xF2), G=1, DB=1, L=0 (flags=0xC).
inline constexpr uint64_t make_user_data_desc() noexcept {
    constexpr uint64_t limit_lo = 0x0000FFFFULL;
    constexpr uint64_t access   = (1ULL << 47)   // P = 1
                                | (3ULL << 45)   // DPL = 3
                                | (1ULL << 44)   // S = 1 (codigo/dados)
                                | (1ULL << 41);  // W = 1 (gravavel)
    constexpr uint64_t limit_hi = 0x0FULL << 48;
    constexpr uint64_t flags    = (1ULL << 55)   // G = 1 (granularidade 4 KiB)
                                | (1ULL << 54);  // DB = 1
    return limit_lo | access | limit_hi | flags;
}

static_assert(make_user_code_desc() == 0x00AFFA000000FFFFULL, "descritor User CS 64-bit");
static_assert(make_user_data_desc() == 0x00CFF2000000FFFFULL, "descritor User DS 64-bit");

// ------------------------------------------------------------------ 2. MSRs de SYSCALL / SYSRET
inline constexpr uint32_t MSR_EFER   = 0xC0000080u;
inline constexpr uint32_t MSR_STAR   = 0xC0000081u;
inline constexpr uint32_t MSR_LSTAR  = 0xC0000082u;
inline constexpr uint32_t MSR_SFMASK = 0xC0000084u;

inline constexpr uint64_t EFER_SCE   = 1ULL << 0;
inline constexpr uint64_t EFER_NXE   = 1ULL << 11;

// Intel SDM Vol. 2B (SYSCALL / SYSRET 64-bit):
//   SYSCALL: CS = STAR[47:32] & ~3 = 0x08; SS = (STAR[47:32] + 8) & ~3 = 0x10.
//   SYSRET:  SS = (STAR[63:48] + 8) | 3 = 0x18 | 3 = 0x1B (SEL_USER_DS);
//            CS = (STAR[63:48] + 16) | 3 = 0x20 | 3 = 0x23 (SEL_USER_CS).
inline constexpr uint64_t compute_star_msr() noexcept {
    return (static_cast<uint64_t>(STAR_SYSRET_BASE) << 48)
         | (static_cast<uint64_t>(SEL_KERNEL_CS) << 32);
}

static_assert(((compute_star_msr() >> 32) & 0xFFFFULL) == SEL_KERNEL_CS, "SYSCALL CS");
static_assert((((compute_star_msr() >> 32) & 0xFFFFULL) + 8ULL) == SEL_KERNEL_DS, "SYSCALL SS");
static_assert(((((compute_star_msr() >> 48) & 0xFFFFULL) + 8ULL) | 3ULL) == SEL_USER_DS, "SYSRET SS");
static_assert(((((compute_star_msr() >> 48) & 0xFFFFULL) + 16ULL) | 3ULL) == SEL_USER_CS, "SYSRET CS");

// Mascara RFLAGS aplicada pela CPU na entrada de SYSCALL: limpa TF (8), IF (9), DF (10) e AC (18).
inline constexpr uint64_t compute_sfmask() noexcept {
    constexpr uint64_t RFLAGS_TF = 1ULL << 8;
    constexpr uint64_t RFLAGS_IF = 1ULL << 9;
    constexpr uint64_t RFLAGS_DF = 1ULL << 10;
    constexpr uint64_t RFLAGS_AC = 1ULL << 18;
    constexpr uint64_t RFLAGS_IOPL_MASK = 3ULL << 12;
    constexpr uint64_t RFLAGS_NT        = 1ULL << 14;
    constexpr uint64_t RFLAGS_RF        = 1ULL << 16;
    return RFLAGS_TF | RFLAGS_IF | RFLAGS_DF | RFLAGS_IOPL_MASK | RFLAGS_NT | RFLAGS_RF | RFLAGS_AC;
}

static_assert(compute_sfmask() == 0x57700ULL, "SFMASK deve mascarar IF|TF|DF|IOPL|NT|RF|AC");

// Protecao contra CVE-2012-0217: exige RIP canonico estritamente no espaco de usuario antes de SYSRET.
inline constexpr bool is_safe_sysret_rip(uint64_t rip) noexcept {
    return user_access::is_canonical_user_addr(rip);
}

// RFLAGS minimo seguro para o usuario: bit 1 (sempre 1) + IF. Definido
// antes de sanitize_sysret_rflags (usado por ela e por sanitize_user_rflags).
// RFLAGS minimo seguro para o usuario: bit 1 (sempre 1) + IF. Definido
// antes de sanitize_sysret_rflags (usado por ela e por sanitize_user_rflags).
inline constexpr uint64_t USER_RFLAGS_SAFE = 0x202ULL;

// Sanitiza o RFLAGS que o SYSRET vai carregar de R11 (P2-1 seg): o
// processo pode setar TF via POPF em Ring 3 e voltar do sysretq com
// TF=1 -> #DB imediata (auto-DoS). Zera TF/RF/VM/AC/NT/IOPL/VIF/VIP e os
// reservados altos; forca IF=1 e o bit 1. Os flags de condicao (CF/PF/AF/
// ZF/SF/OF/DF) passam intactos — sao estado legitimo do usuario.
inline constexpr uint64_t sanitize_sysret_rflags(uint64_t rflags) noexcept {
    constexpr uint64_t FORBIDDEN = (1ULL << 8)    // TF
                                 | (3ULL << 12)   // IOPL
                                 | (1ULL << 14)   // NT
                                 | (1ULL << 16)   // RF
                                 | (1ULL << 17)   // VM
                                 | (1ULL << 18)   // AC
                                 | (1ULL << 19)   // VIF
                                 | (1ULL << 20)   // VIP
                                 | (~0ULL << 22); // reservados altos
    return (rflags & ~FORBIDDEN) | USER_RFLAGS_SAFE;
}

static_assert((sanitize_sysret_rflags(~0ULL) & ((1ULL << 8) | (1ULL << 17) | (1ULL << 18))) == 0ULL,
              "sysret nao devolve TF/VM/AC ao usuario");
static_assert((sanitize_sysret_rflags(0ULL) & USER_RFLAGS_SAFE) == USER_RFLAGS_SAFE,
              "sysret sempre volta com IF=1 e bit 1");

// ------------------------------------------------------------------ 3. IretFrame e RFLAGS seguros
struct IretFrame {
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
};

static_assert(sizeof(IretFrame) == 40u, "layout de pilha iretq 64-bit");

// Sanitiza RFLAGS de usuario: forca IF=1 e bit1=1; zera TF, IOPL, NT, RF, VM, VIF, VIP e bits reservados.
inline constexpr uint64_t sanitize_user_rflags(uint64_t rflags) noexcept {
    constexpr uint64_t RFLAGS_TF        = 1ULL << 8;
    constexpr uint64_t RFLAGS_IOPL_MASK = 3ULL << 12;
    constexpr uint64_t RFLAGS_NT        = 1ULL << 14;
    constexpr uint64_t RFLAGS_RES15     = 1ULL << 15;
    constexpr uint64_t RFLAGS_RF        = 1ULL << 16;
    constexpr uint64_t RFLAGS_VM        = 1ULL << 17;
    constexpr uint64_t RFLAGS_AC        = 1ULL << 18;
    constexpr uint64_t RFLAGS_VIF       = 1ULL << 19;
    constexpr uint64_t RFLAGS_VIP       = 1ULL << 20;
    constexpr uint64_t RFLAGS_RES3      = 1ULL << 3;
    constexpr uint64_t RFLAGS_RES5      = 1ULL << 5;
    constexpr uint64_t RFLAGS_UPPER_RES = ~0x003FFFFFULL;
    constexpr uint64_t FORBIDDEN = RFLAGS_TF | RFLAGS_IOPL_MASK | RFLAGS_NT | RFLAGS_RES15
                                 | RFLAGS_RF | RFLAGS_VM | RFLAGS_AC | RFLAGS_VIF | RFLAGS_VIP
                                 | RFLAGS_RES3 | RFLAGS_RES5 | RFLAGS_UPPER_RES;
    return (rflags & ~FORBIDDEN) | USER_RFLAGS_SAFE;
}

static_assert(sanitize_user_rflags(0ULL) == USER_RFLAGS_SAFE, "RFLAGS minimo seguro");
static_assert((sanitize_user_rflags(~0ULL) & ((1ULL << 8) | (3ULL << 12) | (1ULL << 14) |
               (1ULL << 16) | (1ULL << 17) | (1ULL << 19) | (1ULL << 20))) == 0ULL,
              "bits privilegiados zerados");

inline constexpr bool build_iret_frame(uint64_t entry_rip, uint64_t user_rsp, IretFrame& out) noexcept {
    if (!user_access::is_canonical_user_addr(entry_rip)) {
        out = IretFrame{};
        return false;
    }
    if (!user_access::is_canonical_user_addr(user_rsp)) {
        out = IretFrame{};
        return false;
    }
    if ((user_rsp & 0xFULL) != 0ULL) {
        out = IretFrame{};
        return false;
    }
    out.rip    = entry_rip;
    out.cs     = SEL_USER_CS;
    out.rflags = USER_RFLAGS_SAFE;
    out.rsp    = user_rsp;
    out.ss     = SEL_USER_DS;
    return true;
}

// ------------------------------------------------------------------ 4. Caminho bare-metal x86_64
#if defined(__x86_64__) && defined(GIRAOS_BARE_METAL)

namespace detail {

inline uint64_t rdmsr(uint32_t msr) noexcept {
    uint32_t lo = 0;
    uint32_t hi = 0;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<uint64_t>(hi) << 32) | static_cast<uint64_t>(lo);
}

inline void wrmsr(uint32_t msr, uint64_t val) noexcept {
    const uint32_t lo = static_cast<uint32_t>(val);
    const uint32_t hi = static_cast<uint32_t>(val >> 32);
    asm volatile("wrmsr" :: "c"(msr), "a"(lo), "d"(hi) : "memory");
}

} // namespace detail

inline void setup_syscall_msrs(uint64_t lstar_handler) noexcept {
    const uint64_t efer = detail::rdmsr(MSR_EFER);
    detail::wrmsr(MSR_EFER, efer | EFER_SCE | EFER_NXE);
    detail::wrmsr(MSR_STAR, compute_star_msr());
    detail::wrmsr(MSR_LSTAR, lstar_handler);
    detail::wrmsr(MSR_SFMASK, compute_sfmask());
}

[[noreturn]] inline void enter_ring3_iretq(uint64_t cr3_phys, const IretFrame& frame) noexcept {
    const uint64_t rip    = frame.rip;
    const uint64_t cs     = frame.cs;
    const uint64_t rflags = sanitize_user_rflags(frame.rflags);
    const uint64_t rsp    = frame.rsp;
    const uint64_t ss     = frame.ss;

    // [P0-1 seg, desenho B'] `cr3_phys` e o CR3 DO KERNEL (raiz unica com
    // as paginas do usuario espelhadas, U/S=1 — ver kernel/ring3_launch.hpp).
    // O CR3 carregado e o do kernel (o lancador ja roda nele): a carga e
    // semanticamente um no-op e serve como flush de TLB para as paginas
    // espelhadas. Na versao anterior o `mov cr3` vinha antes dos `pushq`
    // e carregava o CR3 do usuario — que nao tinha nenhum mapeamento do
    // kernel — e o primeiro push ja dava #PF -> #DF -> triple fault. Aqui
    // nao existe janela sem pilha: interrupcoes desligadas antes, CR3 do
    // kernel valido o tempo todo, quadro construido nele.
    // [P2-8 seg] Os XMM sao zerados: o processo herda o estado FP do
    // lancador se nao forem limpos (vazamento kernel -> usuario).
    // Dois blocos asm separados (volatile = ordem garantida): o primeiro
    // carrega o CR3 e constroi o quadro, consumindo os operandos de
    // entrada; o segundo zera os registradores e faz o iretq. Separar e
    // necessario porque o segundo bloco zera TODOS os GPRs/XMM — se fosse
    // um bloco so, o compilador poderia guardar um operando de entrada num
    // registrador que o proprio bloco zera antes de usar.
    // O CR3 e carregado AQUI, antes dos pushes: o CR3 carregado e o DO
    // KERNEL (desenho B' — o lancador passa o CR3 do kernel como `root`),
    // logo as pushes acontecem com um CR3 que contem o kernel e nao ha a
    // janela do P0-1 (que era carregar o CR3 DO USUARIO antes dos pushes).
    // Carregar aqui tambem resolve a alocacao do segundo bloco: ele nao
    // tem mais operandos de entrada, entao o GCC nao precisa de um
    // registrador livre para %[cr3] enquanto todos os GPRs sao clobbers
    // ("'asm' operand has impossible constraints" se houver input "r").
    asm volatile(
        "cli\n\t"
        "movq %[cr3], %%rax\n\t"
        "testq %%rax, %%rax\n\t"
        "jz 1f\n\t"
        "movq %%rax, %%cr3\n\t"
        "1:\n\t"
        "movq %[ss], %%rax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "pushq %[ss]\n\t"
        "pushq %[rsp]\n\t"
        "pushq %[rflags]\n\t"
        "pushq %[cs]\n\t"
        "pushq %[rip]\n\t"
        :
        : [cr3]    "r"(cr3_phys),
          [ss]     "r"(ss),
          [rsp]    "r"(rsp),
          [rflags] "r"(rflags),
          [cs]     "r"(cs),
          [rip]    "r"(rip)
        : "rax", "memory"
    );
    // Segundo bloco: zera os registradores e faz o iretq. Sem operandos
    // de entrada (o CR3 ja foi carregado no primeiro bloco).
    // [CORRECAO] "rbp" NAO esta na lista de clobbers: o GCC/Clang proibe
    // declarar o frame pointer como clobber ("bp cannot be used in 'asm'")
    // e a compilacao bare-metal real de kernel/main.cpp falhava por isso
    // (o -fsyntax-only do lint NAO pega o erro; so o -c real pega). O
    // `xorl %%ebp, %%ebp` no texto continua (como no Passo 5) e e seguro:
    // o bloco nao retorna (iretq + __builtin_unreachable), entao nada
    // apos ele observa o rbp.
    asm volatile(
        "xorl %%eax, %%eax\n\t"
        "xorl %%ebx, %%ebx\n\t"
        "xorl %%ecx, %%ecx\n\t"
        "xorl %%edx, %%edx\n\t"
        "xorl %%esi, %%esi\n\t"
        "xorl %%edi, %%edi\n\t"
        "xorl %%ebp, %%ebp\n\t"
        "xorq %%r8, %%r8\n\t"
        "xorq %%r9, %%r9\n\t"
        "xorq %%r10, %%r10\n\t"
        "xorq %%r11, %%r11\n\t"
        "xorq %%r12, %%r12\n\t"
        "xorq %%r13, %%r13\n\t"
        "xorq %%r14, %%r14\n\t"
        "xorq %%r15, %%r15\n\t"
        "xorps %%xmm0, %%xmm0\n\t"
        "xorps %%xmm1, %%xmm1\n\t"
        "xorps %%xmm2, %%xmm2\n\t"
        "xorps %%xmm3, %%xmm3\n\t"
        "xorps %%xmm4, %%xmm4\n\t"
        "xorps %%xmm5, %%xmm5\n\t"
        "xorps %%xmm6, %%xmm6\n\t"
        "xorps %%xmm7, %%xmm7\n\t"
        "xorps %%xmm8, %%xmm8\n\t"
        "xorps %%xmm9, %%xmm9\n\t"
        "xorps %%xmm10, %%xmm10\n\t"
        "xorps %%xmm11, %%xmm11\n\t"
        "xorps %%xmm12, %%xmm12\n\t"
        "xorps %%xmm13, %%xmm13\n\t"
        "xorps %%xmm14, %%xmm14\n\t"
        "xorps %%xmm15, %%xmm15\n\t"
        "swapgs\n\t"
        "iretq\n\t"
        :
        :
        : "rax", "rbx", "rcx", "rdx", "rsi", "rdi",
          "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
          "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
          "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
          "memory"
    );
    __builtin_unreachable();
}

#endif // defined(__x86_64__) && defined(GIRAOS_BARE_METAL)

// ------------------------------------------------------------------ 5. Construtor ELF64 minimo x86_64
namespace detail {

inline void wr16(uint8_t* p, uint16_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void wr32(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void wr64(uint8_t* p, uint64_t v) noexcept {
    wr32(p, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    wr32(p + 4, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFULL));
}

} // namespace detail

inline constexpr uint64_t MINIMAL_ELF_TEXT_VADDR   = 0x0000000000400000ULL;
inline constexpr uint64_t MINIMAL_ELF_RODATA_VADDR = 0x0000000000401000ULL;
inline constexpr size_t   MINIMAL_ELF_TEXT_OFF     = 0x1000u;
inline constexpr size_t   MINIMAL_ELF_RODATA_OFF   = 0x2000u;
inline constexpr size_t   MINIMAL_ELF_MSG_LEN      = 16u;
inline constexpr size_t   MINIMAL_ELF_TOTAL_SIZE   = MINIMAL_ELF_RODATA_OFF + MINIMAL_ELF_MSG_LEN;

// Gera um binario ELF64 minimo valido para x86_64 (EM_X86_64) com 2 segmentos PT_LOAD W^X:
//   - .text   em 0x400000 (PF_R | PF_X)
//   - .rodata em 0x401000 (PF_R) contendo "GiraOS Ring3 OK\n" (16 bytes)
// Retorna o tamanho em bytes gravado em out_buf, ou 0 se out_buf for nulo ou out_cap insuficiente.
inline size_t build_minimal_x86_elf64(uint8_t* out_buf, size_t out_cap) noexcept {
    static constexpr uint8_t kTextCode[] = {
        // mov eax, 2 (GIRA_SYS_WRITE)
        0xB8u, static_cast<uint8_t>(GIRA_SYS_WRITE), 0x00u, 0x00u, 0x00u,
        // mov edi, 1 (fd = 1)
        0xBFu, 0x01u, 0x00u, 0x00u, 0x00u,
        // movabs rsi, 0x0000000000401000 (.rodata)
        0x48u, 0xBEu, 0x00u, 0x10u, 0x40u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        // mov edx, 16 (len)
        0xBAu, 0x10u, 0x00u, 0x00u, 0x00u,
        // syscall
        0x0Fu, 0x05u,
        // mov eax, 1 (GIRA_SYS_EXIT)
        0xB8u, static_cast<uint8_t>(GIRA_SYS_EXIT), 0x00u, 0x00u, 0x00u,
        // xor edi, edi (status = 0)
        0x31u, 0xFFu,
        // syscall
        0x0Fu, 0x05u,
        // ud2 (trava de seguranca caso exit retorne)
        0x0Fu, 0x0Bu
    };

    static constexpr char kRodataMsg[MINIMAL_ELF_MSG_LEN + 1u] = "GiraOS Ring3 OK\n";

    static_assert(sizeof(kTextCode) == 38u, "tamanho do payload x86_64");
    // ABI v1 canonica (include/giraos_abi_v1.h): EXIT == 1, WRITE == 2.
    static_assert(GIRA_SYS_EXIT == 1 && GIRA_SYS_WRITE == 2, "ABI v1 syscall numbers");

    if (!out_buf || out_cap < MINIMAL_ELF_TOTAL_SIZE) {
        return 0u;
    }

    for (size_t i = 0; i < MINIMAL_ELF_TOTAL_SIZE; ++i) {
        out_buf[i] = 0u;
    }

    // --- ELF64 Header (64 bytes em offset 0) ---
    out_buf[0] = 0x7Fu;
    out_buf[1] = 'E';
    out_buf[2] = 'L';
    out_buf[3] = 'F';
    out_buf[4] = 2u; // ELFCLASS64
    out_buf[5] = 1u; // ELFDATA2LSB
    out_buf[6] = 1u; // EV_CURRENT
    out_buf[7] = 0u; // ELFOSABI_NONE

    detail::wr16(out_buf + 16, 2u);                      // e_type = ET_EXEC
    detail::wr16(out_buf + 18, 62u);                     // e_machine = EM_X86_64
    detail::wr32(out_buf + 20, 1u);                      // e_version = EV_CURRENT
    detail::wr64(out_buf + 24, MINIMAL_ELF_TEXT_VADDR);  // e_entry = 0x400000
    detail::wr64(out_buf + 32, 64ULL);                   // e_phoff = 64
    detail::wr64(out_buf + 40, 0ULL);                    // e_shoff = 0
    detail::wr32(out_buf + 48, 0u);                      // e_flags = 0
    detail::wr16(out_buf + 52, 64u);                     // e_ehsize = 64
    detail::wr16(out_buf + 54, 56u);                     // e_phentsize = 56
    detail::wr16(out_buf + 56, 2u);                      // e_phnum = 2
    detail::wr16(out_buf + 58, 0u);                      // e_shentsize = 0
    detail::wr16(out_buf + 60, 0u);                      // e_shnum = 0
    detail::wr16(out_buf + 62, 0u);                      // e_shstrndx = 0

    // --- Program Header 0: .text (PT_LOAD, PF_R | PF_X) ---
    constexpr uint32_t PT_LOAD = 1u;
    constexpr uint32_t PF_X    = 1u;
    constexpr uint32_t PF_R    = 4u;

    uint8_t* ph0 = out_buf + 64u;
    detail::wr32(ph0 + 0,  PT_LOAD);
    detail::wr32(ph0 + 4,  PF_R | PF_X);
    detail::wr64(ph0 + 8,  MINIMAL_ELF_TEXT_OFF);
    detail::wr64(ph0 + 16, MINIMAL_ELF_TEXT_VADDR);
    detail::wr64(ph0 + 24, MINIMAL_ELF_TEXT_VADDR);
    detail::wr64(ph0 + 32, sizeof(kTextCode));
    detail::wr64(ph0 + 40, sizeof(kTextCode));
    detail::wr64(ph0 + 48, GIRAOS_PAGE_SIZE);

    // --- Program Header 1: .rodata (PT_LOAD, PF_R) ---
    uint8_t* ph1 = out_buf + 64u + 56u;
    detail::wr32(ph1 + 0,  PT_LOAD);
    detail::wr32(ph1 + 4,  PF_R);
    detail::wr64(ph1 + 8,  MINIMAL_ELF_RODATA_OFF);
    detail::wr64(ph1 + 16, MINIMAL_ELF_RODATA_VADDR);
    detail::wr64(ph1 + 24, MINIMAL_ELF_RODATA_VADDR);
    detail::wr64(ph1 + 32, MINIMAL_ELF_MSG_LEN);
    detail::wr64(ph1 + 40, MINIMAL_ELF_MSG_LEN);
    detail::wr64(ph1 + 48, GIRAOS_PAGE_SIZE);

    // --- Secoes de payload ---
    for (size_t i = 0; i < sizeof(kTextCode); ++i) {
        out_buf[MINIMAL_ELF_TEXT_OFF + i] = kTextCode[i];
    }
    for (size_t i = 0; i < MINIMAL_ELF_MSG_LEN; ++i) {
        out_buf[MINIMAL_ELF_RODATA_OFF + i] = static_cast<uint8_t>(kRodataMsg[i]);
    }

    return MINIMAL_ELF_TOTAL_SIZE;
}

// ------------------------------------------------------------------ Espelho Ring 3: slots da PTE anterior (P1-1 seg)
// O espelho (gira_ring3_mirror_page, kernel_x86.cpp) sobrescreve a entrada
// do leaf na raiz do kernel. Numa VA identidade, essa entrada ERA o
// mapeamento identidade original — e o desespelho antigo a zerava
// (*leaf = 0ULL), destruindo-o. Cada pagina espelhada guarda aqui a PTE
// anterior, e o desespelho a restaura em vez de zerar.
//   - save(va, pte): guarda a PTE anterior da VA; se a VA ja tem slot,
//     mantem o PRIMEIRO valor guardado (um segundo espelho da mesma VA nao
//     pode sobrescrever o original); sem slot livre, falha fechada (false)
//     e o espelho nao acontece.
//   - restore(va, &pte): devolve a PTE guardada e libera o slot; sem slot
//     (a VA nunca foi espelhada por nos), falha (false) e NAO toca em nada
//     — o chamador nao deve zerar o leaf nesse caso.
// Logica pura, sem asm nem estado global: o gate host a prova direto
// (check 17). Capacidade: o processo minimo espelha 6 paginas (2 ELF +
// 4 pilha); 16 da folga e falha fechada se um processo futuro precisar de
// mais (o lancador falha visivelmente, boot segue). Chamada so pela thread
// lancadora (espelho no launch, desespelho na volta/MIRROR_FAILED): sem lock.
struct Ring3MirrorSlot {
    uint64_t va = 0;
    uint64_t saved_pte = 0;
    bool used = false;
};

inline constexpr size_t kRing3MirrorSlots = 16;

struct Ring3MirrorSlots {
    Ring3MirrorSlot slots[kRing3MirrorSlots]{};

    bool save(uint64_t va, uint64_t pte) noexcept {
        for (size_t i = 0; i < kRing3MirrorSlots; ++i) {
            if (slots[i].used && slots[i].va == va) {
                return true;  // ja guardada: mantem o original.
            }
        }
        for (size_t i = 0; i < kRing3MirrorSlots; ++i) {
            if (!slots[i].used) {
                slots[i].va = va;
                slots[i].saved_pte = pte;
                slots[i].used = true;
                return true;
            }
        }
        return false;  // sem slot livre: falha fechada.
    }

    bool restore(uint64_t va, uint64_t* out_pte) noexcept {
        if (out_pte == nullptr) {
            return false;
        }
        for (size_t i = 0; i < kRing3MirrorSlots; ++i) {
            if (slots[i].used && slots[i].va == va) {
                *out_pte = slots[i].saved_pte;
                slots[i] = Ring3MirrorSlot{};
                return true;
            }
        }
        return false;  // sem slot: a VA nunca foi espelhada por nos.
    }

    size_t used_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kRing3MirrorSlots; ++i) {
            if (slots[i].used) {
                ++n;
            }
        }
        return n;
    }
};

} // namespace ring3_x86

#endif // GIRAOS_ARCH_X86_64_RING3_X86_HPP
