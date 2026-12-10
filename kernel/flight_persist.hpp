#pragma once
// GiraOS Elite v4.7.1 — Persistencia Automatica da Caixa-Preta para Leitura no Windows.
//
// Grava automaticamente (sem precisar rodar comando manual no Terminal):
//   1. Particao "GiraOS Data" (FAT32, visivel direto no Windows Explorer como GIRAOS_DATA):
//        GiraOS-Logs/voo-atual.log        -> log completo deste boot (boot -> cliques -> agora)
//        GiraOS-Logs/voo-anterior.log     -> copia preservada do boot anterior (sobrevive a travamentos!)
//        GiraOS-Logs/erros-anomalias.log  -> triagem rapida so com erros, avisos, anomalias de UI e stalls
//   2. Volume de boot (ESP compartilhada com Windows -> EFI/GiraOS/logs/, ou pendrive -> GiraOS-Logs/):
//        mesmo conjunto de arquivos, funcionando tambem no modo firmware UEFI (via hal::write_boot_file).
//
// Quando grava automaticamente:
//   - Ao final do boot (kernel_init), assim que o armazenamento FAT32 monta;
//   - A cada 5 segundos no laco principal (kernel_step) quando houver eventos novos;
//   - Em ate 1 segundo apos qualquer ERROR, ANOMALY ou FAULT isolada;
//   - Imediatamente antes de reboot() e shutdown();
//   - Melhor esforco em kernel_panic_screen() se o volume FAT32 nativo estiver montado.

#include "flight_log.hpp"

namespace flightlog {

constexpr uint64_t PERIODIC_FLUSH_MS = 5000ULL;  // grava a cada 5 s se houver novidades
constexpr uint64_t URGENT_DEBOUNCE_MS = 1000ULL; // debounce de 1 s para rajadas de erro
constexpr size_t   EXPORT_CAP = MAIN_CAP + PANIC_CAP + 2048;

struct PersistResult {
    bool   attempted = false;
    bool   data_ok   = false;
    bool   boot_ok   = false;
    bool   rotated   = false;
    size_t full_bytes = 0;
    size_t prob_bytes = 0;
};

// Backend abstrato de persistencia (producao usa FAT32/HAL; testes injetam disco em memoria).
struct PersistBackend {
    void* ctx = nullptr;
    bool (*mkdir_data)(void* ctx, const char* dir) = nullptr;
    bool (*exists_data)(void* ctx, const char* path) = nullptr;
    bool (*read_data)(void* ctx, const char* path, void* out, size_t cap, size_t& out_len) = nullptr;
    bool (*write_data)(void* ctx, const char* path, const void* data, size_t len) = nullptr;

    bool (*mkdir_boot)(void* ctx, const char* dir) = nullptr;
    bool (*write_boot)(void* ctx, const char* path, const void* data, size_t len) = nullptr;
    bool (*is_shared_esp)(void* ctx) = nullptr;
    void (*flush_block)(void* ctx) = nullptr;
};

namespace persist_detail {

struct ExportArea {
    char     full_buf[EXPORT_CAP];
    char     prob_buf[PROBLEM_CAP + PANIC_CAP + 2048];
    volatile uint32_t busy = 0;
    PersistBackend backend{};
};

inline ExportArea& area() noexcept {
    static ExportArea a{};
    return a;
}

inline void ensure_dirs(bool (*mk)(void*, const char*), void* ctx, const char* dir) noexcept {
    if (!mk || !dir || !*dir) return;
    char part[96];
    size_t plen = 0;
    for (const char* p = dir;; ++p) {
        if (*p == '/' || *p == '\0') {
            if (plen > 0) {
                part[plen] = '\0';
                mk(ctx, part);
            }
            if (*p == '\0') break;
        }
        if (plen + 1 < sizeof(part)) part[plen++] = *p;
    }
}

inline void join_path(char* out, size_t cap, const char* dir, const char* file) noexcept {
    size_t n = 0;
    auto push = [&](const char* s) {
        while (s && *s && n + 1 < cap) out[n++] = *s++;
    };
    push(dir);
    if (n > 0 && out[n - 1] != '/' && n + 1 < cap) out[n++] = '/';
    push(file);
    if (cap) out[n] = '\0';
}

} // namespace persist_detail

inline void register_persist_backend(const PersistBackend& b) noexcept {
    persist_detail::area().backend = b;
}

inline PersistResult flush_now(const char* reason, bool force_rotate_check = false) noexcept {
    PersistResult r{};
    auto& a = persist_detail::area();
    if (__atomic_exchange_n(&a.busy, 1u, __ATOMIC_ACQ_REL) != 0u) return r;

    const PersistBackend& b = a.backend;
    if (!b.write_data && !b.write_boot) {
        __atomic_store_n(&a.busy, 0u, __ATOMIC_RELEASE);
        return r;
    }

    r.attempted = true;
    State& s = st();

    // 1. Rotacao unica no inicio do boot: preserva voo-atual.log -> voo-anterior.log
    if ((force_rotate_check || !s.rotated_once) && b.exists_data && b.read_data && b.write_data) {
        persist_detail::ensure_dirs(b.mkdir_data, b.ctx, "GiraOS-Logs");
        if (b.exists_data(b.ctx, "GiraOS-Logs/voo-atual.log")) {
            size_t prev_len = 0;
            if (b.read_data(b.ctx, "GiraOS-Logs/voo-atual.log", a.full_buf, EXPORT_CAP, prev_len) && prev_len > 0) {
                if (b.write_data(b.ctx, "GiraOS-Logs/voo-anterior.log", a.full_buf, prev_len)) {
                    r.rotated = true;
                }
            }
        }
        s.rotated_once = true;
    }

    // 2. Serializa o registro completo e o arquivo de triagem de problemas (sem heap)
    size_t full_n = 0;
    dump_full([&](const char* data, size_t n) {
        if (!data || !n) return;
        size_t take = (full_n + n <= EXPORT_CAP) ? n : (EXPORT_CAP - full_n);
        for (size_t i = 0; i < take; ++i) a.full_buf[full_n + i] = data[i];
        full_n += take;
    });
    r.full_bytes = full_n;

    size_t prob_n = 0;
    const size_t prob_cap = sizeof(a.prob_buf);
    dump_problems([&](const char* data, size_t n) {
        if (!data || !n) return;
        size_t take = (prob_n + n <= prob_cap) ? n : (prob_cap - prob_n);
        for (size_t i = 0; i < take; ++i) a.prob_buf[prob_n + i] = data[i];
        prob_n += take;
    });
    r.prob_bytes = prob_n;

    // 3. Destino primario: particao FAT32 "GiraOS Data" (visivel no Windows Explorer)
    if (b.write_data) {
        persist_detail::ensure_dirs(b.mkdir_data, b.ctx, "GiraOS-Logs");
        bool ok1 = b.write_data(b.ctx, "GiraOS-Logs/voo-atual.log", a.full_buf, full_n);
        bool ok2 = b.write_data(b.ctx, "GiraOS-Logs/erros-anomalias.log", a.prob_buf, prob_n);
        r.data_ok = ok1 && ok2;
    }

    // 4. Destino secundario / espelho: volume de boot (ESP do Windows ou pendrive Live)
    if (b.write_boot) {
        const bool esp = b.is_shared_esp ? b.is_shared_esp(b.ctx) : false;
        const char* dir = esp ? "EFI/GiraOS/logs" : "GiraOS-Logs";
        persist_detail::ensure_dirs(b.mkdir_boot, b.ctx, dir);
        char p_full[96], p_prob[96];
        persist_detail::join_path(p_full, sizeof(p_full), dir, "voo-atual.log");
        persist_detail::join_path(p_prob, sizeof(p_prob), dir, "erros-anomalias.log");
        bool ok1 = b.write_boot(b.ctx, p_full, a.full_buf, full_n);
        bool ok2 = b.write_boot(b.ctx, p_prob, a.prob_buf, prob_n);
        r.boot_ok = ok1 && ok2;
    }

    if ((r.data_ok || r.boot_ok) && b.flush_block) {
        b.flush_block(b.ctx);
    }

    // Atualiza estatisticas sem entrar em loop de log
    if (!in_panic()) {
        gira::IrqSpinGuard guard(s.lock);
        if (r.data_ok || r.boot_ok) {
            ++s.stats.flushes_ok;
            s.stats.last_flush_ms = s.clock_ms ? s.clock_ms() : 0ULL;
            s.stats.last_flush_seq = s.stats.seq;
            s.dirty = false;
            s.urgent_flush = false;
        } else {
            ++s.stats.flushes_fail;
        }
    }
    (void)reason;
    __atomic_store_n(&a.busy, 0u, __ATOMIC_RELEASE);
    return r;
}

// Chamado periodicamente (ex.: 1x/s no kernel_step): grava a cada 5 s se dirty ou em 1 s se urgente.
inline PersistResult persist_tick(uint64_t cur_ms) noexcept {
    State& s = st();
    if (in_panic()) return PersistResult{};
    bool need = false;
    const char* why = "periodico";
    {
        gira::IrqSpinGuard guard(s.lock);
        if (!s.boot_flushed) {
            need = true;
            why = "boot";
        } else if (s.urgent_flush && (cur_ms - s.last_urgent_ms >= URGENT_DEBOUNCE_MS || s.last_urgent_ms == 0)) {
            need = true;
            why = "urgente";
            s.last_urgent_ms = cur_ms;
        } else if (s.dirty && (cur_ms - s.stats.last_flush_ms >= PERIODIC_FLUSH_MS)) {
            need = true;
            why = "periodico";
        }
    }
    if (!need) return PersistResult{};
    PersistResult r = flush_now(why, !s.boot_flushed);
    if (r.data_ok || r.boot_ok) {
        gira::IrqSpinGuard guard(s.lock);
        s.boot_flushed = true;
    }
    return r;
}

inline PersistResult persist_boot_ready() noexcept {
    PersistResult r = flush_now("boot_inicial", true);
    if (r.data_ok || r.boot_ok) {
        gira::IrqSpinGuard guard(st().lock);
        st().boot_flushed = true;
    }
    return r;
}

inline PersistResult persist_emergency_panic() noexcept {
    return flush_now("panico_emergencia", false);
}

} // namespace flightlog
