#pragma once
// v2.6 / v4.7.1 — Registro de diagnostico do kernel + espelhamento na Caixa-Preta (flightlog).
//
// Tudo o que o kernel manda para a serial (hal::serial_write) tambem cai aqui, com o
// instante (ms desde o boot) no inicio de cada linha — inclusive em maquinas SEM porta
// serial (ex.: Dell Inspiron 5558), onde antes essas mensagens se perdiam. Desde a v4.7.1
// cada linha concluida tambem e classificada e espelhada automaticamente no Flight Recorder
// (kernel/flight_log.hpp), que persiste voo-atual.log e erros-anomalias.log direto para o Windows.
//
// Memoria fixa (sem heap: funciona antes do kernel iniciar o alocador). Quando enche,
// as primeiras 32 KiB (boot) sao preservadas e o restante vira um anel com as mais recentes.
// Trava giratoria com __atomic: pode ser chamado de qualquer nucleo.
#include "../include/types.hpp"
#include "spinlock.hpp"
#include "flight_log.hpp"

namespace diaglog {

constexpr size_t CAP = 192 * 1024;
constexpr size_t KEEP_HEAD = 32 * 1024;     // inicio do boot sempre preservado

struct State {
    char     buf[CAP];
    size_t   len = 0;            // bytes validos em buf (ate CAP)
    size_t   ring_pos = KEEP_HEAD;   // proxima escrita no anel (depois de cheio)
    bool     wrapped = false;
    bool     at_line_start = true;
    uint64_t dropped = 0;        // bytes sobrescritos no anel
    uint64_t isr_dropped = 0;    // [GIRA-30] mensagens descartadas em ISR com lock ocupado
    uint64_t lines = 0;
    uint32_t warn = 0, err = 0;
    uint64_t (*clock_ms)() = nullptr;
    char     cur[240];           // linha corrente (para classificar mesmo quando chega em pedacos)
    size_t   cur_len = 0;
    gira::Spinlock lock{};
};

inline State& st() { static State s; return s; }

inline void set_clock(uint64_t (*fn)()) {
    st().clock_ms = fn;
    flightlog::set_clock_ms(fn);
}

namespace detail {
// [GIRA-30] Lock IRQ-safe delegando a gira::Spinlock / gira::IrqSpinGuard
inline uint64_t lock_irq() { uint64_t fl = gira::irq_save_safe(); st().lock.lock(); return fl; }
inline void unlock_irq(uint64_t fl) { st().lock.unlock(); gira::irq_restore_safe(fl); }
inline void put(char c) {
    State& s = st();
    if (s.len < CAP) { s.buf[s.len++] = c; return; }
    s.wrapped = true;
    s.buf[s.ring_pos++] = c;
    ++s.dropped;
    if (s.ring_pos >= CAP) s.ring_pos = KEEP_HEAD;
}
inline void put_num(uint64_t v, int min_digits) {
    char t[24]; int n = 0;
    do { t[n++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && n < 23);
    while (n < min_digits) t[n++] = '0';
    while (n) put(t[--n]);
}
} // namespace detail

// Nivel da linha: 2 = erro, 1 = aviso, 0 = normal (palavras-chave PT/EN, sem diferenciar caixa).
// "0 erros"/"sem erros" nao contam: o relatorio de testes do GiraOS imprime isso o tempo todo.
inline int level(const char* line, size_t n) {
    auto has = [&](const char* w) {
        size_t wl = 0; while (w[wl]) ++wl;
        for (size_t i = 0; i + wl <= n; ++i) {
            size_t k = 0;
            while (k < wl) { char a = line[i + k]; if (a >= 'a' && a <= 'z') a = static_cast<char>(a - 32); if (a != w[k]) break; ++k; }
            if (k == wl) {
                const bool plural = i + wl < n && (line[i + wl] | 0x20) == 's';   // erros, falhas, errors, fails
                if (plural && i >= 2 && line[i - 1] == ' ' && line[i - 2] == '0' && (i < 3 || line[i - 3] < '0' || line[i - 3] > '9')) continue; // "0 erros"
                if (plural && i >= 4 && (line[i - 4] | 0x20) == 's' && (line[i - 3] | 0x20) == 'e' && (line[i - 2] | 0x20) == 'm' && line[i - 1] == ' ') continue; // "sem erros"
                return true;
            }
        }
        return false;
    };
    if (has("ERRO") || has("FALHA") || has("FALHOU") || has("PANIC") || has("ERROR") || has("FAIL")) return 2;
    if (has("AVISO") || has("WARN") || has("RECUSOU") || has("SEM DRIVER") || has("NAO ENCONTR") || has("TIMEOUT")) return 1;
    return 0;
}

inline volatile uint32_t& panic_flag() { static volatile uint32_t f = 0; return f; }
inline void enter_panic() {
    __atomic_store_n(&panic_flag(), 1u, __ATOMIC_SEQ_CST);
    flightlog::enter_panic();
}

inline void capture(const char* s) {
    if (!s || !*s) return;
    if (__atomic_load_n(&panic_flag(), __ATOMIC_ACQUIRE) != 0u) return; // lock-free em panico (sem self-deadlock)

    // Copia ate 8 linhas completadas para fora do lock antes de espelhar no flightlog
    // (evita qualquer inversao de ordem de locks entre diaglog::lock e flightlog::lock).
    struct Completed { char line[240]; size_t len; int lv; };
    Completed done[8];
    int done_n = 0;

    // [GIRA-30] Em contexto de ISR, nunca gira bloqueando (evita self-deadlock): usa try_lock()
    uint64_t irq_fl = gira::irq_save_safe();
    State& st_ = st();
    if (gira::in_isr_context()) {
        if (!st_.lock.try_lock()) {
            __atomic_fetch_add(&st_.isr_dropped, 1ULL, __ATOMIC_RELAXED);
            gira::irq_restore_safe(irq_fl);
            return;
        }
    } else {
        st_.lock.lock();
    }
    while (*s) {
        if (st_.at_line_start) {
            if (*s == '\r') { ++s; continue; }
            uint64_t ms = st_.clock_ms ? st_.clock_ms() : 0;
            detail::put('[');
            detail::put_num(ms / 1000, 4); detail::put('.'); detail::put_num(ms % 1000, 3);
            detail::put(']'); detail::put(' ');
            st_.at_line_start = false;
            st_.cur_len = 0;
        }
        char c = *s++;
        if (c == '\r') continue;
        // remove sequencias ANSI (ESC [ ... letra) do terminal serial
        if (c == 0x1B) { if (*s == '[') { ++s; while (*s && !((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z'))) ++s; if (*s) ++s; } continue; }
        detail::put(c);
        if (c == '\n') {
            st_.at_line_start = true;
            ++st_.lines;
            int lv = level(st_.cur, st_.cur_len);
            if (lv == 2) ++st_.err; else if (lv == 1) ++st_.warn;
            if (st_.cur_len > 0 && done_n < 8) {
                Completed& d = done[done_n++];
                d.len = st_.cur_len;
                d.lv = lv;
                for (size_t i = 0; i < d.len; ++i) d.line[i] = st_.cur[i];
            }
        } else if (st_.cur_len < sizeof(st_.cur)) st_.cur[st_.cur_len++] = c;
    }
    st_.lock.unlock();
    gira::irq_restore_safe(irq_fl);

    for (int i = 0; i < done_n; ++i) {
        flightlog::ingest_serial_line(done[i].line, done[i].len, done[i].lv);
    }
}

// Copia o registro em ordem cronologica (cabeca + anel desenrolado) para fn(ctx, dados, n).
template <class Fn>
inline void dump(Fn&& fn) {
    gira::IrqSpinGuard guard(st().lock);
    State& s = st();
    if (!s.wrapped) fn(s.buf, s.len);
    else {
        fn(s.buf, KEEP_HEAD);
        static const char gap[] = "\n[... trecho intermediario descartado: registro maior que 192 KiB ...]\n";
        fn(gap, sizeof(gap) - 1);
        fn(s.buf + s.ring_pos, CAP - s.ring_pos);
        fn(s.buf + KEEP_HEAD, s.ring_pos - KEEP_HEAD);
    }
}

inline void reset_for_tests() {
    gira::IrqSpinGuard guard(st().lock);
    State& s = st();
    s.len = 0;
    s.ring_pos = KEEP_HEAD;
    s.wrapped = false;
    s.at_line_start = true;
    s.dropped = 0;
    s.isr_dropped = 0;
    s.lines = 0;
    s.warn = s.err = 0;
    s.cur_len = 0;
}

} // namespace diaglog
