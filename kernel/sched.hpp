#pragma once
#include "../include/types.hpp"
#include "../arch/hal.hpp"

// Escalonador cooperativo v0.4.
// A v0.3 era apenas uma tabela com ciclos inventados. Agora:
//  * servicos do kernel (compositor, entrada, ocioso...) recebem a conta de
//    ticks REAIS medidos no laco principal;
//  * tarefas de usuario executam de verdade: cada uma e uma funcao de passo
//    (run-to-yield) com orcamento de tempo, em round-robin;
//  * CPU% por tarefa e calculado a cada janela de 1 s.
// Preempcao por interrupcao de timer exige IDT/GIC proprios (roteiro).

enum class TaskState : uint8_t { UNUSED = 0, RUNNING = 1, READY = 2, PAUSED = 3 };
enum class TaskKind  : uint8_t { KERNEL = 0, WORKER = 1 };
enum class JobType   : uint8_t { NONE = 0, PRIMES = 1, COLLATZ = 2, HASH = 3 };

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
    uint64_t  st[4];         // estado do trabalho (progresso)
    TaskFn    fn;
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
} // namespace jobs

class TaskScheduler {
public:
    static constexpr size_t MAX_TASKS = 32;
    // Indices fixos dos servicos do kernel (contabilidade real).
    enum Service : uint32_t { SVC_IDLE = 0, SVC_COMPOSITOR = 1, SVC_INPUT = 2, SVC_FS = 3, SVC_SHELL = 4, SVC_SCHED = 5 };

    void init() {
        memset(tasks_, 0, sizeof(tasks_));
        next_cap_ = 100;
        rr_ = 0;
        spawn_kernel("NucleoOcioso",   64);
        spawn_kernel("CompositorOLED", 4096);
        spawn_kernel("DriverEntrada",  128);
        spawn_kernel("OmniFS_Serv",    256);
        spawn_kernel("GiraShell",      192);
        spawn_kernel("Escalonador",    64);
    }

    uint32_t spawn_job(JobType job, const char* name = nullptr) {
        TaskFn fn = nullptr;
        const char* def = "Worker";
        switch (job) {
            case JobType::PRIMES:  fn = jobs::primes;  def = "Primos";  break;
            case JobType::COLLATZ: fn = jobs::collatz; def = "Collatz"; break;
            case JobType::HASH:    fn = jobs::hash;    def = "HashFNV"; break;
            default: return 0;
        }
        SovereignTask* t = alloc_slot();
        if (!t) return 0;
        kstd::strcpy_safe(t->name, name ? name : def, sizeof(t->name));
        t->kind = TaskKind::WORKER;
        t->job = job;
        t->state = TaskState::READY;
        t->mem_kb = 64;
        t->fn = fn;
        return t->cap_id;
    }

    bool terminate(uint32_t cap_id) {
        SovereignTask* t = find(cap_id);
        if (!t || t->system_critical) return false;
        memset(t, 0, sizeof(SovereignTask));
        return true;
    }

    bool set_paused(uint32_t cap_id, bool paused) {
        SovereignTask* t = find(cap_id);
        if (!t || t->kind != TaskKind::WORKER) return false;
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
        for (auto& t : tasks_) if (t.kind == TaskKind::WORKER && (t.state == TaskState::READY || t.state == TaskState::RUNNING)) ++ready;
        if (ready == 0 || budget == 0) return 0;
        uint64_t slice = budget / ready;
        uint64_t start = hal::read_ticks();
        for (size_t k = 0; k < MAX_TASKS; ++k) {
            size_t i = (rr_ + k) % MAX_TASKS;
            SovereignTask& t = tasks_[i];
            if (t.kind != TaskKind::WORKER || !t.fn) continue;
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
        for (auto& t : tasks_) {
            if (t.state == TaskState::UNUSED) continue;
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
