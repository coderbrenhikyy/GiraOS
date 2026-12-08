#pragma once
#include "../include/types.hpp"
#include "spinlock.hpp"
#include "cache_sched.hpp"  // [cache-l1l2l3] afinidade por grupo L3 em pick_locked

// GiraOS Elite v1.3 — threads de kernel preemptivas (nucleo portavel).
//
// Este arquivo so decide QUEM roda e guarda a contabilidade; a troca de contexto
// em si (salvar registradores, FPU/SSE/AVX, trocar a pilha) e da arquitetura:
// arch/x86_64/kernel_x86.cpp chama schedule() de dentro do tratador de
// interrupcao (timer LAPIC a 1 kHz ou "int" de cessao voluntaria).
//
// Modelo:
//  * thread 0 = laco da interface (kernel_step), prioridade ALTA, fixa na CPU 0;
//    quando nao tem trabalho, dorme ate o proximo tick e as outras rodam;
//  * thread de entrada (hal::input_thread_start), prioridade ALTA, tambem fixa
//    na CPU 0: reveza com a interface e nunca preempta workers de outras CPUs;
//  * workers (tarefas do ps: primos, collatz, hash, laco...) em prioridade
//    NORMAL, em qualquer CPU, em round-robin a cada tick (quantum de 1 ms);
//  * uma thread ociosa por CPU (prioridade OCIOSA, "hlt"), escolhida quando nao
//    ha mais nada; o tempo dela e o tempo ocioso daquela CPU.
//
// Concorrencia: tudo o que muda a tabela passa pelo spinlock "lock" com as
// interrupcoes desligadas (o tratador do timer tambem o pega). Uma thread so
// pode ser escolhida por outra CPU quando on_cpu == -1; quem zera on_cpu e o
// codigo da troca, DEPOIS de sair da pilha dela (ver release_slot()).
//
// Onde nao ha preempcao (modo firmware, ARM64 fora da EL1, simulador) nada
// daqui e iniciado: available() fica falso e o escalonador cooperativo de
// sched.hpp continua como antes.

namespace kt {

constexpr int MAX_THREADS = 48;
constexpr int MAX_CPUS    = 16;

enum class St : uint8_t { FREE = 0, READY, RUNNING, SLEEPING, PAUSED, DEAD, FAULTED };
enum Prio : uint8_t { P_IDLE = 0, P_NORMAL = 1, P_HIGH = 2 };

struct alignas(64) Thread { // [T-28] evita false sharing entre CPUs a 1 kHz
    int32_t   on_cpu;   // CPU em que esta (ou da qual ainda nao saiu); -1 = nenhuma
    uint32_t  id;
    St        st;
    uint8_t   prio;
    int8_t    pin;             // CPU fixa (-1 = qualquer)
    volatile uint8_t kill_req;
    volatile uint8_t pause_req;
    uint8_t   resources;       // 1 = pilha/FPU proprias que o reap() devolve
    uint64_t  ctx;             // ponteiro de pilha salvo (quadro de interrupcao da arquitetura)
    uint8_t*  fpu;             // area XSAVE/FXSAVE (64 alinhada)
    void*     fpu_mem;         // bloco do heap que contem a area (devolvido no reap)
    int32_t   slot;            // fatia de pilha da arquitetura (-1 = pilha do firmware)
    uint8_t   reported;        // falha ja registrada na serial
    uint64_t  stack_lo, stack_hi;
    uint64_t  wake_at;         // SLEEPING: acorda quando now >= wake_at (0 = no proximo tick)
    uint64_t  run_start;       // inicio da fatia atual (ticks do contador)
    uint64_t  ticks_total;
    uint64_t  ticks_window;
    uint64_t  ticks_last;      // ticks da ultima janela fechada
    uint64_t  switches;        // vezes em que entrou numa CPU
    int32_t   last_cpu;
    uint32_t  affinity_skips;  // [cache-l1l2l3, S-04] vezes seguidas em que o
                               // desempate por afinidade pulou esta thread em
                               // favor de outra; zera quando ela roda
    uint32_t  cpu_pct_x10;     // ultima janela (100% = uma CPU inteira)
    // falha isolada (st == FAULTED)
    uint32_t  fault_vec;
    uint64_t  fault_rip, fault_addr, fault_err;
    void    (*entry)(void*);
    void*     arg;
    char      name[24];
};

struct alignas(64) Cpu {
    uint32_t index;
    uint32_t apic_id;
    volatile uint32_t online;
    Thread*  cur;
    Thread*  idle;
    uint64_t ticks;           // interrupcoes de timer atendidas
    uint64_t yields;          // cessoes voluntarias
    uint64_t switches;        // trocas de contexto efetivas
    uint64_t other_irqs;      // vetores sem dono (contados e ignorados)
    uint32_t busy_pct_x10;    // ultima janela (100% - ocioso)
};

using Spin = gira::Spinlock;

// Ganchos da arquitetura (definidos por quem chama init()).
struct Arch {
    uint64_t (*now)() = nullptr;                 // contador monotono (TSC/CNTVCT)
    uint64_t (*irq_save)() = nullptr;            // desliga interrupcoes, devolve o estado anterior
    void     (*irq_restore)(uint64_t) = nullptr;
    void     (*yield)() = nullptr;               // entra no escalonador (int 0x22 no x86)
    uint32_t (*this_cpu)() = nullptr;
};

struct System {
    alignas(64) Spin lock{};
    Arch     arch{};
    bool     running = false;     // preempcao ativa
    uint32_t ncpu = 1;
    uint32_t next_id = 1;
    uint32_t rr[3] = {0, 0, 0};   // ponto de partida do round-robin, um por prioridade
    uint64_t window_start = 0;
    uint64_t faults = 0;          // falhas isoladas desde o boot
    uint32_t main_id = 0;         // thread da interface (0 = ainda nao definida: vale a prioridade)
    Thread   th[MAX_THREADS]{};
    Cpu      cpu[MAX_CPUS]{};
};

inline System& sys() {
    static constinit System s{};
    return s;
}

inline bool available() { return sys().running; }

// Guarda de seção critica (interrupcoes desligadas + spinlock).
struct Guard {
    uint64_t flags;
    Guard() : flags(sys().arch.irq_save ? sys().arch.irq_save() : 0) { sys().lock.lock(); }
    ~Guard() { sys().lock.unlock(); if (sys().arch.irq_restore) sys().arch.irq_restore(flags); }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
};

inline Thread* by_id(uint32_t id) {
    if (!id) return nullptr;
    for (auto& t : sys().th) if (t.st != St::FREE && t.id == id) return &t;
    return nullptr;
}

// ------------------------------------------------------------------ criacao
// Reserva um registro (com o lock). A arquitetura preenche ctx/fpu/pilha e depois
// chama make_ready(). Retorna nullptr se a tabela esta cheia.
inline Thread* alloc_locked(const char* name, uint8_t prio, int8_t pin) {
    System& s = sys();
    for (auto& t : s.th) {
        if (t.st != St::FREE) continue;
        memset(&t, 0, sizeof(t));
        __atomic_store_n(&t.on_cpu, -1, __ATOMIC_RELEASE);
        t.id = s.next_id++;
        if (s.next_id == 0) s.next_id = 1;
        t.prio = prio;
        t.pin = pin;
        t.last_cpu = -1;
        t.st = St::PAUSED;           // invisivel ao escalonador ate make_ready()
        kstd::strcpy_safe(t.name, name ? name : "thread", sizeof(t.name));
        return &t;
    }
    return nullptr;
}

// ------------------------------------------------------------------ escalonamento
// Escolhe a proxima thread para a CPU c. "cur" (a que esta saindo) pode ser
// escolhida de novo mesmo com on_cpu == c. Chamado com o lock.
// O round-robin e por prioridade: a thread da interface (alta) acorda a cada
// tick, e se o ponteiro fosse um so ela o puxaria de volta para o comeco da
// tabela e o segundo worker nunca seria escolhido (defeito achado no QEMU com
// -smp 1 e dois "laco"; teste em tests/kthread_tests.hpp).
inline bool eligible(const Thread& t, uint32_t c, const Thread* cur) {
    if (t.st != St::READY || t.prio == P_IDLE) return false;              // ociosas so como ultimo recurso
    if (__atomic_load_n(&t.on_cpu, __ATOMIC_ACQUIRE) != -1 && &t != cur) return false;                        // ainda saindo de outra CPU
    return t.pin < 0 || static_cast<uint32_t>(t.pin) == c;
}

inline Thread* pick_locked(uint32_t c, Thread* cur, uint64_t now) {
    System& s = sys();
    int top = -1;
    for (auto& t : s.th) {
        if (t.st == St::SLEEPING && t.wake_at && now >= t.wake_at) t.st = St::READY;
        if (eligible(t, c, cur) && t.prio > top) top = t.prio;
    }
    if (top < 0) return s.cpu[c].idle;
    // [cache-l1l2l3, Passo 3 / GAP-01] Afinidade por cache como DESEMPATE
    // LIMITADO, nunca como passada absoluta: uma preferencia absoluta por
    // last_cpu==c re-escolheria a thread que acabou de rodar e mataria o
    // round-robin justo (3 workers numa CPU: a mesma ganhava sempre).
    // Regra: toma os dois primeiros elegiveis da maior prioridade na
    // ordem do round-robin; se o PRIMEIRO rodou por ultimo em outro
    // nucleo/grupo L3 (pontuacao 0: a cache dele esta quente la, nao
    // aqui) e o SEGUNDO rodou por ultimo nesta CPU ou no mesmo grupo L3,
    // escolhe o segundo. Em qualquer outro caso vale o round-robin puro.
    // [S-04] O desempate tem LIMITE: cada vez que uma thread e pulada por
    // afinidade, affinity_skips dela incrementa; com kAffinitySkipLimit
    // pulos seguidos o proximo pick IGNORA a afinidade e devolve o
    // primeiro do round-robin (a thread fria volta a ter CPU). Sem o
    // limite, 2 threads de mesma prioridade (A fria, B quente em c)
    // deixavam A com 0% da CPU c para sempre. Quando a thread escolhida
    // roda, o contador dela zera. O limite e por thread e por CPU: o
    // contador so e lido aqui, no pick desta CPU.
    // Pontuacao do candidato para a CPU c (so para este desempate):
    //   3 = rodou por ultimo em c (L1/L2 quentes);
    //   2 = rodou por ultimo noutra CPU do MESMO grupo L3 que c
    //       (so com topologia detectada e L3 compartilhada);
    //   1 = nunca rodou (sem cache a perder em lugar nenhum);
    //   0 = rodou por ultimo noutra CPU / noutro grupo L3.
    // Threads com pin continuam restritas pelo eligible(); o rr[top] so
    // avanca na thread escolhida. Sem topologia, a pontuacao 2 nao existe
    // e a 3 continua valendo (last_cpu e dado real, nao da cache).
    const uint32_t l3_shared = cache::shared_logical(3);
    const bool use_l3 = s.ncpu > 1 && l3_shared > 1;
    const uint32_t apic_c = s.cpu[c].apic_id;
    auto score = [&](const Thread& t) -> int {
        if (t.last_cpu == static_cast<int32_t>(c)) return 3;
        if (t.last_cpu < 0) return 1;
        if (static_cast<uint32_t>(t.last_cpu) >= kt::MAX_CPUS) return 0;
        // [S-04, nota] So pontua 2 quando o slot da ultima CPU JA
        // INICIOU (last_cpu < ncpu): slots nunca iniciados tem apic_id 0,
        // igual ao do BSP, e dariam score 2 espurio por grupo inventado.
        if (static_cast<uint32_t>(t.last_cpu) >= s.ncpu) return 0;
        if (use_l3 && cache::same_l3_group(s.cpu[static_cast<uint32_t>(t.last_cpu)].apic_id, apic_c, l3_shared)) return 2;
        return 0;
    };
    Thread* first = nullptr;
    Thread* second = nullptr;
    uint32_t first_i = 0, second_i = 0;
    for (int k = 0; k < MAX_THREADS && !second; ++k) {
        uint32_t i = (s.rr[top] + 1 + static_cast<uint32_t>(k)) % MAX_THREADS;
        Thread& t = s.th[i];
        if (t.prio != top || !eligible(t, c, cur)) continue;
        if (!first) { first = &t; first_i = i; }
        else { second = &t; second_i = i; }
    }
    Thread* pick = first;
    uint32_t pick_i = first_i;
    // Limite de afinidade (S-04): com affinity_skips no limite, a
    // thread fria NAO pode ser pulada de novo — o round-robin decide.
    constexpr uint32_t kAffinitySkipLimit = 2;
    if (first && second && score(*first) == 0 && score(*second) > 0 &&
        first->affinity_skips < kAffinitySkipLimit) {
        pick = second;
        pick_i = second_i;
        ++first->affinity_skips;
    }
    if (pick) { pick->affinity_skips = 0; s.rr[top] = pick_i; return pick; }
    return s.cpu[c].idle;
}

inline void account_locked(Thread* t, uint64_t now) {
    if (!t) return;
    if (now > t->run_start) {
        uint64_t d = now - t->run_start;
        t->ticks_total += d;
        t->ticks_window += d;
    }
    t->run_start = now;
}

// Motivo da entrada no escalonador.
enum class Why : uint8_t { TICK, YIELD, FAULT };

// Nucleo da troca: chamado pela arquitetura com as interrupcoes desligadas.
// saved_ctx = ponteiro de pilha do quadro da thread que estava rodando na CPU c.
// Devolve a thread que deve rodar agora (pode ser a mesma). Se for outra, a
// arquitetura precisa liberar a anterior (on_cpu = -1) so depois de sair da
// pilha dela.
inline Thread* schedule(uint32_t c, uint64_t saved_ctx, Why why) {
    System& s = sys();
    s.lock.lock();
    uint64_t now = s.arch.now ? s.arch.now() : 0;
    Cpu& cpu = s.cpu[c];
    Thread* cur = cpu.cur;
    if (why == Why::TICK) {
        ++cpu.ticks;
        // acorda quem dormia "ate o proximo tick"
        for (auto& t : s.th) if (t.st == St::SLEEPING && t.wake_at == 0) t.st = St::READY;
    } else if (why == Why::YIELD) {
        ++cpu.yields;
    }
    if (cur) {
        cur->ctx = saved_ctx;
        account_locked(cur, now);
        if (cur->st == St::RUNNING) {
            if (cur->kill_req) cur->st = St::DEAD;
            else if (cur->pause_req) cur->st = St::PAUSED;
            else cur->st = St::READY;
        }
        else if (cur->st == St::SLEEPING && cur->kill_req) cur->st = St::DEAD;
        if (cur == cpu.idle && cur->st != St::FAULTED) cur->st = St::READY;   // a ociosa nunca morre
    }
    Thread* next = pick_locked(c, cur, now);
    if (!next) next = cur;                     // sem ociosa registrada (nao deveria ocorrer)
    if (next != cur) {
        ++cpu.switches;
        ++next->switches;
    }
    next->st = St::RUNNING;
    __atomic_store_n(&next->on_cpu, static_cast<int32_t>(c), __ATOMIC_RELEASE);
    next->last_cpu = static_cast<int32_t>(c);
    next->run_start = now;
    cpu.cur = next;
    s.lock.unlock();
    return next;
}

// Falha (excecao) na thread atual da CPU c: a thread e isolada (FAULTED) e nunca
// mais roda; o resto do sistema segue. Retorna false se a thread atual nao pode
// ser isolada (thread 0, ociosa ou nenhuma): a arquitetura deve entrar em panico.
inline bool isolate_fault(uint32_t c, uint32_t vec, uint64_t rip, uint64_t addr, uint64_t err) {
    System& s = sys();
    s.lock.lock();
    Thread* cur = s.cpu[c].cur;
    bool ok = cur && cur->prio == P_NORMAL;
    if (ok) {
        cur->st = St::FAULTED;
        cur->fault_vec = vec;
        cur->fault_rip = rip;
        cur->fault_addr = addr;
        cur->fault_err = err;
        ++s.faults;
    }
    s.lock.unlock();
    return ok;
}

// ------------------------------------------------------------------ API para o kernel
inline void yield() { if (available() && sys().arch.yield) sys().arch.yield(); }

// A thread atual dorme ate "deadline" (0 = ate o proximo tick do timer).
inline void sleep_until(uint64_t deadline) {
    if (!available()) return;
    System& s = sys();
    {
        Guard g;
        Thread* cur = s.cpu[s.arch.this_cpu()].cur;
        if (!cur || cur->prio == P_IDLE) return;
        cur->st = St::SLEEPING;
        cur->wake_at = deadline;
    }
    yield();
}

inline uint32_t current_id() {
    if (!available()) return 0;
    Guard g;
    Thread* cur = sys().cpu[sys().arch.this_cpu()].cur;
    return cur ? cur->id : 0;
}

// A thread atual e a da interface (thread 0)? Sem o nucleo preemptivo so
// existe ela. Ha outras threads de prioridade alta (a de entrada), entao vale o
// id registrado pela arquitetura; sem ele, a prioridade.
inline bool current_is_main() {
    if (!available()) return true;
    Guard g;
    Thread* cur = sys().cpu[sys().arch.this_cpu()].cur;
    if (!cur) return false;
    return sys().main_id ? cur->id == sys().main_id : cur->prio == P_HIGH;
}

// Pede o fim da thread; quem roda em outra CPU sai no proximo tick dela.
inline bool kill(uint32_t id) {
    Guard g;
    Thread* t = by_id(id);
    if (!t || t->prio != P_NORMAL) return false;
    switch (t->st) {
        case St::RUNNING: t->kill_req = 1; break;
        case St::READY: case St::SLEEPING: case St::PAUSED: t->st = St::DEAD; break;
        default: break;   // DEAD/FAULTED: ja nao roda
    }
    return true;
}

inline bool set_paused(uint32_t id, bool paused) {
    Guard g;
    Thread* t = by_id(id);
    if (!t || t->prio != P_NORMAL) return false;
    if (paused) {
        if (t->st == St::RUNNING) t->pause_req = 1;
        else if (t->st == St::READY || t->st == St::SLEEPING) t->st = St::PAUSED;
    } else {
        t->pause_req = 0;
        if (t->st == St::PAUSED) t->st = St::READY;
    }
    return t->st != St::DEAD && t->st != St::FAULTED;
}

// Torna visivel ao escalonador uma thread recem-montada pela arquitetura.
inline void make_ready(Thread* t, bool start_paused) {
    Guard g;
    t->st = start_paused ? St::PAUSED : St::READY;
}

// A thread terminou ou falhou e ja saiu de todas as CPUs? (pronta para o reap)
inline bool gone(const Thread& t) {
    return (t.st == St::DEAD || t.st == St::FAULTED) && __atomic_load_n(&t.on_cpu, __ATOMIC_ACQUIRE) == -1;
}

inline bool is_gone(uint32_t id) {
    Guard g;
    Thread* t = by_id(id);
    return !t || gone(*t);
}

// Copia o registro de uma thread (para exibir sem segurar o lock).
inline bool snapshot(uint32_t id, Thread& out) {
    Guard g;
    Thread* t = by_id(id);
    if (!t) return false;
    out = *t;
    return true;
}

// Esquece o registro de uma thread que falhou ou terminou (depois do reap).
inline void forget(uint32_t id) {
    Guard g;
    Thread* t = by_id(id);
    if (t && gone(*t) && !t->resources) t->st = St::FREE;
}

// Fecha a janela de medicao (normalmente 1 s): CPU% por thread e por CPU.
inline void roll_window(uint64_t now) {
    System& s = sys();
    Guard g;
    uint64_t elapsed = now > s.window_start ? now - s.window_start : 0;
    s.window_start = now;
    if (!elapsed) return;
    for (uint32_t c = 0; c < s.ncpu; ++c) {
        Cpu& cpu = s.cpu[c];
        if (cpu.online && cpu.cur && cpu.cur->st == St::RUNNING) account_locked(cpu.cur, now);
    }
    for (auto& t : s.th) {
        if (t.st == St::FREE) continue;
        uint64_t w = t.ticks_window < elapsed ? t.ticks_window : elapsed;
        t.cpu_pct_x10 = static_cast<uint32_t>((w * 1000) / elapsed);
        t.ticks_last = t.ticks_window;
        t.ticks_window = 0;
    }
    for (uint32_t c = 0; c < s.ncpu; ++c) {
        Cpu& cpu = s.cpu[c];
        uint32_t idle = cpu.idle ? cpu.idle->cpu_pct_x10 : 0;
        cpu.busy_pct_x10 = cpu.online ? (idle >= 1000 ? 0 : 1000 - idle) : 0;
    }
}

// CPU% do sistema todo (media das CPUs online), x10.
inline uint32_t system_busy_x10() {
    System& s = sys();
    uint32_t n = 0, sum = 0;
    for (uint32_t c = 0; c < s.ncpu; ++c) if (s.cpu[c].online) { sum += s.cpu[c].busy_pct_x10; ++n; }
    return n ? sum / n : 0;
}

inline uint32_t online_cpus() {
    uint32_t n = 0;
    for (uint32_t c = 0; c < sys().ncpu; ++c) if (sys().cpu[c].online) ++n;
    return n;
}

inline const char* state_name(St st) {
    switch (st) {
        case St::READY: return "PRONTA";
        case St::RUNNING: return "EXECUTANDO";
        case St::SLEEPING: return "DORMINDO";
        case St::PAUSED: return "PAUSADA";
        case St::DEAD: return "ENCERRADA";
        case St::FAULTED: return "FALHOU";
        default: return "LIVRE";
    }
}

inline const char* vector_name(uint32_t v) {
    static constexpr const char* N[32] = {
        "#DE divisao por zero", "#DB depuracao", "NMI", "#BP breakpoint", "#OF overflow", "#BR limite",
        "#UD instrucao invalida", "#NM FPU indisponivel", "#DF falha dupla", "coproc", "#TS TSS invalido",
        "#NP segmento ausente", "#SS pilha", "#GP protecao geral", "#PF falta de pagina", "reservado",
        "#MF x87", "#AC alinhamento", "#MC verificacao de maquina", "#XM SIMD", "#VE virtualizacao",
        "#CP controle de fluxo", "reservado", "reservado", "reservado", "reservado", "reservado",
        "reservado", "#HV", "#VC", "#SX seguranca", "reservado"};
    if (v < 32) return N[v];
    // ARM64: 0x100 + classe da excecao (ESR_EL1.EC)
    switch (v) {
        case 0x100: return "instrucao indefinida (ARM64)";
        case 0x115: return "SVC inesperado (ARM64)";
        case 0x121: return "aborto de instrucao (ARM64)";
        case 0x122: return "PC desalinhado (ARM64)";
        case 0x125: return "aborto de dados (ARM64)";
        case 0x126: return "SP desalinhado (ARM64)";
        case 0x12F: return "SError (ARM64)";
        case 0x13C: return "BRK, armadilha do compilador (ARM64)";
        default: return v >= 0x100 ? "excecao sincrona (ARM64)" : "interrupcao";
    }
}

} // namespace kt

