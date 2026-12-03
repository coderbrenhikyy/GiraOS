// Testes do nucleo portavel de threads (kernel/kthread.hpp): escolha por
// prioridade, CPU fixa, round-robin, sono, pausa, encerramento, isolamento de
// falha, contabilidade e a regra de nao pegar uma thread que ainda esta saindo
// de outra CPU. A troca de contexto real (x86_64) e testada no QEMU
// (tests/qemu_kernel_test.py); aqui so a logica, com relogio falso.

namespace kthread_t {

uint64_t g_now = 0;
uint32_t g_cpu = 0;
uint64_t fake_now() { return g_now; }
uint32_t fake_cpu() { return g_cpu; }

void reset() {
    memset(static_cast<void*>(&kt::sys()), 0, sizeof(kt::System));
    kt::sys().next_id = 1;
    kt::sys().ncpu = 1;
    g_now = 1000;
    g_cpu = 0;
}

kt::Thread* make(const char* name, uint8_t prio, int8_t pin) {
    kt::Thread* t = kt::alloc_locked(name, prio, pin);
    t->ctx = 0x1000 + t->id;       // "pilha" falsa, so para conferir quem foi escolhida
    t->st = kt::St::READY;
    return t;
}

// Simula o fim da troca no stub: a thread que saiu deixa a CPU.
kt::Thread* tick(uint32_t cpu, kt::Why why = kt::Why::TICK, uint64_t dt = 1000) {
    kt::Thread* prev = kt::sys().cpu[cpu].cur;
    g_now += dt;
    g_cpu = cpu;
    kt::Thread* next = kt::schedule(cpu, prev ? prev->ctx : 0, why);
    if (prev && next != prev) prev->on_cpu = -1;
    return next;
}

void setup_two_cpus(kt::Thread*& t0, kt::Thread*& w1, kt::Thread*& w2) {
    reset();
    kt::System& s = kt::sys();
    s.arch.now = fake_now;
    s.arch.this_cpu = fake_cpu;
    s.ncpu = 2;
    t0 = make("Interface", kt::P_HIGH, 0);
    kt::Thread* i0 = make("Ocioso0", kt::P_IDLE, 0);
    kt::Thread* i1 = make("Ocioso1", kt::P_IDLE, 1);
    t0->st = kt::St::RUNNING; t0->on_cpu = 0;
    i1->st = kt::St::RUNNING; i1->on_cpu = 1;
    s.cpu[0] = {0, 0, 1, t0, i0, 0, 0, 0, 0, 0};
    s.cpu[1] = {1, 1, 1, i1, i1, 0, 0, 0, 0, 0};
    w1 = make("A", kt::P_NORMAL, -1);
    w2 = make("B", kt::P_NORMAL, -1);
    s.running = true;
}

} // namespace kthread_t

void test_kthread() {
    using namespace kthread_t;
    printf("-- Nucleo de threads preemptivas (escolha, sono, pausa, fim, falha, contabilidade)\n");
    kt::Thread *t0, *a, *b;
    setup_two_cpus(t0, a, b);
    kt::System& s = kt::sys();

    // A thread da interface (alta) continua na CPU 0 enquanto quiser rodar.
    CHECK(tick(0) == t0, "kthread: prioridade alta fica na CPU 0 no tick");
    // A CPU 1 pega um worker; a CPU 0 nao pode pegar o mesmo enquanto ele roda la.
    kt::Thread* on1 = tick(1);
    CHECK(on1 == a || on1 == b, "kthread: CPU ociosa pega um worker pronto");
    CHECK(on1->on_cpu == 1 && on1->st == kt::St::RUNNING, "kthread: worker marcado na CPU 1");
    // A interface dorme ate o proximo tick: a CPU 0 roda o OUTRO worker.
    t0->st = kt::St::SLEEPING; t0->wake_at = 0;
    kt::Thread* on0 = tick(0, kt::Why::YIELD);
    CHECK(on0 != on1 && (on0 == a || on0 == b), "kthread: thread em outra CPU nao e escolhida de novo");
    CHECK(t0->st == kt::St::SLEEPING, "kthread: cessao voluntaria nao acorda quem dorme");
    // Proximo tick acorda a interface, que toma a CPU 0 de volta (prioridade).
    CHECK(tick(0) == t0, "kthread: tick acorda a interface e ela preempta o worker");
    CHECK(on0->st == kt::St::READY && on0->on_cpu == -1, "kthread: worker preemptado volta a pronto e sai da CPU");
    // A interface e fixa na CPU 0: mesmo pronta, a CPU 1 nunca a pega.
    for (int i = 0; i < 20; ++i) CHECK(tick(1) != t0, "kthread: thread fixa nao roda em outra CPU");

    // Regra da saida: uma thread pronta que ainda nao deixou a CPU dela (on_cpu != -1)
    // nao pode ser escolhida por outra CPU.
    {
        kt::Thread* c1 = s.cpu[1].cur;
        kt::Thread* other = c1 == a ? b : a;
        other->on_cpu = 3;                  // "ainda saindo" de outra CPU
        t0->st = kt::St::SLEEPING; t0->wake_at = 0;
        kt::Thread* r = tick(0, kt::Why::YIELD);
        CHECK(r != other, "kthread: nao pega thread que ainda esta saindo de outra CPU");
        other->on_cpu = -1;
    }

    // Round-robin justo: 3 workers numa CPU, 300 ticks -> ~100 cada.
    {
        reset();
        s.arch.now = fake_now;
        s.arch.this_cpu = fake_cpu;
        kt::Thread* i0 = make("Ocioso0", kt::P_IDLE, 0);
        i0->st = kt::St::RUNNING; i0->on_cpu = 0;
        s.cpu[0] = {0, 0, 1, i0, i0, 0, 0, 0, 0, 0};
        kt::Thread* w[3] = {make("w0", kt::P_NORMAL, -1), make("w1", kt::P_NORMAL, -1), make("w2", kt::P_NORMAL, -1)};
        s.running = true;
        s.window_start = g_now;
        int count[3] = {0, 0, 0};
        for (int i = 0; i < 300; ++i) {
            kt::Thread* r = tick(0);
            for (int k = 0; k < 3; ++k) if (r == w[k]) ++count[k];
        }
        CHECK(count[0] >= 99 && count[0] <= 101 && count[1] >= 99 && count[1] <= 101 && count[2] >= 99 && count[2] <= 101,
              "kthread: round-robin divide a CPU por igual (3 x ~100 fatias)");
        CHECK(s.cpu[0].ticks == 300, "kthread: ticks contados por CPU");
        tick(0);                                   // fecha a ultima fatia
        kt::roll_window(g_now);
        uint32_t sum = w[0]->cpu_pct_x10 + w[1]->cpu_pct_x10 + w[2]->cpu_pct_x10;
        CHECK(w[0]->cpu_pct_x10 >= 320 && w[0]->cpu_pct_x10 <= 340 && sum >= 990 && sum <= 1000,
              "kthread: CPU% por thread soma ~100% de uma CPU (33,3% cada)");
        CHECK(s.cpu[0].busy_pct_x10 >= 990, "kthread: CPU sem tempo ocioso aparece ~100% ocupada");
        uint64_t total = w[0]->ticks_total + w[1]->ticks_total + w[2]->ticks_total;
        CHECK(total == 300ULL * 1000, "kthread: tempo contabilizado = tempo decorrido (relogio falso)");
    }

    // Regressao: a interface acorda a cada tick e dorme de novo; os dois workers
    // da mesma CPU tem de se revezar (antes o ponteiro unico do round-robin voltava
    // ao comeco a cada escolha da interface e o segundo worker nunca rodava).
    {
        reset();
        s.arch.now = fake_now;
        s.arch.this_cpu = fake_cpu;
        kt::Thread* ui = make("Interface", kt::P_HIGH, 0);
        kt::Thread* i0 = make("Ocioso0", kt::P_IDLE, 0);
        ui->st = kt::St::RUNNING; ui->on_cpu = 0;
        s.cpu[0] = {0, 0, 1, ui, i0, 0, 0, 0, 0, 0};
        kt::Thread* l1 = make("Laco", kt::P_NORMAL, -1);
        kt::Thread* l2 = make("Laco", kt::P_NORMAL, -1);
        s.running = true;
        int n1 = 0, n2 = 0;
        for (int i = 0; i < 200; ++i) {
            CHECK(tick(0) == ui, "kthread: interface acorda e toma a CPU a cada tick");
            ui->st = kt::St::SLEEPING; ui->wake_at = 0;
            kt::Thread* r = tick(0, kt::Why::YIELD, 10);
            if (r == l1) ++n1;
            if (r == l2) ++n2;
        }
        CHECK(n1 == 100 && n2 == 100, "kthread: dois workers se revezam na CPU da interface (100 + 100)");
    }

    // Sono com prazo: nao roda antes da hora; roda depois.
    {
        reset();
        s.arch.now = fake_now;
        s.arch.this_cpu = fake_cpu;
        kt::Thread* i0 = make("Ocioso0", kt::P_IDLE, 0);
        i0->st = kt::St::RUNNING; i0->on_cpu = 0;
        s.cpu[0] = {0, 0, 1, i0, i0, 0, 0, 0, 0, 0};
        kt::Thread* sl = make("dorminhoca", kt::P_NORMAL, -1);
        sl->st = kt::St::SLEEPING;
        sl->wake_at = g_now + 5500;
        s.running = true;
        bool early = false;
        for (int i = 0; i < 5; ++i) if (tick(0) == sl) early = true;
        CHECK(!early && sl->st == kt::St::SLEEPING, "kthread: sono com prazo nao acorda antes da hora");
        CHECK(tick(0) == sl, "kthread: acorda e roda quando o prazo passa");
    }

    // Pausa e encerramento de uma thread que esta rodando em outra CPU.
    {
        setup_two_cpus(t0, a, b);
        kt::Thread* r = tick(1);
        CHECK(r == a || r == b, "kthread: worker na CPU 1");
        CHECK(kt::set_paused(r->id, true) && r->pause_req && r->st == kt::St::RUNNING,
              "kthread: pausar quem roda so pede (sai no proximo tick)");
        kt::Thread* r2 = tick(1);
        CHECK(r->st == kt::St::PAUSED && r2 != r && r->on_cpu == -1, "kthread: no tick a pausada sai da CPU");
        for (int i = 0; i < 10; ++i) { CHECK(tick(1) != r, "kthread: pausada nunca e escolhida"); }
        CHECK(kt::set_paused(r->id, false) && r->st == kt::St::READY, "kthread: retomar volta a pronta");
        // encerrar a que estiver rodando
        kt::Thread* run = s.cpu[1].cur;
        if (run->prio != kt::P_NORMAL) run = tick(1);
        CHECK(run->prio == kt::P_NORMAL, "kthread: ha worker rodando na CPU 1");
        CHECK(kt::kill(run->id) && run->kill_req && !kt::gone(*run), "kthread: encerrar quem roda so pede");
        tick(1);
        CHECK(run->st == kt::St::DEAD && kt::gone(*run), "kthread: no tick ela morre e sai da CPU");
        for (int i = 0; i < 10; ++i) { CHECK(tick(1) != run, "kthread: encerrada nunca volta"); }
        CHECK(!kt::kill(t0->id) && !kt::set_paused(t0->id, true), "kthread: interface (alta) nao pode ser encerrada nem pausada");
        uint32_t rid = run->id;
        run->resources = 0;
        kt::forget(rid);
        CHECK(kt::by_id(rid) == nullptr, "kthread: registro esquecido depois do reap");
    }

    // Falha: worker e isolado; interface e ociosa nao (a arquitetura entra em panico).
    {
        setup_two_cpus(t0, a, b);
        kt::Thread* r = tick(1);
        CHECK(kt::isolate_fault(1, 14, 0xABC, 0, 2) && r->st == kt::St::FAULTED && r->fault_vec == 14 && r->fault_rip == 0xABC,
              "kthread: falha num worker isola so ele (com vetor e RIP)");
        kt::Thread* n = tick(1, kt::Why::FAULT);
        CHECK(n != r && r->on_cpu == -1 && kt::gone(*r) && s.faults == 1, "kthread: CPU segue com outra thread depois da falha");
        for (int i = 0; i < 10; ++i) { CHECK(tick(1) != r, "kthread: thread que falhou nunca volta"); }
        CHECK(!kt::isolate_fault(0, 6, 0, 0, 0) && t0->st != kt::St::FAULTED, "kthread: falha na interface nao e isolavel (panico)");
        s.cpu[1].cur = s.cpu[1].idle;
        CHECK(!kt::isolate_fault(1, 13, 0, 0, 0), "kthread: falha na ociosa nao e isolavel (panico)");
    }

    // Tabela cheia e identificadores.
    {
        reset();
        int made = 0;
        while (kt::alloc_locked("x", kt::P_NORMAL, -1)) ++made;
        CHECK(made == kt::MAX_THREADS, "kthread: tabela aceita exatamente MAX_THREADS registros");
        CHECK(kt::alloc_locked("y", kt::P_NORMAL, -1) == nullptr, "kthread: tabela cheia recusa sem estourar");
    }

    // Spinlock basico (sem concorrencia aqui: so a semantica).
    {
        kt::Spin l;
        l.lock();
        CHECK(l.v == 1, "kthread: spinlock fechado");
        l.unlock();
        CHECK(l.v == 0, "kthread: spinlock aberto");
    }

    reset();   // o simulador segue no modo cooperativo
    CHECK(!kt::available(), "kthread: simulador volta ao modo cooperativo");
}
