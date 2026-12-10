#if defined(__x86_64__)
// GiraOS Elite v1.3 — nucleo x86_64 do modo nativo:
//   * GDT/TSS/IDT proprias (256 vetores); excecoes capturadas (#DF e #MC numa
//     pilha IST propria);
//   * LAPIC (xAPIC ou x2APIC) com timer periodico de 1 kHz calibrado pelo TSC;
//     PIC 8259 e IOAPICs mascarados (a entrada continua por polling);
//   * paginacao propria: mapa identidade de todo o espaco fisico (paginas de
//     1 GiB ou 2 MiB), NX em tudo que nao e codigo, W^X na imagem do kernel
//     (.text so leitura+execucao, .rdata so leitura), pagina 0 ausente
//     (ponteiro nulo falha) e paginas de guarda sob a pilha de cada thread;
//   * threads preemptivas (kernel/kthread.hpp): troca de contexto dentro do
//     tratador de interrupcao, com o estado x87/SSE/AVX salvo por XSAVE (ou
//     FXSAVE) em cada troca;
//   * SMP: os outros nucleos partem por INIT-SIPI-SIPI (trampolim abaixo de
//     1 MiB) e rodam as threads de trabalho;
//   * falha numa thread de trabalho isola so aquela thread; falha na thread
//     da interface, na ociosa ou dentro do tratador = panico (tela + serial).
// O modo firmware nao passa por aqui: os Boot Services sao donos do timer.
#include "../hal.hpp"
#include "../irq.hpp"
#include "../acpi.hpp"
#include "../cpu.hpp"
#include "../intel_pm.hpp"
#include "cache_cr0_pat.hpp"
#include "../pci_access.hpp"
#include "../../kernel/kthread.hpp"
#include "../../kernel/slot_pool.hpp"
#include "../../kernel/heap.hpp"
#include "../../kernel/diaglog.hpp"
#include "ring3_x86.hpp"
#include "../../kernel/ring3_launch.hpp"

void kernel_panic_screen(const char* text);   // kernel/main.cpp

namespace x86k {

struct Frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vec, err, rip, cs, rflags, rsp, ss;
};

// [P1/ARCH-05] Sinalizacao da entrada paranoica (NMI/#MC) no quadro de excecao.
// A entrada paranoica (gira_isr_paranoid) marca o bit 8 do slot `vec` quando
// precisou normalizar GS_BASE via RDMSR/WRMSR (GS interrompido era de usuario);
// a saida comum le esse bit e restaura GS com um unico SWAPGS atomico. O vetor
// real tem 8 bits (0..255), entao o bit 8 nunca colide com um vetor valido.
// TODO leitor de Frame::vec: mascarar com kVecRealMask (panic, on_exception,
// gira_isr_dispatch) — o bit 8 e estado interno, nao parte do vetor.
inline constexpr uint64_t kParanoidGsVecFlag = 1ULL << 8;
inline constexpr uint64_t kVecRealMask       = 0xFFULL;

struct [[gnu::packed]] Tss {
    uint32_t r0;
    uint64_t rsp[3];
    uint64_t r1;
    uint64_t ist[7];
    uint64_t r2;
    uint16_t r3;
    uint16_t iomap;
};
static_assert(sizeof(Tss) == 104, "TSS de 64 bits tem 104 bytes");

// Estrutura por CPU, apontada pelo GS (o stub de interrupcao le gs:0 e gs:8).
// [cache-l1l2l3, Passo 4, S-09] alignas(128): cada PerCpu ocupa linhas proprias ate 128 B;
// linhas proprias mesmo em CPU com linha de 128 B (com 64, dois PerCpu
// vizinhos no array g_pc dividiriam uma linha e sofreriam false sharing).
struct alignas(128) PerCpu {
    uint8_t*          fpu_cur;   // gs:0  area XSAVE da thread atual
    volatile int32_t* release;   // gs:8  on_cpu da thread que acabou de sair (o stub grava -1)
    PerCpu*           self;      // gs:16
    uint32_t          index;     // gs:24
    uint32_t          apic_id;
    uint32_t          depth;     // gs:32 aninhamento dentro do tratador
    uint32_t          nmi;       // gs:36
    uint32_t          fpu_depth; // gs:40 [T-06] profundidade de salvamento FPU/XSAVE
    uint32_t          _pad_fpu;  // gs:44
    alignas(8) uint64_t gdt[7];
    Tss               tss;
    uint8_t*          ist_top;
};
static_assert(__builtin_offsetof(PerCpu, fpu_cur) == 0, "gs:0");
static_assert(__builtin_offsetof(PerCpu, release) == 8, "gs:8");
static_assert(__builtin_offsetof(PerCpu, self) == 16, "gs:16");
static_assert(__builtin_offsetof(PerCpu, index) == 24, "gs:24");
static_assert(__builtin_offsetof(PerCpu, fpu_depth) == 40, "gs:40");

struct [[gnu::packed]] IdtEntry {
    uint16_t off0, sel;
    uint8_t  ist, attr;
    uint16_t off1;
    uint32_t off2, zero;
};

} // namespace x86k

// ------------------------------------------------------------------ simbolos do assembly
extern "C" {
extern uint8_t gira_isr_stubs[], gira_isr_stubs_end[];
extern "C" void gira_syscall_entry();   // [P-RING3-1] tratador LSTAR (asm abaixo)
extern uint8_t gira_ap_tramp[], gira_ap_tramp_end[], gira_ap_long[], gira_ap_gdt[], gira_ap_gdtr[], gira_ap_far[];
extern uint8_t gira_ap_cr0[], gira_ap_cr3[], gira_ap_cr4[], gira_ap_efer[], gira_ap_stack[], gira_ap_entry[], gira_ap_arg[];
constinit uint8_t gira_kt_xsave = 0;          // 1 = XSAVE64/XRSTOR64, 0 = FXSAVE64/FXRSTOR64
uint64_t gira_isr_dispatch(x86k::Frame* f);
[[noreturn]] void gira_thread_start(kt::Thread* t);
[[noreturn]] void gira_ap_main(uint64_t idx);
}

// Stubs: um por vetor, 16 bytes cada. Vetores com codigo de erro (8, 10-14, 17,
// 21, 29, 30) ja o tem na pilha; os outros empilham 0 para o quadro ficar igual.
// O comum salva os 15 registradores, o estado x87/SSE/AVX na area da thread
// atual (gs:0), chama gira_isr_dispatch(quadro) e troca para a pilha que ele
// devolver: e assim que a troca de thread acontece.
asm(R"(
    .text
    .balign 16
    .globl gira_isr_stubs
gira_isr_stubs:
    .set gira_v, 0
    .rept 256
    .balign 16
    .if (gira_v == 8) || (gira_v == 10) || (gira_v == 11) || (gira_v == 12) || (gira_v == 13) || (gira_v == 14) || (gira_v == 17) || (gira_v == 21) || (gira_v == 29) || (gira_v == 30)
    .else
    pushq $0
    .endif
    pushq $gira_v
    .if (gira_v == 2) || (gira_v == 18)
    jmp gira_isr_paranoid
    .else
    jmp gira_isr_common
    .endif
    .set gira_v, gira_v + 1
    .endr
    .globl gira_isr_stubs_end
gira_isr_stubs_end:

    .balign 16
// ------------------------------------------------------------------ entrada paranoica (P1/ARCH-05)
// NMI (vetor 2) e #MC (vetor 18) sao as unicas excecoes assincronas que podem
// interromper gira_isr_common com IF=0 — inclusive DENTRO da janela do SWAPGS
// (entre a entrada do stub e o `swapgs`, ou entre o `swapgs` de saida e o
// `iretq`). Nessa janela GS_BASE ainda e o de usuario, mas o CS empilhado ja e
// de kernel (RPL 0): o teste `testb $3, 24(%rsp)` da entrada comum concluiria
// (errado) que nao ha swapgs a fazer, e o tratador executaria `incl %gs:40` /
// `movq %gs:0, %rbx` sobre a base GS de usuario — corrupcao de TLS de usuario,
// XSAVE para endereco de usuario, ou falta dentro do tratador de NMI/#MC.
// A decisao por CS/RPL e INERENTEMENTE ambigua nessa janela (o mesmo RIP do
// stub executa com GS de usuario numa entrada vinda de Ring 3 e com GS de
// kernel numa entrada vinda de Ring 0), entao esta entrada NAO usa SWAPGS
// condicional: ela le o proprio GS_BASE (RDMSR IA32_GS_BASE) e decide pelo
// endereco — base de usuario (bit 63 == 0) => GS e de usuario e precisa ser
// normalizada; base de kernel (bit 63 == 1) => GS ja e de kernel. O teste pelo
// bit 63 vale para LA48 e LA57 (meio alto = kernel nos dois); a base GS de
// usuario neste kernel e 0 (load_cpu_tables zera KERNEL_GS_BASE) ou um
// endereco baixo de TLS, nunca um endereco de kernel.
//
// Normalizacao (so quando a base atual e de usuario):
//   cur = RDMSR(GS_BASE); other = RDMSR(KERNEL_GS_BASE);
//   WRMSR(GS_BASE, other); WRMSR(KERNEL_GS_BASE, cur);
//   marca o bit 8 do slot `vec` do quadro (kParanoidGsVecFlag).
// Invariante do par (GS_BASE, KERNEL_GS_BASE): fora das sequencias abaixo ele
// e sempre {base_de_usuario, PerCpu} em alguma ordem (ou (PerCpu, 0) antes da
// primeira entrada de usuario); o unico estado intermediario e (PerCpu,
// PerCpu), que e benigno — uma entrada paranoica aninhada ve GS_BASE de
// kernel e nao faz nada. Em particular NUNCA ocorre (usuario, usuario), ou
// seja, quando a base atual e de usuario, KERNEL_GS_BASE e sempre o PerCpu
// desta CPU. A saida restaura o par com UM UNICO SWAPGS (atomico, sem janela)
// quando o bit 8 de `vec` esta marcado; sem a marca, a saida e a normal.
// A marca vive no proprio quadro (um slot por invocacao), logo e segura contra
// aninhamento (NMI dentro de #MC e vice-versa); vetores paranoicos nunca
// fazem resched, entao o quadro devolvido pelo despacho e sempre o proprio.
// #DF (vetor 8) NAO usa esta entrada: e falta de entrega (o CS/RIP salvos
// sao do contexto original, nao do stub), ja tem IST1, e pode fazer resched
// via isolate_fault — a entrada comum decide corretamente para ele.
gira_isr_paranoid:
    pushq %rax
    pushq %rcx
    pushq %rdx
    movl $0xC0000101, %ecx   # IA32_GS_BASE
    rdmsr                    # edx:eax = GS_BASE atual
    testl $0x80000000, %edx  # bit 63: 1 = endereco de kernel, 0 = de usuario
    jnz 8f                   # GS ja e de kernel: nada a normalizar
    pushq %rax               # salva GS_BASE atual (base de usuario)
    pushq %rdx
    movl $0xC0000102, %ecx   # IA32_KERNEL_GS_BASE
    rdmsr                    # edx:eax = PerCpu desta CPU
    movl $0xC0000101, %ecx   # IA32_GS_BASE
    wrmsr                    # GS_BASE = PerCpu (estado intermediario: (PerCpu, PerCpu))
    movl $0xC0000102, %ecx   # IA32_KERNEL_GS_BASE
    popq %rdx                # restaura GS_BASE de usuario (parte alta)
    popq %rax                # (parte baixa)
    wrmsr                    # KERNEL_GS_BASE = base de usuario (par final: (PerCpu, usuario))
    orq $0x100, 24(%rsp)     # marca bit 8 do slot vec (3 pushes vivos: vec em 24(%rsp))
8:  popq %rdx
    popq %rcx
    popq %rax
    jmp gira_isr_body

    .balign 16
gira_isr_common:
    testb $3, 24(%rsp)
    jz 6f
    swapgs
6:
gira_isr_body:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    cld
    incl %gs:40
    cmpl $1, %gs:40
    jne 1f
    movq %gs:0, %rbx
    testq %rbx, %rbx
    jz 1f
    cmpb $0, gira_kt_xsave(%rip)
    je 2f
    movl $0xFFFFFFFF, %eax
    movl $0xFFFFFFFF, %edx
    xsave64 (%rbx)
    jmp 1f
2:  fxsave64 (%rbx)
1:  movq %rsp, %rcx
    andq $-16, %rsp
    subq $32, %rsp
    call gira_isr_dispatch
    movq %rax, %rsp
    movq %gs:8, %rcx
    testq %rcx, %rcx
    jz 3f
    movl $-1, (%rcx)
    movq $0, %gs:8
3:  decl %gs:40
    jnz 4f
    movq %gs:0, %rbx
    testq %rbx, %rbx
    jz 4f
    cmpb $0, gira_kt_xsave(%rip)
    je 5f
    movl $0xFFFFFFFF, %eax
    movl $0xFFFFFFFF, %edx
    xrstor64 (%rbx)
    jmp 4f
5:  fxrstor64 (%rbx)
4:  popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    # [P1/ARCH-05] Saida: rsp -> [vec, err, rip, cs, rflags, rsp, ss].
    # Se a entrada paranoica normalizou GS (bit 8 de `vec` marcado), o par
    # (GS_BASE, KERNEL_GS_BASE) esta em (PerCpu, base_de_usuario) e volta a
    # (base_de_usuario, PerCpu) com UM UNICO SWAPGS atomico — sem janela e
    # sem depender do CS de retorno (o contexto interrompido pode ser o
    # proprio stub, na janela de SWAPGS, com CS de kernel mas GS de usuario).
    # Sem a marca, a saida e a normal (SWAPGS se o retorno for para Ring 3).
    # Vetores reais tem 8 bits, entao o bit 8 nunca esta marcado num quadro
    # comum; vetores paranoicos nunca fazem resched, entao o quadro aqui e
    # sempre o proprio (o bit lido e o marcado na entrada).
    testq $0x100, (%rsp)
    jz 9f
    addq $16, %rsp
    swapgs
    jmp 7f
9:  addq $16, %rsp
    testb $3, 8(%rsp)
    jz 7f
    swapgs
7:  iretq
)");

#if defined(GIRAOS_BARE_METAL)
// ------------------------------------------------------------------ entrada de syscall (P-RING3-1 Passo 2)
// Estado do tratador LSTAR: RSP de usuario salvo na entrada e pilha
// dedicada do tratador (16 KiB). SYSCALL nao troca de pilha, entao o
// tratador nao pode chamar C sobre a pilha de usuario. Um unico processo
// de usuario por boot => uma pilha basta; IF=0 na entrada (SFMASK) impede
// preempcao por IRQ durante o tratador; NMI usa IST.
extern "C" {
uint64_t g_ring3_user_rsp = 0;
alignas(16) uint8_t g_ring3_syscall_stack[16384]{};
} // extern "C"

// O bloco asm abaixo e opaco para o compilador: estas referencias forcam a
// emissao das funcoes inline de kernel/ring3_launch.hpp que ele chama por
// nome (sem elas, o link do EFI falha com simbolo indefinido).
// __attribute__((used)) e obrigatorio: sem ele o otimizador elimina as
// variaveis nao usadas e a emissao nao acontece (verificado com nm).
namespace {
[[maybe_unused]] __attribute__((used)) const auto kRing3DispatchRef =
    &ring3::gira_syscall_dispatch;
[[maybe_unused]] __attribute__((used)) const auto kRing3RestoreRef =
    &ring3::gira_ring3_restore_launcher;
[[maybe_unused]] __attribute__((used)) const auto kRing3BadSysretRef =
    &ring3::gira_ring3_kill_bad_sysret;
} // namespace

// Tratador de SYSCALL 64-bit (LSTAR). Entrada pela CPU: CS/SS de kernel
// (STAR), RIP = LSTAR, RFLAGS &= ~SFMASK (IF=0), RCX = RIP de usuario,
// R11 = RFLAGS de usuario, RSP = RSP de usuario (ainda). A entrada vem
// sempre de Ring 3 (o kernel nunca executa `syscall` em Ring 0), entao o
// SWAPGS e incondicional.
//   - Salva os registradores de usuario que a chamada C pode destruir e
//     chama gira_syscall_dispatch(nr=rax, a0=rdi, a1=rsi, a2=rdx), que
//     devolve {ret: rax, exited: rdx}.
//   - [N2-ABI] O alvo UEFI e x86_64-unknown-windows (ABI Microsoft x64:
//     args em rcx/rdx/r8/r9, struct de 16 B devolvida por ponteiro oculto).
//     Este tratador fala SysV; por isso gira_syscall_dispatch e as duas
//     funcoes [[noreturn]] abaixo sao declaradas GIRA_SYSV_ABI
//     (__attribute__((sysv_abi))) em kernel/ring3_launch.hpp.
//   - exited == 0: restaura tudo e SYSRET (ret em rax).
//   - exited != 0: NAO retoma o processo; chama gira_ring3_restore_launcher
//     ([[noreturn]], restaura o contexto da thread lancadora).
// Janela cli/swapgs/iretq do enter_ring3_iretq: o tratador nao depende dela
// (a entrada de syscall tem o proprio swapgs e a propria pilha).
// [P1-2 seg] Alinhamento: a pilha de syscall comeca alinhada a 16 e o
// tratador faz 16 pushes (14 registradores + 2 dummies) antes do `call`:
// na entrada de gira_syscall_dispatch, RSP%16 == 8 (ABI SysV). Com 11
// pushes (versao anterior) o `movaps` do compilador sobre write_tmp[256]
// podia dar #GP dentro do tratador.
// [P2-1 seg] r8/r9/r10 do usuario sao preservados (a chamada C pode
// destrui-los; a versao anterior os devolvia corrompidos). Antes do
// sysretq, RCX e validado (is_safe_sysret_rip — CVE-2012-0217: RCX
// invalido desvia para gira_ring3_kill_bad_sysret, que marca KILLED e
// restaura o lancador, em vez de executar sysretq) e R11 e sanitizado
// (sanitize_sysret_rflags: sem TF/VM/AC — o processo nao pode voltar
// com single-step ligado e se matar com #DB).
asm(R"(
    .text
    .balign 16
    .globl gira_syscall_entry
gira_syscall_entry:
    endbr64
    swapgs
    movq %rsp, g_ring3_user_rsp(%rip)
    leaq g_ring3_syscall_stack+16384(%rip), %rsp
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    pushq %rdi
    pushq %rsi
    pushq %rdx
    pushq %rcx
    pushq %r11
    pushq %r8
    pushq %r9
    pushq %r10
    pushq $0
    pushq $0
    movq %rdx, %rcx
    movq %rsi, %rdx
    movq %rdi, %rsi
    movq %rax, %rdi
    call gira_syscall_dispatch
    testq %rdx, %rdx
    jnz 1f
    addq $16, %rsp
    popq %r10
    popq %r9
    popq %r8
    popq %r11
    popq %rcx
    popq %rdx
    popq %rsi
    popq %rdi
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    # [N2-ABI] Validacao de RCX/R11 AINDA na pilha de syscall do kernel e
    # com o GS do kernel: se RCX for invalido, gira_ring3_kill_bad_sysret
    # roda em Ring 0 sobre pilha confiavel (a versao anterior trocava para
    # a pilha do usuario e fazia swapgs ANTES do teste, e o C de Ring 0
    # rodava sobre RSP controlado pelo usuario com o GS do usuario).
    # RCX (RIP de retorno) tem que ser canonico de usuario (CVE-2012-0217).
    pushq %rax
    movq %rcx, %rax
    shrq $47, %rax
    testq %rax, %rax
    popq %rax
    jnz 2f
    # R11 (RFLAGS de retorno) sem TF/VM/AC/RF/NT/IOPL/reservados, com IF=1.
    # Mascara 0x208EFF = bits mantidos por sanitize_sysret_rflags()
    # (arch/x86_64/ring3_x86.hpp): condicao + DF + bit 21; o `orq` forca
    # IF=1 e o bit 1.
    pushq %rax
    andq $0x208EFF, %r11
    orq $0x202, %r11
    popq %rax
    movq g_ring3_user_rsp(%rip), %rsp
    swapgs
    sysretq
2:
    call gira_ring3_kill_bad_sysret
    ud2
1:
    call gira_ring3_restore_launcher
    ud2
)");

// [N2-CTX] save/restore do contexto da thread lancadora (setjmp/longjmp
// minimo) como funcoes asm de verdade, na ABI SysV (ctx em rdi). A versao
// anterior era asm inline dentro de uma funcao C++ sem declarar os
// registradores que destruia (rax/r10/r11): o compilador podia escolher um
// deles para o ponteiro do contexto e o restore lia lixo — no QEMU o
// lancador voltava com RSP=0 (#PF em 0xFFFFFFFFFFFFFFF8 -> #DF). Agora:
//   - gira_ring3_ctx_save e returns_twice (o chamador nao confia em
//     registradores atravessando a chamada) e sysv_abi (o chamador, ABI
//     Microsoft, preserva sozinho rdi/rsi/xmm6-15, que na SysV sao
//     volateis);
//   - offsets = LauncherContext (static_assert em kernel/ring3_launch.hpp).
asm(R"(
    .text
    .balign 16
    .globl gira_ring3_ctx_save
gira_ring3_ctx_save:
    endbr64
    movq %rbx, 0(%rdi)
    movq %rbp, 8(%rdi)
    movq %r12, 16(%rdi)
    movq %r13, 24(%rdi)
    movq %r14, 32(%rdi)
    movq %r15, 40(%rdi)
    leaq 8(%rsp), %rax
    movq %rax, 48(%rdi)
    movq (%rsp), %rax
    movq %rax, 56(%rdi)
    movq %cr3, %rax
    movq %rax, 64(%rdi)
    pushfq
    popq %rax
    movq %rax, 72(%rdi)
    xorl %eax, %eax
    ret

    .balign 16
    .globl gira_ring3_ctx_restore
gira_ring3_ctx_restore:
    endbr64
    cli
    movq 64(%rdi), %rax
    movq %rax, %cr3
    movq 0(%rdi), %rbx
    movq 8(%rdi), %rbp
    movq 16(%rdi), %r12
    movq 24(%rdi), %r13
    movq 32(%rdi), %r14
    movq 40(%rdi), %r15
    movq 48(%rdi), %rsp
    movq 56(%rdi), %r11
    pushq 72(%rdi)
    popfq
    movl $1, %eax
    jmp *%r11
)");
#endif // defined(GIRAOS_BARE_METAL)

// v2.6: RDMSR/WRMSR "seguros". Se o MSR nao existir neste modelo a CPU gera #GP; o tratador
// (on_exception) reconhece o endereco da instrucao e retoma no rotulo *_fault, que devolve 0.
// ABI x64 da Microsoft (alvo PE/UEFI): ecx = MSR, rdx = ponteiro (leitura) ou valor (escrita).
asm(R"(
    .text
    .globl gira_msr_read
    .globl gira_msr_rd_insn
    .globl gira_msr_rd_fault
gira_msr_read:
    movq %rdx, %r8
gira_msr_rd_insn:
    rdmsr
    shlq $32, %rdx
    orq %rdx, %rax
    movq %rax, (%r8)
    movl $1, %eax
    ret
gira_msr_rd_fault:
    xorl %eax, %eax
    ret
    .globl gira_msr_write
    .globl gira_msr_wr_insn
    .globl gira_msr_wr_fault
gira_msr_write:
    movl %edx, %eax
    shrq $32, %rdx
gira_msr_wr_insn:
    wrmsr
    movl $1, %eax
    ret
gira_msr_wr_fault:
    xorl %eax, %eax
    ret
)");
extern "C" int gira_msr_read(uint32_t msr, uint64_t* out);
extern "C" int gira_msr_write(uint32_t msr, uint64_t v);
extern "C" char gira_msr_rd_insn[], gira_msr_rd_fault[], gira_msr_wr_insn[], gira_msr_wr_fault[];

// Trampolim dos outros nucleos. E copiado para uma pagina abaixo de 1 MiB (o
// SIPI so aponta para la) e corrigido na copia: base da GDT, destino do salto,
// CR0/CR3/CR4/EFER do BSP, pilha, entrada e indice da CPU. Vai direto do modo
// real para o modo longo (PAE + LME + PG|PE de uma vez + salto longo).
asm(R"(
    .text
    .balign 16
    .globl gira_ap_tramp
gira_ap_tramp:
    .code16
    cli
    cld
    movw %cs, %ax
    movw %ax, %ds
    lgdtl (gira_ap_gdtr - gira_ap_tramp)
    movl (gira_ap_cr4 - gira_ap_tramp), %eax
    movl %eax, %cr4
    movl (gira_ap_cr3 - gira_ap_tramp), %eax
    movl %eax, %cr3
    movl $0xC0000080, %ecx
    movl (gira_ap_efer - gira_ap_tramp), %eax
    xorl %edx, %edx
    wrmsr
    movl (gira_ap_cr0 - gira_ap_tramp), %eax
    movl %eax, %cr0
    ljmpl *(gira_ap_far - gira_ap_tramp)
    .code64
    .globl gira_ap_long
gira_ap_long:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorl %eax, %eax
    movw %ax, %fs
    movw %ax, %gs
    movq gira_ap_stack(%rip), %rsp
    movq gira_ap_arg(%rip), %rcx
    movq gira_ap_entry(%rip), %rax
    subq $32, %rsp
    callq *%rax
6:  hlt
    jmp 6b
    .balign 8
    .globl gira_ap_gdt
gira_ap_gdt:
    .quad 0
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
    .globl gira_ap_gdtr
gira_ap_gdtr:
    .word 23
    .long 0
    .balign 4
    .globl gira_ap_far
gira_ap_far:
    .long 0
    .word 0x08
    .balign 4
    .globl gira_ap_cr0
gira_ap_cr0: .long 0
    .globl gira_ap_cr3
gira_ap_cr3: .long 0
    .globl gira_ap_cr4
gira_ap_cr4: .long 0
    .globl gira_ap_efer
gira_ap_efer: .long 0
    .balign 8
    .globl gira_ap_stack
gira_ap_stack: .quad 0
    .globl gira_ap_entry
gira_ap_entry: .quad 0
    .globl gira_ap_arg
gira_ap_arg: .quad 0
    .globl gira_ap_tramp_end
gira_ap_tramp_end:
)");

namespace {
using namespace x86k;

constexpr uint16_t SEL_TSS      = ring3_x86::SEL_TSS;
constexpr uint32_t VEC_TIMER    = 0x20;
constexpr uint32_t VEC_YIELD    = 0x22;
constexpr uint32_t VEC_STOP     = 0xF2;
constexpr uint32_t VEC_SPURIOUS = 0xFF;
constexpr uint32_t TIMER_HZ     = 1000;
constexpr uint64_t PAGE         = 4096;
constexpr uint64_t STACK_BYTES  = 64 * 1024;
constexpr uint64_t SLOT_BYTES   = STACK_BYTES + PAGE;      // pagina de guarda + pilha
constexpr int      NUM_SLOTS    = kt::MAX_THREADS;
constexpr uint64_t IST_BYTES    = 16 * 1024;

// bits das entradas de pagina
constexpr uint64_t PT_P = 1, PT_RW = 2, PT_US = 4, PT_PWT = 8, PT_PCD = 0x10, PT_PS = 0x80, PT_NX = 1ULL << 63;
constexpr uint64_t ADDR_MASK = 0x000FFFFFFFFFF000ULL;

// ------------------------------------------------------------------ baixo nivel
inline uint64_t rdmsr(uint32_t m) { uint32_t lo, hi; asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return (static_cast<uint64_t>(hi) << 32) | lo; }
inline void wrmsr(uint32_t m, uint64_t v) { asm volatile("wrmsr" :: "c"(m), "a"(static_cast<uint32_t>(v)), "d"(static_cast<uint32_t>(v >> 32)) : "memory"); }
inline uint64_t rd_cr0() { uint64_t v; asm volatile("mov %%cr0, %0" : "=r"(v)); return v; }
inline uint64_t rd_cr2() { uint64_t v; asm volatile("mov %%cr2, %0" : "=r"(v)); return v; }
inline uint64_t rd_cr3() { uint64_t v; asm volatile("mov %%cr3, %0" : "=r"(v)); return v; }
inline uint64_t rd_cr4() { uint64_t v; asm volatile("mov %%cr4, %0" : "=r"(v)); return v; }
inline void wr_cr0(uint64_t v) { asm volatile("mov %0, %%cr0" :: "r"(v) : "memory"); }
inline void wr_cr3(uint64_t v) { asm volatile("mov %0, %%cr3" :: "r"(v) : "memory"); }
inline void wr_cr4(uint64_t v) { asm volatile("mov %0, %%cr4" :: "r"(v) : "memory"); }
inline void outb(uint16_t port, uint8_t val) { asm volatile("outb %0, %1" : : "a"(val), "Nd"(port)); }
inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub));
}
inline uint64_t xgetbv0() { uint32_t lo, hi; asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0)); return (static_cast<uint64_t>(hi) << 32) | lo; }
inline void xsetbv0(uint64_t v) { asm volatile("xsetbv" :: "a"(static_cast<uint32_t>(v)), "d"(static_cast<uint32_t>(v >> 32)), "c"(0) : "memory"); }

void udelay(uint64_t us) {
    uint64_t f = hal::ticks_per_second();
    uint64_t end = hal::read_ticks() + f / 1000000 * us + (f % 1000000) * us / 1000000;
    while (hal::read_ticks() < end) asm volatile("pause");
}

// ------------------------------------------------------------------ estado
constinit PerCpu   g_pc[kt::MAX_CPUS]{};
alignas(16) constinit IdtEntry g_idt[256]{};
constinit bool     g_x2apic = false;
constinit volatile uint32_t* g_lapic = nullptr;
constinit uint32_t g_timer_count = 0;     // contagem do LAPIC por tick (divisor 16)
constinit uint32_t g_fpu_size = 512;
constinit uint64_t g_pml4 = 0;            // nossas tabelas (0 = ficou com as do firmware)
constinit bool     g_nx = false, g_gb = false;
constinit uint32_t g_phys_bits = 0;
constinit uint64_t g_map_top = 0;
constinit uint64_t g_tramp = 0;           // pagina do trampolim (< 1 MiB); +4 KiB = copia da PML4
constinit uint8_t* g_slots = nullptr;
constinit gira::SlotPool<NUM_SLOTS> g_slot_pool{};       // bitmap (so a thread 0 mexe)
constinit uint64_t g_bsp_cr0 = 0, g_bsp_cr4 = 0, g_bsp_xcr0 = 0, g_bsp_pat = 0;
constinit bool     g_pat_wc_ok = false;  // [cache-l1l2l3] PAT proprio (PA7=WC) programado e conferido
constinit bool     g_pat_ucm_ok = false; // [S-01] PA2 do PAT em vigor e UC-: condicao do MMIO em UC-
constinit bool     g_pat_restore_failed = false;  // [S-02] restauracao do PAT do firmware nao conferiu
constinit bool     g_fb_wc_ok = false;   // [cache-l1l2l3] framebuffer GOP remapeado em WC
constinit bool     g_cr0_cache_ok = false;  // [cache-l1l2l3] CR0 do BSP conferido com CD/NW=0
constinit uint32_t g_ap_cr0_failed = 0;  // [S-07] APs cujo CR0 nao limpou CD/NW (cache divergente)
constinit uint32_t g_ap_pat_failed = 0;  // [S-02] APs cujo PAT lido de volta divergiu de g_bsp_pat
// [S-06] MTRR lidos no boot (so quando a CPU tem MTRR): tipo padrao e
// variaveis, para conferir a cobertura UC dos ranges de MMIO/FB.
constinit bool     g_mtrr_checked = false;  // MTRRs lidos (false = CPU sem MTRR ou sem leitura)
constinit uint8_t  g_mtrr_def_type = 0xFF;  // tipo padrao (0xFF = desconhecido)
constinit x86_cache::MtrrVar g_mtrr_vars[x86_cache::kMtrrVarMax]{};
constinit int      g_mtrr_n = 0;
// [S-06] Ranges de MMIO que ficaram em WB (efetivo) em vez de UC-: cada
// entrada registra base, tamanho e motivo (1 = BAR pulada na coleta,
// 2 = set_pages falhou no remapeamento, 3 = sem cobertura UC no MTRR).
struct MmioWb { uint64_t base, size; uint8_t why; };
constinit MmioWb   g_mmio_wb[16]{};
constinit int      g_mmio_wb_n = 0;
constinit uint64_t g_img_base = 0, g_img_size = 0;
constinit volatile uint32_t g_panicking = 0;
constinit volatile uint32_t g_msr_faults = 0;   // #GP recuperados em RDMSR/WRMSR seguros
constinit uint32_t g_ap_failed = 0;       // nucleos que nao responderam ao SIPI
constinit uint32_t g_guards = 0;          // paginas de guarda ativas
constinit char     g_status[256] = "multitarefa cooperativa (preempcao nao iniciada)";
constinit const char* g_paging_note = "";

static_assert(NUM_SLOTS <= 64, "bitmap de 64 bits");

PerCpu& this_pc() {
    PerCpu* p;
    asm volatile("movq %%gs:16, %0" : "=r"(p));
    return *p;
}

// ------------------------------------------------------------------ LAPIC
uint32_t lapic_read(uint32_t reg) {
    if (g_x2apic) return static_cast<uint32_t>(rdmsr(0x800 + (reg >> 4)));
    return g_lapic[reg / 4];
}
void lapic_write(uint32_t reg, uint32_t v) {
    if (g_x2apic) wrmsr(0x800 + (reg >> 4), v);
    else g_lapic[reg / 4] = v;
}
inline void lapic_eoi() { lapic_write(0x0B0, 0); }
uint32_t lapic_id() {
    if (g_x2apic) return static_cast<uint32_t>(rdmsr(0x802));
    return lapic_read(0x020) >> 24;
}
// ICR: low = vetor | modo | nivel | atalho de destino.
void send_ipi(uint32_t dest, uint32_t low) {
    if (g_x2apic) { wrmsr(0x830, (static_cast<uint64_t>(dest) << 32) | low); return; }
    lapic_write(0x310, dest << 24);
    lapic_write(0x300, low);
    for (int i = 0; i < 1000000 && (lapic_read(0x300) & (1u << 12)); ++i) asm volatile("pause");
}
void lapic_enable() {
    lapic_write(0x0F0, 0x100 | VEC_SPURIOUS);  // SVR: liga o APIC, vetor espurio
    lapic_write(0x080, 0);                     // TPR: aceita todas as prioridades
    lapic_write(0x370, 1u << 16);              // LVT de erro mascarada
}
void timer_start() {
    lapic_write(0x3E0, 0x3);                       // divisor 16
    lapic_write(0x320, VEC_TIMER | (1u << 17));    // periodico
    lapic_write(0x380, g_timer_count);
}
uint32_t timer_calibrate() {
    lapic_write(0x3E0, 0x3);
    lapic_write(0x320, 1u << 16);                  // mascarado, uma vez
    lapic_write(0x380, 0xFFFFFFFFu);
    udelay(10000);
    uint32_t cur = lapic_read(0x390);
    lapic_write(0x380, 0);
    uint64_t per10ms = 0xFFFFFFFFull - cur;
    return static_cast<uint32_t>(per10ms * 100 / TIMER_HZ);
}

void mask_legacy_pics(const BootInfo& bi) {
    outb(0x21, 0xFF);                              // 8259 mestre
    outb(0xA1, 0xFF);                              // 8259 escravo
    uint64_t io[8];
    uint32_t n = acpi::madt_ioapics(bi.acpi_rsdp, io, 8);
    for (uint32_t i = 0; i < n; ++i) {
        volatile uint32_t* r = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(io[i]));
        r[0] = 1;
        uint32_t max = (r[4] >> 16) & 0xFF;
        for (uint32_t e = 0; e <= max; ++e) {
            r[0] = 0x10 + 2 * e;
            uint32_t lo = r[4];
            r[0] = 0x10 + 2 * e;
            r[4] = lo | 0x10000;                   // mascara a entrada
        }
    }
}

// ------------------------------------------------------------------ GDT/TSS/IDT
void build_idt() {
    for (uint32_t v = 0; v < 256; ++v) {
        uint64_t a = reinterpret_cast<uint64_t>(gira_isr_stubs) + 16 * v;
        IdtEntry& e = g_idt[v];
        e.off0 = static_cast<uint16_t>(a);
        e.sel = 0x08;
        e.ist = (v == 8 || v == 18) ? 1 : 0;      // #DF e #MC numa pilha propria
        e.attr = 0x8E;                             // porta de interrupcao, presente, DPL 0
        e.off1 = static_cast<uint16_t>(a >> 16);
        e.off2 = static_cast<uint32_t>(a >> 32);
        e.zero = 0;
    }
}

void load_cpu_tables(PerCpu& pc) {
    pc.self = &pc;
    pc.gdt[0] = 0;
    pc.gdt[1] = 0x00AF9A000000FFFFULL;             // Kernel CS (0x08, DPL=0)
    pc.gdt[2] = 0x00CF92000000FFFFULL;             // Kernel DS (0x10, DPL=0)
    pc.gdt[3] = ring3_x86::make_user_data_desc();  // User DS   (0x1B, DPL=3)
    pc.gdt[4] = ring3_x86::make_user_code_desc();  // User CS   (0x23, DPL=3)
    uint64_t base = reinterpret_cast<uint64_t>(&pc.tss);
    uint64_t lim = sizeof(Tss) - 1;
    pc.gdt[5] = (lim & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) | (((lim >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    pc.gdt[6] = base >> 32;
    memset(&pc.tss, 0, sizeof(pc.tss));
    pc.tss.iomap = sizeof(Tss);
    // ARCH-01: fallback pre-thread apenas. rsp[0] e a pilha que a CPU usa na
    // transicao Ring 3 -> Ring 0; apontar para o topo da IST1 aqui so vale
    // enquanto nenhuma thread existe. Assim que uma thread passa a ser a
    // atual, set_kernel_stack() aponta rsp[0] para a pilha kernel dela
    // (stack_hi) — nunca mais para a IST1. ist[0] fica com a IST1.
    pc.tss.rsp[0] = reinterpret_cast<uint64_t>(pc.ist_top);
    pc.tss.ist[0] = reinterpret_cast<uint64_t>(pc.ist_top);
    struct [[gnu::packed]] { uint16_t lim; uint64_t base; } gdtr{sizeof(pc.gdt) - 1, reinterpret_cast<uint64_t>(pc.gdt)};
    asm volatile("lgdt %0" :: "m"(gdtr) : "memory");
    asm volatile(
        "pushq $0x08\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%ss\n\t"
        "xorl %%eax, %%eax\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        ::: "rax", "memory");
    asm volatile("ltr %w0" :: "r"(SEL_TSS));
    wrmsr(0xC0000101, reinterpret_cast<uint64_t>(&pc));   // GS base (depois de carregar o seletor GS)
    wrmsr(0xC0000102, 0);
    struct [[gnu::packed]] { uint16_t lim; uint64_t base; } idtr{sizeof(g_idt) - 1, reinterpret_cast<uint64_t>(g_idt)};
    asm volatile("lidt %0" :: "m"(idtr) : "memory");
}

// ------------------------------------------------------------------ paginacao propria
constinit uint8_t* g_pool = nullptr;
constinit uint32_t g_pool_pages = 0, g_pool_used = 0;

uint64_t* pool_page() {
    if (g_pool_used >= g_pool_pages) return nullptr;
    uint64_t* p = reinterpret_cast<uint64_t*>(g_pool + static_cast<uint64_t>(g_pool_used++) * PAGE);
    memset(p, 0, PAGE);
    return p;
}

// Entrada de 4 KiB para va, quebrando paginas de 1 GiB/2 MiB no caminho.
uint64_t* leaf_4k(uint64_t va) {
    uint64_t* pml4 = reinterpret_cast<uint64_t*>(g_pml4);
    uint64_t e4 = pml4[(va >> 39) & 511];
    if (!(e4 & PT_P)) return nullptr;
    uint64_t* pdpt = reinterpret_cast<uint64_t*>(e4 & ADDR_MASK);
    uint64_t& e3 = pdpt[(va >> 30) & 511];
    if (!(e3 & PT_P)) return nullptr;
    if (e3 & PT_PS) {
        uint64_t* pd = pool_page();
        if (!pd) return nullptr;
        uint64_t base = e3 & 0x000FFFFFC0000000ULL, fl = e3 & (PT_P | PT_RW | PT_PWT | PT_PCD | PT_NX);
        for (uint64_t j = 0; j < 512; ++j) pd[j] = (base + (j << 21)) | fl | PT_PS;
        e3 = reinterpret_cast<uint64_t>(pd) | PT_P | PT_RW;
    }
    uint64_t* pd = reinterpret_cast<uint64_t*>(e3 & ADDR_MASK);
    uint64_t& e2 = pd[(va >> 21) & 511];
    if (!(e2 & PT_P)) return nullptr;
    if (e2 & PT_PS) {
        uint64_t* pt = pool_page();
        if (!pt) return nullptr;
        uint64_t base = e2 & 0x000FFFFFFFE00000ULL, fl = e2 & (PT_P | PT_RW | PT_PWT | PT_PCD | PT_NX);
        for (uint64_t j = 0; j < 512; ++j) pt[j] = (base + (j << 12)) | fl;
        e2 = reinterpret_cast<uint64_t>(pt) | PT_P | PT_RW;
    }
    uint64_t* pt = reinterpret_cast<uint64_t*>(e2 & ADDR_MASK);
    return &pt[(va >> 12) & 511];
}

bool set_pages(uint64_t lo, uint64_t hi, uint64_t set, uint64_t clear) {
    lo &= ~(PAGE - 1);
    for (uint64_t va = lo; va < hi; va += PAGE) {
        uint64_t* e = leaf_4k(va);
        if (!e) return false;
        *e = (*e | set) & ~clear;
    }
    return true;
}

// O endereco esta mapeado (presente) nas tabelas em uso? Sem quebrar nada.
bool mapped(uint64_t va) {
    if (!g_pml4) return true;                       // tabelas do firmware: identidade completa
    if ((va >> 47) != 0) return false;
    const uint64_t* t = reinterpret_cast<const uint64_t*>(g_pml4);
    uint64_t e = t[(va >> 39) & 511];
    if (!(e & PT_P)) return false;
    e = reinterpret_cast<const uint64_t*>(e & ADDR_MASK)[(va >> 30) & 511];
    if (!(e & PT_P)) return false;
    if (e & PT_PS) return true;
    e = reinterpret_cast<const uint64_t*>(e & ADDR_MASK)[(va >> 21) & 511];
    if (!(e & PT_P)) return false;
    if (e & PT_PS) return true;
    e = reinterpret_cast<const uint64_t*>(e & ADDR_MASK)[(va >> 12) & 511];
    return e & PT_P;
}

#if defined(GIRAOS_BARE_METAL)
// ------------------------------------------------------------------ espelho Ring 3 (P-RING3-1, correcao P0-1)
// Desenho B' (raiz unica): o primeiro processo entra em Ring 3 com o CR3
// DO KERNEL (g_pml4, mapa identidade) e suas paginas espelhadas nele com
// U/S=1. Sem espelho, o enter/syscall/IRQ triple-faulta (o CR3 do usuario
// nao tinha nenhum mapeamento do kernel — CRITICA-SEGURANCA.md P0-1).
// Por que nao copiar a metade do kernel para a raiz do usuario (a
// alternativa (b) literal)? O mapa identidade cobre ate 2^46 de VA e a
// PML4[0] e compartilhada entre a imagem do kernel e as VAs de usuario:
// copiar pagina a pagina seriam milhoes de entradas e o merge na PML4[0]
// disputaria as mesmas tabelas que o VmmSpace do processo. Espelhar as
// 6 paginas do processo (2 ELF + 4 pilha) na raiz do kernel da a MESMA
// garantia — todo VA que a CPU toca no enter/syscall/IRQ existe no CR3
// carregado — com o caminho de interrupcao/excecao byte-identico ao de
// antes (nenhuma mudanca no ISR), e o Ring 3 continua sem acesso a
// nenhuma pagina de supervisor (U/S=0 nas demais entradas).
inline void invlpg(uint64_t va) { asm volatile("invlpg (%0)" :: "r"(va) : "memory"); }

// Guardas do espelho (fail-closed: qualquer uma delas barra o espelho e
// o lancador falha visivelmente, boot segue):
//   - sem paginacao propria (g_pml4 == 0): as tabelas sao do firmware,
//     nao sao nossas para escrever;
//   - VA dentro da imagem do kernel: espelhar ali destruiria o proprio
//     kernel (o VA 0x400000 do ELF poderia colidir com uma pagina da
//     imagem se o UEFI a tivesse carregado ali);
//   - VA ja mapeada para um fisico diferente de VA (nao-identidade):
//     alguem ja escreveu ali — nao sobrescrever.
// Limite conhecido (documentado no RELATORIO-CORRECAO.md): a colisao com
// uma estrutura do kernel fora da imagem (heap, arena do PMM) nao e
// detectavel por estes guardas; as 6 VAs do processo minimo sao fixas e
// baixas (0x400000/0x401000/0x7FFEC000+) e o CI/QEMU e a prova real.
// Liga U/S (e desliga NX) nas entradas de tabela do caminho ate a folha
// 4 KiB de `va` (leaf_4k ja quebrou as paginas grandes). Nao toca folhas.
bool ring3_path_user(uint64_t va) {
    uint64_t* pml4 = reinterpret_cast<uint64_t*>(g_pml4);
    uint64_t& e4 = pml4[(va >> 39) & 511];
    if (!(e4 & PT_P) || (e4 & PT_PS)) return false;
    e4 = (e4 | PT_US) & ~PT_NX;
    uint64_t& e3 = reinterpret_cast<uint64_t*>(e4 & ADDR_MASK)[(va >> 30) & 511];
    if (!(e3 & PT_P) || (e3 & PT_PS)) return false;
    e3 = (e3 | PT_US) & ~PT_NX;
    uint64_t& e2 = reinterpret_cast<uint64_t*>(e3 & ADDR_MASK)[(va >> 21) & 511];
    if (!(e2 & PT_P) || (e2 & PT_PS)) return false;
    e2 = (e2 | PT_US) & ~PT_NX;
    return true;
}

extern "C" bool gira_ring3_kernel_root_ready() { return g_pml4 != 0; }
extern "C" uint64_t gira_ring3_kernel_cr3() { return g_pml4 ? g_pml4 : rd_cr3(); }

// PTEs anteriores as paginas espelhadas (P1-1 seg): o desespelho restaura
// o mapeamento identidade original em vez de zera-lo. Ver Ring3MirrorSlots
// (arch/x86_64/ring3_x86.hpp). So a thread lancadora toca aqui (espelho no
// launch, desespelho na volta/MIRROR_FAILED): sem lock.
ring3_x86::Ring3MirrorSlots g_ring3_mirror_slots{};

extern "C" bool gira_ring3_mirror_page(uint64_t va, uint64_t paddr, uint32_t perms) {
    if (!g_pml4) return false;
    if ((va & (PAGE - 1)) != 0ULL || (paddr & (PAGE - 1)) != 0ULL) return false;
    if (g_img_base != 0ULL && va >= g_img_base && va < g_img_base + g_img_size) return false;
    uint64_t* leaf = leaf_4k(va);
    if (leaf == nullptr) return false;
    const uint64_t cur = *leaf;
    if ((cur & PT_P) != 0ULL && (cur & ADDR_MASK) != va) return false;  // nao-identidade: nao tocar
    // [P1-1 seg] Guarda a PTE anterior ANTES de sobrescrever: numa VA
    // identidade, `cur` e o mapeamento identidade original (leaf_4k ja
    // quebrou a pagina grande de 1 GiB/2 MiB no caminho, entao `cur` e a
    // folha 4 KiB identidade). Sem slot livre, falha fechada — o leaf
    // nao e tocado e o lancador falha visivelmente, boot segue.
    if (!g_ring3_mirror_slots.save(va, cur)) return false;
    // [N2-US] A CPU so permite acesso de Ring 3 se U/S=1 em TODOS os niveis
    // (PML4E, PDPTE, PDE e PTE) e so executa se nenhum nivel tiver NX. O
    // espelho antigo ligava U/S so na folha: no QEMU o primeiro fetch em
    // 0x400000 dava #PF erro 0x15 (P|U|I). Ligar U/S nas entradas de
    // tabela e seguro: o acesso efetivo e o AND dos niveis, e todas as
    // outras folhas do mapa identidade continuam com U/S=0.
    if (!ring3_path_user(va)) { uint64_t dummy = 0; static_cast<void>(g_ring3_mirror_slots.restore(va, &dummy)); return false; }
    uint64_t e = (paddr & ADDR_MASK) | PT_P | PT_US;
    if ((perms & vmm::PERM_WRITE) != 0u) e |= PT_RW;
    if ((perms & vmm::PERM_EXEC) == 0u) e |= PT_NX;
    *leaf = e;
    invlpg(va);
    return true;
}

extern "C" bool gira_ring3_unmirror_page(uint64_t va) {
    if (!g_pml4) return false;
    if ((va & (PAGE - 1)) != 0ULL) return false;
    uint64_t* leaf = leaf_4k(va);
    if (leaf == nullptr) return false;
    // [P1-1 seg] Restaura a PTE guardada no espelho em vez de zerar o
    // leaf: zera-lo destruiria o mapeamento identidade original. Sem
    // slot (a VA nunca foi espelhada por nos — ex.: pagina alem do ponto
    // de falha no caminho MIRROR_FAILED), NAO toca no leaf e falha: o
    // desespelho e melhor esforco e tolera a falha em silencio.
    uint64_t saved = 0;
    if (!g_ring3_mirror_slots.restore(va, &saved)) return false;
    *leaf = saved;
    invlpg(va);
    return true;
}
#endif // defined(GIRAOS_BARE_METAL)

// Secoes da imagem PE do kernel: executavel -> RX; so leitura -> R (NX); resto RW (NX).
bool protect_image() {
    const uint8_t* img = reinterpret_cast<const uint8_t*>(g_img_base);
    if (!g_img_base || img[0] != 'M' || img[1] != 'Z') return false;
    uint32_t pe = 0;
    memcpy(&pe, img + 0x3C, 4);
    if (pe > 4096 || img[pe] != 'P' || img[pe + 1] != 'E') return false;
    uint16_t nsec = 0, opt = 0;
    memcpy(&nsec, img + pe + 6, 2);
    memcpy(&opt, img + pe + 20, 2);
    const uint8_t* sec = img + pe + 24 + opt;
    // cabecalhos: so leitura
    if (!set_pages(g_img_base, g_img_base + PAGE, 0, PT_RW)) return false;
    for (uint16_t i = 0; i < nsec && i < 32; ++i, sec += 40) {
        uint32_t vsize = 0, va = 0, ch = 0;
        memcpy(&vsize, sec + 8, 4);
        memcpy(&va, sec + 12, 4);
        memcpy(&ch, sec + 36, 4);
        if (!vsize || (va & (PAGE - 1))) continue;  // secoes sem alinhamento de pagina ficam RW+NX
        uint64_t lo = g_img_base + va, hi = (lo + vsize + PAGE - 1) & ~(PAGE - 1);
        bool x = ch & 0x20000000u, w = ch & 0x80000000u;
        if (x && !w) { if (!set_pages(lo, hi, 0, PT_RW | PT_NX)) return false; }
        else if (!w) { if (!set_pages(lo, hi, 0, PT_RW)) return false; }
    }
    return true;
}

// BARs PCI de memoria acima da faixa principal do mapa de identidade. Caso real (matriz de
// emuladores da v1.3): i440FX + CPU qemu64, sem paginas de 1 GiB, faixa principal ate 512 GiB,
// e o OVMF pos o BAR de 64 bits do xHCI em 768 GiB; a thread de entrada caia em #PF no primeiro
// acesso ao controlador. Uma BAR e alinhada ao proprio tamanho, entao ocupa GiBs inteiros a
// partir do GiB em que comeca (ou parte de um so, se tem ate 1 GiB).
struct GibRange { uint64_t first, count; };
constexpr int      MAX_EXTRA = 32;
constexpr uint64_t MAX_EXTRA_GIB_PER_BAR = 64;
constinit GibRange g_extra[MAX_EXTRA]{};
constinit int      g_extra_n = 0;
constinit uint32_t g_extra_skipped = 0;    // BARs que nao couberam na lista (diagnostico)
constinit uint64_t g_extra_gib = 0;        // GiBs mapeados alem da faixa principal

// [cache-l1l2l3, Passo 5] BARs PCI de memoria DENTRO da faixa principal
// (MMIO baixo, hoje WB por omissao). Coletadas na mesma varredura que
// as altas, para o remapeamento em UC- em build_page_tables(). Limites:
// so BARs comecando em >= 1 MiB (fora da memoria baixa legada), fora do
// range do framebuffer GOP (o FB vai para WC, nao UC-) e com ate 512 MiB
// [S-06] (antes: 16 MiB — a abertura da GPU HD 5500 tem centenas de MB e
// caia no caso "maior que 16 MiB", ficando em WB em silencio). Cada
// pedaco de 2 MiB do range precisa de 1 pagina de tabela no pool, e a
// reserva em build_page_tables() ja escala por range, entao 512 MiB
// custam ~256 paginas de tabela. Acima de 512 MiB, ou com a lista cheia,
// o BAR fica em WB e e REGISTRADO em g_mmio_wb (why=1) — nunca em
// silencio — e aparece no status e na serial (ver threads_start).
// Um BAR que sobrepoe o FB tambem vai para g_mmio_wb: parte dele e o FB
// (WC) e o resto fica em WB.
struct MmioRange { uint64_t base, size; };
constexpr int      MAX_MMIO_LOW = 32;
constexpr uint64_t MAX_MMIO_LOW_SIZE = 512ULL << 20;
constinit MmioRange g_mmio_low[MAX_MMIO_LOW]{};
constinit int       g_mmio_low_n = 0;
constinit uint32_t  g_mmio_low_skipped = 0;
constinit uint64_t  g_fb_lo = 0, g_fb_hi = 0;  // range do framebuffer GOP (para excluir do UC-)

void collect_high_bars(uint64_t top) {
    g_extra_n = 0;
    g_extra_skipped = 0;
    g_mmio_low_n = 0;
    g_mmio_low_skipped = 0;
    g_mmio_wb_n = 0;
    auto record_wb = [&](uint64_t base, uint64_t size, uint8_t why) {
        if (g_mmio_wb_n < 16) g_mmio_wb[g_mmio_wb_n++] = {base, size, why};
    };
    pci::PortAccess pa;
    pci::for_each(pa, [&](const pci::Device& d) {
        uint32_t hdr = (pa.read32(d.bus, d.dev, d.fn, 0x0C) >> 16) & 0x7F;
        int nbars = hdr == 0 ? 6 : hdr == 1 ? 2 : 0;       // ponte PCI-PCI: so BAR0 e BAR1
        for (int i = 0; i < nbars; ++i) {
            if (d.bar_io[i]) continue;
            if (d.bar[i] >= top) {
                uint64_t size = pci::mem_bar_size(pa, d, i);
                if (!size) continue;
                uint64_t first = d.bar[i] >> 30, count = ((d.bar[i] + size - 1) >> 30) - first + 1;
                if (count > MAX_EXTRA_GIB_PER_BAR) count = MAX_EXTRA_GIB_PER_BAR;
                if (g_extra_n < MAX_EXTRA) g_extra[g_extra_n++] = {first, count};
                else ++g_extra_skipped;
                continue;
            }
            // BAR baixa: candidata a UC-, salvo os limites acima.
            if (d.bar[i] < (1ULL << 20)) continue;         // memoria baixa legada: nao tocar
            uint64_t size = pci::mem_bar_size(pa, d, i);
            if (!size || size > MAX_MMIO_LOW_SIZE) {
                if (size) { ++g_mmio_low_skipped; record_wb(d.bar[i], size, 1); }
                continue;
            }
            if (g_fb_hi > g_fb_lo && d.bar[i] < g_fb_hi && d.bar[i] + size > g_fb_lo) {
                ++g_mmio_low_skipped;  // [S-06] sobrepoe o FB: o resto do BAR fica em WB
                record_wb(d.bar[i], size, 1);
                continue;
            }
            if (g_mmio_low_n < MAX_MMIO_LOW) g_mmio_low[g_mmio_low_n++] = {d.bar[i], size};
            else { ++g_mmio_low_skipped; record_wb(d.bar[i], size, 1); }
        }
    });
}

// Mapeia (identidade) o GiB 'gib' fora da faixa principal. So ha MMIO ali, entao vai com PCD
// (UC-: sem cache, mas um MTRR de write-combining do firmware ainda vale para framebuffers).
bool map_extra_gib(uint64_t* pml4, uint64_t gib, uint64_t nx) {
    uint64_t i4 = gib >> 9, i3 = gib & 511;
    if (i4 >= 256) return false;                         // fora da metade baixa (48 bits)
    uint64_t* pdpt;
    if (pml4[i4] & PT_P) pdpt = reinterpret_cast<uint64_t*>(pml4[i4] & ADDR_MASK);
    else {
        pdpt = pool_page();
        if (!pdpt) return false;
        pml4[i4] = reinterpret_cast<uint64_t>(pdpt) | PT_P | PT_RW;
    }
    if (pdpt[i3] & PT_P) return true;                    // ja mapeado
    if (g_gb) {
        pdpt[i3] = (gib << 30) | PT_P | PT_RW | PT_PS | PT_PCD | nx;
    } else {
        uint64_t* pd = pool_page();
        if (!pd) return false;
        for (uint64_t j = 0; j < 512; ++j) pd[j] = ((gib << 30) + (j << 21)) | PT_P | PT_RW | PT_PS | PT_PCD | nx;
        pdpt[i3] = reinterpret_cast<uint64_t>(pd) | PT_P | PT_RW;
    }
    ++g_extra_gib;
    return true;
}

bool build_page_tables(const BootInfo& bi, uint64_t& note_flags) {
    uint32_t a, b, c, d, maxext;
    cpuid(0x80000000, 0, maxext, b, c, d);
    g_phys_bits = 36;
    if (maxext >= 0x80000008) { cpuid(0x80000008, 0, a, b, c, d); g_phys_bits = a & 0xFF; }
    if (maxext >= 0x80000001) {
        cpuid(0x80000001, 0, a, b, c, d);
        g_nx = d & (1u << 20);
        g_gb = d & (1u << 26);
    }
    if (rd_cr4() & (1ULL << 12)) { g_paging_note = "paginacao de 5 niveis do firmware mantida"; return false; }
    uint32_t bits = g_phys_bits;
    if (bits < 32) bits = 32;
    if (g_gb && bits > 46) bits = 46;           // ate 64 TiB com paginas de 1 GiB
    if (!g_gb && bits > 39) bits = 39;          // ate 512 GiB com paginas de 2 MiB
    g_map_top = 1ULL << bits;
    uint64_t n_gib = g_map_top >> 30;
    uint64_t n_pml4e = (g_map_top + (1ULL << 39) - 1) >> 39;
    uint64_t pages = 1 + n_pml4e + (g_gb ? 0 : n_gib) + 160;   // +160 para as quebras em 4 KiB
    // [cache-l1l2l3] Range do framebuffer, para a coleta de BARs excluir o
    // FB do UC- (o FB vai para WC) e para reservar paginas de tabela.
    g_fb_lo = bi.fb.base_addr & ~(PAGE - 1);
    g_fb_hi = bi.fb.base_addr && bi.fb.size_bytes
        ? (bi.fb.base_addr + bi.fb.size_bytes + PAGE - 1) & ~(PAGE - 1) : 0;
    collect_high_bars(g_map_top);
    for (int i = 0; i < g_extra_n; ++i)                         // PDs (2 MiB) e PDPTs novas
        pages += (g_gb ? 0 : g_extra[i].count) + g_extra[i].count / 512 + 2;
    // [cache-l1l2l3] Reserva para as quebras em 4 KiB do FB (WC) e do MMIO
    // baixo (UC-): uma pagina de tabela por pedaco de 2 MiB, +1 por range.
    // O MMIO so reserva quando a PA2 efetiva e UC- (g_pat_ucm_ok, S-01),
    // nao quando o WC do FB deu certo: os dois nao tem nada a ver.
    if (g_pat_wc_ok && g_fb_hi > g_fb_lo) pages += ((g_fb_hi - g_fb_lo) >> 21) + 3;
    if (g_pat_ucm_ok) for (int i = 0; i < g_mmio_low_n; ++i) pages += (g_mmio_low[i].size >> 21) + 1;
    void* raw = kheap().alloc(pages * PAGE + PAGE, false);
    if (!raw) { g_paging_note = "sem memoria para as tabelas"; return false; }
    g_pool = reinterpret_cast<uint8_t*>((reinterpret_cast<uint64_t>(raw) + PAGE - 1) & ~(PAGE - 1));
    g_pool_pages = static_cast<uint32_t>(pages);
    g_pool_used = 0;
    uint64_t nx = g_nx ? PT_NX : 0;
    uint64_t* pml4 = pool_page();
    g_pml4 = reinterpret_cast<uint64_t>(pml4);
    for (uint64_t i4 = 0; i4 < n_pml4e; ++i4) {
        uint64_t* pdpt = pool_page();
        pml4[i4] = reinterpret_cast<uint64_t>(pdpt) | PT_P | PT_RW;
        for (uint64_t i3 = 0; i3 < 512; ++i3) {
            uint64_t gib = i4 * 512 + i3;
            if (gib >= n_gib) break;
            if (g_gb) { pdpt[i3] = (gib << 30) | PT_P | PT_RW | PT_PS | nx; continue; }
            uint64_t* pd = pool_page();
            pdpt[i3] = reinterpret_cast<uint64_t>(pd) | PT_P | PT_RW;
            for (uint64_t j = 0; j < 512; ++j) pd[j] = ((gib << 30) + (j << 21)) | PT_P | PT_RW | PT_PS | nx;
        }
    }
    g_extra_gib = 0;
    for (int i = 0; i < g_extra_n; ++i)
        for (uint64_t k = 0; k < g_extra[i].count; ++k)
            if (!map_extra_gib(pml4, g_extra[i].first + k, nx)) { g_pml4 = 0; g_paging_note = "BAR PCI fora do alcance do mapa"; return false; }
    // [cache-l1l2l3, Passo 5] Tipos de memoria por range. set_pages()
    // quebra as paginas grandes do range em 4 KiB e poe o bit PAT nelas;
    // o CR3 so e recarregado depois, em load_page_tables(), entao nada
    // aqui e acessado com o tipo novo antes de valer. Qualquer falha volta
    // o range para WB (o tipo anterior) e so registra: nunca falha o boot.
    //   * framebuffer GOP -> WC (indice PAT 7: PAT|PCD|PWT), para o
    //     compositor nao pagar leitura-modificacao-escrita por pixel.
    //     So com o PAT proprio programado (g_pat_wc_ok). O tipo EFETIVO
    //     defere ao MTRR (SDM 11.5.2.2): a mensagem de boot afirma so a
    //     PTE programada, nao WC efetivo (H-05).
    //   * MMIO baixo (<= 512 MiB, fora do FB) -> UC- (PCD, indice PAT 2).
    //     [S-01/S-06] So quando a PA2 do PAT em vigor e UC-
    //     (g_pat_ucm_ok), INDEPENDENTE do WC do framebuffer. UC- defere
    //     ao MTRR (H-02): com MTRR WB sobre o range o efetivo continua
    //     WB, e o range e registrado em g_mmio_wb (why=3) com cobertura
    //     verificada quando os MTRRs foram lidos (g_mtrr_checked); sem
    //     leitura de MTRR nao ha como provar UC e o range fica registrado
    //     como nao-verificado (why=3). Falha do set_pages num BAR volta
    //     aquele BAR para WB e o registra (why=2) — sem silencio.
    g_fb_wc_ok = false;
    if (g_pat_wc_ok && g_fb_hi > g_fb_lo) {
        g_fb_wc_ok = set_pages(g_fb_lo, g_fb_hi, x86_cache::PTE_WC_4K, 0);
        if (!g_fb_wc_ok) {  // fallback: volta o FB para WB (limpa PAT/PCD/PWT)
            set_pages(g_fb_lo, g_fb_hi, 0, x86_cache::PTE_WC_4K);
            g_paging_note = "framebuffer ficou em WB ou WC parcial (WC nao aplicado)";
        }
    }
    if (g_pat_ucm_ok) {
        for (int i = 0; i < g_mmio_low_n; ++i) {
            const uint64_t lo = g_mmio_low[i].base & ~(PAGE - 1);
            const uint64_t hi = (g_mmio_low[i].base + g_mmio_low[i].size + PAGE - 1) & ~(PAGE - 1);
            if (!set_pages(lo, hi, x86_cache::PTE_UCM_4K, 0)) {
                set_pages(lo, hi, 0, x86_cache::PTE_UCM_4K);  // fallback WB neste BAR
                if (g_mmio_wb_n < 16) g_mmio_wb[g_mmio_wb_n++] = {g_mmio_low[i].base, g_mmio_low[i].size, 2};
                continue;
            }
            // Remapeado para UC- na PTE: o efetivo so e UC se o MTRR
            // cobrir o range com UC (S-06). Sem leitura de MTRR, ou sem
            // cobertura, registra — o BAR pode estar efetivamente em WB.
            if (!g_mtrr_checked ||
                !x86_cache::mtrr_range_uc_covered(lo, hi, g_mtrr_vars, g_mtrr_n, g_mtrr_def_type)) {
                if (g_mmio_wb_n < 16) g_mmio_wb[g_mmio_wb_n++] = {g_mmio_low[i].base, g_mmio_low[i].size, 3};
            }
        }
    } else if (g_mmio_low_n > 0) {
        // PA2 nao e UC-: nenhum BAR baixo foi remapeado; todos ficam em
        // WB e sao registrados (why=1 e "nao remapeado", sem silencio).
        for (int i = 0; i < g_mmio_low_n; ++i)
            if (g_mmio_wb_n < 16) g_mmio_wb[g_mmio_wb_n++] = {g_mmio_low[i].base, g_mmio_low[i].size, 1};
    }
    // Codigo de runtime do UEFI continua executavel (ResetSystem, SetVariable).
    for (uint32_t i = 0; i < bi.region_count; ++i) {
        const MemoryRegion& r = bi.regions[i];
        // [GIRA-31] W^X estrito: EfiRuntimeServicesCode mapeado como RX (limpa PT_NX e PT_RW)
        if (r.efi_type == 5 && g_nx && !set_pages(r.base, r.base + r.pages * PAGE, 0, PT_NX | PT_RW)) { g_pml4 = 0; return false; }
    }
    if (!protect_image()) { g_pml4 = 0; g_paging_note = "imagem PE do kernel nao reconhecida"; return false; }
    if (!set_pages(0, PAGE, 0, PT_P)) { g_pml4 = 0; return false; }             // pagina 0 ausente
    if (g_tramp && !set_pages(g_tramp, g_tramp + PAGE, 0, PT_NX)) { g_pml4 = 0; return false; }
    for (int s = 0; s < NUM_SLOTS; ++s) {                                         // guardas das pilhas
        uint64_t g = reinterpret_cast<uint64_t>(g_slots) + static_cast<uint64_t>(s) * SLOT_BYTES;
        if (!set_pages(g, g + PAGE, 0, PT_P)) { g_pml4 = 0; return false; }
        ++g_guards;
    }
    note_flags = nx;
    return true;
}

void load_page_tables() {
    // [P-RING3-1 Passo 2] EFER.SCE (bit 0) junto com NXE: sem SCE, `syscall`
    // em Ring 3 gera #UD. Os MSRs STAR/LSTAR/SFMASK sao programados por
    // setup_syscall_msrs() em threads_start()/gira_ap_main().
    if (g_nx) wrmsr(0xC0000080, rdmsr(0xC0000080) | (1ULL << 11) | (1ULL << 0));   // EFER.NXE+SCE
    else wrmsr(0xC0000080, rdmsr(0xC0000080) | (1ULL << 0));                     // EFER.SCE
    wr_cr0(rd_cr0() | (1ULL << 16));                                    // CR0.WP: so leitura vale no anel 0
    uint64_t cr4 = rd_cr4();
    wr_cr4(cr4 & ~(1ULL << 7));                                         // PGE off: limpa entradas globais
    wr_cr3(g_pml4);
    wr_cr4(cr4);
}

// ------------------------------------------------------------------ pilhas e FPU das threads
int slot_alloc() { return g_slot_pool.alloc(); }
void slot_free(int i) { g_slot_pool.free(i); }
uint32_t slots_free_count() { return static_cast<uint32_t>(g_slot_pool.free_count()); }
uint64_t slots_exhausted_count() { return g_slot_pool.exhausted(); }
uint64_t slot_lo(int i) { return reinterpret_cast<uint64_t>(g_slots) + static_cast<uint64_t>(i) * SLOT_BYTES + PAGE; }
uint64_t slot_hi(int i) { return reinterpret_cast<uint64_t>(g_slots) + static_cast<uint64_t>(i + 1) * SLOT_BYTES; }

bool fpu_alloc(kt::Thread& t) {
    void* raw = kheap().alloc(g_fpu_size + 64, true);
    if (!raw) return false;
    t.fpu_mem = raw;
    t.fpu = reinterpret_cast<uint8_t*>((reinterpret_cast<uint64_t>(raw) + 63) & ~63ULL);
    uint16_t fcw = 0x037F;
    uint32_t mxcsr = 0x1F80;
    memcpy(t.fpu + 0, &fcw, 2);            // FCW padrao
    memcpy(t.fpu + 24, &mxcsr, 4);         // MXCSR padrao (XSTATE_BV = 0: resto no estado inicial)
    return true;
}

// Monta o quadro inicial: o primeiro "retorno de interrupcao" cai em gira_thread_start(t).
void build_initial_frame(kt::Thread& t) {
    uint64_t top = t.stack_hi & ~15ULL;
    uint64_t entry_rsp = top - 56;          // [rsp] = retorno falso; 32 bytes de "shadow space" acima
    *reinterpret_cast<uint64_t*>(entry_rsp) = 0;
    Frame* f = reinterpret_cast<Frame*>(entry_rsp - 64 - sizeof(Frame));
    memset(f, 0, sizeof(Frame));
    f->rcx = reinterpret_cast<uint64_t>(&t);
    f->rip = reinterpret_cast<uint64_t>(&gira_thread_start);
    f->cs = 0x08;
    f->rflags = 0x202;                      // IF ligado
    f->rsp = entry_rsp;
    f->ss = 0x10;
    t.ctx = reinterpret_cast<uint64_t>(f);
}

kt::Thread* new_thread(const char* name, uint8_t prio, int8_t pin, void (*entry)(void*), void* arg) {
    int slot = slot_alloc();
    if (slot < 0) return nullptr;
    kt::Thread* t;
    { kt::Guard g; t = kt::alloc_locked(name, prio, pin); }
    if (!t) { slot_free(slot); return nullptr; }
    if (!fpu_alloc(*t)) { slot_free(slot); kt::Guard g; t->st = kt::St::FREE; return nullptr; }
    t->slot = slot;
    t->stack_lo = slot_lo(slot);
    t->stack_hi = slot_hi(slot);
    t->entry = entry;
    t->arg = arg;
    t->resources = 1;
    return t;
}

// ------------------------------------------------------------------ panico
void hex(char* out, size_t n, const char* label, uint64_t v) {
    char h[24];
    kstd::u64_to_hex(v, h, 16);
    kstd::strcat_safe(out, label, n);
    kstd::strcat_safe(out, h, n);
}

[[noreturn]] void halt_forever() { for (;;) asm volatile("cli; hlt"); }

[[noreturn]] void panic(Frame* f, const char* why, PerCpu& pc) {
    asm volatile("cli");
    if (__atomic_exchange_n(&g_panicking, 1u, __ATOMIC_ACQ_REL)) halt_forever();
    diaglog::enter_panic();
    if (kt::online_cpus() > 1) send_ipi(0, VEC_STOP | (1u << 14) | (3u << 18));   // para os outros nucleos
    static char text[2048];
    text[0] = '\0';
    const size_t N = sizeof(text);
    uint64_t cr2 = rd_cr2();
    kstd::strcat_safe(text, "PANICO DO NUCLEO - GiraOS Elite\n", N);
    kstd::strcat_safe(text, why, N);
    kstd::strcat_safe(text, ": ", N);
    kstd::strcat_safe(text, kt::vector_name(static_cast<uint32_t>(f->vec & kVecRealMask)), N);
    kstd::strcat_safe(text, " (vetor ", N); kstd::cat_u64(text, f->vec & kVecRealMask, N);
    hex(text, N, ", codigo de erro ", f->err);
    kstd::strcat_safe(text, ")\nCPU ", N); kstd::cat_u64(text, pc.index, N);
    kstd::strcat_safe(text, " (APIC ", N); kstd::cat_u64(text, pc.apic_id, N); kstd::strcat_safe(text, ")", N);
    const kt::Cpu& kc = kt::sys().cpu[pc.index];
    if (kc.cur) {
        kstd::strcat_safe(text, ", thread \"", N); kstd::strcat_safe(text, kc.cur->name, N);
        kstd::strcat_safe(text, "\" (id ", N); kstd::cat_u64(text, kc.cur->id, N); kstd::strcat_safe(text, ")", N);
    }
    hex(text, N, "\nRIP ", f->rip);
    if (f->rip >= g_img_base && f->rip < g_img_base + g_img_size) hex(text, N, " (imagem+", f->rip - g_img_base), kstd::strcat_safe(text, ")", N);
    hex(text, N, "  RFLAGS ", f->rflags);
    hex(text, N, "\nRSP ", f->rsp);
    hex(text, N, "  CR2 ", cr2);
    hex(text, N, "  CR3 ", rd_cr3());
    hex(text, N, "\nRAX ", f->rax); hex(text, N, " RBX ", f->rbx); hex(text, N, " RCX ", f->rcx);
    hex(text, N, "\nRDX ", f->rdx); hex(text, N, " RSI ", f->rsi); hex(text, N, " RDI ", f->rdi);
    hex(text, N, "\nRBP ", f->rbp); hex(text, N, " R8  ", f->r8); hex(text, N, " R9  ", f->r9);
    hex(text, N, "\nR10 ", f->r10); hex(text, N, " R11 ", f->r11); hex(text, N, " R12 ", f->r12);
    hex(text, N, "\nR13 ", f->r13); hex(text, N, " R14 ", f->r14); hex(text, N, " R15 ", f->r15);
    hex(text, N, "\nImagem do kernel em ", g_img_base);
    if ((f->vec & kVecRealMask) != 8 && (f->rsp & 7) == 0 && mapped(f->rsp) && mapped(f->rsp + 63)) {
        kstd::strcat_safe(text, "\nPilha:", N);
        const uint64_t* sp = reinterpret_cast<const uint64_t*>(f->rsp);
        for (int i = 0; i < 8; ++i) hex(text, N, i == 4 ? "\n      " : " ", sp[i]);
    }
    kstd::strcat_safe(text, "\nO sistema parou para nao corromper dados. Reinicie o computador.\n", N);
    hal::serial_write("\n[GiraOS Elite] ");
    hal::serial_write(text);
    kernel_panic_screen(text);
    halt_forever();
}

// ------------------------------------------------------------------ despacho
// ARCH-01: TSS.rsp[0] por thread. A CPU carrega rsp[0] como pilha do kernel
// em toda transicao Ring 3 -> Ring 0 (interrupcao, excecao, syscall), entao
// ele precisa ser o topo da pilha kernel da thread atual (stack_hi: pilha do
// slot, ou a pilha de boot para a thread 0) — e nunca a IST1, que e exclusiva
// de #DF/#MC (ist[0]). Se rsp[0] == ist[0], uma interrupcao vinda de Ring 3
// cai na pilha de #DF e uma #DF aninhada nao tem pilha limpa: falha tripla.
// ist[0] nunca e tocado aqui.
// [N2-RSP0] Pilha kernel dedicada as transicoes Ring 3 -> Ring 0 da thread
// lancadora (IRQ/excecao enquanto o primeiro processo roda). Sem ela,
// rsp[0] = stack_hi da propria lancadora: a primeira IRQ vinda de Ring 3
// empilhava o quadro no TOPO da pilha da lancadora, por cima dos quadros
// vivos de launcher_thread_entry/gira_thread_start, e o caminho de volta
// (restore_launcher_context) retomava sobre memoria corrompida (visto no
// QEMU: #PF em RSP=0 -> #DF). As 16 KiB abaixo sao exclusivas: so a
// thread g_ring3_kstack_tid as usa, e so enquanto esta em Ring 3.
#if defined(GIRAOS_BARE_METAL)
extern "C" {
alignas(16) uint8_t g_ring3_kstack[16384]{};
}
#endif
constinit uint32_t g_ring3_kstack_tid = 0;   // 0 = nenhuma thread em Ring 3

void set_kernel_stack(PerCpu& pc, const kt::Thread* t) {
#if defined(GIRAOS_BARE_METAL)
    if (t && g_ring3_kstack_tid != 0 && t->id == g_ring3_kstack_tid) {
        pc.tss.rsp[0] = reinterpret_cast<uint64_t>(g_ring3_kstack + sizeof(g_ring3_kstack));
        return;
    }
#endif
    if (t && t->stack_hi) pc.tss.rsp[0] = t->stack_hi;
}

#if defined(GIRAOS_BARE_METAL)
// Chamado pela thread lancadora (kernel/ring3_launch.hpp) imediatamente
// antes do iretq (on=true, IF ainda ligado mas o efeito e imediato no
// nucleo atual) e no caminho de volta (on=false).
extern "C" void gira_ring3_use_user_kstack(bool on) {
    uint64_t fl = 0;
    asm volatile("pushfq; popq %0; cli" : "=r"(fl) :: "memory");
    PerCpu& pc = this_pc();
    kt::Thread* cur = kt::sys().cpu[pc.index].cur;
    g_ring3_kstack_tid = (on && cur) ? cur->id : 0;
    set_kernel_stack(pc, cur);
    if (fl & 0x200) asm volatile("sti" ::: "memory");
}
#endif

uint64_t resched(PerCpu& pc, Frame* f, kt::Why why) {
    kt::Thread* prev = kt::sys().cpu[pc.index].cur;
    kt::Thread* next = kt::schedule(pc.index, reinterpret_cast<uint64_t>(f), why);
    if (next != prev) {
        pc.release = prev ? &prev->on_cpu : nullptr;
        pc.fpu_cur = next->fpu;
        set_kernel_stack(pc, next);   // ARCH-01: rsp[0] acompanha a thread atual
    }
    return next->ctx;
}

uint64_t on_exception(PerCpu& pc, Frame* f) {
    uint32_t v = static_cast<uint32_t>(f->vec & kVecRealMask);
    if (v == 13) {   // #GP de RDMSR/WRMSR seguro: MSR inexistente -> retorna 0 ao chamador
        if (f->rip == reinterpret_cast<uint64_t>(gira_msr_rd_insn)) { f->rip = reinterpret_cast<uint64_t>(gira_msr_rd_fault); __atomic_add_fetch(&g_msr_faults, 1u, __ATOMIC_RELAXED); return reinterpret_cast<uint64_t>(f); }
        if (f->rip == reinterpret_cast<uint64_t>(gira_msr_wr_insn)) { f->rip = reinterpret_cast<uint64_t>(gira_msr_wr_fault); __atomic_add_fetch(&g_msr_faults, 1u, __ATOMIC_RELAXED); return reinterpret_cast<uint64_t>(f); }
    }
    if (pc.depth > 1) panic(f, "excecao dentro do tratador de interrupcao", pc);
    if (v == 18) panic(f, "erro de hardware", pc);                 // #MC
    // [P-RING3-1, correcao P1-3] Falta vinda de Ring 3 na thread
    // lancadora: marca o primeiro processo como KILLED (via
    // kernel_dispatch_page_fault -> handle_user_fault) e restaura o
    // contexto do lancador, em vez de isolar a thread para sempre (o
    // caminho antigo deixava o processo READY para sempre e o ramo
    // KILLED de report_first_process_exit() inalcançavel). So vale para
    // excecao de usuario (CS.RPL == 3) com o processo corrente; falta de
    // kernel ou de outra thread segue o caminho normal abaixo.
    // --pc.depth antes do restore: gira_isr_dispatch incrementou na
    // entrada e o restore desvia do epilogo comum (que decrementaria).
    if ((f->cs & 3ULL) == 3ULL && ring3::first_pid() != 0u && kt::available()) {
        const kt::Thread* cur = kt::sys().cpu[pc.index].cur;
        bool is_launcher = false;
        if (cur != nullptr) {
            const char* want = "Ring3Primeiro";
            size_t i = 0;
            for (; want[i] != '\0' && cur->name[i] == want[i]; ++i) {}
            is_launcher = (want[i] == '\0' && cur->name[i] == '\0');
        }
        if (is_launcher) {
            pf::FaultContext ctx{};
            if (v == 14) {
                ctx = pf::decode_x86_pf(rd_cr2(), f->rip, f->err, ring3::first_pid());
            } else {
                // #UD/#GP/#DE/... de usuario (ex.: o `ud2` de seguranca
                // do payload se o EXIT retornasse): falta sintetica de
                // usuario no proprio RIP — handle_fault mata o processo.
                ctx.fault_addr = f->rip;
                ctx.rip_or_elr = f->rip;
                ctx.raw_error = f->err;
                ctx.access = pf::AccessType::EXEC;
                ctx.from_user = true;
                ctx.present = false;
                ctx.reserved_bit = false;
                ctx.pid = ring3::first_pid();
            }
            const pf::FaultResult res = kernel_dispatch_page_fault(ctx);
            if (res.action == pf::Action::KILL_USER_PROCESS) {
                --pc.depth;
                ring3::gira_ring3_restore_launcher();  // [[noreturn]]
            }
            // RESOLVED (nao acontece para falta de usuario sem pager) ou
            // KERNEL_PANIC: cai no caminho normal abaixo.
        }
    }
    uint64_t addr = (v == 14 || v == 8) ? rd_cr2() : 0;
    if (!kt::available() || !kt::isolate_fault(pc.index, v, f->rip, addr, f->err))
        panic(f, "excecao numa thread do sistema", pc);
    return resched(pc, f, kt::Why::FAULT);
}

} // namespace

extern "C" uint64_t gira_isr_dispatch(Frame* f) {
    PerCpu& pc = this_pc();
    uint32_t v = static_cast<uint32_t>(f->vec & kVecRealMask);
    ++pc.depth;
    uint64_t r = reinterpret_cast<uint64_t>(f);
    if (v == VEC_TIMER) { lapic_eoi(); r = kt::available() ? resched(pc, f, kt::Why::TICK) : r; }
    else if (v == VEC_YIELD) r = kt::available() ? resched(pc, f, kt::Why::YIELD) : r;
    else if (v == VEC_STOP) halt_forever();
    else if (v == VEC_SPURIOUS) {}
    else if (v == 2) ++pc.nmi;                                         // NMI: contada
    else if (v < 32) r = on_exception(pc, f);
    else {
        irq::dispatcher().dispatch(static_cast<uint32_t>(v));
        lapic_eoi();
        ++kt::sys().cpu[pc.index].other_irqs;
    }
    --pc.depth;
    return r;
}

extern "C" [[noreturn]] void gira_thread_start(kt::Thread* t) {
    t->entry(t->arg);
    { kt::Guard g; t->st = kt::St::DEAD; }
    kt::yield();
    halt_forever();
}

namespace {
uint32_t arch_this_cpu();
uint32_t g_pm_gen[64]{};
void idle_loop(void*) {
    for (;;) {
        // aplica a configuracao de "desempenho" neste nucleo (POWER_CTL/CLOCK_MODULATION sao por nucleo)
        const uint32_t me = arch_this_cpu();
        if (me < 64) intelpm::manager().apply_local(&g_pm_gen[me], me);
        // P1-5: cao-de-guarda da guarda termica fora da thread do desktop: se a guarda nao
        // roda ha > 2 s, restaura o firmware (ver intel_pm.hpp para o limite honesto).
        (void)intelpm::manager().guard_watchdog();
        asm volatile("sti; hlt");
    }
}

uint64_t arch_now() { return hal::read_ticks(); }
uint64_t arch_irq_save() { uint64_t f; asm volatile("pushfq; popq %0; cli" : "=r"(f) :: "memory"); return f; }
void arch_irq_restore(uint64_t f) { if (f & 0x200) asm volatile("sti" ::: "memory"); }
void arch_yield() { asm volatile("int $0x22" ::: "memory"); }
uint32_t arch_this_cpu() { uint32_t v; asm volatile("movl %%gs:24, %0" : "=r"(v)); return v; }

// Pagina convencional abaixo de 1 MiB (2 paginas: trampolim + copia da PML4).
uint64_t find_low_pages(const BootInfo& bi) {
    for (uint32_t i = 0; i < bi.region_count; ++i) {
        const MemoryRegion& r = bi.regions[i];
        if (r.efi_type != 7) continue;                                 // EfiConventionalMemory
        uint64_t lo = r.base < 0x1000 ? 0x1000 : r.base;
        uint64_t hi = r.base + r.pages * PAGE;
        if (hi > 0x9F000) hi = 0x9F000;
        lo = (lo + PAGE - 1) & ~(PAGE - 1);
        if (hi > lo && hi - lo >= 2 * PAGE) return lo;
    }
    return 0;
}

void start_aps(const BootInfo& bi, uint32_t bsp_id) {
    if (!g_pml4 || !g_tramp) return;
    uint32_t ids[64];
    uint32_t n = acpi::madt_apic_ids(bi.acpi_rsdp, ids, 64);
    uint8_t* T = reinterpret_cast<uint8_t*>(g_tramp);
    size_t len = static_cast<size_t>(gira_ap_tramp_end - gira_ap_tramp);
    memcpy(T, gira_ap_tramp, len);
    memcpy(T + PAGE, reinterpret_cast<const void*>(g_pml4), PAGE);
    auto at = [&](uint8_t* sym) { return T + (sym - gira_ap_tramp); };
    uint32_t v32;
    uint64_t v64;
    v32 = static_cast<uint32_t>(g_tramp + (gira_ap_gdt - gira_ap_tramp)); memcpy(at(gira_ap_gdtr) + 2, &v32, 4);
    v32 = static_cast<uint32_t>(g_tramp + (gira_ap_long - gira_ap_tramp)); memcpy(at(gira_ap_far), &v32, 4);
    v32 = static_cast<uint32_t>(g_bsp_cr0 & ~0x6000000CULL); memcpy(at(gira_ap_cr0), &v32, 4);   // sem CD/NW/TS/EM
    v32 = static_cast<uint32_t>(g_tramp + PAGE); memcpy(at(gira_ap_cr3), &v32, 4);
    v32 = static_cast<uint32_t>(g_bsp_cr4 & ((1u << 4) | (1u << 5) | (1u << 7) | (1u << 9) | (1u << 10) | (1u << 18)));
    memcpy(at(gira_ap_cr4), &v32, 4);
    v32 = (1u << 8) | (g_nx ? (1u << 11) : 0) | (1u << 0); memcpy(at(gira_ap_efer), &v32, 4);     // LME (+NXE) +SCE [P-RING3-1]
    v64 = reinterpret_cast<uint64_t>(&gira_ap_main); memcpy(at(gira_ap_entry), &v64, 8);
    // [cache-l1l2l3, Passo 7 / GAP-12, S-08] O trampolim e codigo copiado
    // e depois executado apos o SIPI: sincroniza a icache com a copia
    // (clflush por linha + mfence; no x86 a coerencia ja e arquitetural,
    // aqui ela fica explicita e testada). O sync roda DEPOIS de todos os
    // patches acima (gdtr/cr0/cr3/cr4/efer/entry): sincronizar antes
    // deixava os bytes finais, reescritos depois, fora do sync. A copia
    // da PML4 e dado, nao codigo.
    cache::icache_sync(T, len);
    kt::System& s = kt::sys();
    uint32_t idx = 1;
    for (uint32_t i = 0; i < n && idx < kt::MAX_CPUS; ++i) {
        if (ids[i] == bsp_id) continue;
        if (!g_x2apic && ids[i] > 254) continue;
        kt::Thread* t = new_thread("Ocioso", kt::P_IDLE, static_cast<int8_t>(idx), idle_loop, nullptr);
        void* ist = kheap().alloc(IST_BYTES, false);
        if (!t || !ist) { g_paging_note = "sem memoria para mais nucleos"; break; }
        char nm[24] = "Ocioso CPU";
        kstd::cat_u64(nm, idx, sizeof(nm));
        kstd::strcpy_safe(t->name, nm, sizeof(t->name));
        PerCpu& pc = g_pc[idx];
        pc.index = idx;
        pc.apic_id = ids[i];
        pc.ist_top = static_cast<uint8_t*>(ist) + IST_BYTES;
        pc.fpu_cur = t->fpu;
        pc.self = &pc;
        {
            kt::Guard g;
            t->st = kt::St::RUNNING;
            t->on_cpu = static_cast<int32_t>(idx);
            t->last_cpu = static_cast<int32_t>(idx);
            t->run_start = hal::read_ticks();
            kt::Cpu& kc = s.cpu[idx];
            kc.index = idx;
            kc.apic_id = ids[i];
            kc.online = 0;
            kc.cur = kc.idle = t;
            s.ncpu = idx + 1;
        }
        v64 = t->stack_hi & ~15ULL; memcpy(at(gira_ap_stack), &v64, 8);
        v64 = idx; memcpy(at(gira_ap_arg), &v64, 8);
        asm volatile("mfence" ::: "memory");
        if (!g_x2apic) lapic_write(0x280, 0);
        send_ipi(ids[i], 0x4500);                                      // INIT
        udelay(10000);
        uint32_t vec = static_cast<uint32_t>(g_tramp >> 12);
        for (int sipi = 0; sipi < 2 && !__atomic_load_n(&s.cpu[idx].online, __ATOMIC_ACQUIRE); ++sipi) {
            send_ipi(ids[i], 0x4600 | vec);                            // SIPI
            uint64_t until = hal::read_ticks() + hal::ticks_per_second() / (sipi ? 5 : 1000);
            while (!__atomic_load_n(&s.cpu[idx].online, __ATOMIC_ACQUIRE) && hal::read_ticks() < until) asm volatile("pause");
        }
        if (!__atomic_load_n(&s.cpu[idx].online, __ATOMIC_ACQUIRE)) {
            // nao respondeu: os dados do trampolim continuam apontando para este
            // nucleo, entao nao tentamos os seguintes (ele poderia acordar atrasado)
            ++g_ap_failed;
            break;
        }
        ++idx;
    }
    // [GIRA-31] Revoga permissao executavel/gravavel da pagina de trampolim apos boot dos APs (W^X)
    if (g_tramp) {
        set_pages(g_tramp, g_tramp + PAGE, g_nx ? PT_NX : 0, PT_RW);
        wr_cr3(g_pml4);
    }
}
} // namespace

extern "C" [[noreturn]] void gira_ap_main(uint64_t idx) {
    PerCpu& pc = g_pc[idx];
    // [cache-l1l2l3, Bug 1 / GAP-06] O trampolim carregou o CR0 mascarado
    // (sem CD/NW/TS/EM); aqui se escrevia o CR0 cru do BSP, desfazendo a
    // mascara. Escreve o valor MASCARADO e confere por leitura.
    // [S-07] Falha nao e so aviso serial anonimo: o AP e identificado
    // (indice) e contado em g_ap_cr0_failed, que vai para o status — um
    // AP com CD=1 roda com cache desligado enquanto os outros rodam com
    // cache ligado, e isso nao pode ficar invisivel. Decisao consciente:
    // fail-open (o AP segue), como no BSP; parar o AP seria pior.
    wr_cr0(x86_cache::cache_enable_cr0(g_bsp_cr0));
    if (!x86_cache::cr0_cache_ok(rd_cr0())) {
        ++g_ap_cr0_failed;
        hal::serial_write("[cache] AVISO: AP ");
        char t[16];
        t[0] = 0;
        kstd::cat_u64(t, idx, sizeof(t));
        hal::serial_write(t);
        hal::serial_write(" nao conseguiu limpar CD/NW do CR0 (cache divergente do BSP)\n");
    }
    wr_cr4(g_bsp_cr4);
    if (g_bsp_cr4 & (1ULL << 18)) xsetbv0(g_bsp_xcr0);
    // [S-02] O AP aplica o PAT do BSP seguindo a sequencia do SDM 11.12.4
    // (wbinvd antes) e CONFERE por releitura, como o BSP: PAT divergente
    // entre CPUs e comportamento indefinido (aliasing de tipo de memoria).
    asm volatile("wbinvd" ::: "memory");
    wrmsr(0x277, g_bsp_pat);
    if (rdmsr(0x277) != g_bsp_pat) {
        ++g_ap_pat_failed;
        hal::serial_write("[cache] AVISO: AP ");
        char t[16];
        t[0] = 0;
        kstd::cat_u64(t, idx, sizeof(t));
        hal::serial_write(t);
        hal::serial_write(" com PAT divergente do BSP\n");
    }
    wr_cr3(g_pml4);
    load_cpu_tables(pc);
#if defined(GIRAOS_BARE_METAL)
    // [P-RING3-1 Passo 2] Entrada de syscall do AP: os MSRs sao por CPU, o
    // trampolim so programa EFER — STAR/LSTAR/SFMASK vao aqui.
    ring3_x86::setup_syscall_msrs(reinterpret_cast<uint64_t>(&gira_syscall_entry));
#endif
    // ARCH-01: a ociosa deste nucleo ja e a thread atual (start_aps); rsp[0]
    // e a pilha kernel dela, nao a IST1.
    set_kernel_stack(pc, kt::sys().cpu[idx].cur);
    if (g_x2apic && !(rdmsr(0x1B) & (1ULL << 10))) wrmsr(0x1B, rdmsr(0x1B) | (1ULL << 11) | (1ULL << 10));
    lapic_enable();
    timer_start();
    __atomic_store_n(&kt::sys().cpu[idx].online, 1u, __ATOMIC_RELEASE);
    idle_loop(nullptr);
    halt_forever();
}

namespace {
bool pm_rd(uint32_t m, uint64_t& v) { return gira_msr_read(m, &v) != 0; }
bool pm_wr(uint32_t m, uint64_t v) { return gira_msr_write(m, v) != 0; }
uint64_t pm_now_us() { const uint64_t tps = hal::ticks_per_second(); return tps ? hal::read_ticks() / (tps / 1000000 ? tps / 1000000 : 1) : 0; }
void pm_num(uint64_t v, char* t, int base) {
    char r[24]; int n = 0;
    do { const int x = static_cast<int>(v % static_cast<uint64_t>(base)); r[n++] = static_cast<char>(x < 10 ? '0' + x : 'A' + x - 10); v /= static_cast<uint64_t>(base); } while (v && n < 23);
    for (int i = 0; i < n; ++i) t[i] = r[n - 1 - i];
    t[n] = 0;
}
void probe_intel_pm() {
    uint32_t a, b, c, d;
    cpuid(0, 0, a, b, c, d);
    const bool intel = b == 0x756E6547u && d == 0x49656E69u && c == 0x6C65746Eu;   // "GenuineIntel"
    cpuid(1, 0, a, b, c, d);
    uint32_t fam = (a >> 8) & 0xF, model = (a >> 4) & 0xF;
    if (fam == 6 || fam == 15) model |= ((a >> 16) & 0xF) << 4;
    if (fam == 15) fam += (a >> 20) & 0xFF;
    const bool hv = (c >> 31) & 1, msr = (d >> 5) & 1;
    intelpm::Manager& m = intelpm::manager();
    m.set_ops(intelpm::Ops{pm_rd, pm_wr, pm_now_us});
    const bool ok = m.probe(intel, hv, msr, fam, model, a & 0xF);
    hal::serial_write("[desempenho] CPU familia ");
    char t[64]; pm_num(fam, t, 10); hal::serial_write(t);
    hal::serial_write(" modelo 0x"); pm_num(model, t, 16); hal::serial_write(t);
    hal::serial_write(ok ? " suportada (" : " nao suportada: ");
    hal::serial_write(ok ? m.cpu().gen : m.cpu().why);
    hal::serial_write(ok ? "); BD PROCHOT do firmware = " : "\n");
    if (ok) { hal::serial_write((m.fw_power_ctl() & 1) ? "ligado\n" : "desligado\n"); }
    if (g_msr_faults) { hal::serial_write("[desempenho] AVISO: MSR inexistente (#GP recuperado) x"); pm_num(g_msr_faults, t, 10); hal::serial_write(t); hal::serial_write("\n"); }
}
} // namespace

namespace hal {
bool threads_start(const BootInfo& bi) {
    if (bi.boot_mode == BootMode::FIRMWARE && bi.efi_system_table) {
        kstd::strcpy_safe(g_status, "modo firmware: o timer e as interrupcoes sao dos Boot Services do UEFI", sizeof(g_status));
        return false;
    }
    if (!kheap().ready()) return false;
    uint32_t a, b, c, d;
    cpuid(1, 0, a, b, c, d);
    if (!(d & (1u << 9))) { kstd::strcpy_safe(g_status, "sem LAPIC: multitarefa cooperativa", sizeof(g_status)); return false; }
    asm volatile("cli");
    g_img_base = bi.kernel_image_base;
    g_img_size = bi.kernel_image_size;
    g_bsp_cr4 = rd_cr4();
    gira_kt_xsave = (g_bsp_cr4 & (1ULL << 18)) ? 1 : 0;
    if (gira_kt_xsave) {
        g_bsp_xcr0 = xgetbv0();
        cpuid(0xD, 0, a, b, c, d);
        g_fpu_size = b > 512 ? b : 576;
    }
    // [cache-l1l2l3, Passo 5] PAT proprio, ANTES de montar as tabelas
    // proprias e ANTES de start_aps() (os APs copiam g_bsp_pat em
    // gira_ap_main). Sequencia do SDM 11.12.4: wbinvd, escreve o MSR,
    // le de volta e confere. A troca acontece com os APs ainda
    // desligados, entao nao ha nucleo com PAT divergente.
    // [S-03] A capability e testada ANTES do primeiro rdmsr(0x277): numa
    // CPU sem PAT a leitura geraria #GP sem tratador (a IDT propria so e
    // montada depois) e o boot morreria. Sem PAT, pula o bloco inteiro
    // com o PAT do firmware intocado.
    // [S-01] O PAT programado DERIVA do firmware (gira_pat_from_firmware:
    // preserva PA0..PA6, muda SO a PA7 para WC) e so e programado quando
    // o PAT do firmware e EXATAMENTE o padrao; com firmware nao-padrao
    // o PAT do firmware e mantido e o FB fica em WB. A PA2 (UC-, do
    // MMIO) e validada a parte (pat_ucm_ok) e NAO depende do WC do FB.
    g_bsp_pat = 0;
    g_pat_wc_ok = false;
    g_pat_ucm_ok = false;
    g_pat_restore_failed = false;
    if (cpu::features().pat) {
        g_bsp_pat = rdmsr(0x277);
        g_pat_ucm_ok = x86_cache::pat_ucm_ok(g_bsp_pat);
        if (x86_cache::pat_firmware_is_standard(g_bsp_pat)) {
            const uint64_t fw_pat = g_bsp_pat;
            const uint64_t gira_pat = x86_cache::gira_pat_from_firmware(fw_pat);
            asm volatile("wbinvd" ::: "memory");
            wrmsr(0x277, gira_pat);
            g_bsp_pat = rdmsr(0x277);
            if (g_bsp_pat == gira_pat) {
                g_pat_wc_ok = true;
            } else {  // leitura nao conferiu: restaura o PAT do firmware
                wrmsr(0x277, fw_pat);
                // [S-02] Re-le a restauracao: confiar no valor assumido
                // sem conferir e o mesmo erro do AP. Se continuar
                // divergente, registra e trata como falha do PAT.
                g_bsp_pat = rdmsr(0x277);
                if (g_bsp_pat != fw_pat) {
                    g_pat_restore_failed = true;
                    g_pat_ucm_ok = false;
                } else {
                    g_pat_ucm_ok = x86_cache::pat_ucm_ok(g_bsp_pat);
                }
            }
        }
    }
    hal::serial_write(g_pat_wc_ok ? "[cache] PAT proprio programado (PA7=WC para o framebuffer)\n"
                                  : "[cache] PAT do firmware mantido (sem WC no framebuffer)\n");
    if (g_pat_restore_failed)
        hal::serial_write("[cache] AVISO: restauracao do PAT do firmware nao conferiu (PAT divergente)\n");

    // [S-06] Leitura dos MTRRs variaveis, para conferir a cobertura UC
    // dos ranges de MMIO/FB em build_page_tables(). So quando a CPU tem
    // MTRR (features().mtrr); sem ele, g_mtrr_checked fica falso e os
    // ranges sao registrados como nao-verificados, nunca assumidos.
    if (cpu::features().mtrr) {
        const uint64_t cap = rdmsr(0xFE);  // IA32_MTRR_CAP
        const int vcnt = static_cast<int>(cap & 0xFF);
        g_mtrr_def_type = static_cast<uint8_t>(rdmsr(0x2FF) & 0xFF);  // IA32_MTRR_DEF_TYPE
        g_mtrr_n = vcnt < x86_cache::kMtrrVarMax ? vcnt : x86_cache::kMtrrVarMax;
        for (int i = 0; i < g_mtrr_n; ++i) {
            g_mtrr_vars[i].base_msr = rdmsr(0x200 + 2 * i);
            g_mtrr_vars[i].mask_msr = rdmsr(0x201 + 2 * i);
        }
        g_mtrr_checked = true;
    }

    // pilhas das threads (com pagina de guarda) e pagina baixa do trampolim
    void* raw = kheap().alloc(static_cast<size_t>(NUM_SLOTS) * SLOT_BYTES + PAGE, false);
    if (!raw) return false;
    g_slots = reinterpret_cast<uint8_t*>((reinterpret_cast<uint64_t>(raw) + PAGE - 1) & ~(PAGE - 1));
    g_tramp = find_low_pages(bi);

    // paginacao propria (se falhar, segue com as tabelas do firmware, sem guardas nem SMP)
    uint64_t nxflag = 0;
    if (build_page_tables(bi, nxflag)) load_page_tables();
    else { g_pml4 = 0; g_guards = 0; }
    // [cache-l1l2l3, Passo 2 / GAP-05] O BSP nunca limpava nem verificava
    // CR0.CD/NW: o valor vinha do firmware. Limpa CD/NW/TS/EM de verdade,
    // escreve de volta e confere por leitura. [H-06] A releitura prova
    // que os bits ficaram limpos no registrador, NAO que a cache esta
    // operacional (um MTRR UC sobre a RAM, por exemplo, deixaria CD=0 e
    // cache inefetiva) — a mensagem afirma so os bits. Se nao limpar,
    // registra o aviso e segue (rodar sem cache seria ordens de magnitude
    // mais lento, mas travar o boot seria pior); o valor mascarado e o
    // que os APs recebem (trampolim + gira_ap_main). [S-07] A falha vai
    // para o status (ver abaixo), nao so para a serial. O CR0 so e
    // mascarado DEPOIS de build_page_tables()/load_page_tables(): a
    // construcao das tabelas roda sob o CR0 que o firmware deixou
    // (benigno, so mais lento).
    g_bsp_cr0 = x86_cache::cache_enable_cr0(rd_cr0());
    wr_cr0(g_bsp_cr0);
    g_cr0_cache_ok = x86_cache::cr0_cache_ok(rd_cr0());
    hal::serial_write(g_cr0_cache_ok ? "[cache] CR0 BSP: CD/NW=0 (bits de cache limpos)\n"
                                     : "[cache] AVISO: CR0 BSP manteve CD/NW=1 (bits de cache nao limparam)\n");
    // [H-05] g_fb_wc_ok so prova que o PAT aceitou kGiraPat e que o
    // set_pages() pos os bits 0x98 nas PTEs. O tipo EFETIVO e o mais
    // restritivo entre PAT e MTRR: com MTRR UC sobre o FB o efetivo e UC,
    // nao WC — e o MTRR do FB nao e lido aqui. A mensagem afirma so a
    // PTE programada.
    if (g_fb_wc_ok) hal::serial_write("[cache] Framebuffer GOP: PTEs com indice PAT 7 (WC pedido; efetivo depende do MTRR)\n");
    g_bsp_cr4 = rd_cr4();

    // CPU 0: GDT/TSS/IDT, GS
    build_idt();
    PerCpu& pc = g_pc[0];
    void* ist = kheap().alloc(IST_BYTES, false);
    if (!ist) return false;
    pc.ist_top = static_cast<uint8_t*>(ist) + IST_BYTES;
    pc.index = 0;
    load_cpu_tables(pc);
#if defined(GIRAOS_BARE_METAL)
    // [P-RING3-1 Passo 2] Entrada de syscall do BSP: SCE + STAR/LSTAR/SFMASK
    // com o tratador gira_syscall_entry. Sem isto, `syscall` em Ring 3 e #UD.
    ring3_x86::setup_syscall_msrs(reinterpret_cast<uint64_t>(&gira_syscall_entry));
#endif
    probe_intel_pm();   // IDT propria ativa: #GP de MSR agora e recuperavel

    // LAPIC
    uint64_t apic_base = rdmsr(0x1B);
    g_x2apic = (apic_base & (1ULL << 10)) && (apic_base & (1ULL << 11));
    if (!g_x2apic) {
        if (!(apic_base & (1ULL << 11))) wrmsr(0x1B, apic_base | (1ULL << 11));
        g_lapic = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(apic_base & 0x000FFFFFFFFFF000ULL));
    }
    mask_legacy_pics(bi);
    lapic_enable();
    pc.apic_id = lapic_id();
    g_timer_count = timer_calibrate();
    if (g_timer_count < 10) { kstd::strcpy_safe(g_status, "timer LAPIC nao conta: multitarefa cooperativa", sizeof(g_status)); return false; }

    // threads: a 0 e este fluxo (laco da interface); a ociosa da CPU 0 ganha pilha propria
    kt::System& s = kt::sys();
    s.arch.now = arch_now;
    s.arch.irq_save = arch_irq_save;
    s.arch.irq_restore = arch_irq_restore;
    auto arch_in_isr = +[]() -> bool { return this_pc().depth > 0; };
    gira::register_irq_hooks(arch_irq_save, arch_irq_restore, arch_in_isr, true);
    s.arch.yield = arch_yield;
    s.arch.this_cpu = arch_this_cpu;
    kt::Thread* t0;
    { kt::Guard g; t0 = kt::alloc_locked("Interface", kt::P_HIGH, 0); if (t0) s.main_id = t0->id; }
    if (!t0 || !fpu_alloc(*t0)) return false;
    t0->slot = -1;
    t0->stack_hi = bi.boot_stack_ptr;
    kt::Thread* idle0 = new_thread("Ocioso CPU0", kt::P_IDLE, 0, idle_loop, nullptr);
    if (!idle0) return false;
    build_initial_frame(*idle0);
    uint64_t now = hal::read_ticks();
    {
        kt::Guard g;
        t0->st = kt::St::RUNNING;
        t0->on_cpu = 0;
        t0->last_cpu = 0;
        t0->run_start = now;
        idle0->st = kt::St::READY;
        kt::Cpu& kc = s.cpu[0];
        kc.index = 0;
        kc.apic_id = pc.apic_id;
        kc.online = 1;
        kc.cur = t0;
        kc.idle = idle0;
        s.ncpu = 1;
        s.window_start = now;
    }
    pc.fpu_cur = t0->fpu;
    set_kernel_stack(pc, t0);   // ARCH-01: a thread 0 ja e a atual; rsp[0] e a pilha de boot
    s.running = true;
    timer_start();
    asm volatile("sti" ::: "memory");

    start_aps(bi, pc.apic_id);

    // [S-06] Cada range de MMIO que ficou efetivamente em WB e registrado
    // na serial (base/tamanho/motivo), sem silencio. Motivos: 1 = BAR
    // pulada na coleta ou PA2 sem UC- (nao remapeado); 2 = set_pages
    // falhou no remapeamento; 3 = sem cobertura UC no MTRR (ou MTRR nao
    // verificado — o efetivo pode ser WB mesmo com a PTE em UC-).
    for (int i = 0; i < g_mmio_wb_n; ++i) {
        char t[32];
        hal::serial_write("[cache] MMIO em WB: base 0x");
        pm_num(g_mmio_wb[i].base, t, 16);
        hal::serial_write(t);
        hal::serial_write(" tam 0x");
        pm_num(g_mmio_wb[i].size, t, 16);
        hal::serial_write(t);
        hal::serial_write(" (motivo ");
        pm_num(g_mmio_wb[i].why, t, 10);
        hal::serial_write(t);
        hal::serial_write(g_mmio_wb[i].why == 1 ? ": BAR pulada/PA2 sem UC-)\n"
                          : g_mmio_wb[i].why == 2 ? ": remapeamento falhou)\n"
                          : ": sem cobertura UC no MTRR)\n");
    }

    // descricao
    char* st = g_status;
    const size_t N = sizeof(g_status);
    st[0] = '\0';
    kstd::strcat_safe(st, "preemptiva, ", N);
    kstd::strcat_safe(st, g_x2apic ? "x2APIC" : "xAPIC", N);
    kstd::strcat_safe(st, ", timer 1000 Hz, ", N);
    kstd::cat_u64(st, kt::online_cpus(), N);
    kstd::strcat_safe(st, kt::online_cpus() == 1 ? " CPU online" : " CPUs online", N);
    if (g_ap_failed) kstd::strcat_safe(st, " (um nucleo nao respondeu)", N);
    kstd::strcat_safe(st, gira_kt_xsave ? ", XSAVE " : ", FXSAVE ", N);
    kstd::cat_u64(st, g_fpu_size, N);
    kstd::strcat_safe(st, " B; ", N);
    if (g_pml4) {
        kstd::strcat_safe(st, "paginacao propria (", N);
        kstd::strcat_safe(st, g_gb ? "1 GiB" : "2 MiB", N);
        kstd::strcat_safe(st, ", ", N);
        kstd::cat_u64(st, g_map_top >> 30, N);
        kstd::strcat_safe(st, " GiB", N);
        if (g_extra_gib) {
            kstd::strcat_safe(st, " + ", N);
            kstd::cat_u64(st, g_extra_gib, N);
            kstd::strcat_safe(st, " GiB de BARs PCI acima", N);
        }
        if (g_extra_skipped) kstd::strcat_safe(st, " (BARs demais: algumas sem mapa)", N);
        kstd::strcat_safe(st, nxflag ? ", NX" : ", sem NX", N);
        kstd::strcat_safe(st, ", W^X na imagem, pagina 0 ausente, ", N);
        kstd::cat_u64(st, g_guards, N);
        kstd::strcat_safe(st, " guardas de pilha)", N);
    } else {
        kstd::strcat_safe(st, "tabelas de pagina do firmware (", N);
        kstd::strcat_safe(st, g_paging_note[0] ? g_paging_note : "falha ao montar as proprias", N);
        kstd::strcat_safe(st, "; sem guardas e sem SMP)", N);
    }
    // [S-06/S-07] Estado de cache/PAT/MMIO no status (antes so existia
    // na serial, e o g_mmio_low_skipped nunca era exibido em lugar
    // nenhum). Formato curto: g_status tem 256 bytes.
    if (!g_cr0_cache_ok) kstd::strcat_safe(st, " [CR0 BSP sem cache]", N);
    if (g_ap_cr0_failed) {
        kstd::strcat_safe(st, " [APs sem cache: ", N);
        kstd::cat_u64(st, g_ap_cr0_failed, N);
        kstd::strcat_safe(st, "]", N);
    }
    if (g_ap_pat_failed) {
        kstd::strcat_safe(st, " [APs PAT divergente: ", N);
        kstd::cat_u64(st, g_ap_pat_failed, N);
        kstd::strcat_safe(st, "]", N);
    }
    if (g_pat_restore_failed) kstd::strcat_safe(st, " [PAT restauracao falhou]", N);
    if (g_mmio_wb_n) {
        kstd::strcat_safe(st, " [MMIO em WB: ", N);
        kstd::cat_u64(st, static_cast<uint64_t>(g_mmio_wb_n), N);
        kstd::strcat_safe(st, " range(s)]", N);
    }
    return true;
}

uint32_t thread_create(const char* name, void (*entry)(void*), void* arg, bool start_paused) {
    if (!kt::available()) return 0;
    kt::Thread* t = new_thread(name, kt::P_NORMAL, -1, entry, arg);
    if (!t) return 0;
    build_initial_frame(*t);
    uint32_t id = t->id;
    kt::make_ready(t, start_paused);
    return id;
}

uint32_t thread_create_system(const char* name, void (*entry)(void*), void* arg) {
    if (!kt::available()) return 0;
    // Fixa na CPU 0, a da interface: sem CPU fixa, ela acordava a cada 2 ms em qualquer CPU e
    // preemptava um worker, que migrava e deixava a CPU de origem ociosa ate o tick seguinte
    // (QEMU -smp 4: uma CPU de worker caiu para 86,5 %; teste em tests/kthread_tests.hpp).
    kt::Thread* t = new_thread(name, kt::P_HIGH, 0, entry, arg);
    if (!t) return 0;
    build_initial_frame(*t);
    uint32_t id = t->id;
    kt::make_ready(t, false);
    return id;
}

void thread_reap() {
    if (!kt::available()) return;
    for (auto& t : kt::sys().th) {
        int slot = -1;
        void* fpu = nullptr;
        {
            kt::Guard g;
            if (!t.resources || !kt::gone(t)) continue;
            slot = t.slot;
            fpu = t.fpu_mem;
            t.resources = 0;
            t.fpu = nullptr;
            t.fpu_mem = nullptr;
            if (t.st == kt::St::DEAD) t.st = kt::St::FREE;
        }
        slot_free(slot);
        kheap().free(fpu);
    }
}

void idle() {
    if (kt::available()) kt::sleep_until(0);
    else asm volatile("pause");
}

const char* kernel_status() {
    static char buf[320];
    kstd::strcpy_safe(buf, g_status, sizeof(buf));
    char tmp[32];
    kstd::strcat_safe(buf, " | slots=", sizeof(buf));
    kstd::u64_to_str(slots_free_count(), tmp);
    kstd::strcat_safe(buf, tmp, sizeof(buf));
    kstd::strcat_safe(buf, "/", sizeof(buf));
    kstd::u64_to_str(NUM_SLOTS, tmp);
    kstd::strcat_safe(buf, tmp, sizeof(buf));
    kstd::strcat_safe(buf, " exh=", sizeof(buf));
    kstd::u64_to_str(slots_exhausted_count(), tmp);
    kstd::strcat_safe(buf, tmp, sizeof(buf));
    return buf;
}
} // namespace hal
#endif

