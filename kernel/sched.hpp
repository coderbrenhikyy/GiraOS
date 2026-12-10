#pragma once
#include "../include/types.hpp"
#include "../arch/hal.hpp"
#include "kthread.hpp"

// Escalonador v1.3. Com multitarefa preemptiva (modo nativo x86_64/ARM64, kthread.hpp)
// cada worker e uma thread de kernel de verdade: roda em qualquer CPU, e
// interrompido pelo timer a cada 1 ms e nao precisa ceder. Sem preempcao
// (modo firmware, simulador) vale o modelo cooperativo abaixo.
//
// Escalonador cooperativo v0.4.
// A v0.3 era apenas uma tabela com ciclos inventados. Agora:
//  * servicos do kernel (compositor, entrada, ocioso...) recebem a conta de
//    ticks REAIS medidos no laco principal;
//  * tarefas de usuario executam de verdade: cada uma e uma funcao de passo
//    (run-to-yield) com orcamento de tempo, em round-robin;
//  * CPU% por tarefa e calculado a cada janela de 1 s.

enum class TaskState : uint8_t { UNUSED = 0, RUNNING = 1, READY = 2, PAUSED = 3, FAULTED = 4 };
enum class TaskKind  : uint8_t { KERNEL = 0, WORKER = 1 };
// LOOP (laco que nunca cede) e FAULT (provoca uma excecao de proposito) so
// existem com preempcao: sem ela o laco travaria o sistema e a falha o derrubaria.
enum class JobType   : uint8_t { NONE = 0, PRIMES = 1, COLLATZ = 2, HASH = 3, LOOP = 4, FAULT = 5 };
// Tipos de falha do JobType::FAULT (diagnostico do isolamento entre threads).
enum class FaultKind : uint8_t { NONE = 0, DIV0 = 1, UD = 2, GP = 3, NULLPTR = 4, NX = 5, RODATA = 6, STACK = 7 };

struct SovereignTask;
using TaskFn = void (*)(SovereignTask& self, uint64_t deadline);

struct SovereignTask {
    uint32_t  cap_id;
    char      name[24];
    TaskState state;
    TaskKind  kind;
    JobType   job;
    bool      system_critical;
    uint32_t  mem_kb;
    uint32_t  cpu_pct_x10;   // CPU% x10 na ultima janela
    uint64_t  total_ticks;
    uint64_t  window_ticks;
    uint64_t  runs;
    uint64_t  st[4];         // estado do trabalho (progresso); st[3] = argumento (FAULT: tipo)
    TaskFn    fn;
    // v1.3 (preempcao)
    uint32_t  kt_id;         // thread de kernel (0 = cooperativa)
    int32_t   cpu;           // ultima CPU em que rodou
    uint8_t   zombie;        // encerramento pedido, a thread ainda nao saiu da CPU
    uint32_t  fault_vec;     // FAULTED: excecao, RIP e endereco
    uint64_t  fault_rip, fault_addr;
};

namespace jobs {
// Conta primos por divisao de tentativa, retomando de onde parou.
inline void primes(SovereignTask& t, uint64_t deadline) {
    if (t.st[0] < 2) { t.st[0] = 2; t.st[1] = 0; }
    for (int batch = 0;; ++batch) {
        uint64_t n = t.st[0];
        bool prime = n >= 2;
        for (uint64_t d = 2; d * d <= n; ++d) {
            if (n % d == 0) { prime = false; break; }
        }
        if (prime) { ++t.st[1]; t.st[2] = n; }
        t.st[0] = n + 1;
        if ((batch & 7) == 7 && hal::read_ticks() >= deadline) return;
    }
}
// Conjectura de Collatz: maior numero de passos encontrado.
inline void collatz(SovereignTask& t, uint64_t deadline) {
    if (t.st[0] < 1) t.st[0] = 1;
    for (int batch = 0;; ++batch) {
        uint64_t n = t.st[0], steps = 0;
        while (n != 1 && steps < 10000) { n = (n & 1) ? 3 * n + 1 : n >> 1; ++steps; }
        if (steps > t.st[1]) { t.st[1] = steps; t.st[2] = t.st[0]; }
        ++t.st[0];
        if ((batch & 15) == 15 && hal::read_ticks() >= deadline) return;
    }
}
// FNV-1a 64 bits sobre um fluxo sintetico (mede vazao de inteiros).
inline void hash(SovereignTask& t, uint64_t deadline) {
    if (t.st[1] == 0) t.st[1] = 0xCBF29CE484222325ULL;
    for (;;) {
        for (int i = 0; i < 4096; ++i) {
            t.st[1] ^= (t.st[0]++ & 0xFF);
            t.st[1] *= 0x100000001B3ULL;
        }
        t.st[2] += 4096;
        if (hal::read_ticks() >= deadline) return;
    }
}
// Laco que nunca cede a CPU: so a preempcao pelo timer o tira de la.
inline void spin(SovereignTask& t, uint64_t) {
    volatile uint64_t* c = &t.st[0];
    for (;;) *c = *c + 1;
}

#if defined(__x86_64__) || defined(__aarch64__)
[[gnu::noinline]] inline uint64_t deep_recursion(uint64_t n) {
    volatile uint8_t buf[512];
    buf[n & 511] = static_cast<uint8_t>(n);
    if (n > 100000000ULL) return buf[0];
    return deep_recursion(n + 1) + buf[(n * 7) & 511];
}
#endif

// Provoca de proposito a excecao escolhida em st[3]. Se ela nao acontecer (ex.:
// CPU sem NX), st[1] = 1 e a tarefa segue viva: a protecao nao existe ali.
inline void fault(SovereignTask& t, uint64_t) {
#if defined(__x86_64__)
    switch (static_cast<FaultKind>(t.st[3])) {
        case FaultKind::DIV0: asm volatile("xorl %%ecx, %%ecx\n\tdivl %%ecx" ::: "eax", "ecx", "edx", "memory"); break;
        case FaultKind::UD: asm volatile("ud2" ::: "memory"); break;
        case FaultKind::GP: asm volatile("movq (%0), %%rax" :: "r"(0x8000000000000000ULL) : "rax", "memory"); break;
        case FaultKind::NULLPTR: asm volatile("movq (%0), %%rax" :: "r"(0ULL) : "rax", "memory"); break;
        case FaultKind::NX: {
            static uint8_t code[16] = {0xC3};               // "ret" num dado gravavel
            asm volatile("call *%0" :: "r"(code) : "memory");
            break;
        }
        case FaultKind::RODATA: {
            static const char ro[] = "dado somente leitura";
            asm volatile("movb $1, (%0)" :: "r"(ro) : "memory");
            break;
        }
        case FaultKind::STACK: t.st[2] = deep_recursion(0); break;
        default: break;
    }
#elif defined(__aarch64__)
    // ARM64 (etapa K2): as tabelas de pagina sao as do firmware. Divisao inteira
    // por zero nao gera excecao (a arquitetura devolve 0) e o endereco 0 pode
    // estar mapeado (na virt do QEMU e a flash): nesses casos a tarefa segue e
    // o shell mostra "sem falha (protecao ausente)". v1.13: a pilha tem pagina de
    // guarda e os vetores trocam para a pilha de emergencia da CPU no estouro.
    switch (static_cast<FaultKind>(t.st[3])) {
        case FaultKind::DIV0: {
            uint64_t q, z = 0;
            asm volatile("udiv %0, %1, %2" : "=r"(q) : "r"(t.st[3]), "r"(z) : "memory");
            t.st[2] = q;
            break;
        }
        case FaultKind::UD: asm volatile("udf #0" ::: "memory"); break;
        case FaultKind::GP: asm volatile("ldr x9, [%0]" :: "r"(0x8000000000000000ULL) : "x9", "memory"); break;
        case FaultKind::NULLPTR: asm volatile("ldr x9, [%0]" :: "r"(0ULL) : "x9", "memory"); break;
        case FaultKind::NX: {
            static uint32_t code[4] = {0xD65F03C0u};        // "ret" num dado gravavel
            asm volatile("dsb ish; ic ivau, %0; dsb ish; isb; blr %0" :: "r"(code) : "x30", "memory");
            break;
        }
        case FaultKind::RODATA: {
            static const char ro[] = "dado somente leitura";
            asm volatile("mov w9, #1; strb w9, [%0]" :: "r"(ro) : "x9", "memory");
            break;
        }
        case FaultKind::STACK: t.st[2] = deep_recursion(0); break;   // v1.13: guarda + pilha de emergencia
        default: break;
    }
#endif
    t.st[1] = 1;
}
} // namespace jobs

// Corpo das threads de trabalho (modo preemptivo): repete o passo do trabalho
// para sempre; quem decide quando ela sai da CPU e o timer.
inline void worker_entry(void* p) {
    SovereignTask* t = static_cast<SovereignTask*>(p);
    for (;;) {
        uint64_t slice = hal::ticks_per_second() / 100;
        t->fn(*t, hal::read_ticks() + slice);
        __atomic_add_fetch(&t->runs, 1, __ATOMIC_RELAXED);
    }
}

class TaskScheduler {
public:
    static constexpr size_t MAX_TASKS = 32;
    // Indices fixos dos servicos do kernel (contabilidade real).
    enum Service : uint32_t { SVC_IDLE = 0, SVC_COMPOSITOR = 1, SVC_INPUT = 2, SVC_FS = 3, SVC_SHELL = 4, SVC_SCHED = 5, SVC_GIRALINK = 6 };

    void init() {
        memset(tasks_, 0, sizeof(tasks_));
        next_cap_ = 100;
        rr_ = 0;
        spawn_kernel("NucleoOcioso",   64);
        spawn_kernel("CompositorOLED", 4096);
        spawn_kernel("DriverEntrada",  128);
        spawn_kernel("OmniFS_Serv",    256);
        spawn_kernel("GiraShell",      192);
        // [N2] A ordem TEM de seguir o enum Service: indice 5 = SVC_SCHED,
        // indice 6 = SVC_GIRALINK (antes estavam trocados e a contabilidade
        // de CPU do escalonador caia na linha do GiraLink e vice-versa).
        spawn_kernel("Escalonador",    64);
        spawn_kernel("GiraLink",       256);   // v4.5 L1: agente remoto (servico do kernel, nao Ring 3)
    }

    // Tarefas que so existem com preempcao (laco infinito, falha provocada).
    static bool needs_preemption(JobType job) { return job == JobType::LOOP || job == JobType::FAULT; }
    static bool preemptive() { return kt::available(); }

    uint32_t spawn_job(JobType job, const char* name = nullptr, bool start_paused = false, uint64_t arg = 0) {
        TaskFn fn = nullptr;
        const char* def = "Worker";
        switch (job) {
            case JobType::PRIMES:  fn = jobs::primes;  def = "Primos";  break;
            case JobType::COLLATZ: fn = jobs::collatz; def = "Collatz"; break;
            case JobType::HASH:    fn = jobs::hash;    def = "HashFNV"; break;
            case JobType::LOOP:    fn = jobs::spin;    def = "Laco";    break;
            case JobType::FAULT:   fn = jobs::fault;   def = "TesteFalha"; break;
            default: return 0;
        }
        if (needs_preemption(job) && !preemptive()) return 0;
        SovereignTask* t = alloc_slot();
        if (!t) return 0;
        kstd::strcpy_safe(t->name, name ? name : def, sizeof(t->name));
        t->kind = TaskKind::WORKER;
        t->job = job;
        t->state = start_paused ? TaskState::PAUSED : TaskState::READY;
        t->mem_kb = 64;
        t->fn = fn;
        t->st[3] = arg;
        t->cpu = -1;
        if (preemptive()) {
            t->kt_id = hal::thread_create(t->name, worker_entry, t, start_paused);
            if (!t->kt_id) { memset(t, 0, sizeof(SovereignTask)); return 0; }
        }
        return t->cap_id;
    }

    bool terminate(uint32_t cap_id) {
        SovereignTask* t = find(cap_id);
        if (!t || t->system_critical) return false;
        if (t->kt_id) {
            // a thread pode estar rodando em outra CPU: sai no proximo tick dela (<= 1 ms)
            kt::kill(t->kt_id);
            uint64_t until = hal::read_ticks() + hal::ticks_per_second() / 20;
            while (!kt::is_gone(t->kt_id) && hal::read_ticks() < until) hal::cpu_relax();
            if (!kt::is_gone(t->kt_id)) { t->zombie = 1; return true; }   // o roll_window termina a limpeza
            hal::thread_reap();
            kt::forget(t->kt_id);
        }
        memset(t, 0, sizeof(SovereignTask));
        return true;
    }

    bool set_paused(uint32_t cap_id, bool paused) {
        SovereignTask* t = find(cap_id);
        if (!t || t->kind != TaskKind::WORKER || t->state == TaskState::FAULTED || t->zombie) return false;
        if (t->kt_id && !kt::set_paused(t->kt_id, paused)) return false;
        t->state = paused ? TaskState::PAUSED : TaskState::READY;
        return true;
    }

    // Contabiliza ticks reais medidos para um servico do kernel.
    void account(Service svc, uint64_t ticks) {
        if (svc < MAX_TASKS && tasks_[svc].state != TaskState::UNUSED) {
            tasks_[svc].total_ticks += ticks;
            tasks_[svc].window_ticks += ticks;
            ++tasks_[svc].runs;
        }
    }

    // Executa os workers em round-robin dentro do orcamento. Retorna ticks usados.
    uint64_t run_workers(uint64_t budget) {
        uint32_t ready = 0;
        for (auto& t : tasks_) if (t.kind == TaskKind::WORKER && !t.kt_id && (t.state == TaskState::READY || t.state == TaskState::RUNNING)) ++ready;
        if (ready == 0 || budget == 0) return 0;
        uint64_t slice = budget / ready;
        uint64_t start = hal::read_ticks();
        for (size_t k = 0; k < MAX_TASKS; ++k) {
            size_t i = (rr_ + k) % MAX_TASKS;
            SovereignTask& t = tasks_[i];
            if (t.kind != TaskKind::WORKER || !t.fn || t.kt_id) continue;
            if (t.state != TaskState::READY && t.state != TaskState::RUNNING) continue;
            uint64_t t0 = hal::read_ticks();
            t.state = TaskState::RUNNING;
            t.fn(t, t0 + slice);
            t.state = TaskState::READY;
            uint64_t used = hal::read_ticks() - t0;
            t.total_ticks += used;
            t.window_ticks += used;
            ++t.runs;
        }
        rr_ = (rr_ + 1) % MAX_TASKS;
        uint64_t total = hal::read_ticks() - start;
        account(SVC_SCHED, 0);
        return total;
    }

    // Fecha a janela de medicao (normalmente 1 s).
    void roll_window(uint64_t window_total) {
        if (window_total == 0) return;
        if (preemptive()) hal::thread_reap();
        for (auto& t : tasks_) {
            if (t.state == TaskState::UNUSED) continue;
            if (t.kt_id) {
                // workers preemptivos: a contabilidade vem da thread (kt::roll_window ja fechou a janela)
                kt::Thread s;
                if (!kt::snapshot(t.kt_id, s)) { memset(&t, 0, sizeof(t)); continue; }
                t.cpu_pct_x10 = s.cpu_pct_x10;
                t.total_ticks = s.ticks_total;
                t.cpu = s.last_cpu;
                if (s.st == kt::St::FAULTED && t.state != TaskState::FAULTED) {
                    t.state = TaskState::FAULTED;
                    t.fault_vec = s.fault_vec;
                    t.fault_rip = s.fault_rip;
                    t.fault_addr = s.fault_addr;
                }
                if (t.zombie && kt::gone(s)) {
                    hal::thread_reap();
                    kt::forget(t.kt_id);
                    memset(&t, 0, sizeof(t));
                }
                continue;
            }
            uint64_t w = kstd::min_u64(t.window_ticks, window_total);
            t.cpu_pct_x10 = static_cast<uint32_t>((w * 1000) / window_total);
            t.window_ticks = 0;
        }
    }

    struct StressResult { bool ok = false; bool skipped = false; uint32_t ops = 0; };

    // Rajada de criacao/execucao/pausa/destruicao sem vazamento de slots.
    StressResult run_stress_test() {
        StressResult r;
        size_t before = active_count();
        if (MAX_TASKS - before < 2) { r.skipped = true; return r; }
        if (preemptive()) return run_stress_preemptive(before);
        uint64_t tiny = hal::ticks_per_second() / 20000 + 1; // ~50 us
        for (int round = 0; round < 32; ++round) {
            uint32_t a = spawn_job(JobType::PRIMES, "StressA");
            uint32_t b = spawn_job(JobType::HASH, "StressB");
            if (a == 0 || b == 0 || a == b) { terminate(a); terminate(b); return r; }
            if (!set_paused(b, true)) return r;
            run_workers(tiny);
            if (find(b)->runs != 0) return r;          // pausada nao pode executar
            if (find(a)->runs == 0) return r;          // ativa precisa ter executado
            if (!terminate(a) || !terminate(b)) return r;
            r.ops += 6;
        }
        r.ok = (active_count() == before);
        return r;
    }

    // Mesma rajada com threads reais: a pausada nao pode entrar em CPU nenhuma
    // e a ativa precisa ter rodado enquanto a thread da interface dormia.
    StressResult run_stress_preemptive(size_t before) {
        StressResult r;
        for (int round = 0; round < 16; ++round) {
            uint32_t a = spawn_job(JobType::PRIMES, "StressA");
            uint32_t b = spawn_job(JobType::HASH, "StressB", true);
            if (a == 0 || b == 0 || a == b) { terminate(a); terminate(b); return r; }
            uint32_t ka = find(a)->kt_id, kb = find(b)->kt_id;
            kt::sleep_until(hal::read_ticks() + hal::ticks_per_second() / 250);   // 4 ms
            kt::Thread sa, sb;
            bool ok = kt::snapshot(ka, sa) && kt::snapshot(kb, sb) && sb.switches == 0 && sa.switches > 0;
            bool ta = terminate(a);
            bool tb = terminate(b);
            if (!ta || !tb || !ok) return r;
            r.ops += 6;
        }
        hal::thread_reap();
        r.ok = (active_count() == before);
        return r;
    }

    size_t active_count() const {
        size_t c = 0;
        for (const auto& t : tasks_) if (t.state != TaskState::UNUSED) ++c;
        return c;
    }
    size_t worker_count() const {
        size_t c = 0;
        for (const auto& t : tasks_) if (t.state != TaskState::UNUSED && t.kind == TaskKind::WORKER) ++c;
        return c;
    }
    uint64_t total_task_mem_kb() const {
        uint64_t s = 0;
        for (const auto& t : tasks_) if (t.state != TaskState::UNUSED) s += t.mem_kb;
        return s;
    }

    const SovereignTask* tasks() const { return tasks_; }
    SovereignTask* find(uint32_t cap_id) {
        if (cap_id == 0) return nullptr;
        for (auto& t : tasks_) if (t.state != TaskState::UNUSED && t.cap_id == cap_id) return &t;
        return nullptr;
    }

private:
    void spawn_kernel(const char* name, uint32_t mem_kb) {
        SovereignTask* t = alloc_slot();
        if (!t) return;
        kstd::strcpy_safe(t->name, name, sizeof(t->name));
        t->kind = TaskKind::KERNEL;
        t->state = TaskState::RUNNING;
        t->system_critical = true;
        t->mem_kb = mem_kb;
    }

    SovereignTask* alloc_slot() {
        for (auto& t : tasks_) {
            if (t.state == TaskState::UNUSED) {
                memset(&t, 0, sizeof(t));
                t.cap_id = allocate_unique_cap();
                t.state = TaskState::READY;
                return &t;
            }
        }
        return nullptr;
    }

    uint32_t allocate_unique_cap() {
        for (uint32_t tries = 0; tries < 4096; ++tries) {
            uint32_t cand = next_cap_++;
            if (cand < 100 || cand > 999999) { next_cap_ = 100; cand = next_cap_++; }
            bool clash = false;
            for (const auto& t : tasks_) {
                if (t.state != TaskState::UNUSED && t.cap_id == cand) { clash = true; break; }
            }
            if (!clash) return cand;
        }
        return 0;
    }

    SovereignTask tasks_[MAX_TASKS]{};
    uint32_t      next_cap_ = 100;
    uint32_t      rr_ = 0;
};

