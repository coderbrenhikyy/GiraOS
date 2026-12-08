// GiraOS Elite - Fase 1, ARCH-01: TSS.rsp[0] por thread (x86_64)
// ---------------------------------------------------------------------------
// Defeito (reproduzido em test_old_rule_aliases_stacks):
//   load_cpu_tables() fazia
//       pc.tss.rsp[0] = (uint64_t)pc.ist_top;
//       pc.tss.ist[0] = (uint64_t)pc.ist_top;
//   ou seja, rsp[0] == ist[0]. A CPU carrega rsp[0] como pilha do kernel em
//   toda transicao Ring 3 -> Ring 0, entao uma interrupcao vinda de Ring 3
//   caia na pilha IST1 — a mesma pilha de #DF/#MC. Uma #DF aninhada nessa
//   situacao nao tem pilha limpa: falha tripla.
//
// Correcao (producao, arch/x86_64/kernel_x86.cpp):
//   * set_kernel_stack(pc, t): pc.tss.rsp[0] = t->stack_hi (pilha kernel
//     dedicada da thread: pilha do slot, ou pilha de boot para a thread 0);
//   * resched() chama set_kernel_stack(pc, next) em toda troca de thread;
//   * threads_start() e gira_ap_main() fixam rsp[0] da thread inicial;
//   * ist[0] continua sendo pc.ist_top e nunca e tocado pela troca.
//
// Este teste e host-only: modela o layout real da TSS (offsets verificados
// com static_assert contra a struct de producao), duas threads com pilhas
// kernel distintas, a regra de troca do resched e a selecao de pilha que a
// CPU faz por vetor (#DF/#MC -> IST1; resto vindo de Ring 3 -> rsp[0]).
// Nao ha QEMU/hardware aqui: boot real continua PENDENTE.
//
// Compilacao:
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti
//       -fsanitize=address,undefined -fno-sanitize-recover=undefined
//       -I. tests/fase1_arch01_test.cpp -o /tmp/fase1_arch01_test && /tmp/fase1_arch01_test

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <initializer_list>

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
// 1. Layout real da TSS (copia fiel de arch/x86_64/kernel_x86.cpp)
// ============================================================================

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
static_assert(__builtin_offsetof(Tss, rsp) == 4, "rsp[0] no offset 4");
static_assert(__builtin_offsetof(Tss, ist) == 36, "ist[0] no offset 36");

// Thread minima: so o que a regra ARCH-01 usa (stack_hi = topo da pilha
// kernel dedicada; em producao: slot_hi do slot, ou boot_stack_ptr p/ t0).
struct Thread {
    const char* name;
    uint64_t    stack_lo;
    uint64_t    stack_hi;
};

struct PerCpu {
    Tss      tss;
    uint8_t* ist_top;   // topo da IST1 (16 KiB), fora das pilhas das threads
};

// --- Regra de producao, espelhada literalmente ---
// set_kernel_stack(): kernel_x86.cpp, chamada por resched() na troca,
// por threads_start() (thread 0) e por gira_ap_main() (ociosa do AP).
void arch01_set_kernel_stack(PerCpu& pc, const Thread* t) {
    if (t && t->stack_hi) pc.tss.rsp[0] = t->stack_hi;
}

// resched(): so atualiza na troca real (next != prev); a thread que continua
// ja tem rsp[0] certo.
uint64_t arch01_resched_switch(PerCpu& pc, const Thread* prev, const Thread* next) {
    if (next != prev) arch01_set_kernel_stack(pc, next);
    return next ? next->stack_hi : 0;   // ctx da proxima (modelo)
}

// --- Selecao de pilha que a CPU faz (Intel SDM Vol. 3, 6.14 / 7.5) ---
// Vetores 8 (#DF) e 18 (#MC) tem IST=1 na IDT de producao (build_idt()).
// Qualquer outra interrupcao/excecao vinda de Ring 3 usa TSS.rsp[0].
uint64_t cpu_stack_for_vector(const PerCpu& pc, uint32_t vec) {
    if (vec == 8 || vec == 18) return pc.tss.ist[0];
    return pc.tss.rsp[0];
}

// Arenas reais (ASan/UBSan validam os acessos): 2 pilhas kernel de 64 KiB
// com pagina de guarda embaixo, e a IST1 de 16 KiB.
constexpr uint64_t STACK_BYTES = 64 * 1024;
constexpr uint64_t IST_BYTES   = 16 * 1024;

alignas(4096) static uint8_t g_stack_a[STACK_BYTES + 4096];
alignas(4096) static uint8_t g_stack_b[STACK_BYTES + 4096];
alignas(4096) static uint8_t g_ist1[IST_BYTES];

Thread make_thread_a() {
    const uint64_t lo = reinterpret_cast<uint64_t>(g_stack_a) + 4096;  // guarda
    return {"Ring3-A", lo, lo + STACK_BYTES};
}
Thread make_thread_b() {
    const uint64_t lo = reinterpret_cast<uint64_t>(g_stack_b) + 4096;  // guarda
    return {"Ring3-B", lo, lo + STACK_BYTES};
}

PerCpu make_pc() {
    PerCpu pc{};
    std::memset(&pc.tss, 0, sizeof(pc.tss));
    pc.tss.iomap = sizeof(Tss);
    pc.ist_top = g_ist1 + IST_BYTES;
    // Estado inicial de producao (load_cpu_tables): fallback pre-thread.
    pc.tss.rsp[0] = reinterpret_cast<uint64_t>(pc.ist_top);
    pc.tss.ist[0] = reinterpret_cast<uint64_t>(pc.ist_top);
    return pc;
}

bool in_range(uint64_t v, uint64_t lo, uint64_t hi) { return v >= lo && v <= hi; }

// Empilha um quadro de interrupcao falso no topo dado e devolve o novo RSP.
uint64_t push_fake_frame(uint64_t top, uint64_t marker) {
    uint64_t* p = reinterpret_cast<uint64_t*>(top - 8 * sizeof(uint64_t));
    for (int i = 0; i < 8; ++i) p[i] = marker + static_cast<uint64_t>(i);
    return reinterpret_cast<uint64_t>(p);
}

// ============================================================================
// 2. Reproducao do defeito (regra antiga)
// ============================================================================

bool test_old_rule_aliases_stacks() {
    // Regra antiga, literal: rsp[0] e ist[0] recebem o mesmo topo.
    PerCpu pc = make_pc();
    CHECK(pc.tss.rsp[0] == pc.tss.ist[0]);
    CHECK(pc.tss.rsp[0] == reinterpret_cast<uint64_t>(pc.ist_top));
    // Consequencia: a pilha que a CPU usaria p/ uma IRQ vinda de Ring 3
    // E a pilha de #DF. Uma #DF nesse momento nao tem pilha limpa.
    const uint64_t irq_stack = cpu_stack_for_vector(pc, 0x20);  // timer, Ring 3
    const uint64_t df_stack  = cpu_stack_for_vector(pc, 8);     // #DF
    CHECK(irq_stack == df_stack);   // <- o defeito: aliased
    // E o quadro da IRQ cairia dentro da IST1:
    CHECK(in_range(irq_stack, reinterpret_cast<uint64_t>(g_ist1),
                   reinterpret_cast<uint64_t>(g_ist1) + IST_BYTES));
    return true;
}

// ============================================================================
// 3. Correcao: rsp[0] por thread
// ============================================================================

bool test_two_threads_distinct_rsp0() {
    Thread a = make_thread_a();
    Thread b = make_thread_b();
    CHECK(a.stack_hi != b.stack_hi);
    CHECK((a.stack_hi & 15ULL) == 0 && (b.stack_hi & 15ULL) == 0);  // alinhado

    PerCpu pc = make_pc();
    const uint64_t ist0_before = pc.tss.ist[0];

    // Primeira troca (resched para A): rsp[0] passa a ser a pilha de A.
    arch01_resched_switch(pc, nullptr, &a);
    CHECK(pc.tss.rsp[0] == a.stack_hi);
    CHECK(pc.tss.rsp[0] != pc.tss.ist[0]);
    CHECK(in_range(pc.tss.rsp[0], a.stack_lo, a.stack_hi));
    CHECK(pc.tss.ist[0] == ist0_before);

    // Troca A -> B: rsp[0] acompanha; IST1 intocada.
    arch01_resched_switch(pc, &a, &b);
    CHECK(pc.tss.rsp[0] == b.stack_hi);
    CHECK(pc.tss.rsp[0] != a.stack_hi);
    CHECK(in_range(pc.tss.rsp[0], b.stack_lo, b.stack_hi));
    CHECK(pc.tss.ist[0] == ist0_before);

    // Volta B -> A: rsp[0] volta a ser a pilha de A.
    arch01_resched_switch(pc, &b, &a);
    CHECK(pc.tss.rsp[0] == a.stack_hi);
    CHECK(pc.tss.ist[0] == ist0_before);
    return true;
}

bool test_ist1_untouched_by_switches() {
    Thread a = make_thread_a();
    Thread b = make_thread_b();
    PerCpu pc = make_pc();

    // IST1 recebe um canario no topo; nenhuma troca pode toca-lo.
    uint64_t* canary = reinterpret_cast<uint64_t*>(pc.ist_top - 8);
    *canary = 0x4953543143414E41ULL;  // "IST1CANA"
    const uint64_t ist0 = pc.tss.ist[0];

    const Thread* cur = nullptr;
    for (int i = 0; i < 100; ++i) {
        const Thread* next = (i % 2 == 0) ? &a : &b;
        arch01_resched_switch(pc, cur, next);
        cur = next;
        CHECK(pc.tss.ist[0] == ist0);
        CHECK(*canary == 0x4953543143414E41ULL);
    }
    // Troca para a mesma thread: rsp[0] e IST1 ficam como estao.
    arch01_resched_switch(pc, cur, cur);
    CHECK(pc.tss.rsp[0] == cur->stack_hi);
    CHECK(pc.tss.ist[0] == ist0);
    CHECK(*canary == 0x4953543143414E41ULL);
    // rsp[1], rsp[2] e ist[1..6] nunca sao usados: continuam zero.
    CHECK(pc.tss.rsp[1] == 0 && pc.tss.rsp[2] == 0);
    for (int i = 1; i < 7; ++i) CHECK(pc.tss.ist[i] == 0);
    return true;
}

bool test_df_mc_use_own_ist() {
    Thread a = make_thread_a();
    Thread b = make_thread_b();
    PerCpu pc = make_pc();
    arch01_resched_switch(pc, nullptr, &a);

    // #DF e #MC usam IST1, nao rsp[0], com qualquer thread atual.
    for (const Thread* t : {&a, &b}) {
        arch01_resched_switch(pc, nullptr, t);  // forca o estado (prev=null)
        CHECK(cpu_stack_for_vector(pc, 8) == reinterpret_cast<uint64_t>(pc.ist_top));
        CHECK(cpu_stack_for_vector(pc, 18) == reinterpret_cast<uint64_t>(pc.ist_top));
        CHECK(cpu_stack_for_vector(pc, 8) != pc.tss.rsp[0]);
        CHECK(cpu_stack_for_vector(pc, 18) != pc.tss.rsp[0]);
    }

    // #DF aninhada: IRQ de Ring 3 ja empilhou um quadro na pilha da thread
    // (rsp[0]); a #DF seguinte cai na IST1, sem tocar nesse quadro.
    arch01_resched_switch(pc, nullptr, &a);
    const uint64_t rsp_after_irq = push_fake_frame(pc.tss.rsp[0], 0x5151515151515100ULL);
    CHECK(in_range(rsp_after_irq, a.stack_lo, a.stack_hi));
    const uint64_t df_sp = push_fake_frame(cpu_stack_for_vector(pc, 8), 0xDFDFDFDFDFDFDF00ULL);
    CHECK(in_range(df_sp, reinterpret_cast<uint64_t>(g_ist1),
                   reinterpret_cast<uint64_t>(g_ist1) + IST_BYTES));
    CHECK(!in_range(df_sp, a.stack_lo, a.stack_hi));
    // O quadro da IRQ sobrevive intacto na pilha da thread.
    const uint64_t* irq_frame = reinterpret_cast<const uint64_t*>(rsp_after_irq);
    for (int i = 0; i < 8; ++i)
        CHECK(irq_frame[i] == 0x5151515151515100ULL + static_cast<uint64_t>(i));
    return true;
}

bool test_ring3_entry_uses_thread_stack() {
    Thread a = make_thread_a();
    Thread b = make_thread_b();
    PerCpu pc = make_pc();

    // Transicao Ring 3 -> Ring 0 (IRQ do timer, syscall, #PF) usa rsp[0]
    // da thread atual — nunca a IST1.
    for (const Thread* t : {&a, &b, &a}) {
        arch01_resched_switch(pc, nullptr, t);
        for (uint32_t vec : {0x20u, 0x80u, 14u, 13u}) {  // timer, syscall, #PF, #GP
            const uint64_t sp = cpu_stack_for_vector(pc, vec);
            CHECK(sp == t->stack_hi);
            CHECK(sp != pc.tss.ist[0]);
            CHECK(in_range(sp, t->stack_lo, t->stack_hi));
        }
        // O quadro da interrupcao cabe na pilha da thread, sem tocar na IST1.
        const uint64_t sp = push_fake_frame(cpu_stack_for_vector(pc, 0x20), 0xAA00ULL);
        CHECK(in_range(sp, t->stack_lo, t->stack_hi));
        CHECK(!in_range(sp, reinterpret_cast<uint64_t>(g_ist1),
                        reinterpret_cast<uint64_t>(g_ist1) + IST_BYTES));
    }
    return true;
}

bool test_set_kernel_stack_guard() {
    Thread a = make_thread_a();
    PerCpu pc = make_pc();
    arch01_resched_switch(pc, nullptr, &a);
    const uint64_t good = pc.tss.rsp[0];

    // Thread nula ou sem pilha (stack_hi == 0) nao corrompe rsp[0].
    arch01_set_kernel_stack(pc, nullptr);
    CHECK(pc.tss.rsp[0] == good);
    Thread no_stack{"sem-pilha", 0, 0};
    arch01_set_kernel_stack(pc, &no_stack);
    CHECK(pc.tss.rsp[0] == good);
    CHECK(pc.tss.ist[0] == reinterpret_cast<uint64_t>(pc.ist_top));
    return true;
}

bool test_tss_layout_offsets() {
    // A regra ARCH-01 depende destes offsets; se a struct mudar, o teste
    // quebra em tempo de compilacao (static_assert acima) e aqui em runtime.
    Tss t{};
    CHECK(reinterpret_cast<uintptr_t>(&t.rsp[0]) - reinterpret_cast<uintptr_t>(&t) == 4);
    CHECK(reinterpret_cast<uintptr_t>(&t.ist[0]) - reinterpret_cast<uintptr_t>(&t) == 36);
    CHECK(sizeof(t) == 104);
    // rsp[0] e ist[0] sao campos distintos: escrever um nao afeta o outro.
    t.rsp[0] = 0x1111111111111111ULL;
    t.ist[0] = 0x2222222222222222ULL;
    CHECK(t.rsp[0] == 0x1111111111111111ULL);
    CHECK(t.ist[0] == 0x2222222222222222ULL);
    return true;
}

} // namespace

int main() {
    std::printf("GiraOS Fase 1 ARCH-01: TSS.rsp[0] por thread (host-only)\n");
    RUN_TEST(test_tss_layout_offsets);
    RUN_TEST(test_old_rule_aliases_stacks);
    RUN_TEST(test_two_threads_distinct_rsp0);
    RUN_TEST(test_ist1_untouched_by_switches);
    RUN_TEST(test_df_mc_use_own_ist);
    RUN_TEST(test_ring3_entry_uses_thread_stack);
    RUN_TEST(test_set_kernel_stack_guard);
    std::printf("ARCH-01: %d/%d testes PASS, %d FAIL\n",
                g_tests_passed, g_tests_run, g_tests_failed);
    return g_tests_failed == 0 ? 0 : 1;
}
