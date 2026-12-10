#if defined(__aarch64__)
// GiraOS Elite v1.3 (etapa K2) — nucleo ARM64 do modo nativo:
//   * tabela de vetores propria (VBAR_EL1): excecoes sincronas, IRQ, FIQ e
//     SError capturadas; o quadro salva x0-x30, SP, ELR, SPSR, ESR e o estado
//     SIMD/FP inteiro (q0-q31, FPCR, FPSR) na pilha da thread interrompida;
//   * GIC v2 (MMIO) ou v3 (registradores ICC_* + redistribuidor por CPU),
//     achado pela MADT; tudo que o firmware deixou ligado e desligado;
//   * timer virtual da EL1 (CNTV) a 1000 Hz em cada CPU (PPI da GTDT, 27);
//   * threads preemptivas (kernel/kthread.hpp), as mesmas do x86_64: a troca
//     acontece dentro do tratador de IRQ, trocando o SP do quadro;
//   * SMP: os outros nucleos ligam pelo PSCI CPU_ON (HVC ou SMC, conforme a
//     FADT), entram com a MMU desligada e copiam TTBR0/TCR/MAIR/SCTLR do
//     nucleo de boot antes de chegar ao C;
//   * falha numa thread de trabalho isola so aquela thread; falha na thread da
//     interface, na ociosa ou dentro do tratador = panico (tela + serial).
// Limites: so EL1 (firmware em EL2 fica no laco cooperativo); paginacao e a
// do firmware (mapa identidade do UEFI), entao nao ha paginas de guarda nas
// pilhas e estouro de pilha nao e isolavel; divisao inteira por zero nao gera
// excecao no ARM64 (a arquitetura devolve 0).
#include "../hal.hpp"
#include "../irq.hpp"
#include "../acpi.hpp"
#include "../../kernel/kthread.hpp"
#include "../../kernel/slot_pool.hpp"
#include "../../kernel/heap.hpp"
#include "../../kernel/diaglog.hpp"
#include "el0_arm64.hpp"
#include "../../kernel/ring3_launch.hpp"

void kernel_panic_screen(const char* text);   // kernel/main.cpp

namespace a64k {

struct Frame {
    uint64_t x[30];          // x0..x29         @0
    uint64_t lr, sp;         // x30, SP antes   @240
    uint64_t elr, spsr;      //                 @256
    uint64_t kind, esr;      // tipo do vetor   @272
    uint8_t  q[512];         // q0..q31         @288
    uint64_t fpcr, fpsr;     //                 @800
    uint64_t tpidr_el0;      // [T-05]          @816
    uint64_t tpidrro_el0;    // [T-05]          @824
    uint64_t sp_el0;         // [ARCH-02] SP do usuario (EL0) antes da excecao @832
    uint64_t reserved;       //                 @840 (quadro multiplo de 16)
};
static_assert(sizeof(Frame) == 848, "quadro de 848 bytes (multiplo de 16)");
static_assert(__builtin_offsetof(Frame, elr) == 256 && __builtin_offsetof(Frame, q) == 288 && __builtin_offsetof(Frame, fpcr) == 800 && __builtin_offsetof(Frame, tpidr_el0) == 816 && __builtin_offsetof(Frame, sp_el0) == 832, "offsets do assembly");

// Estrutura por CPU, apontada por TPIDR_EL1 (o stub le [tpidr + 8]).
// [cache-l1l2l3, Passo 4, S-09] alignas(128): isola linhas de ate 128 B, como no x86_64
// (CACHE_LINE_MAX e 256 B; linhas de 256 B nao sao isoladas por alignas estatico).
struct alignas(128) PerCpu {
    PerCpu*           self;      // +0
    volatile int32_t* release;   // +8  on_cpu da thread que acabou de sair (o stub grava -1)
    uint32_t          index;     // +16
    uint32_t          depth;
    uint64_t          mpidr;
    uint64_t          gicr;      // GICv3: redistribuidor desta CPU
    uint64_t          stk_lo;    // +40 v1.13: base util da pilha da thread atual (0 = sem verificacao)
    uint64_t          emerg_top; // +48 v1.13: topo da pilha de emergencia desta CPU
    uint64_t          scratch_x1;// +56 [T-05] rascunho de x1 na entrada de vetor EL1 (sem tocar TPIDR_EL0)
    uint64_t          scratch_x0;// +64 [ARCH-02] rascunho de x0 na entrada de vetor EL1 (sem tocar SP_EL0)
};
static_assert(__builtin_offsetof(PerCpu, release) == 8, "tpidr+8");
static_assert(__builtin_offsetof(PerCpu, stk_lo) == 40 && __builtin_offsetof(PerCpu, emerg_top) == 48 && __builtin_offsetof(PerCpu, scratch_x1) == 56 && __builtin_offsetof(PerCpu, scratch_x0) == 64, "tpidr+40/+48/+56/+64 (vetores)");

// Dados de partida de um nucleo secundario (lidos com a MMU desligada).
// [cache-l1l2l3, Passo 4] alignas(128): um ApBoot por nucleo, sem dividir
// linha com o vizinho quando o BSP escreve e o AP le com a MMU desligada.
struct alignas(128) ApBoot {
    uint64_t ttbr0, tcr, mair, sctlr, cpacr, sp, tpidr, vbar, index;
};

} // namespace a64k

using namespace a64k;

extern "C" {
extern uint8_t gira_arm_vectors[];
void gira_arm_ap_entry();
void gira_arm_ap_entry_end();
uint64_t gira_arm_dispatch(Frame* f);
[[noreturn]] void gira_arm_ap_main(uint64_t idx);
[[noreturn]] void gira_arm_thread_start(kt::Thread* t);
}

// Vetores: 16 entradas de 0x80 bytes (SP0/SPx da EL atual, EL inferior 64/32).
// Cada uma reserva o quadro, guarda x0/x1, poe o tipo em x0 e vai ao comum.
// O comum salva o resto, chama gira_arm_dispatch(quadro) e troca para a pilha
// que ele devolver: e assim que a troca de thread acontece.
asm(R"(
    .text
    .balign 2048
    .globl gira_arm_vectors
gira_arm_vectors:
    .set gira_k, 0
    .rept 16
    .balign 128
    // v1.13: se faltam menos de 848 bytes (um quadro) acima da guarda da pilha da
    // thread, o quadro iria para a pagina de guarda e o aborto se repetiria sem fim.
    // Nesse caso o quadro vai para a pilha de emergencia da CPU e o tipo ganha +16.
    // [T-05] Nunca sobrescrever TPIDR_EL0/TPIDRRO_EL0.
    // [ARCH-02] Nunca usar SP_EL0 como rascunho: ele e o SP do usuario (EL0) e
    // uma excecao tomada em EL1 o destruiria. PAR_EL1 e registrador morto (o
    // kernel nunca executa instrucoes AT*, ninguem le PAR_EL1): serve como ponte
    // de 1 instrucao para x0 ate chegar em [tpidr_el1+64]; [tpidr_el1+56] guarda x1.
    // INVARIANTE [ARCH-02]: PAR_EL1 e scratch do stub — nunca le-lo apos a
    // excecao; nunca executar instrucoes AT* (o teste fase1_arch02 documenta
    // par_el1==X0_IRQ).
    // Em EL1 (gira_k < 8), PAR_EL1/x0 e [tpidr_el1+56] guardam x0/x1 sem tocar
    // SP_EL0 nem a pilha antes da checagem de estouro (o push na pilha antes da
    // checagem transformaria um estouro real em laco infinito de Data Abort).
    // Em EL0 (gira_k >= 8), a CPU ja trocou para SP_EL1 (pilha de kernel limpa), sem tocar SP_EL0.
    .if gira_k < 8
    msr par_el1, x0
    mrs x0, tpidr_el1
    str x1, [x0, #56]
    mrs x1, par_el1
    str x1, [x0, #64]
    ldr x1, [x0, #40]
    cbz x1, 2f
    mov x0, sp
    sub x1, x0, x1
    cmp x1, #848
    b.ge 2f
    mrs x0, tpidr_el1
    ldr x1, [x0, #56]
    ldr x0, [x0, #48]
    mov sp, x0
    mrs x0, tpidr_el1
    ldr x0, [x0, #64]
    sub sp, sp, #848
    stp x0, x1, [sp, #0]
    mov x0, #(gira_k + 16)
    b gira_arm_common
2:  mrs x0, tpidr_el1
    ldr x1, [x0, #56]
    ldr x0, [x0, #64]
    sub sp, sp, #848
    stp x0, x1, [sp, #0]
    mov x0, #gira_k
    b gira_arm_common
    .else
    sub sp, sp, #848
    stp x0, x1, [sp, #0]
    mov x0, #gira_k
    b gira_arm_common
    .endif
    .set gira_k, gira_k + 1
    .endr

    .balign 16
gira_arm_common:
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    add x1, sp, #848
    stp x30, x1, [sp, #240]
    mrs x1, elr_el1
    mrs x2, spsr_el1
    stp x1, x2, [sp, #256]
    mrs x1, esr_el1
    stp x0, x1, [sp, #272]
    add x2, sp, #288
    stp q0, q1, [x2, #0]
    stp q2, q3, [x2, #32]
    stp q4, q5, [x2, #64]
    stp q6, q7, [x2, #96]
    stp q8, q9, [x2, #128]
    stp q10, q11, [x2, #160]
    stp q12, q13, [x2, #192]
    stp q14, q15, [x2, #224]
    stp q16, q17, [x2, #256]
    stp q18, q19, [x2, #288]
    stp q20, q21, [x2, #320]
    stp q22, q23, [x2, #352]
    stp q24, q25, [x2, #384]
    stp q26, q27, [x2, #416]
    stp q28, q29, [x2, #448]
    stp q30, q31, [x2, #480]
    mrs x3, fpcr
    mrs x4, fpsr
    str x3, [sp, #800]
    str x4, [sp, #808]
    mrs x3, tpidr_el0
    mrs x4, tpidrro_el0
    str x3, [sp, #816]
    str x4, [sp, #824]
    mrs x3, sp_el0
    str x3, [sp, #832]
    mov x0, sp
    bl gira_arm_dispatch
    mov sp, x0
    mrs x1, tpidr_el1
    ldr x2, [x1, #8]
    cbz x2, 1f
    mov w3, #-1
    stlr w3, [x2]
    str xzr, [x1, #8]
1:
    ldr x3, [sp, #816]
    ldr x4, [sp, #824]
    msr tpidr_el0, x3
    msr tpidrro_el0, x4
    ldr x3, [sp, #832]
    msr sp_el0, x3
    ldr x3, [sp, #800]
    ldr x4, [sp, #808]
    msr fpcr, x3
    msr fpsr, x4
    add x2, sp, #288
    ldp q0, q1, [x2, #0]
    ldp q2, q3, [x2, #32]
    ldp q4, q5, [x2, #64]
    ldp q6, q7, [x2, #96]
    ldp q8, q9, [x2, #128]
    ldp q10, q11, [x2, #160]
    ldp q12, q13, [x2, #192]
    ldp q14, q15, [x2, #224]
    ldp q16, q17, [x2, #256]
    ldp q18, q19, [x2, #288]
    ldp q20, q21, [x2, #320]
    ldp q22, q23, [x2, #352]
    ldp q24, q25, [x2, #384]
    ldp q26, q27, [x2, #416]
    ldp q28, q29, [x2, #448]
    ldp q30, q31, [x2, #480]
    ldp x1, x2, [sp, #256]
    msr elr_el1, x1
    msr spsr_el1, x2
    ldr x30, [sp, #240]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldp x0, x1, [sp, #0]
    add sp, sp, #848
    eret

// Nucleo secundario: chega do PSCI CPU_ON com a MMU desligada e x0 = &ApBoot.
// Com a MMU desligada os acessos sao "Device": so leituras alinhadas aqui.
    .balign 16
    .globl gira_arm_ap_entry
gira_arm_ap_entry:
    msr daifset, #0xf
    ldr x1, [x0, #32]
    msr cpacr_el1, x1
    ldr x1, [x0, #16]
    msr mair_el1, x1
    ldr x1, [x0, #8]
    msr tcr_el1, x1
    ldr x1, [x0, #0]
    msr ttbr0_el1, x1
    isb
    tlbi vmalle1
    dsb nsh
    isb
    ldr x1, [x0, #24]
    msr sctlr_el1, x1
    isb
    msr spsel, #1
    ldr x1, [x0, #40]
    mov sp, x1
    ldr x1, [x0, #48]
    msr tpidr_el1, x1
    ldr x1, [x0, #56]
    msr vbar_el1, x1
    isb
    ldr x0, [x0, #64]
    b gira_arm_ap_main
    .globl gira_arm_ap_entry_end
gira_arm_ap_entry_end:
)");

namespace {

// ------------------------------------------------------------------ estado
constexpr int      NUM_SLOTS  = 48;
constexpr uint64_t SLOT_BYTES = 64 * 1024;
constexpr uint32_t SGI_STOP   = 1;

constinit PerCpu   g_pc[kt::MAX_CPUS]{};
constexpr uint64_t EMERG_BYTES = 16 * 1024;
alignas(16) constinit uint8_t g_emerg[kt::MAX_CPUS][EMERG_BYTES]{};   // v1.13: pilhas de emergencia (estouro)
constinit ApBoot   g_ap[kt::MAX_CPUS]{};
constinit uint8_t* g_slots = nullptr;
constinit gira::SlotPool<NUM_SLOTS> g_slot_pool{};
constinit uint32_t g_gic_ver = 0;
constinit uint64_t g_gicd = 0, g_gicc = 0, g_gicr = 0;
constinit uint32_t g_gicr_len = 0;
constinit uint32_t g_timer_irq = 27;
constinit uint64_t g_timer_step = 0;      // contagens do CNTV por tick (1 ms)
constinit bool     g_psci_hvc = false;
constinit uint32_t g_ap_failed = 0;
constinit uint64_t g_img_base = 0, g_img_size = 0;
constinit volatile uint32_t g_panicking = 0;
constinit char     g_status[256] = "multitarefa cooperativa (preempcao nao iniciada)";

// ------------------------------------------------------------------ baixo nivel
inline uint32_t rd32(uint64_t a) { return *reinterpret_cast<volatile uint32_t*>(a); }
inline void wr32(uint64_t a, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(a) = v; }
inline uint64_t rd64(uint64_t a) { return *reinterpret_cast<volatile uint64_t*>(a); }
#define SYSREG_RD(name) ([] { uint64_t v; asm volatile("mrs %0, " #name : "=r"(v)); return v; }())
#define SYSREG_WR(name, v) asm volatile("msr " #name ", %0" :: "r"(static_cast<uint64_t>(v)) : "memory")

PerCpu& this_pc() { return *reinterpret_cast<PerCpu*>(SYSREG_RD(tpidr_el1)); }
uint64_t my_mpidr() { return SYSREG_RD(mpidr_el1) & 0xFF00FFFFFFULL; }

// ------------------------------------------------------------------ GIC
// GICv2: distribuidor e interface de CPU por MMIO. GICv3: distribuidor por
// MMIO, redistribuidor por CPU e interface pelos registradores ICC_* (grupo 1).
uint64_t gicr_for(uint64_t mpidr) {
    uint64_t aff = (mpidr & 0xFFFFFF) | (((mpidr >> 32) & 0xFF) << 24);
    uint64_t end = g_gicr_len ? g_gicr + g_gicr_len : g_gicr + 0x20000ULL * kt::MAX_CPUS * 2;
    for (uint64_t rd = g_gicr; rd < end;) {
        uint64_t typer = rd64(rd + 0x08);
        if ((typer >> 32) == aff) return rd;
        if (typer & (1u << 4)) break;                              // Last
        rd += (typer & (1u << 1)) ? 0x40000 : 0x20000;             // VLPIS: 4 quadros
    }
    return 0;
}

void gic_dist_init() {
    if (g_gic_ver == 2) {
        wr32(g_gicd + 0x000, 0);                                   // desliga para mexer
        uint32_t lines = ((rd32(g_gicd + 0x004) & 0x1F) + 1) * 32;
        for (uint32_t i = 32; i < lines; i += 32) wr32(g_gicd + 0x180 + i / 8, 0xFFFFFFFFu);   // SPIs desligadas
        wr32(g_gicd + 0x000, 1);
    } else {
        uint32_t lines = ((rd32(g_gicd + 0x004) & 0x1F) + 1) * 32;
        for (uint32_t i = 32; i < lines; i += 32) wr32(g_gicd + 0x180 + i / 8, 0xFFFFFFFFu);
        wr32(g_gicd + 0x000, rd32(g_gicd + 0x000) | (1u << 4) | (1u << 1));   // ARE + grupo 1
    }
}

// Interface desta CPU: tudo desligado, menos o timer e o SGI de parada.
bool gic_cpu_init(PerCpu& pc) {
    uint32_t prio_word_timer = 0xA0u << ((g_timer_irq & 3) * 8);
    if (g_gic_ver == 2) {
        wr32(g_gicd + 0x180, 0xFFFFFFFFu);                         // SGI/PPI desta CPU (registro banked)
        wr32(g_gicd + 0x400 + (g_timer_irq & ~3u), (rd32(g_gicd + 0x400 + (g_timer_irq & ~3u)) & ~(0xFFu << ((g_timer_irq & 3) * 8))) | prio_word_timer);
        wr32(g_gicd + 0x400 + (SGI_STOP & ~3u), (rd32(g_gicd + 0x400 + (SGI_STOP & ~3u)) & ~(0xFFu << ((SGI_STOP & 3) * 8))) | (0x80u << ((SGI_STOP & 3) * 8)));
        wr32(g_gicd + 0x100, (1u << g_timer_irq) | (1u << SGI_STOP));
        wr32(g_gicc + 0x004, 0xF0);                                // PMR
        wr32(g_gicc + 0x008, 0);                                   // BPR
        wr32(g_gicc + 0x000, 1);                                   // liga a interface
        return true;
    }
    uint64_t rd = gicr_for(pc.mpidr);
    if (!rd) return false;
    pc.gicr = rd;
    wr32(rd + 0x14, rd32(rd + 0x14) & ~(1u << 1));                 // WAKER.ProcessorSleep = 0
    for (int i = 0; i < 100000 && (rd32(rd + 0x14) & (1u << 2)); ++i) asm volatile("yield");
    uint64_t sgi = rd + 0x10000;
    wr32(sgi + 0x180, 0xFFFFFFFFu);                                // desliga SGI/PPI
    wr32(sgi + 0x080, 0xFFFFFFFFu);                                // grupo 1
    wr32(sgi + 0x400 + (g_timer_irq & ~3u), (rd32(sgi + 0x400 + (g_timer_irq & ~3u)) & ~(0xFFu << ((g_timer_irq & 3) * 8))) | prio_word_timer);
    wr32(sgi + 0x400 + (SGI_STOP & ~3u), (rd32(sgi + 0x400 + (SGI_STOP & ~3u)) & ~(0xFFu << ((SGI_STOP & 3) * 8))) | (0x80u << ((SGI_STOP & 3) * 8)));
    wr32(sgi + 0x100, (1u << g_timer_irq) | (1u << SGI_STOP));
    uint64_t sre;
    asm volatile("mrs %0, S3_0_C12_C12_5" : "=r"(sre));            // ICC_SRE_EL1
    asm volatile("msr S3_0_C12_C12_5, %0; isb" :: "r"(sre | 7));
    asm volatile("msr S3_0_C4_C6_0, %0" :: "r"(0xF0ULL));          // ICC_PMR_EL1
    asm volatile("msr S3_0_C12_C12_3, %0" :: "r"(0ULL));           // ICC_BPR1_EL1
    asm volatile("msr S3_0_C12_C12_7, %0; isb" :: "r"(1ULL));      // ICC_IGRPEN1_EL1
    return true;
}

uint32_t gic_ack() {
    if (g_gic_ver == 2) return rd32(g_gicc + 0x00C);
    uint64_t v;
    asm volatile("mrs %0, S3_0_C12_C12_0" : "=r"(v));              // ICC_IAR1_EL1
    return static_cast<uint32_t>(v);
}
void gic_eoi(uint32_t iar) {
    if (g_gic_ver == 2) { wr32(g_gicc + 0x010, iar); return; }
    asm volatile("msr S3_0_C12_C12_1, %0" :: "r"(static_cast<uint64_t>(iar)));   // ICC_EOIR1_EL1
}
void stop_others() {
    if (g_gic_ver == 2) { wr32(g_gicd + 0xF00, (1u << 24) | SGI_STOP); return; }   // todas menos esta
    uint64_t v = (1ULL << 40) | (static_cast<uint64_t>(SGI_STOP) << 24);          // IRM = todas menos esta
    asm volatile("msr S3_0_C12_C11_5, %0; isb" :: "r"(v));                          // ICC_SGI1R_EL1
}

// ------------------------------------------------------------------ timer virtual
void timer_start() {
    SYSREG_WR(cntp_ctl_el0, 0);                                    // o timer fisico era do firmware
    SYSREG_WR(cntv_tval_el0, g_timer_step);
    SYSREG_WR(cntv_ctl_el0, 1);
    asm volatile("isb");
}
void timer_rearm() {
    SYSREG_WR(cntv_tval_el0, g_timer_step);
    asm volatile("isb");
}

// ------------------------------------------------------------------ pilhas
int slot_alloc() { return g_slot_pool.alloc(); }
void slot_free(int i) { g_slot_pool.free(i); }
uint32_t slots_free_count() { return static_cast<uint32_t>(g_slot_pool.free_count()); }
uint64_t slots_exhausted_count() { return g_slot_pool.exhausted(); }

// O primeiro "retorno de excecao" da thread cai em gira_arm_thread_start(t),
// em EL1h com IRQ ligada (D, A e F mascarados).
void build_initial_frame(kt::Thread& t) {
    uint64_t top = t.stack_hi & ~15ULL;
    Frame* f = reinterpret_cast<Frame*>(top - sizeof(Frame));
    memset(f, 0, sizeof(Frame));
    f->x[0] = reinterpret_cast<uint64_t>(&t);
    f->elr = reinterpret_cast<uint64_t>(&gira_arm_thread_start);
    f->spsr = 0x5 | (1u << 9) | (1u << 8) | (1u << 6);
    f->sp = top;
    t.ctx = reinterpret_cast<uint64_t>(f);
}

kt::Thread* new_thread(const char* name, uint8_t prio, int8_t pin, void (*entry)(void*), void* arg) {
    int slot = slot_alloc();
    if (slot < 0) return nullptr;
    kt::Thread* t;
    { kt::Guard g; t = kt::alloc_locked(name, prio, pin); }
    if (!t) { slot_free(slot); return nullptr; }
    t->slot = slot;
    // v1.13: a primeira pagina do slot e a guarda; stack_lo e a base util (como no x86_64)
    uint64_t base = reinterpret_cast<uint64_t>(g_slots) + static_cast<uint64_t>(slot) * SLOT_BYTES;
    t->stack_lo = base + 4096;
    t->stack_hi = base + SLOT_BYTES;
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

[[noreturn]] void halt_forever() { for (;;) asm volatile("msr daifset, #0xf; wfi"); }

uint32_t ec_vector(uint64_t esr) { return 0x100 + static_cast<uint32_t>((esr >> 26) & 0x3F); }

[[noreturn]] void panic(Frame* f, const char* why, PerCpu& pc) {
    asm volatile("msr daifset, #0xf");
    if (__atomic_exchange_n(&g_panicking, 1u, __ATOMIC_ACQ_REL)) halt_forever();
    diaglog::enter_panic();
    if (kt::online_cpus() > 1) stop_others();
    static char text[2048];
    text[0] = '\0';
    const size_t N = sizeof(text);
    uint64_t far = SYSREG_RD(far_el1);
    kstd::strcat_safe(text, "PANICO DO NUCLEO - GiraOS Elite\n", N);
    kstd::strcat_safe(text, why, N);
    kstd::strcat_safe(text, ": ", N);
    kstd::strcat_safe(text, (f->kind & 3) == 3 ? "SError (ARM64)" : kt::vector_name(ec_vector(f->esr)), N);
    hex(text, N, " (ESR ", f->esr);
    kstd::strcat_safe(text, ")\nCPU ", N); kstd::cat_u64(text, pc.index, N);
    hex(text, N, " (MPIDR ", pc.mpidr); kstd::strcat_safe(text, ")", N);
    const kt::Cpu& kc = kt::sys().cpu[pc.index];
    if (kc.cur) {
        kstd::strcat_safe(text, ", thread \"", N); kstd::strcat_safe(text, kc.cur->name, N);
        kstd::strcat_safe(text, "\" (id ", N); kstd::cat_u64(text, kc.cur->id, N); kstd::strcat_safe(text, ")", N);
    }
    hex(text, N, "\nPC ", f->elr);
    if (f->elr >= g_img_base && f->elr < g_img_base + g_img_size) {
        hex(text, N, " (imagem+", f->elr - g_img_base);
        kstd::strcat_safe(text, ")", N);
    }
    hex(text, N, "  SPSR ", f->spsr);
    hex(text, N, "\nSP ", f->sp);
    hex(text, N, "  FAR ", far);
    hex(text, N, "  LR ", f->lr);
    for (int i = 0; i < 30; ++i) {
        char lbl[8] = "\nX";
        if (i % 3) kstd::strcpy_safe(lbl, " X", sizeof(lbl));
        kstd::cat_u64(lbl, static_cast<uint64_t>(i), sizeof(lbl));
        kstd::strcat_safe(lbl, i < 10 ? "  " : " ", sizeof(lbl));
        hex(text, N, lbl, f->x[i]);
    }
    hex(text, N, "\nImagem do kernel em ", g_img_base);
    kstd::strcat_safe(text, "\nO sistema parou para nao corromper dados. Reinicie o computador.\n", N);
    hal::serial_write("\n[GiraOS Elite] ");
    hal::serial_write(text);
    kernel_panic_screen(text);
    halt_forever();
}

// ------------------------------------------------------------------ despacho
uint64_t resched(PerCpu& pc, Frame* f, kt::Why why) {
    kt::Thread* prev = kt::sys().cpu[pc.index].cur;
    kt::Thread* next = kt::schedule(pc.index, reinterpret_cast<uint64_t>(f), why);
    if (next != prev) pc.release = prev ? &prev->on_cpu : nullptr;
    pc.stk_lo = (next->slot >= 0 && next->stack_lo > 4096 && pc.emerg_top) ? next->stack_lo : 0;   // v1.13: verificacao de estouro nos vetores
    return next->ctx;
}

uint64_t on_el0_svc0(PerCpu& pc, Frame* f) {
    const uint32_t nr = (f->x[8] > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(f->x[8]);
    f->spsr = el0_arm64::sanitize_spsr_el0(f->spsr);
    // [N2-ELR] Sem avanco do ELR: no SVC64 o ELR_EL1 ja aponta para a
    // instrucao seguinte ao `svc` (o antigo `f->elr += 4` pulava o
    // `mov x8, #1` do payload e o EXIT nunca era alcancado no QEMU).
    // [P-RING3-1 Passo 3] Um so dispatcher: quando ha um processo de usuario
    // corrente (o primeiro processo do lancador), o SVC #0 de EL0 vai para a
    // ProcessTable — WRITE espelha via callback, EXIT termina de verdade e
    // NAO retoma o processo (volta para a thread lancadora). Sem processo
    // corrente, mantem o comportamento paralelo anterior. O svc #0x22 do
    // arch_yield nunca chega aqui (on_sync o desvia antes, :556-557).
    // [P0-1 hon] A decisao e route_production_svc() — a mesma que o gate
    // testa — e nao uma condicao duplicada aqui.
    if (ring3::route_production_svc(f->esr, f->spsr)) {
        el0_arm64::El0TrapFrame tf{};
        for (size_t i = 0; i < 30u; ++i) tf.x[i] = f->x[i];
        tf.x[30] = f->lr;
        bool exited = false;
        const int64_t ret = ring3::dispatch_el0_svc(ring3::first_pid(), tf, &exited);
        f->x[0] = tf.x[0];
        if (exited) {
            // [N2-DEPTH] gira_arm_dispatch fez ++pc.depth na entrada deste SVC e
            // o restore e [[noreturn]] (pula o --pc.depth do epilogo). Sem isto
            // a CPU ficava com depth=1 para sempre e a PROXIMA falha isolavel
            // nela (ex.: `falha ud`) virava "excecao dentro do tratador" -> panico.
            --pc.depth;
            ring3::gira_ring3_restore_launcher();
        }
        // YIELD via tabela nao reagenda sozinho: reproduz o comportamento
        // anterior (resched) quando o dispatcher aceitou o YIELD.
        if (nr == GIRA_SYS_YIELD && ret == GIRA_OK && kt::available()) {
            return resched(pc, f, kt::Why::YIELD);
        }
        return reinterpret_cast<uint64_t>(f);
    }
    int64_t ret = GIRA_EINVAL;
    switch (nr) {
        case GIRA_SYS_YIELD:
            f->x[0] = static_cast<uint64_t>(GIRA_OK);
            if (kt::available()) return resched(pc, f, kt::Why::YIELD);
            return reinterpret_cast<uint64_t>(f);
        case GIRA_SYS_CLOCK_MS: {
            const uint64_t hz = hal::ticks_per_second();
            ret = hz ? static_cast<int64_t>((hal::read_ticks() * 1000ULL) / hz) : 0;
            break;
        }
        case GIRA_SYS_WRITE: {
            const uint64_t fd  = f->x[0];
            const uint64_t ptr = f->x[1];
            const size_t   len = static_cast<size_t>(f->x[2]);
            if ((fd != 1ULL && fd != 2ULL) || len > 4096u) {
                ret = GIRA_EINVAL;
            } else if (!user_access::validate_user_range(ptr, len)) {
                ret = GIRA_EFAULT;
            } else {
                ret = static_cast<int64_t>(len);
            }
            break;
        }
        case GIRA_SYS_EXIT:
        case GIRA_SYS_PLEDGE:
            ret = GIRA_OK;
            break;
        default:
            ret = GIRA_EINVAL;
            break;
    }
    f->x[0] = static_cast<uint64_t>(ret);
    return reinterpret_cast<uint64_t>(f);
}

uint64_t on_sync(PerCpu& pc, Frame* f) {
    if (el0_arm64::is_svc0_from_el0(f->esr) && el0_arm64::is_valid_el0_spsr(f->spsr))
        return on_el0_svc0(pc, f);
    uint32_t ec = static_cast<uint32_t>((f->esr >> 26) & 0x3F);
    if (ec == 0x15 && (f->esr & 0xFFFF) == 0x22 && !el0_arm64::is_valid_el0_spsr(f->spsr) && kt::available()) // svc #0x22: cede a CPU (EL1)
        return resched(pc, f, kt::Why::YIELD);
    if (pc.depth > 1) panic(f, "excecao dentro do tratador de interrupcao", pc);
    uint32_t v = ec_vector(f->esr);
    uint64_t addr = (ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25 || ec == 0x22) ? SYSREG_RD(far_el1) : 0;
    // [P-RING3-1, correcao P1-3] Falta vinda de EL0 na thread lancadora
    // (ex.: o `brk #0` de seguranca do payload se o EXIT falhasse):
    // marca o primeiro processo como KILLED e restaura o lancador, em
    // vez de isolar a thread para sempre. --pc.depth antes do restore:
    // gira_arm_dispatch incrementou na entrada e o restore desvia do
    // epilogo (que decrementaria).
    if (el0_arm64::is_valid_el0_spsr(f->spsr) && ring3::first_pid() != 0u && kt::available()) {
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
            if (ec == 0x20 || ec == 0x21 || ec == 0x24 || ec == 0x25) {
                ctx = pf::decode_arm64_abort(addr, f->elr, f->esr, ring3::first_pid());
            } else {
                // BRK/outras excecoes sincronas de EL0: falta sintetica
                // de usuario no proprio ELR — handle_fault mata o processo.
                ctx.fault_addr = f->elr;
                ctx.rip_or_elr = f->elr;
                ctx.raw_error = f->esr;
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
        }
    }
    if (!kt::available() || !kt::isolate_fault(pc.index, v == 0x120 ? 0x121 : (v == 0x124 ? 0x125 : v), f->elr, addr, f->esr))
        panic(f, "excecao numa thread do sistema", pc);
    return resched(pc, f, kt::Why::FAULT);
}

void idle_loop(void*) { for (;;) asm volatile("msr daifclr, #2; wfi"); }

uint64_t arch_now() { return hal::read_ticks(); }
uint64_t arch_irq_save() { uint64_t d; asm volatile("mrs %0, daif; msr daifset, #2" : "=r"(d) :: "memory"); return d; }
void arch_irq_restore(uint64_t d) { asm volatile("msr daif, %0" :: "r"(d) : "memory"); }
void arch_yield() { asm volatile("svc #0x22" ::: "memory"); }
uint32_t arch_this_cpu() { return this_pc().index; }

// PSCI (SMC Calling Convention): x0 = funcao, x1..x3 = argumentos; x0 = resultado.
int64_t psci_call(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3) {
    register uint64_t x0 asm("x0") = fn;
    register uint64_t x1 asm("x1") = a1;
    register uint64_t x2 asm("x2") = a2;
    register uint64_t x3 asm("x3") = a3;
    if (g_psci_hvc) asm volatile("hvc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) :: "memory");
    else asm volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) :: "memory");
    return static_cast<int64_t>(x0);
}

void clean_to_poc(const void* p, size_t n) {
    uint64_t a = reinterpret_cast<uint64_t>(p) & ~63ULL, end = reinterpret_cast<uint64_t>(p) + n;
    for (; a < end; a += 64) asm volatile("dc cvac, %0" :: "r"(a) : "memory");
    asm volatile("dsb sy" ::: "memory");
}

// v1.13: Tabelas de pagina proprias ARM64, reescritas.
//
// Defeito da v1.8-v1.12 (achado ao depurar o boot no QEMU virt + AAVMF 2025):
// as tabelas eram montadas em paginas do heap, que vem de EfiConventionalMemory;
// depois do ExitBootServices o TTBR0 ainda apontava para as tabelas do firmware,
// e o memset do pool zerava uma delas: a CPU perdia o mapeamento do proprio codigo
// e ficava presa no vetor de excecao (VBAR+0x200) sem mensagem. Alem disso, o MAIR
// era trocado antes do TTBR0 (por um instante o codigo virava memoria Device) e
// todo o primeiro 1 GiB (UART, PCIe, GIC do QEMU virt) era mapeado como RAM cacheavel.
//
// Agora:
//   * os dois conjuntos de tabelas ficam em .bss (memoria da imagem, fora do heap);
//   * o conjunto "cedo" e ativado no hal::init, antes de qualquer alocacao; o
//     conjunto "final" (W^X, pagina 0, guardas de pilha) e montado no threads_start
//     enquanto o cedo esta ativo e so entao trocado;
//   * TCR e MAIR do firmware sao mantidos (so o TTBR0 muda): os indices de atributo
//     sao procurados no MAIR existente (WB 0xFF, Device 0x00, NC 0x44);
//   * RAM (mapa de memoria do UEFI) = Normal WB; o resto = Device-nGnRnE;
//     framebuffer fora da RAM = Normal nao cacheavel (write-combining);
//   * nivel inicial 0 ou 1 conforme o T0SZ do firmware; cobre todo o espaco de
//     enderecos fisicos do TCR.IPS ate 4 TiB (as BARs de 64 bits do QEMU ficam em 512 GiB+).
constexpr uint64_t A64_PAGE      = 4096ULL;
constexpr uint64_t A64_DESC_BLK  = 0x1ULL;
constexpr uint64_t A64_DESC_TBL  = 0x3ULL;
constexpr uint64_t A64_DESC_PAGE = 0x3ULL;
constexpr uint64_t A64_AF        = (1ULL << 10);
constexpr uint64_t A64_SH_INNER  = (3ULL << 8);
constexpr uint64_t A64_AP_RO     = (2ULL << 6); // EL1 Read-Only
constexpr uint64_t A64_PXN       = (1ULL << 53);
constexpr uint64_t A64_UXN       = (1ULL << 54);
constexpr uint64_t A64_ADDR_MASK = 0x0000FFFFFFFFF000ULL;
constexpr uint32_t A64_POOL_PAGES = 96;

alignas(4096) uint8_t g_a64_pool_early[A64_POOL_PAGES * A64_PAGE];
alignas(4096) uint8_t g_a64_pool_final[A64_POOL_PAGES * A64_PAGE];

constinit uint64_t* g_a64_root = nullptr;      // tabela do nivel inicial (L0 ou L1)
constinit int       g_a64_start_level = 1;
constinit uint64_t  g_a64_va_limit = 0;        // enderecos mapeados: [0, limite)
constinit uint8_t*  g_a64_pool = nullptr;
constinit uint32_t  g_a64_pool_cap = 0, g_a64_pool_used = 0;
constinit uint32_t  g_a64_guards = 0;
constinit bool      g_a64_own_mmu = false;
constinit bool      g_a64_early = false;
constinit uint64_t  g_attr_norm = 0, g_attr_dev = 0, g_attr_nc = 0;
constinit uint64_t  g_fb_lo = 0, g_fb_hi = 0;
constinit const BootInfo* g_a64_bi = nullptr;
constinit char      g_a64_note[96] = "";
constinit bool      g_sctlr_cache_ok = false;  // [cache-l1l2l3] SCTLR.C/I conferidos no BSP

uint64_t* a64_alloc_table() {
    if (g_a64_pool_used >= g_a64_pool_cap) return nullptr;
    auto* t = reinterpret_cast<uint64_t*>(g_a64_pool + static_cast<uint64_t>(g_a64_pool_used++) * A64_PAGE);
    memset(t, 0, A64_PAGE);
    return t;
}

// Classe de memoria de [lo, hi): 0 = Device, 1 = RAM, 2 = framebuffer (NC), 3 = misto.
int a64_classify(uint64_t lo, uint64_t hi) {
    if (g_fb_hi > g_fb_lo && lo >= g_fb_lo && hi <= g_fb_hi) return 2;
    bool any_ram = false, any_other = g_fb_hi > g_fb_lo && lo < g_fb_hi && hi > g_fb_lo;
    uint64_t covered = 0;
    if (g_a64_bi) {
        const BootInfo& bi = *g_a64_bi;
        for (uint32_t i = 0; i < bi.region_count; ++i) {
            const MemoryRegion& r = bi.regions[i];
            uint64_t rlo = r.base, rhi = r.base + r.pages * A64_PAGE;
            if (rhi <= lo || rlo >= hi) continue;
            bool ram = EfiMem::is_ram(r.efi_type) || r.usable;
            if (ram) {
                any_ram = true;
                covered += (rhi < hi ? rhi : hi) - (rlo > lo ? rlo : lo);
            }
        }
        // Mapa truncado: na duvida, um bloco que toca RAM inteira e RAM (codigo nunca vira Device).
        if (bi.regions_truncated && any_ram && !any_other) return 1;
    }
    if (!any_ram) return any_other ? 3 : 0;
    if (covered >= hi - lo && !any_other) return 1;
    return 3;
}

uint64_t a64_leaf_attrs(int cls, bool exec_el1 = false) {
    // W^X em EL1: toda RAM normal recebe A64_PXN por padrao; apenas secao de codigo libera exec_el1.
    if (cls == 1) return g_attr_norm | A64_UXN | (exec_el1 ? 0ULL : A64_PXN);
    if (cls == 2) return g_attr_nc | A64_UXN | A64_PXN;
    return g_attr_dev | A64_UXN | A64_PXN;
}

// Preenche uma tabela do nivel lvl (1, 2 ou 3) cobrindo a partir de base.
bool a64_fill(uint64_t* t, int lvl, uint64_t base) {
    uint64_t span = lvl == 1 ? (1ULL << 30) : (lvl == 2 ? (1ULL << 21) : A64_PAGE);
    for (uint64_t i = 0; i < 512; ++i) {
        uint64_t lo = base + i * span;
        if (lo >= g_a64_va_limit) { t[i] = 0; continue; }
        int cls = a64_classify(lo, lo + span);
        if (lvl == 3) {
            t[i] = lo | a64_leaf_attrs(cls == 3 ? 1 : cls) | A64_DESC_PAGE;   // 4 KiB misto: RAM vence
            continue;
        }
        if (cls != 3) { t[i] = lo | a64_leaf_attrs(cls) | A64_DESC_BLK; continue; }
        uint64_t* sub = a64_alloc_table();
        if (!sub || !a64_fill(sub, lvl + 1, lo)) return false;
        t[i] = reinterpret_cast<uint64_t>(sub) | A64_DESC_TBL;
    }
    return true;
}

// Entrada L1 do endereco (criando L1 sob o L0 quando o nivel inicial e 0).
uint64_t* a64_l1_for(uint64_t addr) {
    if (g_a64_start_level == 1) return g_a64_root;
    uint64_t e0 = g_a64_root[(addr >> 39) & 0x1FFu];
    if ((e0 & 3u) != A64_DESC_TBL) return nullptr;
    return reinterpret_cast<uint64_t*>(e0 & A64_ADDR_MASK);
}

uint64_t* a64_split_to_l3(uint64_t addr) {
    uint64_t* l1 = a64_l1_for(addr);
    if (!l1) return nullptr;
    uint64_t l1i = (addr >> 30) & 0x1FFu;
    uint64_t l2i = (addr >> 21) & 0x1FFu;
    uint64_t e1 = l1[l1i];
    uint64_t* l2 = nullptr;
    if ((e1 & 3u) == A64_DESC_TBL) {
        l2 = reinterpret_cast<uint64_t*>(e1 & A64_ADDR_MASK);
    } else {
        l2 = a64_alloc_table();
        if (!l2) return nullptr;
        uint64_t base1 = addr & ~((1ULL << 30) - 1);
        uint64_t attrs = (e1 & 1u) ? (e1 & ~(A64_ADDR_MASK | 3ULL)) : 0;
        for (uint64_t i = 0; i < 512; ++i) l2[i] = (e1 & 1u) ? ((base1 + (i << 21)) | attrs | A64_DESC_BLK) : 0;
        l1[l1i] = reinterpret_cast<uint64_t>(l2) | A64_DESC_TBL;
    }
    uint64_t e2 = l2[l2i];
    if ((e2 & 3u) == A64_DESC_TBL) return reinterpret_cast<uint64_t*>(e2 & A64_ADDR_MASK);
    uint64_t* l3 = a64_alloc_table();
    if (!l3) return nullptr;
    uint64_t base2 = addr & ~((1ULL << 21) - 1);
    uint64_t attrs = (e2 & 1u) ? (e2 & ~(A64_ADDR_MASK | 3ULL)) : 0;
    for (uint64_t i = 0; i < 512; ++i) l3[i] = (e2 & 1u) ? ((base2 + (i << 12)) | attrs | A64_DESC_PAGE) : 0;
    l2[l2i] = reinterpret_cast<uint64_t>(l3) | A64_DESC_TBL;
    return l3;
}

bool a64_set_range(uint64_t lo, uint64_t hi, uint64_t set_bits, uint64_t clr_bits, bool unmap = false) {
    lo &= ~(A64_PAGE - 1);
    hi = (hi + A64_PAGE - 1) & ~(A64_PAGE - 1);
    for (uint64_t a = lo; a < hi; a += A64_PAGE) {
        if (a >= g_a64_va_limit) return false;
        uint64_t* l3 = a64_split_to_l3(a);
        if (!l3) return false;
        uint64_t idx = (a >> 12) & 0x1FFu;
        if (unmap) l3[idx] = 0;
        else l3[idx] = (l3[idx] & ~clr_bits) | set_bits | A64_DESC_PAGE;
    }
    return true;
}

// Indices de atributo no MAIR do firmware (sem trocar o MAIR). Falta algum = nao assume nada.
bool a64_pick_attrs(uint64_t mair) {
    int wb = -1, dev = -1, nc = -1;
    for (int i = 0; i < 8; ++i) {
        uint8_t b = static_cast<uint8_t>(mair >> (i * 8));
        if (b == 0xFF && wb < 0) wb = i;
        if (b == 0x00 && dev < 0) dev = i;
        if (b == 0x44 && nc < 0) nc = i;
    }
    if (wb < 0 || dev < 0) return false;
    if (nc < 0) nc = dev;                                    // sem NC: framebuffer como Device (correto, so mais lento)
    g_attr_norm = (static_cast<uint64_t>(wb) << 2) | A64_SH_INNER | A64_AF;
    g_attr_dev  = (static_cast<uint64_t>(dev) << 2) | A64_AF | A64_PXN | A64_UXN;
    g_attr_nc   = (static_cast<uint64_t>(nc) << 2) | A64_SH_INNER | A64_AF;
    return true;
}

// Monta um mapa identidade completo no pool dado (sem ativar).
bool a64_build_identity(uint8_t* pool) {
    g_a64_pool = pool;
    g_a64_pool_cap = A64_POOL_PAGES;
    g_a64_pool_used = 0;
    g_a64_root = a64_alloc_table();
    if (!g_a64_root) return false;
    if (g_a64_start_level == 1) return a64_fill(g_a64_root, 1, 0);
    for (uint64_t i = 0; i < 512; ++i) {
        uint64_t lo = i << 39;
        if (lo >= g_a64_va_limit) break;
        uint64_t* l1 = a64_alloc_table();
        if (!l1 || !a64_fill(l1, 1, lo)) return false;
        g_a64_root[i] = reinterpret_cast<uint64_t>(l1) | A64_DESC_TBL;
    }
    return true;
}

void a64_activate() {
    clean_to_poc(g_a64_pool, static_cast<size_t>(g_a64_pool_used) * A64_PAGE);
    asm volatile("dsb ishst\n\tmsr ttbr0_el1, %0\n\tisb\n\ttlbi vmalle1\n\tdsb ish\n\tisb"
                 :: "r"(reinterpret_cast<uint64_t>(g_a64_root)) : "memory");
    g_a64_own_mmu = true;
}

// Ve se o TCR do firmware serve (granulo 4 KiB, nivel inicial 0 ou 1) e calcula o alcance.
bool a64_geometry() {
    uint64_t tcr = SYSREG_RD(tcr_el1);
    uint64_t sctlr = SYSREG_RD(sctlr_el1);
    if (!(sctlr & 1)) { kstd::strcpy_safe(g_a64_note, "MMU desligada pelo firmware", sizeof(g_a64_note)); return false; }
    // [cache-l1l2l3, Passo 2 / GAP-07] SCTLR.C (bit 2, cache de dados) e
    // SCTLR.I (bit 12, cache de instrucao) nunca eram programados nem
    // verificados: o valor vinha do firmware e era copiado para os APs.
    // Se ja estao ligados, so verifica. Se estao desligados, invalida a
    // icache, liga os dois bits, e confere por leitura; se nao ligar,
    // falha com nota legivel em vez de rodar sem cache em silencio. Os
    // APs recebem o SCTLR ja corrigido via ApBoot (start_aps), entao a
    // correcao vale para todos os nucleos.
    constexpr uint64_t SCTLR_C = 1ULL << 2, SCTLR_I = 1ULL << 12;
    g_sctlr_cache_ok = (sctlr & (SCTLR_C | SCTLR_I)) == (SCTLR_C | SCTLR_I);
    if (!g_sctlr_cache_ok) {
        asm volatile("ic ialluis\n\tdsb ish\n\tisb" ::: "memory");
        asm volatile("msr sctlr_el1, %0\n\tisb" :: "r"(sctlr | SCTLR_C | SCTLR_I) : "memory");
        sctlr = SYSREG_RD(sctlr_el1);
        g_sctlr_cache_ok = (sctlr & (SCTLR_C | SCTLR_I)) == (SCTLR_C | SCTLR_I);
        if (!g_sctlr_cache_ok) {
            kstd::strcpy_safe(g_a64_note, "SCTLR.C/I nao ligaram (cache desligado)", sizeof(g_a64_note));
            return false;
        }
        kstd::strcpy_safe(g_a64_note, "SCTLR.C/I ligados pelo GiraOS (bits conferidos por releitura; cache nao verificada alem dos bits)", sizeof(g_a64_note));
    }
    if (((tcr >> 14) & 3) != 0) { kstd::strcpy_safe(g_a64_note, "granulo do firmware nao e 4 KiB", sizeof(g_a64_note)); return false; }
    uint32_t t0sz = static_cast<uint32_t>(tcr & 0x3F);
    uint32_t va_bits = 64 - t0sz;
    if (va_bits < 31 || va_bits > 48) { kstd::strcpy_safe(g_a64_note, "T0SZ do firmware fora do esperado", sizeof(g_a64_note)); return false; }
    g_a64_start_level = va_bits > 39 ? 0 : 1;
    static const uint8_t ips_bits[] = {32, 36, 40, 42, 44, 48, 52, 52};
    uint32_t pa_bits = ips_bits[(tcr >> 32) & 7];
    uint32_t bits = pa_bits < va_bits ? pa_bits : va_bits;
    if (bits > 42) bits = 42;                                 // ate 4 TiB: cobre as janelas PCIe altas
    g_a64_va_limit = 1ULL << bits;
    if (!a64_pick_attrs(SYSREG_RD(mair_el1))) { kstd::strcpy_safe(g_a64_note, "MAIR do firmware sem WB/Device", sizeof(g_a64_note)); return false; }
    return true;
}

// [N2-RT-CODE] Paridade com o x86_64 [GIRA-31]: EfiRuntimeServicesCode (tipo 5)
// fica RX em EL1 (AP somente leitura, sem PXN, UXN). Sem isto o W^X padrao
// (PXN em toda a RAM) fazia o SetVariable/ResetSystem do firmware gerar
// Prefetch Abort de permissao (ESR 0x8600000F) -> panico no comando `salvar`.
bool a64_runtime_code_rx(const BootInfo& bi) {
    for (uint32_t i = 0; i < bi.region_count; ++i) {
        const MemoryRegion& r = bi.regions[i];
        if (r.efi_type != 5 || r.pages == 0) continue;
        if (!a64_set_range(r.base, r.base + r.pages * A64_PAGE, A64_AP_RO | A64_UXN, A64_PXN)) return false;
    }
    return true;
}

bool build_arm64_early(const BootInfo& bi) {
    g_a64_bi = &bi;
    if (bi.fb.base_addr && bi.fb.size_bytes) {
        g_fb_lo = bi.fb.base_addr & ~(A64_PAGE - 1);
        g_fb_hi = (bi.fb.base_addr + bi.fb.size_bytes + A64_PAGE - 1) & ~(A64_PAGE - 1);
        if (a64_classify(g_fb_lo, g_fb_hi) == 1) g_fb_lo = g_fb_hi = 0;   // framebuffer na RAM (ramfb): fica WB
    }
    if (!a64_geometry()) return false;
    if (!a64_build_identity(g_a64_pool_early)) { kstd::strcpy_safe(g_a64_note, "pool de tabelas cedo esgotado", sizeof(g_a64_note)); return false; }
    // [N2-ARM64] O mapa cedo poe PXN em toda a RAM (W^X padrao de a64_leaf_attrs),
    // inclusive na propria imagem do kernel: ao ativar, a primeira busca de
    // instrucao fora do TLB virava Prefetch Abort (ESR 0x8600000E) em laco no
    // VBAR+0x200, sem nenhuma mensagem na serial. A imagem fica executavel ate
    // build_arm64_page_tables aplicar o W^X fino por secao PE.
    if (g_img_base && g_img_size >= A64_PAGE &&
        !a64_set_range(g_img_base, g_img_base + g_img_size, 0, A64_PXN)) {
        kstd::strcpy_safe(g_a64_note, "imagem do kernel fora do mapa cedo", sizeof(g_a64_note));
        return false;
    }
    if (!a64_runtime_code_rx(bi)) { kstd::strcpy_safe(g_a64_note, "runtime UEFI fora do mapa cedo", sizeof(g_a64_note)); return false; }
    a64_activate();
    g_a64_early = true;
    return true;
}

bool build_arm64_page_tables(const BootInfo& bi) {
    if (!g_a64_early && !build_arm64_early(bi)) return false;
    g_a64_guards = 0;
    if (!a64_build_identity(g_a64_pool_final)) return false;

    // Regioes MMIO conhecidas (GIC) sempre como Device, mesmo se o mapa as omitir.
    if (g_gicd) a64_set_range(g_gicd, g_gicd + 0x10000ULL, g_attr_dev, ~(A64_ADDR_MASK | 3ULL));
    if (g_gicc) a64_set_range(g_gicc, g_gicc + 0x10000ULL, g_attr_dev, ~(A64_ADDR_MASK | 3ULL));
    if (g_gicr && g_gicr_len) a64_set_range(g_gicr, g_gicr + g_gicr_len, g_attr_dev, ~(A64_ADDR_MASK | 3ULL));

    // W^X nas secoes PE da imagem do kernel
    if (g_img_base && g_img_size >= A64_PAGE) {
        const auto* dos = reinterpret_cast<const uint8_t*>(g_img_base);
        if (dos[0] == 'M' && dos[1] == 'Z') {
            uint32_t pe_off = *reinterpret_cast<const uint32_t*>(dos + 0x3C);
            if (pe_off + 24 < g_img_size && memcmp(dos + pe_off, "PE\0\0", 4) == 0) {
                uint16_t nsec = *reinterpret_cast<const uint16_t*>(dos + pe_off + 6);
                uint16_t opt  = *reinterpret_cast<const uint16_t*>(dos + pe_off + 20);
                const uint8_t* sh = dos + pe_off + 24 + opt;
                a64_set_range(g_img_base, g_img_base + A64_PAGE, A64_AP_RO | A64_PXN | A64_UXN, 0);
                for (uint16_t i = 0; i < nsec; ++i) {
                    uint32_t vsz  = *reinterpret_cast<const uint32_t*>(sh + i * 40 + 8);
                    uint32_t va   = *reinterpret_cast<const uint32_t*>(sh + i * 40 + 12);
                    uint32_t ch   = *reinterpret_cast<const uint32_t*>(sh + i * 40 + 36);
                    uint64_t lo = g_img_base + va;
                    uint64_t hi = lo + (vsz ? vsz : A64_PAGE);
                    bool w = (ch & 0x80000000u) != 0;
                    bool x = (ch & 0x20000000u) != 0;
                    if (x && !w) a64_set_range(lo, hi, A64_AP_RO | A64_UXN, A64_PXN);
                    else if (!w) a64_set_range(lo, hi, A64_AP_RO | A64_PXN | A64_UXN, 0);
                    else         a64_set_range(lo, hi, A64_PXN | A64_UXN, A64_AP_RO);
                }
            }
        }
    }
    if (!a64_runtime_code_rx(bi)) return false;                          // [N2-RT-CODE] SetVariable/ResetSystem
    if (!a64_set_range(0, A64_PAGE, 0, 0, true)) return false;            // pagina 0: ponteiro nulo = Data Abort
    for (int s = 0; s < NUM_SLOTS; ++s) {                                 // guardas na base de cada pilha
        uint64_t guard = reinterpret_cast<uint64_t>(g_slots) + static_cast<uint64_t>(s) * SLOT_BYTES;
        if (!a64_set_range(guard, guard + A64_PAGE, 0, 0, true)) return false;
        ++g_a64_guards;
    }
    a64_activate();
    return true;
}

void start_aps(const acpi::GicInfo& gi) {
    kt::System& s = kt::sys();
    uint64_t me = my_mpidr();
    uint32_t idx = 1;
    for (uint32_t i = 0; i < gi.ncpu && idx < kt::MAX_CPUS; ++i) {
        uint64_t target = gi.mpidr[i] & 0xFF00FFFFFFULL;
        if (target == me) continue;
        kt::Thread* t = new_thread("Ocioso", kt::P_IDLE, static_cast<int8_t>(idx), idle_loop, nullptr);
        if (!t) break;
        char nm[24] = "Ocioso CPU";
        kstd::cat_u64(nm, idx, sizeof(nm));
        kstd::strcpy_safe(t->name, nm, sizeof(t->name));
        PerCpu& pc = g_pc[idx];
        pc.self = &pc;
        pc.index = idx;
        pc.mpidr = target;
        pc.emerg_top = reinterpret_cast<uint64_t>(&g_emerg[idx][EMERG_BYTES]);
        {
            kt::Guard g;
            t->st = kt::St::RUNNING;
            t->on_cpu = static_cast<int32_t>(idx);
            t->last_cpu = static_cast<int32_t>(idx);
            t->run_start = hal::read_ticks();
            kt::Cpu& kc = s.cpu[idx];
            kc.index = idx;
            kc.apic_id = static_cast<uint32_t>(target & 0xFFFFFF);
            kc.online = 0;
            kc.cur = kc.idle = t;
            s.ncpu = idx + 1;
        }
        ApBoot& b = g_ap[idx];
        b.ttbr0 = SYSREG_RD(ttbr0_el1);
        b.tcr = SYSREG_RD(tcr_el1);
        b.mair = SYSREG_RD(mair_el1);
        b.sctlr = SYSREG_RD(sctlr_el1);
        b.cpacr = SYSREG_RD(cpacr_el1) | (3ULL << 20);              // SIMD/FP liberado
        b.sp = t->stack_hi & ~15ULL;
        b.tpidr = reinterpret_cast<uint64_t>(&pc);
        b.vbar = reinterpret_cast<uint64_t>(gira_arm_vectors);
        b.index = idx;
        clean_to_poc(&b, sizeof(b));
        clean_to_poc(&pc, sizeof(pc));
        // [S-08/H-08] O tamanho do stub vem do simbolo de fim
        // (gira_arm_ap_entry_end), nao do literal 256: se a entrada
        // crescer numa edicao futura, o sync continua cobrindo tudo.
        const size_t ap_entry_len = static_cast<size_t>(
            reinterpret_cast<const uint8_t*>(&gira_arm_ap_entry_end) -
            reinterpret_cast<const uint8_t*>(&gira_arm_ap_entry));
        clean_to_poc(reinterpret_cast<const void*>(&gira_arm_ap_entry), ap_entry_len);   // codigo lido com a MMU desligada
        // [cache-l1l2l3, Passo 7] A entrada do AP e codigo: sincroniza a
        // icache com ela (dc cvau + ic ialluis) antes do PSCI CPU_ON.
        cache::icache_sync(reinterpret_cast<const void*>(&gira_arm_ap_entry), ap_entry_len);
        int64_t r = psci_call(0xC4000003ULL, target, reinterpret_cast<uint64_t>(&gira_arm_ap_entry), reinterpret_cast<uint64_t>(&b));
        uint64_t until = hal::read_ticks() + hal::ticks_per_second() / 5;
        while (r == 0 && !__atomic_load_n(&s.cpu[idx].online, __ATOMIC_ACQUIRE) && hal::read_ticks() < until) asm volatile("yield");
        if (r != 0 || !__atomic_load_n(&s.cpu[idx].online, __ATOMIC_ACQUIRE)) {
            ++g_ap_failed;
            { kt::Guard g; s.ncpu = idx; t->st = kt::St::DEAD; t->on_cpu = -1; }
            slot_free(t->slot);
            t->resources = 0;
            break;
        }
        ++idx;
    }
}

} // namespace

// ---------------------------------------------------------------------------
// [N2-EL0] Espelho das paginas do primeiro processo no TTBR0 DO KERNEL.
// O kernel ARM64 roda em mapa identidade no TTBR0 (nao ha TTBR1). Entrar em
// EL0 com o TTBR0 do VmmSpace do processo tirava o kernel do mapa: o
// primeiro IRQ/SVC dava Prefetch Abort de traducao (ESR 0x86000006) em laco
// no VBAR+0x200. Mesmo desenho B' do x86_64: raiz unica do kernel + paginas
// do usuario espelhadas com AP[1]=1 (EL0), sempre PXN (EL1 nunca executa
// pagina de usuario) e UXN quando a pagina nao e executavel.
namespace {
ring3_x86::Ring3MirrorSlots g_el0_mirror_slots{};
constexpr uint64_t A64_AP_EL0 = (1ULL << 6);
constexpr uint64_t A64_NG     = (1ULL << 11);

uint64_t* a64_leaf_4k(uint64_t va) {
    if (!g_a64_own_mmu || va >= g_a64_va_limit) return nullptr;
    uint64_t* l3 = a64_split_to_l3(va);
    if (!l3) return nullptr;
    return &l3[(va >> 12) & 0x1FFu];
}

void a64_flush_va(uint64_t va) {
    asm volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" :: "r"(va >> 12) : "memory");
}
} // namespace

extern "C" bool gira_ring3_kernel_root_ready() { return g_a64_own_mmu && g_a64_root != nullptr; }
extern "C" uint64_t gira_ring3_kernel_cr3() { return reinterpret_cast<uint64_t>(g_a64_root); }

extern "C" bool gira_ring3_mirror_page(uint64_t va, uint64_t paddr, uint32_t perms) {
    if ((va & (A64_PAGE - 1)) != 0ULL || (paddr & (A64_PAGE - 1)) != 0ULL) return false;
    if (g_img_base != 0ULL && va + A64_PAGE > g_img_base && va < g_img_base + g_img_size) return false;
    if ((perms & vmm::PERM_WRITE) != 0u && (perms & vmm::PERM_EXEC) != 0u) return false;   // W^X
    uint64_t* leaf = a64_leaf_4k(va);
    if (leaf == nullptr) return false;
    const uint64_t cur = *leaf;
    if ((cur & 1u) != 0ULL && (cur & A64_ADDR_MASK) != va) return false;   // nao-identidade: nao tocar
    if (!g_el0_mirror_slots.save(va, cur)) return false;
    uint64_t e = (paddr & A64_ADDR_MASK) | g_attr_norm | A64_AP_EL0 | A64_PXN | A64_NG | A64_DESC_PAGE;
    if ((perms & vmm::PERM_WRITE) == 0u) e |= A64_AP_RO;
    if ((perms & vmm::PERM_EXEC) == 0u) e |= A64_UXN;
    clean_to_poc(reinterpret_cast<void*>(paddr), A64_PAGE);
    *leaf = e;
    clean_to_poc(leaf, sizeof(*leaf));
    a64_flush_va(va);
    if ((perms & vmm::PERM_EXEC) != 0u) asm volatile("ic ialluis\n\tdsb ish\n\tisb" ::: "memory");
    return true;
}

extern "C" bool gira_ring3_unmirror_page(uint64_t va) {
    if ((va & (A64_PAGE - 1)) != 0ULL) return false;
    uint64_t* leaf = a64_leaf_4k(va);
    if (leaf == nullptr) return false;
    uint64_t saved = 0;
    if (!g_el0_mirror_slots.restore(va, &saved)) return false;
    *leaf = saved;
    clean_to_poc(leaf, sizeof(*leaf));
    a64_flush_va(va);
    return true;
}

extern "C" uint64_t gira_arm_dispatch(Frame* f) {
    PerCpu& pc = this_pc();
    ++pc.depth;
    uint64_t r = reinterpret_cast<uint64_t>(f);
    if (f->kind & 16) {   // v1.13: chegou pela pilha de emergencia (estouro da pilha da thread)
        uint32_t ec = static_cast<uint32_t>((f->esr >> 26) & 0x3F);
        uint64_t addr = (f->kind & 3) == 0 && (ec == 0x24 || ec == 0x25) ? SYSREG_RD(far_el1) : pc.stk_lo - 8;
        if (pc.depth > 1 || !kt::available() || !kt::isolate_fault(pc.index, 0x125, f->elr, addr, f->esr))
            panic(f, "estouro de pilha numa thread do sistema", pc);
        pc.stk_lo = 0;
        r = resched(pc, f, kt::Why::FAULT);
        --pc.depth;
        return r;
    }
    switch (f->kind & 3) {
        case 0: r = on_sync(pc, f); break;
        case 1: {
            uint32_t iar = gic_ack(), id = iar & 0x3FF;
            if (id >= 1020) break;                                     // espuria
            if (id == g_timer_irq) {
                timer_rearm();
                gic_eoi(iar);
                if (kt::available()) r = resched(pc, f, kt::Why::TICK);
            } else if (id == SGI_STOP) {
                gic_eoi(iar);
                halt_forever();
            } else {
                irq::dispatcher().dispatch(id);
                gic_eoi(iar);
                ++kt::sys().cpu[pc.index].other_irqs;
            }
            break;
        }
        case 2: break;                                                 // FIQ: nao usamos
        default: panic(f, "SError (erro assincrono do sistema)", pc);
    }
    --pc.depth;
    return r;
}

extern "C" [[noreturn]] void gira_arm_thread_start(kt::Thread* t) {
    t->entry(t->arg);
    { kt::Guard g; t->st = kt::St::DEAD; }
    kt::yield();
    halt_forever();
}

extern "C" [[noreturn]] void gira_arm_ap_main(uint64_t idx) {
    PerCpu& pc = g_pc[idx];
    if (!gic_cpu_init(pc)) halt_forever();
    timer_start();
    __atomic_store_n(&kt::sys().cpu[idx].online, 1u, __ATOMIC_RELEASE);
    idle_loop(nullptr);
    halt_forever();
}

namespace hal {
// v1.13: vetores proprios ja no inicio do modo nativo. Antes, uma excecao entre o
// ExitBootServices e o threads_start caia nos vetores do firmware (ja sem servicos)
// e a CPU ficava presa em VBAR+0x200 sem nenhuma mensagem. Agora vira panico com
// ESR/ELR/FAR na serial (e na tela, se o compositor ja existir).
void early_traps(const BootInfo& bi) {
    if (bi.boot_mode == BootMode::FIRMWARE && bi.efi_system_table) return;
    if (((SYSREG_RD(CurrentEL) >> 2) & 3) != 1) return;
    if (reinterpret_cast<uint64_t>(gira_arm_vectors) & 0x7FF) return;
    g_img_base = bi.kernel_image_base;
    g_img_size = bi.kernel_image_size;
    PerCpu& pc = g_pc[0];
    pc.self = &pc;
    pc.index = 0;
    pc.mpidr = my_mpidr();
    pc.emerg_top = reinterpret_cast<uint64_t>(&g_emerg[0][EMERG_BYTES]);
    SYSREG_WR(tpidr_el1, reinterpret_cast<uint64_t>(&pc));
    SYSREG_WR(vbar_el1, reinterpret_cast<uint64_t>(gira_arm_vectors));
    asm volatile("isb");
    build_arm64_early(bi);   // antes do heap: as tabelas do firmware podem ser reaproveitadas como RAM livre
}

bool threads_start(const BootInfo& bi) {
    if (bi.boot_mode == BootMode::FIRMWARE && bi.efi_system_table) {
        kstd::strcpy_safe(g_status, "modo firmware: o timer e as interrupcoes sao dos Boot Services do UEFI", sizeof(g_status));
        return false;
    }
    if (!kheap().ready()) return false;
    uint64_t el = (SYSREG_RD(CurrentEL) >> 2) & 3;
    if (el != 1) {
        kstd::strcpy_safe(g_status, "firmware em EL2: multitarefa cooperativa (preempcao so em EL1)", sizeof(g_status));
        return false;
    }
    acpi::GicInfo gi = acpi::madt_gic(bi.acpi_rsdp);
    if (gi.version != 2 && gi.version != 3) {
        kstd::strcpy_safe(g_status, "sem GIC v2/v3 na MADT: multitarefa cooperativa", sizeof(g_status));
        return false;
    }
    if (gi.version == 2 && !gi.gicc) {
        kstd::strcpy_safe(g_status, "GICv2 sem interface de CPU na MADT: multitarefa cooperativa", sizeof(g_status));
        return false;
    }
    if (reinterpret_cast<uint64_t>(gira_arm_vectors) & 0x7FF) {
        kstd::strcpy_safe(g_status, "tabela de vetores fora do alinhamento de 2 KiB: multitarefa cooperativa", sizeof(g_status));
        return false;
    }
    asm volatile("msr daifset, #0xf");
    g_gic_ver = gi.version;
    g_gicd = gi.gicd;
    g_gicc = gi.gicc;
    g_gicr = gi.gicr;
    g_gicr_len = gi.gicr_len;
    g_timer_irq = acpi::gtdt_virtual_timer_gsiv(bi.acpi_rsdp);
    if (g_timer_irq < 16 || g_timer_irq > 31) g_timer_irq = 27;
    g_timer_step = hal::ticks_per_second() / 1000;
    uint16_t boot = acpi::fadt_arm_boot_flags(bi.acpi_rsdp);
    g_psci_hvc = (boot & 2) != 0;
    g_img_base = bi.kernel_image_base;
    g_img_size = bi.kernel_image_size;

    void* raw = kheap().alloc(static_cast<size_t>(NUM_SLOTS) * SLOT_BYTES + 4096, false);
    if (!raw) return false;
    g_slots = reinterpret_cast<uint8_t*>((reinterpret_cast<uint64_t>(raw) + 4095) & ~4095ULL);
    if (!build_arm64_page_tables(bi)) {
        kstd::strcpy_safe(g_status, "falha ao construir tabelas de pagina ARM64 (W^X inativo)", sizeof(g_status));
        return false;
    }

    // CPU 0: SP_EL1 (EL1h), TPIDR, vetores, GIC e timer
    asm volatile("mov x9, sp; msr spsel, #1; mov sp, x9" ::: "x9", "memory");
    PerCpu& pc = g_pc[0];
    pc.self = &pc;
    pc.index = 0;
    pc.mpidr = my_mpidr();
    SYSREG_WR(tpidr_el1, reinterpret_cast<uint64_t>(&pc));
    SYSREG_WR(vbar_el1, reinterpret_cast<uint64_t>(gira_arm_vectors));
    asm volatile("isb");
    gic_dist_init();
    if (!gic_cpu_init(pc)) {
        kstd::strcpy_safe(g_status, "redistribuidor GICv3 desta CPU nao encontrado: multitarefa cooperativa", sizeof(g_status));
        return false;
    }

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
    if (!t0) return false;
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
        kc.apic_id = static_cast<uint32_t>(pc.mpidr & 0xFFFFFF);
        kc.online = 1;
        kc.cur = t0;
        kc.idle = idle0;
        s.ncpu = 1;
        s.window_start = now;
    }
    s.running = true;
    timer_start();
    asm volatile("msr daifclr, #2" ::: "memory");

    if (boot & 1) start_aps(gi);

    char* st = g_status;
    const size_t N = sizeof(g_status);
    st[0] = '\0';
    kstd::strcat_safe(st, "preemptiva, GICv", N);
    kstd::cat_u64(st, g_gic_ver, N);
    kstd::strcat_safe(st, ", timer virtual 1000 Hz (PPI ", N);
    kstd::cat_u64(st, g_timer_irq, N);
    kstd::strcat_safe(st, "), ", N);
    kstd::cat_u64(st, kt::online_cpus(), N);
    kstd::strcat_safe(st, kt::online_cpus() == 1 ? " CPU online" : " CPUs online", N);
    if (boot & 1) kstd::strcat_safe(st, g_psci_hvc ? " (PSCI HVC)" : " (PSCI SMC)", N);
    else kstd::strcat_safe(st, " (sem PSCI na FADT)", N);
    if (g_ap_failed) kstd::strcat_safe(st, " (um nucleo nao respondeu)", N);
    if (g_a64_own_mmu) {
        kstd::strcat_safe(st, ", SIMD q0-q31; TTBR0 proprio (W^X, pag.0, ", N);
        kstd::cat_u64(st, g_a64_guards, N);
        kstd::strcat_safe(st, " guardas de pilha)", N);
    } else {
        kstd::strcat_safe(st, ", SIMD q0-q31; tabelas de pagina do firmware", N);
        if (g_a64_note[0]) { kstd::strcat_safe(st, " (", N); kstd::strcat_safe(st, g_a64_note, N); kstd::strcat_safe(st, ")", N); }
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
        {
            kt::Guard g;
            if (!t.resources || !kt::gone(t)) continue;
            slot = t.slot;
            t.resources = 0;
            if (t.st == kt::St::DEAD) t.st = kt::St::FREE;
        }
        slot_free(slot);
    }
}

void idle() {
    if (kt::available()) kt::sleep_until(0);
    else asm volatile("yield");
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

