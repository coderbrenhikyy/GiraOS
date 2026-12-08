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
#include "../intel_pm.hpp"
#include "../pci_access.hpp"
#include "../../kernel/kthread.hpp"
#include "../../kernel/slot_pool.hpp"
#include "../../kernel/heap.hpp"
#include "../../kernel/diaglog.hpp"
#include "ring3_x86.hpp"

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
struct alignas(64) PerCpu {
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
constexpr uint64_t PT_P = 1, PT_RW = 2, PT_PWT = 8, PT_PCD = 0x10, PT_PS = 0x80, PT_NX = 1ULL << 63;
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

void collect_high_bars(uint64_t top) {
    g_extra_n = 0;
    g_extra_skipped = 0;
    pci::PortAccess pa;
    pci::for_each(pa, [&](const pci::Device& d) {
        uint32_t hdr = (pa.read32(d.bus, d.dev, d.fn, 0x0C) >> 16) & 0x7F;
        int nbars = hdr == 0 ? 6 : hdr == 1 ? 2 : 0;       // ponte PCI-PCI: so BAR0 e BAR1
        for (int i = 0; i < nbars; ++i) {
            if (d.bar_io[i] || d.bar[i] < top) continue;     // a metade alta de uma BAR de 64 bits fica 0
            uint64_t size = pci::mem_bar_size(pa, d, i);
            if (!size) continue;
            uint64_t first = d.bar[i] >> 30, count = ((d.bar[i] + size - 1) >> 30) - first + 1;
            if (count > MAX_EXTRA_GIB_PER_BAR) count = MAX_EXTRA_GIB_PER_BAR;
            if (g_extra_n < MAX_EXTRA) g_extra[g_extra_n++] = {first, count};
            else ++g_extra_skipped;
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
    collect_high_bars(g_map_top);
    for (int i = 0; i < g_extra_n; ++i)                         // PDs (2 MiB) e PDPTs novas
        pages += (g_gb ? 0 : g_extra[i].count) + g_extra[i].count / 512 + 2;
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
    if (g_nx) wrmsr(0xC0000080, rdmsr(0xC0000080) | (1ULL << 11));   // EFER.NXE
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
void set_kernel_stack(PerCpu& pc, const kt::Thread* t) {
    if (t && t->stack_hi) pc.tss.rsp[0] = t->stack_hi;
}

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
        if (me < 64) intelpm::manager().apply_local(&g_pm_gen[me]);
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
    v32 = (1u << 8) | (g_nx ? (1u << 11) : 0); memcpy(at(gira_ap_efer), &v32, 4);                // LME (+NXE)
    v64 = reinterpret_cast<uint64_t>(&gira_ap_main); memcpy(at(gira_ap_entry), &v64, 8);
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
    wr_cr0(g_bsp_cr0);
    wr_cr4(g_bsp_cr4);
    if (g_bsp_cr4 & (1ULL << 18)) xsetbv0(g_bsp_xcr0);
    wrmsr(0x277, g_bsp_pat);
    wr_cr3(g_pml4);
    load_cpu_tables(pc);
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
    g_bsp_pat = rdmsr(0x277);

    // pilhas das threads (com pagina de guarda) e pagina baixa do trampolim
    void* raw = kheap().alloc(static_cast<size_t>(NUM_SLOTS) * SLOT_BYTES + PAGE, false);
    if (!raw) return false;
    g_slots = reinterpret_cast<uint8_t*>((reinterpret_cast<uint64_t>(raw) + PAGE - 1) & ~(PAGE - 1));
    g_tramp = find_low_pages(bi);

    // paginacao propria (se falhar, segue com as tabelas do firmware, sem guardas nem SMP)
    uint64_t nxflag = 0;
    if (build_page_tables(bi, nxflag)) load_page_tables();
    else { g_pml4 = 0; g_guards = 0; }
    g_bsp_cr0 = rd_cr0();
    g_bsp_cr4 = rd_cr4();

    // CPU 0: GDT/TSS/IDT, GS
    build_idt();
    PerCpu& pc = g_pc[0];
    void* ist = kheap().alloc(IST_BYTES, false);
    if (!ist) return false;
    pc.ist_top = static_cast<uint8_t*>(ist) + IST_BYTES;
    pc.index = 0;
    load_cpu_tables(pc);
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

