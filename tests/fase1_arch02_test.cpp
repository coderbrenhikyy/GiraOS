// GiraOS Elite - Fase 1, ARCH-02: SP_EL0 preservado em EL1 (ARM64)
// ---------------------------------------------------------------------------
// Defeito (reproduzido em test_old_stub_corrupts_sp_el0):
//   o stub de vetor EL1 (gira_k < 8) usava `msr sp_el0, x0` como rascunho
//   para x0 e nunca restaurava SP_EL0: apos uma excecao tomada em EL1
//   (ex.: IRQ do timer preemptando codigo de kernel), SP_EL0 — o SP do
//   usuario — passava a valer o x0 interrompido. O proximo ERET para EL0
//   usava um SP de usuario corrompido. gira_arm_common tambem nao salvava
//   nem restaurava SP_EL0 no Frame.
//
// Correcao (producao, arch/arm64/kernel_arm64.cpp, so este arquivo):
//   * stub EL1: ponte PAR_EL1 (registrador morto — o kernel nunca executa
//     instrucoes AT*, ninguem le PAR_EL1) + [tpidr_el1+64] (PerCpu.scratch_x0)
//     para x0 e [tpidr_el1+56] (scratch_x1) para x1; SP_EL0 nunca e tocado
//     no stub, e a pilha nao e tocada antes da checagem de estouro;
//   * Frame: 832 -> 848 bytes, campo sp_el0 @832 (+ reserved @840);
//     gira_arm_common salva SP_EL0 em [sp, #832] e o restaura na saida
//     (msr sp_el0, x3), apos `mov sp, x0` — ou seja, do quadro da thread
//     para a qual se esta voltando (troca de thread inclui SP_EL0).
//
// Este teste e host-only: modela o stub + gira_arm_common instrucao por
// instrucao sobre uma CPU simulada (o AArch64 nao executa no host x86_64) e
// audita o artefato real (arch/arm64/kernel_arm64.cpp) por leitura do fonte.
// Nao ha QEMU/hardware aqui: boot real continua PENDENTE.
//
// Compilacao:
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti
//       -fsanitize=address,undefined -fno-sanitize-recover=undefined
//       -I. tests/fase1_arch02_test.cpp -o /tmp/fase1_arch02_test && /tmp/fase1_arch02_test

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_tests_run = 0;
int g_tests_passed = 0;
int g_tests_failed = 0;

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

// ============================================================================
// 1. Layout real do Frame / PerCpu (copia fiel de kernel_arm64.cpp)
// ============================================================================

struct Frame {
    uint64_t x[30];          // x0..x29         @0
    uint64_t lr, sp;         // x30, SP antes   @240
    uint64_t elr, spsr;      //                 @256
    uint64_t kind, esr;      // tipo do vetor   @272
    uint8_t  q[512];         // q0..q31         @288
    uint64_t fpcr, fpsr;     //                 @800
    uint64_t tpidr_el0;      // [T-05]          @816
    uint64_t tpidrro_el0;    // [T-05]          @824
    uint64_t sp_el0;         // [ARCH-02]       @832
    uint64_t reserved;       //                 @840
};
static_assert(sizeof(Frame) == 848, "quadro de 848 bytes (multiplo de 16)");
static_assert(__builtin_offsetof(Frame, elr) == 256, "elr @256");
static_assert(__builtin_offsetof(Frame, q) == 288, "q @288");
static_assert(__builtin_offsetof(Frame, fpcr) == 800, "fpcr @800");
static_assert(__builtin_offsetof(Frame, tpidr_el0) == 816, "tpidr_el0 @816");
static_assert(__builtin_offsetof(Frame, sp_el0) == 832, "sp_el0 @832");

struct PerCpu {
    PerCpu*           self;       // +0
    volatile int32_t* release;    // +8
    uint32_t          index;      // +16
    uint32_t          depth;
    uint64_t          mpidr;
    uint64_t          gicr;
    uint64_t          stk_lo;     // +40
    uint64_t          emerg_top;  // +48
    uint64_t          scratch_x1; // +56
    uint64_t          scratch_x0; // +64 [ARCH-02]
};
static_assert(__builtin_offsetof(PerCpu, release) == 8, "release @8");
static_assert(__builtin_offsetof(PerCpu, stk_lo) == 40, "stk_lo @40");
static_assert(__builtin_offsetof(PerCpu, emerg_top) == 48, "emerg_top @48");
static_assert(__builtin_offsetof(PerCpu, scratch_x1) == 56, "scratch_x1 @56");
static_assert(__builtin_offsetof(PerCpu, scratch_x0) == 64, "scratch_x0 @64");

// ============================================================================
// 2. CPU simulada + arenas
// ============================================================================

struct SimCpu {
    uint64_t x[31]{};       // x0..x30 (x[30] = lr)
    uint64_t sp_el0 = 0;
    uint64_t sp_el1 = 0;    // SP corrente (pilha de kernel, em EL1)
    uint64_t par_el1 = 0;
    uint64_t tpidr_el1 = 0; // &PerCpu
    uint64_t elr_el1 = 0, spsr_el1 = 0, esr_el1 = 0;
    uint64_t tpidr_el0 = 0, tpidrro_el0 = 0;
    uint64_t fpcr = 0, fpsr = 0;
    uint64_t q[32][2]{};
    uint64_t sp_el0_stub_writes = 0; // escritas em SP_EL0 durante o stub (devem ser 0)
    uint64_t sp_el0_exit_writes = 0; // escritas em SP_EL0 na saida do common (devem ser 1)
};

constexpr uint64_t STACK_BYTES = 64 * 1024;
constexpr uint64_t EMERG_BYTES = 16 * 1024;

alignas(16) static uint8_t g_stack_a[STACK_BYTES + 4096]; // guarda de 4 KiB embaixo
alignas(16) static uint8_t g_stack_b[STACK_BYTES + 4096];
alignas(16) static uint8_t g_emerg[EMERG_BYTES];

constexpr uint64_t SP_EL0_A = 0x00007FFFFFFE000ULL; // sentinela: SP de usuario da thread A
constexpr uint64_t SP_EL0_B = 0x00007FFFFFFD000ULL; // sentinela: SP de usuario da thread B
constexpr uint64_t X0_IRQ   = 0xDEADBEEF00001111ULL; // x0 interrompido (distinto das sentinelas)
constexpr uint64_t X1_IRQ   = 0xCAFEBABE22223333ULL;

uint64_t stack_lo(const uint8_t* stack) { return reinterpret_cast<uint64_t>(stack) + 4096; }
uint64_t stack_hi(const uint8_t* stack) { return reinterpret_cast<uint64_t>(stack) + 4096 + STACK_BYTES; }

PerCpu make_pc(const uint8_t* stack, uint64_t stk_lo) {
    PerCpu pc{};
    // self nao e usado pelo modelo (o stub so usa tpidr_el1 como endereco).
    pc.index = 0;
    pc.stk_lo = stk_lo;
    pc.emerg_top = reinterpret_cast<uint64_t>(g_emerg) + EMERG_BYTES;
    pc.scratch_x0 = 0xAAAAAAAAAAAAAAAAULL; // lixo previo: o stub deve sobrescrever
    pc.scratch_x1 = 0xBBBBBBBBBBBBBBBBULL;
    (void)stack;
    return pc;
}

SimCpu make_cpu(uint64_t sp_el0, uint64_t sp_el1, uint64_t x0, uint64_t x1) {
    SimCpu cpu{};
    cpu.sp_el0 = sp_el0;
    cpu.sp_el1 = sp_el1;
    cpu.x[0] = x0;
    cpu.x[1] = x1;
    for (int i = 2; i < 31; ++i)
        cpu.x[i] = 0xA000000000000000ULL | (static_cast<uint64_t>(i) << 32) | (0x1000ULL + static_cast<uint64_t>(i));
    cpu.elr_el1 = 0x00000000F0001000ULL;
    cpu.spsr_el1 = 0x5ULL; // EL1h
    cpu.esr_el1 = 0x96000000ULL;
    cpu.tpidr_el0 = 0x00007FFFFFFF000ULL;
    cpu.tpidrro_el0 = 0x00007FFFFFFE800ULL;
    cpu.fpcr = 0x0ULL;
    cpu.fpsr = 0x0ULL;
    for (int i = 0; i < 32; ++i) { cpu.q[i][0] = 0x1111000011110000ULL + static_cast<uint64_t>(i); cpu.q[i][1] = 0x2222000022220000ULL + static_cast<uint64_t>(i); }
    cpu.par_el1 = 0x504152454C315FULL; // "PAREL1_" — lixo previo; ninguem deve ler
    return cpu;
}

// Quadro suspenso de uma thread (como se ela tivesse sido interrompida antes):
// fica no topo da pilha dela, com os registradores e o SP_EL0 dela.
Frame* build_suspended_frame(uint64_t stack_top, uint64_t sp_el0, uint64_t x0tag) {
    auto* f = reinterpret_cast<Frame*>(stack_top - sizeof(Frame));
    std::memset(f, 0, sizeof(Frame));
    for (int i = 0; i < 30; ++i)
        f->x[i] = 0xB000000000000000ULL | (static_cast<uint64_t>(i) << 32) | x0tag;
    f->lr = 0xB00000000000001EULL;
    f->sp = stack_top;
    f->elr = 0x00000000F0002000ULL;
    f->spsr = 0x0ULL; // EL0t
    f->kind = 8;
    f->esr = 0x56000000ULL;
    for (int i = 0; i < 32; ++i) {
        f->q[i * 16 + 0] = 0x33;
        f->q[i * 16 + 8] = 0x44;
    }
    f->tpidr_el0 = 0x00007FFFFFFF100ULL;
    f->tpidrro_el0 = 0x00007FFFFFFE900ULL;
    f->sp_el0 = sp_el0;
    return f;
}

struct Outcome {
    Frame*   entered_frame = nullptr;
    Frame*   returned_frame = nullptr;
    uint64_t kind_used = 0;
    bool     used_emergency = false;
};

// Modelo fiel do caminho NOVO: stub de vetor + gira_arm_common.
// from_el0=false: stub EL1 (gira_k < 8); true: stub EL0 (gira_k >= 8).
// dispatch_target=nullptr: dispatch devolve o proprio quadro; senao, troca
// de thread para o quadro dado (como resched() devolvendo next->ctx).
Outcome run_exception_new(SimCpu& cpu, uint64_t kind, bool from_el0, Frame* dispatch_target) {
    PerCpu& pc = *reinterpret_cast<PerCpu*>(cpu.tpidr_el1);
    Outcome oc{};
    uint8_t* sp = reinterpret_cast<uint8_t*>(cpu.sp_el1);
    Frame* f = nullptr;
    uint64_t use_kind = kind;
    if (!from_el0) {
        // --- stub EL1 (novo, espelha o asm instrucao por instrucao) ---
        cpu.par_el1 = cpu.x[0];            // msr par_el1, x0
        // mrs x0, tpidr_el1 -> pc (ja resolvido acima)
        pc.scratch_x1 = cpu.x[1];          // str x1, [x0, #56]
        const uint64_t x1 = cpu.par_el1;   // mrs x1, par_el1
        pc.scratch_x0 = x1;                // str x1, [x0, #64]
        const uint64_t stk_lo = pc.stk_lo; // ldr x1, [x0, #40]
        if (stk_lo != 0 && (cpu.sp_el1 - stk_lo) < 848) {
            // caminho de emergencia (kind + 16)
            const uint64_t saved_x1 = pc.scratch_x1; // ldr x1, [x0, #56]
            sp = reinterpret_cast<uint8_t*>(pc.emerg_top); // ldr x0, [x0, #48]; mov sp, x0
            const uint64_t saved_x0 = pc.scratch_x0; // mrs x0, tpidr_el1; ldr x0, [x0, #64]
            sp -= 848;                     // sub sp, sp, #848
            f = reinterpret_cast<Frame*>(sp);
            f->x[0] = saved_x0; f->x[1] = saved_x1; // stp x0, x1, [sp, #0]
            use_kind = kind + 16;
            oc.used_emergency = true;
        } else {
            const uint64_t saved_x1 = pc.scratch_x1; // ldr x1, [x0, #56]
            const uint64_t saved_x0 = pc.scratch_x0; // ldr x0, [x0, #64]
            sp -= 848;
            f = reinterpret_cast<Frame*>(sp);
            f->x[0] = saved_x0; f->x[1] = saved_x1;
        }
    } else {
        // --- stub EL0: a CPU ja trocou para SP_EL1; sem rascunho algum ---
        sp -= 848;                         // sub sp, sp, #848
        f = reinterpret_cast<Frame*>(sp);
        f->x[0] = cpu.x[0]; f->x[1] = cpu.x[1]; // stp x0, x1, [sp, #0]
    }
    oc.entered_frame = f;
    oc.kind_used = use_kind;
    // --- gira_arm_common: save ---
    for (int i = 2; i < 30; ++i) f->x[i] = cpu.x[i];
    f->lr = cpu.x[30];
    f->sp = cpu.sp_el1;                    // add x1, sp, #848; stp x30, x1 (SP antes)
    f->elr = cpu.elr_el1; f->spsr = cpu.spsr_el1;
    f->kind = use_kind; f->esr = cpu.esr_el1;
    std::memcpy(f->q, cpu.q, sizeof(f->q));
    f->fpcr = cpu.fpcr; f->fpsr = cpu.fpsr;
    f->tpidr_el0 = cpu.tpidr_el0; f->tpidrro_el0 = cpu.tpidrro_el0;
    f->sp_el0 = cpu.sp_el0;                // mrs x3, sp_el0; str x3, [sp, #832]
    // --- dispatch (modelo) ---
    Frame* ret = dispatch_target ? dispatch_target : f;
    oc.returned_frame = ret;
    // --- gira_arm_common: exit (mov sp, x0 = ret) ---
    cpu.tpidr_el0 = ret->tpidr_el0; cpu.tpidrro_el0 = ret->tpidrro_el0;
    cpu.sp_el0 = ret->sp_el0;              // ldr x3, [sp, #832]; msr sp_el0, x3
    ++cpu.sp_el0_exit_writes;
    cpu.fpcr = ret->fpcr; cpu.fpsr = ret->fpsr;
    std::memcpy(cpu.q, ret->q, sizeof(cpu.q));
    cpu.elr_el1 = ret->elr; cpu.spsr_el1 = ret->spsr;
    cpu.x[30] = ret->lr;
    for (int i = 2; i < 30; ++i) cpu.x[i] = ret->x[i];
    cpu.x[0] = ret->x[0]; cpu.x[1] = ret->x[1];
    cpu.sp_el1 = reinterpret_cast<uint64_t>(ret) + 848; // add sp, sp, #848
    return oc;
}

// Modelo do caminho ANTIGO (pre-ARCH-02): stub usava `msr sp_el0, x0` como
// rascunho e o common nao salvava/restaurava SP_EL0. So para reproducao.
Outcome run_exception_old(SimCpu& cpu, uint64_t kind) {
    PerCpu& pc = *reinterpret_cast<PerCpu*>(cpu.tpidr_el1);
    Outcome oc{};
    // --- stub EL1 antigo ---
    cpu.sp_el0 = cpu.x[0];                 // msr sp_el0, x0  <- DESTRUI SP_EL0
    ++cpu.sp_el0_stub_writes;
    pc.scratch_x1 = cpu.x[1];              // str x1, [x0, #56]
    uint8_t* sp = reinterpret_cast<uint8_t*>(cpu.sp_el1);
    sp -= 848;
    Frame* f = reinterpret_cast<Frame*>(sp);
    f->x[0] = cpu.sp_el0;                  // mrs x0, sp_el0 (recupera x0...)
    f->x[1] = pc.scratch_x1;               // ...mas SP_EL0 continua com x0
    oc.entered_frame = f;
    oc.kind_used = kind;
    // --- common antigo: salva tudo MENOS sp_el0 ---
    for (int i = 2; i < 30; ++i) f->x[i] = cpu.x[i];
    f->lr = cpu.x[30];
    f->sp = cpu.sp_el1;
    f->elr = cpu.elr_el1; f->spsr = cpu.spsr_el1;
    f->kind = kind; f->esr = cpu.esr_el1;
    std::memcpy(f->q, cpu.q, sizeof(f->q));
    f->fpcr = cpu.fpcr; f->fpsr = cpu.fpsr;
    f->tpidr_el0 = cpu.tpidr_el0; f->tpidrro_el0 = cpu.tpidrro_el0;
    // f->sp_el0 NAO existe no quadro antigo; SP_EL0 nao e salvo nem restaurado.
    oc.returned_frame = f;
    // --- exit antigo: sem msr sp_el0 ---
    cpu.tpidr_el0 = f->tpidr_el0; cpu.tpidrro_el0 = f->tpidrro_el0;
    cpu.fpcr = f->fpcr; cpu.fpsr = f->fpsr;
    std::memcpy(cpu.q, f->q, sizeof(cpu.q));
    cpu.elr_el1 = f->elr; cpu.spsr_el1 = f->spsr;
    cpu.x[30] = f->lr;
    for (int i = 2; i < 30; ++i) cpu.x[i] = f->x[i];
    cpu.x[0] = f->x[0]; cpu.x[1] = f->x[1];
    cpu.sp_el1 = reinterpret_cast<uint64_t>(f) + 848;
    return oc;
}

bool regs_equal(const SimCpu& a, const SimCpu& b) {
    if (std::memcmp(a.x, b.x, sizeof(a.x)) != 0) return false;
    if (std::memcmp(a.q, b.q, sizeof(a.q)) != 0) return false;
    return a.sp_el1 == b.sp_el1 && a.elr_el1 == b.elr_el1 && a.spsr_el1 == b.spsr_el1 &&
           a.esr_el1 == b.esr_el1 && a.tpidr_el0 == b.tpidr_el0 &&
           a.tpidrro_el0 == b.tpidrro_el0 && a.fpcr == b.fpcr && a.fpsr == b.fpsr;
}

// ============================================================================
// 3. Layout
// ============================================================================

bool test_frame_layout() {
    CHECK(sizeof(Frame) == 848);
    CHECK((sizeof(Frame) % 16) == 0);
    CHECK(__builtin_offsetof(Frame, x) == 0);
    CHECK(__builtin_offsetof(Frame, lr) == 240);
    CHECK(__builtin_offsetof(Frame, sp) == 248);
    CHECK(__builtin_offsetof(Frame, elr) == 256);
    CHECK(__builtin_offsetof(Frame, spsr) == 264);
    CHECK(__builtin_offsetof(Frame, kind) == 272);
    CHECK(__builtin_offsetof(Frame, esr) == 280);
    CHECK(__builtin_offsetof(Frame, q) == 288);
    CHECK(__builtin_offsetof(Frame, fpcr) == 800);
    CHECK(__builtin_offsetof(Frame, fpsr) == 808);
    CHECK(__builtin_offsetof(Frame, tpidr_el0) == 816);
    CHECK(__builtin_offsetof(Frame, tpidrro_el0) == 824);
    CHECK(__builtin_offsetof(Frame, sp_el0) == 832);
    CHECK(__builtin_offsetof(Frame, reserved) == 840);
    // sp_el0 e campo distinto: escrever nele nao afeta tpidrro_el0 nem o resto.
    Frame f{};
    f.tpidrro_el0 = 0x1111111111111111ULL;
    f.sp_el0 = SP_EL0_A;
    CHECK(f.tpidrro_el0 == 0x1111111111111111ULL);
    CHECK(f.sp_el0 == SP_EL0_A);
    CHECK(sizeof(PerCpu) == 72);
    CHECK(__builtin_offsetof(PerCpu, scratch_x1) == 56);
    CHECK(__builtin_offsetof(PerCpu, scratch_x0) == 64);
    return true;
}

// ============================================================================
// 4. Reproducao do defeito (stub antigo)
// ============================================================================

bool test_old_stub_corrupts_sp_el0() {
    PerCpu pc = make_pc(g_stack_a, stack_lo(g_stack_a));
    SimCpu cpu = make_cpu(SP_EL0_A, stack_hi(g_stack_a) - 4096, X0_IRQ, X1_IRQ);
    cpu.tpidr_el1 = reinterpret_cast<uint64_t>(&pc);
    const SimCpu before = cpu;

    const Outcome oc = run_exception_old(cpu, 1); // IRQ tomada em EL1
    CHECK(oc.entered_frame != nullptr);
    // O defeito: SP_EL0 passa a valer o x0 interrompido, nao a sentinela.
    CHECK(cpu.sp_el0 == X0_IRQ);
    CHECK(cpu.sp_el0 != SP_EL0_A);
    CHECK(cpu.sp_el0_stub_writes == 1);
    CHECK(cpu.sp_el0_exit_writes == 0); // nada restaura
    // Todo o resto sobrevive (o defeito e so SP_EL0) — por isso era silencioso.
    CHECK(cpu.sp_el1 == before.sp_el1);
    for (int i = 0; i < 31; ++i) CHECK(cpu.x[i] == before.x[i]);
    return true;
}

// ============================================================================
// 5. Correcao: round-trips com o caminho novo
// ============================================================================

bool test_el1_irq_roundtrip_preserves_sp_el0() {
    PerCpu pc = make_pc(g_stack_a, stack_lo(g_stack_a));
    SimCpu cpu = make_cpu(SP_EL0_A, stack_hi(g_stack_a) - 4096, X0_IRQ, X1_IRQ);
    cpu.tpidr_el1 = reinterpret_cast<uint64_t>(&pc);
    const SimCpu before = cpu;
    const uint64_t sp_before = cpu.sp_el1;

    const Outcome oc = run_exception_new(cpu, 1, false, nullptr); // IRQ em EL1
    CHECK(!oc.used_emergency);
    CHECK(oc.kind_used == 1);
    CHECK(oc.entered_frame != nullptr);
    CHECK(oc.returned_frame == oc.entered_frame);
    // SP_EL0 sobrevive a ida e volta, bit a bit.
    CHECK(cpu.sp_el0 == SP_EL0_A);
    CHECK(oc.entered_frame->sp_el0 == SP_EL0_A);
    // O stub nao escreveu em SP_EL0 nenhuma vez; a saida restaurou 1 vez.
    CHECK(cpu.sp_el0_stub_writes == 0);
    CHECK(cpu.sp_el0_exit_writes == 1);
    // Todo o resto do contexto tambem sobrevive.
    CHECK(regs_equal(cpu, before));
    CHECK(cpu.sp_el1 == sp_before);
    CHECK(oc.entered_frame->sp == sp_before);
    // O rascunho foi PAR_EL1 + PerCpu, nao SP_EL0: x0/x1 recuperados intactos.
    CHECK(cpu.x[0] == X0_IRQ && cpu.x[1] == X1_IRQ);
    CHECK(pc.scratch_x0 == X0_IRQ && pc.scratch_x1 == X1_IRQ);
    CHECK(cpu.par_el1 == X0_IRQ);

    // Sub-caso: SP_EL0 == 0 (thread de kernel sem EL0) tambem sobrevive.
    SimCpu cpu0 = make_cpu(0, stack_hi(g_stack_a) - 8192, X0_IRQ, X1_IRQ);
    cpu0.tpidr_el1 = reinterpret_cast<uint64_t>(&pc);
    const Outcome oc0 = run_exception_new(cpu0, 1, false, nullptr);
    CHECK(!oc0.used_emergency);
    CHECK(cpu0.sp_el0 == 0);
    CHECK(oc0.entered_frame->sp_el0 == 0);
    CHECK(cpu0.sp_el0_stub_writes == 0);
    CHECK(cpu0.sp_el0_exit_writes == 1);
    CHECK(cpu0.x[0] == X0_IRQ && cpu0.x[1] == X1_IRQ);
    return true;
}

bool test_el1_sync_emergency_stack_roundtrip() {
    PerCpu pc = make_pc(g_stack_a, stack_lo(g_stack_a));
    // Pilha quase no fim: so 100 bytes acima da guarda (< 848) -> emergencia.
    SimCpu cpu = make_cpu(SP_EL0_A, stack_lo(g_stack_a) + 100, X0_IRQ, X1_IRQ);
    cpu.tpidr_el1 = reinterpret_cast<uint64_t>(&pc);
    Frame* frame_b = build_suspended_frame(stack_hi(g_stack_b), SP_EL0_B, 0x77);
    const uint64_t emerg_lo = reinterpret_cast<uint64_t>(g_emerg);
    const uint64_t emerg_hi = emerg_lo + EMERG_BYTES;

    // Dispatch modela isolate_fault + resched: troca para a thread B.
    const Outcome oc = run_exception_new(cpu, 0, false, frame_b);
    CHECK(oc.used_emergency);
    CHECK(oc.kind_used == 16); // tipo ganha +16 na pilha de emergencia
    CHECK(oc.entered_frame != nullptr);
    // O quadro foi para a pilha de emergencia, nao para a guarda.
    const uint64_t faddr = reinterpret_cast<uint64_t>(oc.entered_frame);
    CHECK(faddr >= emerg_lo && faddr + sizeof(Frame) <= emerg_hi);
    // O quadro da thread A guarda o SP_EL0 dela intacto (suspensao limpa).
    CHECK(oc.entered_frame->sp_el0 == SP_EL0_A);
    CHECK(oc.entered_frame->x[0] == X0_IRQ && oc.entered_frame->x[1] == X1_IRQ);
    // A saida restaura o contexto da thread B, incluindo o SP_EL0 dela.
    CHECK(cpu.sp_el0 == SP_EL0_B);
    CHECK(cpu.sp_el1 == stack_hi(g_stack_b)); // SP da thread B restaurado
    CHECK(cpu.x[0] == (0xB000000000000000ULL | 0x77ULL));
    CHECK(cpu.sp_el0_stub_writes == 0);
    CHECK(cpu.sp_el0_exit_writes == 1);
    return true;
}

bool test_el0_svc_roundtrip_preserves_sp_el0() {
    PerCpu pc = make_pc(g_stack_a, stack_lo(g_stack_a));
    SimCpu cpu = make_cpu(SP_EL0_A, stack_hi(g_stack_a) - 4096, X0_IRQ, X1_IRQ);
    cpu.tpidr_el1 = reinterpret_cast<uint64_t>(&pc);
    const SimCpu before = cpu;
    const uint64_t par_before = cpu.par_el1;

    const Outcome oc = run_exception_new(cpu, 8, true, nullptr); // SVC vindo de EL0
    CHECK(!oc.used_emergency);
    CHECK(oc.kind_used == 8);
    CHECK(cpu.sp_el0 == SP_EL0_A);
    CHECK(oc.entered_frame->sp_el0 == SP_EL0_A);
    CHECK(cpu.sp_el0_stub_writes == 0);
    CHECK(cpu.sp_el0_exit_writes == 1);
    CHECK(regs_equal(cpu, before));
    // O caminho EL0 nao usa rascunho nenhum: PAR_EL1 e scratch intactos.
    CHECK(cpu.par_el1 == par_before);
    CHECK(pc.scratch_x0 == 0xAAAAAAAAAAAAAAAAULL);
    CHECK(pc.scratch_x1 == 0xBBBBBBBBBBBBBBBBULL);
    return true;
}

bool test_thread_switch_restores_next_sp_el0() {
    PerCpu pc = make_pc(g_stack_a, stack_lo(g_stack_a));
    SimCpu cpu = make_cpu(SP_EL0_A, stack_hi(g_stack_a) - 4096, X0_IRQ, X1_IRQ);
    cpu.tpidr_el1 = reinterpret_cast<uint64_t>(&pc);
    Frame* frame_b = build_suspended_frame(stack_hi(g_stack_b), SP_EL0_B, 0x55);

    // IRQ em EL1 + resched A -> B.
    const Outcome oc = run_exception_new(cpu, 1, false, frame_b);
    CHECK(!oc.used_emergency);
    CHECK(oc.returned_frame == frame_b);
    // Vivo: contexto da thread B, incluindo o SP_EL0 dela.
    CHECK(cpu.sp_el0 == SP_EL0_B);
    CHECK(cpu.sp_el1 == stack_hi(g_stack_b));
    CHECK(cpu.x[0] == (0xB000000000000000ULL | 0x55ULL));
    CHECK(cpu.elr_el1 == 0x00000000F0002000ULL);
    // Suspenso: o quadro da thread A continua com o SP_EL0 dela intacto.
    CHECK(oc.entered_frame->sp_el0 == SP_EL0_A);
    CHECK(oc.entered_frame->x[0] == X0_IRQ && oc.entered_frame->x[1] == X1_IRQ);
    CHECK(cpu.sp_el0_stub_writes == 0);
    CHECK(cpu.sp_el0_exit_writes == 1);

    // Volta B -> A: um segundo round-trip restaura o SP_EL0 de A.
    SimCpu cpu2 = make_cpu(SP_EL0_B, stack_hi(g_stack_b) - 4096, 0x1234000056780000ULL, 0x8765000043210000ULL);
    cpu2.tpidr_el1 = reinterpret_cast<uint64_t>(&pc);
    const Outcome oc2 = run_exception_new(cpu2, 1, false, oc.entered_frame);
    CHECK(cpu2.sp_el0 == SP_EL0_A);
    CHECK(cpu2.sp_el1 == stack_hi(g_stack_a) - 4096);
    CHECK(cpu2.x[0] == X0_IRQ && cpu2.x[1] == X1_IRQ);
    CHECK(oc2.returned_frame == oc.entered_frame);
    return true;
}

// ============================================================================
// 6. Auditoria estatica do artefato real (arch/arm64/kernel_arm64.cpp)
// ============================================================================

bool read_file(const char* path, char* buf, size_t cap, size_t& out_len) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    out_len = std::fread(buf, 1, cap - 1, f);
    std::fclose(f);
    buf[out_len] = '\0';
    return out_len > 0 && out_len < cap - 1;
}

bool contains(const char* hay, const char* needle) { return std::strstr(hay, needle) != nullptr; }

size_t count_sub(const char* hay, const char* needle) {
    size_t n = 0;
    const size_t len = std::strlen(needle);
    const char* p = hay;
    while ((p = std::strstr(p, needle)) != nullptr) { ++n; p += len; }
    return n;
}

alignas(16) static char g_src[1024 * 1024];

bool test_source_audit_arch02() {
    // Localiza o fonte real a partir de __FILE__ (compilado como
    // `g++ -I. tests/fase1_arch02_test.cpp` a partir de src/).
    std::string dir = __FILE__;
    const size_t slash = dir.rfind('/');
    if (slash != std::string::npos) dir = dir.substr(0, slash);
    else dir = ".";
    const std::string c0 = dir + "/../arch/arm64/kernel_arm64.cpp";
    const std::string c1 = "arch/arm64/kernel_arm64.cpp";
    size_t len = 0;
    const char* used = nullptr;
    if (read_file(c0.c_str(), g_src, sizeof(g_src), len)) used = c0.c_str();
    else if (read_file(c1.c_str(), g_src, sizeof(g_src), len)) used = c1.c_str();
    CHECK(used != nullptr);
    std::printf("  [audit] fonte: %s (%zu bytes)\n", used, len);

    // (a) O rascunho antigo sumiu; a ponte PAR_EL1 esta la.
    CHECK(!contains(g_src, "msr sp_el0, x0"));
    CHECK(!contains(g_src, "mrs x0, sp_el0"));
    CHECK(contains(g_src, "msr par_el1, x0"));
    CHECK(contains(g_src, "mrs x1, par_el1"));
    // (b) SP_EL0 so e escrito pelo restore do Frame, uma unica vez.
    CHECK(count_sub(g_src, "msr sp_el0") == 1);
    CHECK(contains(g_src, "msr sp_el0, x3"));
    // (c) Save/restore de SP_EL0 no Frame (@832).
    CHECK(contains(g_src, "mrs x3, sp_el0"));
    CHECK(contains(g_src, "str x3, [sp, #832]"));
    CHECK(contains(g_src, "ldr x3, [sp, #832]"));
    // (d) Frame 848 com sp_el0 @832; scratch_x0 em [tpidr+64].
    CHECK(contains(g_src, "sizeof(Frame) == 848"));
    CHECK(contains(g_src, "sp_el0) == 832"));
    CHECK(contains(g_src, "scratch_x0"));
    CHECK(contains(g_src, "str x1, [x0, #64]"));
    CHECK(contains(g_src, "ldr x0, [x0, #64]"));
    // (e) Nenhum imediato #832 de tamanho de quadro restou; todos sao #848.
    CHECK(!contains(g_src, "cmp x1, #832"));
    CHECK(!contains(g_src, "sub sp, sp, #832"));
    CHECK(!contains(g_src, "add x1, sp, #832"));
    CHECK(!contains(g_src, "add sp, sp, #832"));
    CHECK(contains(g_src, "cmp x1, #848"));
    CHECK(contains(g_src, "add x1, sp, #848"));
    CHECK(contains(g_src, "add sp, sp, #848"));
    CHECK(count_sub(g_src, "sub sp, sp, #848") == 3);
    return true;
}

} // namespace

int main() {
    std::printf("GiraOS Fase 1 ARCH-02: SP_EL0 preservado em EL1 (host-only)\n");
    RUN_TEST(test_frame_layout);
    RUN_TEST(test_old_stub_corrupts_sp_el0);
    RUN_TEST(test_el1_irq_roundtrip_preserves_sp_el0);
    RUN_TEST(test_el1_sync_emergency_stack_roundtrip);
    RUN_TEST(test_el0_svc_roundtrip_preserves_sp_el0);
    RUN_TEST(test_thread_switch_restores_next_sp_el0);
    RUN_TEST(test_source_audit_arch02);
    std::printf("ARCH-02: %d/%d testes PASS, %d FAIL\n",
                g_tests_passed, g_tests_run, g_tests_failed);
    return g_tests_failed == 0 ? 0 : 1;
}
