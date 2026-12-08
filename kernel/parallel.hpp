#pragma once
// v1.3: paralelismo de dados nas CPUs do SMP.
//
// par::rows(n, f) divide [0, n) em fatias e chama f(a, b) para cada fatia
// [a, b). Com o nucleo preemptivo (modo nativo, x86_64 ou ARM64) e mais de uma CPU
// online, threads "Paralelo k" (uma por CPU extra, criadas na primeira chamada
// e depois reaproveitadas) pegam fatias ao mesmo tempo que a thread que chamou.
// Sem isso (modo firmware, simulador, 1 CPU, chamada aninhada ou feita
// por outra thread que nao a da interface) tudo roda em serie, na propria thread.
//
// Regras para f, que o chamador tem de cumprir:
//   - so ler dados compartilhados e so escrever no que pertence a [a, b);
//   - nada de kmalloc/kfree (o heap do kernel e exclusivo da thread 0);
//   - nada de estado estatico inicializado na primeira chamada.
// Cumpridas as regras, o resultado e identico ao serial, bit a bit: cada
// linha e calculada pelo mesmo codigo, so que em outra CPU.
//
// Falha isolada: se uma thread ajudante falhar (#PF, #UD...) no meio de uma
// fatia, o nucleo encerra so ela; quem chamou refaz aquela fatia e segue sem
// essa ajudante. Se a falha vier do proprio codigo de f, ela se repete na
// thread da interface e vira panico, que e o mesmo que aconteceria em serie.
#include "kthread.hpp"
#include "cache_sched.hpp"  // [cache-l1l2l3] grain_for_parallel() em for_range
#include "../arch/hal.hpp"

namespace par {

using RangeFn = void (*)(void* ctx, int32_t a, int32_t b);
constexpr int MAX_HELPERS = kt::MAX_CPUS - 1;

struct Job {
    RangeFn fn = nullptr;
    void*   ctx = nullptr;
    int32_t n = 0;
    int32_t grain = 1;
    int64_t next = 0;   // proxima linha livre (atomico; int64 evita overflow)
    int64_t done = 0;   // linhas terminadas (atomico)
};

// Reserva a proxima fatia [a, b). false = nao ha mais.
inline bool take(Job& j, int32_t& a, int32_t& b) {
    int64_t s = __atomic_fetch_add(&j.next, static_cast<int64_t>(j.grain), __ATOMIC_ACQ_REL);
    if (s >= static_cast<int64_t>(j.n)) return false;
    a = static_cast<int32_t>(s);
    int64_t rem = static_cast<int64_t>(j.n) - s;
    b = rem > j.grain ? static_cast<int32_t>(s + j.grain) : j.n;
    return true;
}
inline void finish(Job& j, int32_t a, int32_t b) { __atomic_add_fetch(&j.done, static_cast<int64_t>(b - a), __ATOMIC_ACQ_REL); }
inline bool complete(Job& j) { return __atomic_load_n(&j.done, __ATOMIC_ACQUIRE) >= static_cast<int64_t>(j.n); }

// Executa fatias ate acabarem. *cur guarda o inicio da fatia em andamento
// (-1 = nenhuma) para quem chamou refazer a fatia se esta thread falhar.
inline int32_t run_chunks(Job& j, int32_t* cur) {
    int32_t a = 0, b = 0, rows = 0;
    for (;;) {
        if (cur) __atomic_store_n(cur, -2, __ATOMIC_SEQ_CST); // reserva atomica antes de take()
        if (!take(j, a, b)) {
            if (cur) __atomic_store_n(cur, -1, __ATOMIC_RELEASE);
            break;
        }
        if (cur) __atomic_store_n(cur, a, __ATOMIC_SEQ_CST);
        j.fn(j.ctx, a, b);
        finish(j, a, b);
        if (cur) __atomic_store_n(cur, -1, __ATOMIC_RELEASE);
        rows += b - a;
    }
    return rows;
}

struct Pool {
    alignas(64) uint32_t id[MAX_HELPERS] = {};       // thread de cada ajudante (0 = nenhuma ou perdida)
    alignas(64) int32_t  cur[MAX_HELPERS] = {};      // fatia em andamento (-1 = nenhuma, -2 = reservando)
    alignas(64) uint32_t in_job[MAX_HELPERS] = {};   // 1 = pode estar lendo o Job publicado
    // [S-09] Um CacheAligned por ajudante (128 B cada): o array compacto
    // anterior (alignas(64) no INICIO do array) deixava os contadores de
    // ajudantes diferentes na mesma linha de cache — false sharing a cada
    // chunk. Os arrays id/cur/in_job acima continuam com alignas(64) no
    // inicio: mesmo padrao, mas sao lidos/escritos com atomicas e o custo
    // de trocar todos para CacheAligned (.value em ~12 call-sites) nao
    // foi pago nesta frente; fica como pendencia documentada em CORRECOES.md.
    cache::CacheAligned<uint64_t> rows_by[MAX_HELPERS]{};  // linhas feitas por ajudante (estatistica)
    int      helpers = 0;
    bool     started = false;
    bool     force_serial = false;       // para medir (paralelo teste)
    uint32_t owner = 0;                  // trava: uma chamada paralela por vez
    Job*     job = nullptr;              // publicado pela thread que chamou (atomico)
    uint32_t gen = 0;                    // muda a cada Job publicado
    uint64_t calls = 0, par_calls = 0, rows_main = 0, rows_total = 0, recovered = 0, lost = 0;
};
inline Pool& pool() {
    static Pool p;
    return p;
}

// Laco das threads ajudantes: logo depois de um trabalho ficam 2 ms girando
// com "pause" (os estagios de uma revelacao chegam em sequencia e o proximo
// nao espera); depois dormem tick a tick (1 ms) e, paradas ha mais de 200 ms,
// de 10 em 10 ms (a primeira chamada depois de uma pausa espera ate 10 ms).
inline void helper_main(void* arg) {
    Pool& P = pool();
    const int w = static_cast<int>(reinterpret_cast<uintptr_t>(arg));
    uint32_t seen = __atomic_load_n(&P.gen, __ATOMIC_ACQUIRE);
    uint64_t spin_until = 0, last_work = 0;
    const uint64_t tps = hal::ticks_per_second();
    for (;;) {
        __atomic_store_n(&P.in_job[w], 1u, __ATOMIC_SEQ_CST);
        Job* j = __atomic_load_n(&P.job, __ATOMIC_SEQ_CST);
        uint32_t g = __atomic_load_n(&P.gen, __ATOMIC_SEQ_CST);
        bool ran = false;
        if (j && g != seen) {
            seen = g;
            P.rows_by[w].value += static_cast<uint64_t>(run_chunks(*j, &P.cur[w]));
            ran = true;
        }
        __atomic_store_n(&P.in_job[w], 0u, __ATOMIC_SEQ_CST);
        uint64_t now = hal::read_ticks();
        if (ran) { spin_until = now + tps / 500; last_work = now; }
        if (now < spin_until) hal::cpu_relax();
        else if (now - last_work > tps / 5) kt::sleep_until(now + tps / 100);
        else kt::sleep_until(0);
    }
}

// Cria as ajudantes (uma por CPU extra). So a thread da interface: a criacao
// usa o heap do kernel.
inline void start_helpers() {
    Pool& P = pool();
    if (P.started) return;
    P.started = true;
    uint32_t want = kt::online_cpus();
    want = want > 1 ? want - 1 : 0;
    if (want > static_cast<uint32_t>(MAX_HELPERS)) want = MAX_HELPERS;
    for (uint32_t w = 0; w < want; ++w) {
        P.cur[w] = -1;
        char name[24] = "Paralelo ";
        kstd::cat_u64(name, w + 1, sizeof(name));
        uint32_t id = hal::thread_create(name, helper_main, reinterpret_cast<void*>(static_cast<uintptr_t>(w)), false);
        if (!id) break;
        P.id[P.helpers++] = id;
    }
}

inline bool parallel_available() {
    return kt::available() && kt::online_cpus() > 1 && kt::current_is_main();
}

// Uma ajudante saiu (falhou) no meio de uma fatia: refaz a fatia aqui e para
// de esperar por ela.
inline void recover(Pool& P, Job& j) {
    for (int w = 0; w < P.helpers; ++w) {
        if (!P.id[w] || !kt::is_gone(P.id[w])) continue;
        uint32_t dead_id = P.id[w];
        int32_t a = __atomic_load_n(&P.cur[w], __ATOMIC_SEQ_CST);
        if (a >= 0 && a < j.n) {
            int32_t b = j.n - a > j.grain ? a + j.grain : j.n;
            j.fn(j.ctx, a, b);
            finish(j, a, b);
            ++P.recovered;
        }
        P.cur[w] = -1;
        P.in_job[w] = 0;
        P.id[w] = 0;
        hal::thread_reap();
        kt::forget(dead_id);
        ++P.lost;
    }
}

inline void for_range(int32_t n, RangeFn fn, void* ctx, int32_t min_rows = 16) {
    if (n <= 0) return;
    Pool& P = pool();
    bool par = !P.force_serial && n >= min_rows && parallel_available();
    if (par && !P.started) start_helpers();
    int alive = 0;
    if (par) for (int w = 0; w < P.helpers; ++w) if (P.id[w]) ++alive;
    if (!par || !alive || __atomic_exchange_n(&P.owner, 1u, __ATOMIC_ACQUIRE)) {
        ++P.calls;
        fn(ctx, 0, n);
        return;
    }
    ++P.calls;
    ++P.par_calls;
    Job j;
    j.fn = fn;
    j.ctx = ctx;
    j.n = n;
    int32_t chunks = (alive + 1) * 6;                    // ~6 fatias por CPU: equilibra o fim
    // [cache-l1l2l3, Passo 3 / GAP-01] O grain passa por
    // cache_sched::grain_for_parallel(): a mesma divisao de antes (teto de
    // n/chunks), arredondada para multiplo de linhas de cache e limitada
    // para o trabalho de um worker caber (em grande parte) na L2 dele.
    // elem_bytes = 8 (uma linha de indice de 64 bits): o tamanho real do
    // elemento e do chamador e desconhecido aqui; 8 B e o generico seguro
    // (o arredondamento e por linha de cache, nao por elemento).
    j.grain = cache_sched::grain_for_parallel(n, static_cast<uint32_t>(chunks), 8);
    if (j.grain < 1) j.grain = 1;
    __atomic_store_n(&P.job, &j, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&P.gen, 1u, __ATOMIC_SEQ_CST);
    P.rows_main += static_cast<uint64_t>(run_chunks(j, nullptr));
    uint64_t tps = hal::ticks_per_second();
    uint64_t last = hal::read_ticks();
    while (!complete(j)) {
        hal::cpu_relax();
        uint64_t now = hal::read_ticks();
        if (now - last > tps / 200) { recover(P, j); last = now; }   // a cada ~5 ms
    }
    // Retira o Job (ele vive na pilha desta funcao) e espera quem ainda o le.
    __atomic_store_n(&P.job, static_cast<Job*>(nullptr), __ATOMIC_SEQ_CST);
    for (int w = 0; w < P.helpers; ++w) {
        while (P.id[w] && __atomic_load_n(&P.in_job[w], __ATOMIC_SEQ_CST)) {
            hal::cpu_relax();
            uint64_t now = hal::read_ticks();
            if (now - last > tps / 200) { recover(P, j); last = now; }
        }
    }
    P.rows_total += static_cast<uint64_t>(n);
    __atomic_store_n(&P.owner, 0u, __ATOMIC_RELEASE);
}

template <class F> inline void rows(int32_t n, const F& f, int32_t min_rows = 16) {
    for_range(n, [](void* c, int32_t a, int32_t b) { (*static_cast<const F*>(c))(a, b); },
              const_cast<void*>(static_cast<const void*>(&f)), min_rows);
}

// Fracao das linhas paralelas feitas fora da thread que chamou (x10).
inline uint32_t helper_share_x10() {
    const Pool& P = pool();
    if (!P.rows_total) return 0;
    uint64_t other = P.rows_total > P.rows_main ? P.rows_total - P.rows_main : 0;
    return static_cast<uint32_t>(other * 1000 / P.rows_total);
}

} // namespace par

