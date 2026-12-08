// Testes do nucleo portavel de threads (kernel/kthread.hpp): escolha por
// prioridade, CPU fixa, round-robin, sono, pausa, encerramento, isolamento de
// falha, contabilidade e a regra de nao pegar uma thread que ainda esta saindo
// de outra CPU. A troca de contexto real (x86_64) e testada no QEMU
// (tests/qemu_kernel_test.py); aqui so a logica, com relogio falso.

extern "C" int bridge_run_threads(int n, void (*fn)(void*), void* arg);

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

// ------------------------------------------------------------------ par::rows
namespace par_t {
int32_t g_marks[4096];
void mark(void* ctx, int32_t a, int32_t b) {
    int32_t* m = static_cast<int32_t*>(ctx);
    for (int32_t i = a; i < b; ++i) __atomic_add_fetch(&m[i], 1, __ATOMIC_RELAXED);
}
bool all_once(int32_t n) {
    for (int32_t i = 0; i < n; ++i) if (g_marks[i] != 1) return false;
    return true;
}
struct Conc { par::Job* j; int32_t rows[16]; int32_t idx; };
void conc_worker(void* c) {
    Conc* k = static_cast<Conc*>(c);
    int me = __atomic_fetch_add(&k->idx, 1, __ATOMIC_SEQ_CST);
    k->rows[me] = par::run_chunks(*k->j, nullptr);
}
struct CurSeen { int32_t* cur; bool ok; };
void check_cur(void* ctx, int32_t a, int32_t) {
    CurSeen* c = static_cast<CurSeen*>(ctx);
    if (*c->cur != a) c->ok = false;
}
} // namespace par_t

void test_parallel() {
    using namespace par_t;
    printf("-- Paralelismo de dados (par::rows): fatias, serie sem SMP, concorrencia real, ajudante que falha\n");
    // Sem o nucleo preemptivo (simulador, modo firmware, ARM64) tudo roda em serie, numa chamada.
    {
        int calls = 0;
        int32_t lo = -1, hi = -1;
        par::rows(1000, [&](int32_t a, int32_t b) { ++calls; lo = a; hi = b; });
        CHECK(calls == 1 && lo == 0 && hi == 1000, "par: sem SMP preemptivo roda em serie, uma chamada com [0, n)");
        calls = 0;
        par::rows(0, [&](int32_t, int32_t) { ++calls; });
        CHECK(calls == 0, "par: n = 0 nao chama nada");
    }
    // Fatias intercaladas entre 4 "CPUs", passo a passo: cada linha exatamente uma vez.
    {
        memset(g_marks, 0, sizeof(g_marks));
        par::Job j;
        j.fn = mark; j.ctx = g_marks; j.n = 1001; j.grain = 7;
        int32_t a = 0, b = 0, last_b = 0;
        int turns = 0;
        for (bool any = true; any;) {
            any = false;
            for (int w = 0; w < 4; ++w)
                if (par::take(j, a, b)) { j.fn(j.ctx, a, b); par::finish(j, a, b); last_b = b > last_b ? b : last_b; any = true; ++turns; }
        }
        CHECK(all_once(1001) && par::complete(j), "par: fatias intercaladas cobrem cada linha uma vez");
        CHECK(turns == 143 && last_b == 1001, "par: 1001 linhas em fatias de 7 = 143 fatias, a ultima curta");
        CHECK(!par::take(j, a, b) && !par::take(j, a, b), "par: depois do fim nao ha mais fatias");
    }
    // Concorrencia real: 4 threads POSIX e quem chamou disputam as mesmas fatias.
    for (int rep = 0; rep < 20; ++rep) {
        memset(g_marks, 0, sizeof(g_marks));
        par::Job j;
        j.fn = mark; j.ctx = g_marks; j.n = 4093; j.grain = 3;
        Conc k{&j, {}, 0};
        int made = bridge_run_threads(4, conc_worker, &k);
        int32_t total = par::run_chunks(j, nullptr);
        for (int i = 0; i < made; ++i) total += k.rows[i];
        if (rep == 0) CHECK(made == 4, "par: 4 threads POSIX reais criadas para o teste");
        if (!(total == 4093 && all_once(4093) && par::complete(j))) {
            CHECK(false, "par: concorrencia real perdeu ou repetiu linhas");
            break;
        }
        if (rep == 19) CHECK(true, "par: 20 rodadas com 5 threads reais: cada linha exatamente uma vez");
    }
    // run_chunks expoe a fatia em andamento (para refazer se a ajudante falhar) e limpa no fim.
    {
        int32_t cur = 99;
        CurSeen cs{&cur, true};
        par::Job j;
        j.fn = check_cur; j.ctx = &cs; j.n = 10; j.grain = 4;
        int32_t rows = par::run_chunks(j, &cur);
        CHECK(cs.ok && cur == -1 && rows == 10, "par: fatia em andamento visivel durante a chamada e -1 no fim");
    }
    // Ajudante que falhou no meio de uma fatia: quem chamou refaz so aquela fatia e
    // deixa de esperar por ela; a outra ajudante continua valendo.
    {
        kthread_t::reset();
        kt::System& s = kt::sys();
        s.arch.now = kthread_t::fake_now;
        s.arch.this_cpu = kthread_t::fake_cpu;
        kt::Thread* h1 = kthread_t::make("Paralelo 1", kt::P_NORMAL, -1);
        kt::Thread* h2 = kthread_t::make("Paralelo 2", kt::P_NORMAL, -1);
        h1->st = kt::St::FAULTED;
        h1->on_cpu = -1;
        s.running = true;
        par::Pool& P = par::pool();
        P = par::Pool{};
        P.helpers = 2;
        P.id[0] = h1->id; P.id[1] = h2->id;
        P.cur[0] = 20; P.cur[1] = -1;
        P.in_job[0] = 1;
        memset(g_marks, 0, sizeof(g_marks));
        par::Job j;
        j.fn = mark; j.ctx = g_marks; j.n = 40; j.grain = 10; j.next = 40;
        mark(g_marks, 0, 20); par::finish(j, 0, 20);
        mark(g_marks, 30, 40); par::finish(j, 30, 40);
        CHECK(!par::complete(j), "par: fatia da ajudante que falhou ficou pendente");
        par::recover(P, j);
        CHECK(all_once(40) && par::complete(j), "par: quem chamou refaz a fatia perdida (linhas 20..29) e termina");
        CHECK(P.recovered == 1 && P.lost == 1 && P.id[0] == 0 && P.in_job[0] == 0 && P.id[1] == h2->id,
              "par: a ajudante que falhou sai do grupo; a outra continua");
        par::recover(P, j);
        CHECK(P.recovered == 1 && P.lost == 1, "par: a recuperacao nao se repete");
        P = par::Pool{};
        kthread_t::reset();
    }
    CHECK(!kt::available(), "par: simulador volta ao modo cooperativo");
}

// ------------------------------------------------------------------ thread de entrada
// v1.3: a entrada passou a ser lida por uma thread propria ("Entrada", prioridade
// alta) e entregue a interface pela EventQueue. Aqui: a fila com um produtor e um
// consumidor em threads POSIX reais (nada perdido, repetido ou fora de ordem) e a
// regra de que so a thread registrada como interface conta como "principal".
namespace inq_t {
struct Spsc { EventQueue* q; uint32_t n; int32_t role; uint32_t bad, got, full_spins; };
void spsc_worker(void* p) {
    Spsc* s = static_cast<Spsc*>(p);
    int me = __atomic_fetch_add(&s->role, 1, __ATOMIC_SEQ_CST);
    if (me == 0) {                                   // produtor
        for (uint32_t i = 0; i < s->n; ++i) {
            InputEvent e = make_key(Key::CHAR, 0, i);
            e.dx = static_cast<int32_t>(i * 7u);
            while (!s->q->push(e)) __atomic_add_fetch(&s->full_spins, 1u, __ATOMIC_RELAXED);
        }
    } else {                                         // consumidor
        uint32_t want = 0;
        while (want < s->n) {
            InputEvent e;
            if (!s->q->pop(e)) continue;
            if (e.cp != want || e.dx != static_cast<int32_t>(want * 7u) || e.key != Key::CHAR) ++s->bad;
            ++want;
        }
        s->got = want;
    }
}
} // namespace inq_t

void test_input_thread() {
    using namespace inq_t;
    printf("-- Thread de entrada: EventQueue entre threads reais, prioridade e protecao\n");
    static EventQueue q;                             // 10 KB: fora da pilha
    q.head = 0; q.tail = 0;
    Spsc s{&q, 300000, 0, 0, 0, 0};
    int made = bridge_run_threads(2, spsc_worker, &s);
    CHECK(made == 2, "entrada: produtor e consumidor em 2 threads POSIX reais");
    CHECK(s.got == s.n && s.bad == 0 && q.empty(),
          "entrada: 300000 eventos pela EventQueue entre threads, nenhum perdido, repetido ou fora de ordem");
    // Fila cheia recusa (o produtor decide o que fazer) e volta a aceitar depois de um pop.
    q = EventQueue{};
    uint32_t pushed = 0;
    while (q.push(make_key(Key::CHAR, 0, pushed))) ++pushed;
    InputEvent e;
    CHECK(pushed == EventQueue::CAP - 1 && q.pop(e) && e.cp == 0 && q.push(make_key(Key::ENTER)),
          "entrada: capacidade de 511 eventos; cheia recusa e um pop libera lugar");

    // Thread de sistema de prioridade alta nao e a "principal" (par::rows so divide
    // trabalho quando quem chama e a interface).
    kthread_t::reset();
    kt::System& ks = kt::sys();
    ks.arch.now = kthread_t::fake_now;
    ks.arch.this_cpu = kthread_t::fake_cpu;
    kt::Thread* ui = kthread_t::make("Interface", kt::P_HIGH, 0);
    kt::Thread* in = kthread_t::make("Entrada", kt::P_HIGH, 0);   // como thread_create_system
    ks.main_id = ui->id;
    ks.running = true;
    ks.cpu[0].cur = in;
    bool entrada_main = kt::current_is_main();
    ks.cpu[0].cur = ui;
    bool ui_main = kt::current_is_main();
    CHECK(!entrada_main && ui_main, "entrada: so a thread registrada como interface e a principal");
    CHECK(!kt::kill(in->id) && !kt::set_paused(in->id, true), "entrada: thread de sistema nao pode ser encerrada nem pausada");
    // Com a interface ocupada (READY o tempo todo), a entrada acordada ainda ganha a CPU no tick.
    ui->st = kt::St::RUNNING; ui->on_cpu = 0;
    in->st = kt::St::SLEEPING; in->wake_at = kthread_t::g_now + 1500;
    kt::Thread* i0 = kthread_t::make("Ocioso0", kt::P_IDLE, 0);
    ks.cpu[0].idle = i0;
    kt::Thread* a = kthread_t::tick(0);                 // ainda dormindo
    kt::Thread* b = kthread_t::tick(0);                 // prazo vencido: mesma prioridade, round-robin
    CHECK(a == ui && b == in, "entrada: acorda no prazo e reveza com a interface ocupada");
    // Com 2 CPUs e um worker na CPU 1, a entrada acordada nao o preempta: fica na CPU 0.
    // (Sem CPU fixa ela tomava a CPU do worker, que migrava; no QEMU -smp 4 uma CPU de
    // worker caiu para 86,5 % de ocupacao.)
    {
        kt::Thread *t0, *w1, *w2;
        kthread_t::setup_two_cpus(t0, w1, w2);
        kt::Thread* e = kthread_t::make("Entrada", kt::P_HIGH, 0);
        e->st = kt::St::SLEEPING; e->wake_at = kthread_t::g_now + 1500;
        kt::Thread* c1a = kthread_t::tick(1);           // CPU 1 pega um worker
        kt::Thread* c1b = kthread_t::tick(1);           // prazo vencido: a entrada nao vem para ca
        kt::Thread* c0 = kthread_t::tick(0, kt::Why::TICK, 0);
        CHECK(c1a && c1a->prio == kt::P_NORMAL && c1b && c1b->prio == kt::P_NORMAL && c0 == e,
              "entrada: acordada, roda na CPU 0 e nao preempta o worker da CPU 1");
    }
    kthread_t::reset();
    CHECK(!kt::available(), "entrada: simulador volta ao modo cooperativo");
}

