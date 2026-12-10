#pragma once
// GiraOS Elite v4.7.1 — Caixa-Preta / Flight Recorder Automatico do Kernel e UI.
//
// Inicia junto com a primeira instrucao do boot (memoria estatica em .bss, zero heap,
// seguro antes de kheap/pmm, lock IRQ-safe com degradacao lock-free em ISR e em panico).
//
// Registra com carimbo [SSSS.MMM][SEQ][NIVEL][CATEGORIA]:
//   - Boot, hardware, PCI, USB, GPU, Wi-Fi, Bluetooth, rede, disco/FS, memoria, Ring 3;
//   - Todos os cliques (x, y, botao, alvo hit-test, rotulo, janela em foco, tela/overlay/popup),
//     com deteccao automatica de anomalias de UI:
//       * clique nao tratado (UNHANDLED_CLICK)
//       * clique em zona morta com popup/overlay ativo (DEAD_ZONE_CLICK)
//       * clique vazando para janela de fundo atras de modal/overlay (CLICK_BEHIND_MODAL)
//       * clique repetido 3x no mesmo ponto sem efeito (CLICK_FRUSTRATION)
//       * alvo APP com indice fora de faixa (INVALID_APP_TARGET)
//   - Teclas e rotas de teclado (com redacao ESTRITA de senhas/PINs/cofre -> [REDACTED]);
//   - Mudancas de foco/abertura/fechamento de janelas e acoes de menu/atalhos;
//   - Operacoes escopadas (ScopedOp) com duracao em us/ms e alerta automatico se lento/falho;
//   - Travamentos de quadro/UI (frame stall > 80 ms / > 250 ms);
//   - Falhas isoladas de threads, invariantes violadas (FLOG_ASSERT/FLOG_MISROUTE) e panicos.
//
// Mantem DOIS buffers estaticos independentes:
//   1) Anel completo (512 KiB, preservando os primeiros 64 KiB do boot intactos);
//   2) Caixa-Preta de Problemas (64 KiB) somente com WARN/ERROR/FATAL/ANOMALY/FAULT/PANIC/STALL,
//      para triagem instantanea no Windows mesmo apos horas de uso.

#include "../include/types.hpp"
#include "spinlock.hpp"

namespace flightlog {

constexpr size_t MAIN_CAP      = 512 * 1024;  // 512 KiB de traco completo
constexpr size_t MAIN_HEAD     = 64 * 1024;   // primeiros 64 KiB (boot) nunca sobrescritos
constexpr size_t PROBLEM_CAP   = 64 * 1024;   // 64 KiB exclusivos de erros/avisos/anomalias
constexpr size_t PANIC_CAP     = 4096;        // traco lock-free de emergencia em panico

enum class Level : uint8_t {
    TRACE = 0,
    DEBUG = 1,
    INFO  = 2,
    WARN  = 3,
    ERROR = 4,
    FATAL = 5
};

enum class Cat : uint8_t {
    BOOT = 0,
    HW,
    PCI,
    USB,
    GPU,
    WIFI,
    BT,
    NET,
    FS,
    MEM,
    SCHED,
    SYS,
    UI,
    INPUT,
    CLICK,
    KEY,
    FOCUS,
    ACTION,
    PERF,
    FAULT,
    PANIC,
    ANOMALY,
    SERIAL
};

inline const char* level_str(Level lv) noexcept {
    switch (lv) {
        case Level::TRACE: return "TRACE";
        case Level::DEBUG: return "DEBUG";
        case Level::INFO:  return "INFO ";
        case Level::WARN:  return "WARN ";
        case Level::ERROR: return "ERROR";
        case Level::FATAL: return "FATAL";
    }
    return "INFO ";
}

inline const char* cat_str(Cat c) noexcept {
    switch (c) {
        case Cat::BOOT:    return "BOOT   ";
        case Cat::HW:      return "HW     ";
        case Cat::PCI:     return "PCI    ";
        case Cat::USB:     return "USB    ";
        case Cat::GPU:     return "GPU    ";
        case Cat::WIFI:    return "WIFI   ";
        case Cat::BT:      return "BT     ";
        case Cat::NET:     return "NET    ";
        case Cat::FS:      return "FS     ";
        case Cat::MEM:     return "MEM    ";
        case Cat::SCHED:   return "SCHED  ";
        case Cat::SYS:     return "SYS    ";
        case Cat::UI:      return "UI     ";
        case Cat::INPUT:   return "INPUT  ";
        case Cat::CLICK:   return "CLICK  ";
        case Cat::KEY:     return "KEY    ";
        case Cat::FOCUS:   return "FOCUS  ";
        case Cat::ACTION:  return "ACTION ";
        case Cat::PERF:    return "PERF   ";
        case Cat::FAULT:   return "FAULT  ";
        case Cat::PANIC:   return "PANIC  ";
        case Cat::ANOMALY: return "ANOMALY";
        case Cat::SERIAL:  return "SERIAL ";
    }
    return "SYS    ";
}

struct Stats {
    uint64_t seq                   = 0;
    uint64_t total_events          = 0;
    uint64_t info_count            = 0;
    uint64_t warn_count            = 0;
    uint64_t error_count           = 0;
    uint64_t fatal_count           = 0;
    uint64_t anomaly_count         = 0;
    uint64_t click_count           = 0;
    uint64_t unhandled_clicks      = 0;
    uint64_t frustration_clicks    = 0;
    uint64_t modal_leak_clicks     = 0;
    uint64_t key_count             = 0;
    uint64_t redacted_keys         = 0;
    uint64_t focus_changes         = 0;
    uint64_t action_count          = 0;
    uint64_t action_fail_count     = 0;
    uint64_t stall_count           = 0;
    uint64_t fault_count           = 0;
    uint64_t dropped_bytes         = 0;
    uint64_t problem_dropped_bytes = 0;
    uint64_t isr_dropped           = 0;
    uint64_t flushes_ok            = 0;
    uint64_t flushes_fail          = 0;
    uint64_t last_flush_ms         = 0;
    uint64_t last_flush_seq        = 0;
};

struct ClickTracker {
    uint64_t last_ms = 0;
    int32_t  last_x  = -1000;
    int32_t  last_y  = -1000;
    uint32_t repeat_count = 0;
    uint32_t last_hit_hash = 0;
};

struct State {
    char     main_buf[MAIN_CAP];
    size_t   main_len      = 0;
    size_t   main_ring_pos = MAIN_HEAD;
    bool     main_wrapped  = false;

    char     prob_buf[PROBLEM_CAP];
    size_t   prob_len      = 0;
    size_t   prob_ring_pos = 0;
    bool     prob_wrapped  = false;

    char     panic_buf[PANIC_CAP];
    size_t   panic_len     = 0;

    Stats        stats{};
    ClickTracker click_tr{};
    bool         dirty          = false;
    bool         urgent_flush   = false;
    bool         boot_flushed   = false;
    bool         rotated_once   = false;
    uint64_t     last_urgent_ms = 0;

    uint64_t (*clock_ms)() = nullptr;
    uint64_t (*clock_us)() = nullptr;
    void     (*shutdown_flush_cb)(const char* reason) = nullptr;

    char     machine_banner[192] = "";
    gira::Spinlock lock{};
};

inline State& st() noexcept {
    static State s{};
    return s;
}

inline volatile uint32_t& panic_flag() noexcept {
    static volatile uint32_t f = 0;
    return f;
}

inline void enter_panic() noexcept {
    __atomic_store_n(&panic_flag(), 1u, __ATOMIC_SEQ_CST);
}

inline bool in_panic() noexcept {
    return __atomic_load_n(&panic_flag(), __ATOMIC_ACQUIRE) != 0u;
}

inline void set_clock_ms(uint64_t (*fn)()) noexcept { st().clock_ms = fn; }
inline void set_clock_us(uint64_t (*fn)()) noexcept { st().clock_us = fn; }
inline void set_shutdown_flush_cb(void (*fn)(const char*)) noexcept { st().shutdown_flush_cb = fn; }

inline uint64_t now_ms() noexcept {
    auto fn = st().clock_ms;
    return fn ? fn() : 0ULL;
}

inline uint64_t now_us() noexcept {
    auto fn = st().clock_us;
    if (fn) return fn();
    return now_ms() * 1000ULL;
}

namespace detail {

inline size_t cstrlen(const char* s) noexcept {
    if (!s) return 0;
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

inline bool str_ieq_prefix(const char* s, const char* pfx) noexcept {
    if (!s || !pfx) return false;
    while (*pfx) {
        char a = *s++;
        char b = *pfx++;
        if (a >= 'a' && a <= 'z') a = static_cast<char>(a - 32);
        if (b >= 'a' && b <= 'z') b = static_cast<char>(b - 32);
        if (a != b) return false;
    }
    return true;
}

inline bool str_icontains(const char* s, size_t len, const char* needle) noexcept {
    size_t nl = cstrlen(needle);
    if (!s || !nl || nl > len) return false;
    for (size_t i = 0; i + nl <= len; ++i) {
        size_t k = 0;
        while (k < nl) {
            char a = s[i + k];
            char b = needle[k];
            if (a >= 'a' && a <= 'z') a = static_cast<char>(a - 32);
            if (b >= 'a' && b <= 'z') b = static_cast<char>(b - 32);
            if (a != b) break;
            ++k;
        }
        if (k == nl) return true;
    }
    return false;
}

inline uint32_t fnv1a_32(const char* s) noexcept {
    uint32_t h = 2166136261u;
    if (!s) return h;
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}

// Construtor de linha em pilha (sem heap, sempre terminado em '\0').
struct LineBuilder {
    char*  buf;
    size_t cap;
    size_t len = 0;

    LineBuilder(char* b, size_t c) noexcept : buf(b), cap(c) {
        if (cap) buf[0] = '\0';
    }

    void put(char c) noexcept {
        if (len + 1 < cap) {
            buf[len++] = c;
            buf[len] = '\0';
        }
    }

    void str(const char* s) noexcept {
        if (!s) return;
        while (*s && len + 1 < cap) {
            char c = *s++;
            if (c == '\r') continue;
            if (c == '\n') c = ' ';
            buf[len++] = c;
        }
        if (cap) buf[len] = '\0';
    }

    void str_n(const char* s, size_t n) noexcept {
        if (!s) return;
        for (size_t i = 0; i < n && len + 1 < cap; ++i) {
            char c = s[i];
            if (c == '\r') continue;
            if (c == '\n') c = ' ';
            buf[len++] = c;
        }
        if (cap) buf[len] = '\0';
    }

    void u64(uint64_t v, int min_digits = 1) noexcept {
        char tmp[24];
        int n = 0;
        do {
            tmp[n++] = static_cast<char>('0' + (v % 10));
            v /= 10;
        } while (v && n < 23);
        while (n < min_digits && n < 23) tmp[n++] = '0';
        while (n > 0) put(tmp[--n]);
    }

    void i64(int64_t v) noexcept {
        if (v < 0) {
            put('-');
            uint64_t u = static_cast<uint64_t>(-(v + 1)) + 1ULL;
            u64(u);
        } else {
            u64(static_cast<uint64_t>(v));
        }
    }

    void hex64(uint64_t v) noexcept {
        static constexpr char H[] = "0123456789ABCDEF";
        str("0x");
        char tmp[16];
        int n = 0;
        do {
            tmp[n++] = H[v & 0xF];
            v >>= 4;
        } while (v && n < 16);
        while (n > 0) put(tmp[--n]);
    }

    void kv_str(const char* k, const char* v) noexcept {
        put(' '); str(k); put('=');
        if (!v || !*v) str("-");
        else str(v);
    }

    void kv_i64(const char* k, int64_t v) noexcept {
        put(' '); str(k); put('='); i64(v);
    }

    void kv_u64(const char* k, uint64_t v) noexcept {
        put(' '); str(k); put('='); u64(v);
    }

    void kv_hex(const char* k, uint64_t v) noexcept {
        put(' '); str(k); put('='); hex64(v);
    }
};

inline void put_main_locked(State& s, char c) noexcept {
    if (s.main_len < MAIN_CAP) {
        s.main_buf[s.main_len++] = c;
        return;
    }
    s.main_wrapped = true;
    s.main_buf[s.main_ring_pos++] = c;
    ++s.stats.dropped_bytes;
    if (s.main_ring_pos >= MAIN_CAP) s.main_ring_pos = MAIN_HEAD;
}

inline void write_main_locked(State& s, const char* data, size_t n) noexcept {
    for (size_t i = 0; i < n; ++i) put_main_locked(s, data[i]);
}

inline void put_prob_locked(State& s, char c) noexcept {
    if (s.prob_len < PROBLEM_CAP) {
        s.prob_buf[s.prob_len++] = c;
        return;
    }
    s.prob_wrapped = true;
    s.prob_buf[s.prob_ring_pos++] = c;
    ++s.stats.problem_dropped_bytes;
    if (s.prob_ring_pos >= PROBLEM_CAP) s.prob_ring_pos = 0;
}

inline void write_prob_locked(State& s, const char* data, size_t n) noexcept {
    for (size_t i = 0; i < n; ++i) put_prob_locked(s, data[i]);
}

inline bool is_problem_event(Level lv, Cat cat) noexcept {
    return lv >= Level::WARN || cat == Cat::ANOMALY || cat == Cat::FAULT || cat == Cat::PANIC;
}

inline void append_record_locked(State& s, Level lv, Cat cat, const char* body, size_t body_len) noexcept {
    const uint64_t ms  = s.clock_ms ? s.clock_ms() : 0ULL;
    const uint64_t seq = ++s.stats.seq;
    ++s.stats.total_events;
    switch (lv) {
        case Level::WARN:  ++s.stats.warn_count;  break;
        case Level::ERROR: ++s.stats.error_count; break;
        case Level::FATAL: ++s.stats.fatal_count; break;
        default:           ++s.stats.info_count;  break;
    }
    if (cat == Cat::ANOMALY) ++s.stats.anomaly_count;

    char hdr[64];
    LineBuilder hb(hdr, sizeof(hdr));
    hb.put('[');
    hb.u64(ms / 1000ULL, 4);
    hb.put('.');
    hb.u64(ms % 1000ULL, 3);
    hb.str("][#");
    hb.u64(seq, 5);
    hb.str("][");
    hb.str(level_str(lv));
    hb.str("][");
    hb.str(cat_str(cat));
    hb.str("] ");

    write_main_locked(s, hb.buf, hb.len);
    write_main_locked(s, body, body_len);
    put_main_locked(s, '\n');

    if (is_problem_event(lv, cat)) {
        write_prob_locked(s, hb.buf, hb.len);
        write_prob_locked(s, body, body_len);
        put_prob_locked(s, '\n');
        if (lv >= Level::ERROR || cat == Cat::ANOMALY || cat == Cat::FAULT || cat == Cat::PANIC) {
            s.urgent_flush = true;
        }
    }
    s.dirty = true;
}

} // namespace detail

// Registra banner de maquina/hardware (ex.: "Dell Inspiron 5558 | x86_64 | 8192 MiB").
inline void set_machine_banner(const char* banner) noexcept {
    if (!banner || in_panic()) return;
    gira::IrqSpinGuard guard(st().lock);
    State& s = st();
    size_t i = 0;
    while (banner[i] && i + 1 < sizeof(s.machine_banner)) {
        s.machine_banner[i] = banner[i];
        ++i;
    }
    s.machine_banner[i] = '\0';
}

// Registro generico estruturado (IRQ-safe, lock-free se em panico).
inline void log_raw(Level lv, Cat cat, const char* msg, size_t msg_len) noexcept {
    if (!msg || !msg_len) return;
    if (in_panic()) {
        // Caminho lock-free em panico: grava em panic_buf para nao causar deadlock.
        State& s = st();
        size_t pos = __atomic_load_n(&s.panic_len, __ATOMIC_RELAXED);
        for (size_t i = 0; i < msg_len && pos + 1 < PANIC_CAP; ++i) {
            s.panic_buf[pos++] = msg[i];
        }
        if (pos + 1 < PANIC_CAP) s.panic_buf[pos++] = '\n';
        __atomic_store_n(&s.panic_len, pos, __ATOMIC_RELEASE);
        return;
    }
    uint64_t irq_fl = gira::irq_save_safe();
    State& s = st();
    if (gira::in_isr_context()) {
        if (!s.lock.try_lock()) {
            __atomic_fetch_add(&s.stats.isr_dropped, 1ULL, __ATOMIC_RELAXED);
            gira::irq_restore_safe(irq_fl);
            return;
        }
    } else {
        s.lock.lock();
    }
    detail::append_record_locked(s, lv, cat, msg, msg_len);
    s.lock.unlock();
    gira::irq_restore_safe(irq_fl);
}

inline void log(Level lv, Cat cat, const char* msg) noexcept {
    if (!msg) return;
    log_raw(lv, cat, msg, detail::cstrlen(msg));
}

inline void log_kv(Level lv, Cat cat, const char* msg, const char* k1, const char* v1,
                   const char* k2 = nullptr, const char* v2 = nullptr) noexcept {
    char line[320];
    detail::LineBuilder b(line, sizeof(line));
    b.str(msg ? msg : "");
    if (k1) b.kv_str(k1, v1);
    if (k2) b.kv_str(k2, v2);
    log_raw(lv, cat, b.buf, b.len);
}

// ============================================================================
// 1) Ingestao automatica das linhas da serial (espelhado a partir de diaglog)
// ============================================================================
inline void ingest_serial_line(const char* line, size_t len, int diag_lv) noexcept {
    if (!line || !len) return;
    Level lv = Level::INFO;
    if (diag_lv == 2) lv = Level::ERROR;
    else if (diag_lv == 1) lv = Level::WARN;
    if (detail::str_icontains(line, len, "PANICO") || detail::str_icontains(line, len, "PANIC")) {
        lv = Level::FATAL;
    }
    Cat cat = Cat::SERIAL;
    if (detail::str_icontains(line, len, "PANIC") || detail::str_icontains(line, len, "PANICO")) cat = Cat::PANIC;
    else if (detail::str_icontains(line, len, "FALHA ISOLADA") || detail::str_icontains(line, len, "FAULT")) cat = Cat::FAULT;
    else if (detail::str_icontains(line, len, "WIFI") || detail::str_icontains(line, len, "QCA9565") || detail::str_icontains(line, len, "ATH9K")) cat = Cat::WIFI;
    else if (detail::str_icontains(line, len, "BLUETOOTH") || detail::str_icontains(line, len, "AR3012") || detail::str_icontains(line, len, "BTUSB")) cat = Cat::BT;
    else if (detail::str_icontains(line, len, "XHCI") || detail::str_icontains(line, len, "USB")) cat = Cat::USB;
    else if (detail::str_icontains(line, len, "GPU") || detail::str_icontains(line, len, "HD 5500") || detail::str_icontains(line, len, "VIDEO")) cat = Cat::GPU;
    else if (detail::str_icontains(line, len, "REDE") || detail::str_icontains(line, len, "IPV4") || detail::str_icontains(line, len, "DHCP") || detail::str_icontains(line, len, "GIRALINK")) cat = Cat::NET;
    else if (detail::str_icontains(line, len, "FAT32") || detail::str_icontains(line, len, "/DISCO") || detail::str_icontains(line, len, "AHCI") || detail::str_icontains(line, len, "NVME") || detail::str_icontains(line, len, "WAL")) cat = Cat::FS;
    else if (detail::str_icontains(line, len, "RING 3") || detail::str_icontains(line, len, "NUCLEO") || detail::str_icontains(line, len, "SMP")) cat = Cat::SCHED;
    else if (detail::str_icontains(line, len, "ARQUITETURA") || detail::str_icontains(line, len, "CPU:") || detail::str_icontains(line, len, "MODO:")) cat = Cat::BOOT;

    log_raw(lv, cat, line, len);
}

// ============================================================================
// 2) Cliques, Hit-Test e Deteccao Automatica de Bugs/Desvios de UI
// ============================================================================
struct ClickEvent {
    int32_t     x = 0;
    int32_t     y = 0;
    uint8_t     button = 1;       // 1=esq, 2=dir, 4=meio
    bool        pressed = true;
    bool        is_touch = false;
    const char* hit_kind = "NONE";
    int32_t     hit_arg = 0;
    const char* hit_label = "";
    int32_t     focused_win = -1;
    const char* focused_name = "none";
    const char* screen = "DESKTOP";
    const char* overlay = "NONE";
    const char* popup = "NONE";
    bool        handled = true;
    bool        modal_active = false;
    bool        hit_is_background_win = false;
    bool        invalid_target = false;
    const char* note = "";
};

inline void log_click(const ClickEvent& c) noexcept {
    char line[384];
    detail::LineBuilder b(line, sizeof(line));
    b.str(c.pressed ? (c.button == 2 ? "RCLICK_DOWN" : "CLICK_DOWN") : "CLICK_UP");
    b.kv_i64("x", c.x);
    b.kv_i64("y", c.y);
    b.kv_str("src", c.is_touch ? "touch" : "mouse");
    b.kv_str("hit", c.hit_kind);
    b.kv_i64("arg", c.hit_arg);
    if (c.hit_label && c.hit_label[0]) b.kv_str("label", c.hit_label);
    b.kv_i64("focus", c.focused_win);
    b.kv_str("focus_win", c.focused_name);
    b.kv_str("screen", c.screen);
    if (c.overlay && c.overlay[0] && !detail::str_ieq_prefix(c.overlay, "NONE")) b.kv_str("overlay", c.overlay);
    if (c.popup && c.popup[0] && !detail::str_ieq_prefix(c.popup, "NONE")) b.kv_str("popup", c.popup);
    b.kv_i64("handled", c.handled ? 1 : 0);
    if (c.note && c.note[0]) b.kv_str("note", c.note);

    log_raw(Level::INFO, Cat::CLICK, b.buf, b.len);

    // Atualiza contadores e detecta anomalias de roteamento de UI.
    bool anomaly_unhandled = false;
    bool anomaly_modal_leak = false;
    bool anomaly_invalid = false;
    bool anomaly_frustration = false;
    uint32_t rep_count = 0;

    if (!in_panic()) {
        gira::IrqSpinGuard guard(st().lock);
        State& s = st();
        if (c.pressed) {
            ++s.stats.click_count;
            if (!c.handled) {
                ++s.stats.unhandled_clicks;
                anomaly_unhandled = true;
            }
            if (c.modal_active && c.hit_is_background_win) {
                ++s.stats.modal_leak_clicks;
                anomaly_modal_leak = true;
            }
            if (c.invalid_target) {
                anomaly_invalid = true;
            }
            // Detector de clique de frustracao (3+ cliques no mesmo ponto em < 1500 ms sem tratamento ou em NONE).
            uint64_t ms = s.clock_ms ? s.clock_ms() : 0ULL;
            int32_t dx = c.x - s.click_tr.last_x; if (dx < 0) dx = -dx;
            int32_t dy = c.y - s.click_tr.last_y; if (dy < 0) dy = -dy;
            uint32_t hh = detail::fnv1a_32(c.hit_kind) ^ static_cast<uint32_t>(c.hit_arg * 2654435761u);
            const bool same_spot = (dx <= 8 && dy <= 8 && hh == s.click_tr.last_hit_hash && (ms - s.click_tr.last_ms) <= 1500ULL);
            if (same_spot && (!c.handled || detail::str_ieq_prefix(c.hit_kind, "NONE"))) {
                ++s.click_tr.repeat_count;
                if (s.click_tr.repeat_count == 3u) {
                    ++s.stats.frustration_clicks;
                    anomaly_frustration = true;
                    rep_count = s.click_tr.repeat_count;
                }
            } else {
                s.click_tr.repeat_count = 1u;
            }
            s.click_tr.last_ms = ms;
            s.click_tr.last_x = c.x;
            s.click_tr.last_y = c.y;
            s.click_tr.last_hit_hash = hh;
        }
    }

    if (anomaly_modal_leak) {
        char a[256];
        detail::LineBuilder ab(a, sizeof(a));
        ab.str("UI_CLICK_BEHIND_MODAL: clique atingiu controle de fundo com modal/overlay ativo");
        ab.kv_str("hit", c.hit_kind); ab.kv_str("overlay", c.overlay); ab.kv_i64("x", c.x); ab.kv_i64("y", c.y);
        log_raw(Level::ERROR, Cat::ANOMALY, ab.buf, ab.len);
    }
    if (anomaly_invalid) {
        char a[256];
        detail::LineBuilder ab(a, sizeof(a));
        ab.str("UI_INVALID_TARGET: alvo de clique fora de faixa ou janela inexistente");
        ab.kv_str("hit", c.hit_kind); ab.kv_i64("arg", c.hit_arg); ab.kv_i64("x", c.x); ab.kv_i64("y", c.y);
        log_raw(Level::ERROR, Cat::ANOMALY, ab.buf, ab.len);
    }
    if (anomaly_unhandled) {
        char a[256];
        detail::LineBuilder ab(a, sizeof(a));
        ab.str("UI_UNHANDLED_CLICK: clique nao foi tratado por nenhum manipulador");
        ab.kv_str("hit", c.hit_kind); ab.kv_i64("arg", c.hit_arg); ab.kv_str("screen", c.screen); ab.kv_str("popup", c.popup);
        log_raw(Level::WARN, Cat::ANOMALY, ab.buf, ab.len);
    }
    if (anomaly_frustration) {
        char a[256];
        detail::LineBuilder ab(a, sizeof(a));
        ab.str("UI_CLICK_FRUSTRATION: multiplos cliques seguidos no mesmo ponto sem efeito (botao quebrado/desviado?)");
        ab.kv_u64("reps", rep_count); ab.kv_str("hit", c.hit_kind); ab.kv_i64("x", c.x); ab.kv_i64("y", c.y);
        log_raw(Level::WARN, Cat::ANOMALY, ab.buf, ab.len);
    }
}

// ============================================================================
// 3) Teclado (com redacao ESTRITA de campos de senha/PIN/cofre)
// ============================================================================
struct KeyEventLog {
    const char* key_name = "NONE";
    uint8_t     mods = 0;
    uint32_t    cp = 0;
    bool        released = false;
    bool        is_secret_field = false;
    const char* screen = "DESKTOP";
    const char* overlay = "NONE";
    const char* popup = "NONE";
    int32_t     focused_win = -1;
    const char* focused_name = "none";
    const char* route = "unhandled";
    bool        handled = true;
};

inline void log_key(const KeyEventLog& k) noexcept {
    if (!in_panic()) {
        gira::IrqSpinGuard guard(st().lock);
        ++st().stats.key_count;
        if (k.is_secret_field) ++st().stats.redacted_keys;
    }
    char line[320];
    detail::LineBuilder b(line, sizeof(line));
    b.str(k.released ? "KEY_UP" : "KEY_DOWN");
    if (k.is_secret_field) {
        b.kv_str("key", "[REDACTED]");
        b.kv_str("cp", "[REDACTED]");
    } else {
        b.kv_str("key", k.key_name);
        if (k.mods) b.kv_hex("mods", k.mods);
        // O caractere digitado NUNCA vai para o log (o arquivo fica legivel no Windows em GIRAOS_DATA):
        // so o nome da tecla. Texto de anotacoes, terminal e campos de login de apps nao vaza.
        if (k.cp) b.kv_str("ch", "[texto]");
    }
    b.kv_str("route", k.route);
    b.kv_i64("focus", k.focused_win);
    b.kv_str("focus_win", k.focused_name);
    b.kv_str("screen", k.screen);
    if (k.overlay && !detail::str_ieq_prefix(k.overlay, "NONE")) b.kv_str("overlay", k.overlay);
    if (k.popup && !detail::str_ieq_prefix(k.popup, "NONE")) b.kv_str("popup", k.popup);
    b.kv_i64("handled", k.handled ? 1 : 0);
    log_raw(Level::DEBUG, Cat::KEY, b.buf, b.len);
}

// ============================================================================
// 4) Foco, Janelas e Acoes de Sistema/Menu
// ============================================================================
inline void log_focus(int32_t prev_win, const char* prev_name,
                      int32_t new_win, const char* new_name,
                      const char* reason, bool valid = true) noexcept {
    if (!in_panic()) {
        gira::IrqSpinGuard guard(st().lock);
        ++st().stats.focus_changes;
    }
    char line[256];
    detail::LineBuilder b(line, sizeof(line));
    b.str(valid ? "FOCUS_CHANGE" : "FOCUS_INVALID");
    b.kv_i64("from", prev_win); b.kv_str("from_win", prev_name);
    b.kv_i64("to", new_win);    b.kv_str("to_win", new_name);
    b.kv_str("reason", reason);
    log_raw(valid ? Level::INFO : Level::ERROR, valid ? Cat::FOCUS : Cat::ANOMALY, b.buf, b.len);
}

inline void log_action(const char* source, int32_t action_id, const char* action_name,
                       int32_t focused_win, bool ok, const char* detail_msg = "") noexcept {
    if (!in_panic()) {
        gira::IrqSpinGuard guard(st().lock);
        ++st().stats.action_count;
        if (!ok) ++st().stats.action_fail_count;
    }
    char line[320];
    detail::LineBuilder b(line, sizeof(line));
    b.str(ok ? "ACTION_EXEC" : "ACTION_FAIL");
    b.kv_str("src", source);
    b.kv_i64("id", action_id);
    b.kv_str("name", action_name);
    b.kv_i64("focus", focused_win);
    if (detail_msg && detail_msg[0]) b.kv_str("detail", detail_msg);
    log_raw(ok ? Level::INFO : Level::ERROR, ok ? Cat::ACTION : Cat::ANOMALY, b.buf, b.len);
}

// ============================================================================
// 5) Operacoes Escopadas (ScopedOp) + Watchdog de Stall + Invariantes/Misroute
// ============================================================================
inline void log_op(const char* op_name, Cat cat, int64_t result_code, bool ok,
                   uint64_t duration_us, const char* detail_msg = "") noexcept {
    Level lv = Level::INFO;
    if (!ok) lv = Level::ERROR;
    else if (duration_us >= 100000ULL) lv = Level::WARN; // operacao lenta >= 100 ms

    char line[320];
    detail::LineBuilder b(line, sizeof(line));
    b.str(ok ? "OP_OK" : "OP_FAIL");
    b.kv_str("op", op_name);
    b.kv_i64("rc", result_code);
    b.kv_u64("us", duration_us);
    if (detail_msg && detail_msg[0]) b.kv_str("detail", detail_msg);
    log_raw(lv, cat, b.buf, b.len);
}

class ScopedOp {
public:
    ScopedOp(const char* op_name, Cat cat, const char* detail_msg = "") noexcept
        : op_(op_name), cat_(cat), detail_(detail_msg), t0_us_(now_us()) {}

    void set_result(int64_t rc, bool ok, const char* detail_msg = nullptr) noexcept {
        rc_ = rc;
        ok_ = ok;
        if (detail_msg) detail_ = detail_msg;
    }

    ~ScopedOp() noexcept {
        uint64_t dt = now_us();
        dt = (dt >= t0_us_) ? (dt - t0_us_) : 0ULL;
        log_op(op_, cat_, rc_, ok_, dt, detail_);
    }

    ScopedOp(const ScopedOp&) = delete;
    ScopedOp& operator=(const ScopedOp&) = delete;

private:
    const char* op_;
    Cat         cat_;
    const char* detail_;
    uint64_t    t0_us_;
    int64_t     rc_ = 0;
    bool        ok_ = true;
};

inline void log_frame_stall(uint64_t duration_ms, const char* phase, int32_t focused_win, uint32_t fps) noexcept {
    if (!in_panic()) {
        gira::IrqSpinGuard guard(st().lock);
        ++st().stats.stall_count;
    }
    const Level lv = Level::WARN;
    char line[256];
    detail::LineBuilder b(line, sizeof(line));
    b.str("UI_STALL: quadro/etapa travou acima do orcamento");
    b.kv_u64("ms", duration_ms);
    b.kv_str("phase", phase);
    b.kv_i64("focus", focused_win);
    b.kv_u64("fps", fps);
    log_raw(lv, Cat::PERF, b.buf, b.len);
}

inline void log_misroute(const char* where, const char* expected, const char* actual, const char* detail_msg = "") noexcept {
    char line[320];
    detail::LineBuilder b(line, sizeof(line));
    b.str("OP_MISROUTE: operacao desviada para destino inesperado");
    b.kv_str("where", where);
    b.kv_str("expected", expected);
    b.kv_str("actual", actual);
    if (detail_msg && detail_msg[0]) b.kv_str("detail", detail_msg);
    log_raw(Level::ERROR, Cat::ANOMALY, b.buf, b.len);
}

inline void log_invariant(const char* file, int line_no, const char* expr, const char* detail_msg = "") noexcept {
    char line[320];
    detail::LineBuilder b(line, sizeof(line));
    b.str("INVARIANT_FAIL");
    b.kv_str("file", file);
    b.kv_i64("line", line_no);
    b.kv_str("expr", expr);
    if (detail_msg && detail_msg[0]) b.kv_str("detail", detail_msg);
    log_raw(Level::ERROR, Cat::ANOMALY, b.buf, b.len);
}

inline void log_fault(const char* arch, uint32_t vector, const char* vec_name,
                      uint64_t rip_or_pc, uint64_t fault_addr, uint64_t err_code,
                      uint32_t cpu, const char* thread_name, bool is_panic = false) noexcept {
    if (!in_panic()) {
        gira::IrqSpinGuard guard(st().lock);
        ++st().stats.fault_count;
    }
    char line[320];
    detail::LineBuilder b(line, sizeof(line));
    b.str(is_panic ? "KERNEL_PANIC" : "THREAD_FAULT");
    b.kv_str("arch", arch);
    b.kv_u64("vec", vector);
    b.kv_str("name", vec_name);
    b.kv_hex("pc", rip_or_pc);
    b.kv_hex("addr", fault_addr);
    b.kv_hex("err", err_code);
    b.kv_u64("cpu", cpu);
    b.kv_str("thread", thread_name);
    log_raw(is_panic ? Level::FATAL : Level::ERROR, is_panic ? Cat::PANIC : Cat::FAULT, b.buf, b.len);
}

// Registro lock-free de texto completo de panico (chamado em kernel_panic_screen).
inline void record_panic_text(const char* text) noexcept {
    if (!text) return;
    State& s = st();
    size_t pos = __atomic_load_n(&s.panic_len, __ATOMIC_RELAXED);
    static const char sep[] = "\n=== PANICO DO NUCLEO ===\n";
    for (size_t i = 0; i + 1 < sizeof(sep) && pos + 1 < PANIC_CAP; ++i) s.panic_buf[pos++] = sep[i];
    for (size_t i = 0; text[i] && pos + 1 < PANIC_CAP; ++i) s.panic_buf[pos++] = text[i];
    if (pos + 1 < PANIC_CAP) s.panic_buf[pos++] = '\n';
    __atomic_store_n(&s.panic_len, pos, __ATOMIC_RELEASE);
}

// Dispara callback de flush no desligamento/reinicio (se registrado).
inline void notify_shutdown(const char* reason) noexcept {
    log_kv(Level::INFO, Cat::SYS, "Encerramento/reinicio solicitado", "motivo", reason);
    auto cb = st().shutdown_flush_cb;
    if (cb) cb(reason);
}

// ============================================================================
// 6) Exportacao (resumo + anel completo + caixa-preta de problemas)
// ============================================================================
inline Stats snapshot_stats() noexcept {
    if (in_panic()) return st().stats;
    gira::IrqSpinGuard guard(st().lock);
    return st().stats;
}

template <class Fn>
inline void format_header(Fn&& fn, const char* title) noexcept {
    Stats c = snapshot_stats();
    char hdr[640];
    detail::LineBuilder b(hdr, sizeof(hdr));
    b.str("========================================================================\n");
    b.str(title ? title : "GiraOS Elite — Caixa-Preta Automatica (Flight Recorder)");
    b.str("\n");
    if (st().machine_banner[0]) {
        b.str("Sistema: "); b.str(st().machine_banner); b.str("\n");
    }
    b.str("Resumo : eventos="); b.u64(c.total_events);
    b.str(" erros="); b.u64(c.error_count);
    b.str(" fatais="); b.u64(c.fatal_count);
    b.str(" avisos="); b.u64(c.warn_count);
    b.str(" anomalias_ui="); b.u64(c.anomaly_count);
    b.str("\n");
    b.str("UI/Perf: cliques="); b.u64(c.click_count);
    b.str(" nao_tratados="); b.u64(c.unhandled_clicks);
    b.str(" frustracao="); b.u64(c.frustration_clicks);
    b.str(" vazam_modal="); b.u64(c.modal_leak_clicks);
    b.str(" teclas="); b.u64(c.key_count);
    b.str(" redigidas="); b.u64(c.redacted_keys);
    b.str(" stalls="); b.u64(c.stall_count);
    b.str(" falhas="); b.u64(c.fault_count);
    b.str("\n");
    b.str("Buffer : descarte_anel="); b.u64(c.dropped_bytes);
    b.str("B descarte_isr="); b.u64(c.isr_dropped);
    b.str(" flushes_ok="); b.u64(c.flushes_ok);
    b.str(" flushes_falha="); b.u64(c.flushes_fail);
    b.str("\n========================================================================\n");
    fn(b.buf, b.len);
}

template <class Fn>
inline void dump_full(Fn&& fn) noexcept {
    format_header(fn, "GiraOS Elite — Registro Completo de Voo (Boot ate Agora)");
    if (in_panic()) {
        State& s = st();
        if (!s.main_wrapped) {
            fn(s.main_buf, s.main_len);
        } else {
            fn(s.main_buf, MAIN_HEAD);
            static const char gap[] = "\n[... trecho intermediario rotacionado (anel > 512 KiB) ...]\n";
            fn(gap, sizeof(gap) - 1);
            fn(s.main_buf + s.main_ring_pos, MAIN_CAP - s.main_ring_pos);
            fn(s.main_buf + MAIN_HEAD, s.main_ring_pos - MAIN_HEAD);
        }
        size_t plen = __atomic_load_n(&s.panic_len, __ATOMIC_ACQUIRE);
        if (plen) fn(s.panic_buf, plen);
        return;
    }
    gira::IrqSpinGuard guard(st().lock);
    State& s = st();
    if (!s.main_wrapped) {
        fn(s.main_buf, s.main_len);
    } else {
        fn(s.main_buf, MAIN_HEAD);
        static const char gap[] = "\n[... trecho intermediario rotacionado (anel > 512 KiB) ...]\n";
        fn(gap, sizeof(gap) - 1);
        fn(s.main_buf + s.main_ring_pos, MAIN_CAP - s.main_ring_pos);
        fn(s.main_buf + MAIN_HEAD, s.main_ring_pos - MAIN_HEAD);
    }
    size_t plen = __atomic_load_n(&s.panic_len, __ATOMIC_ACQUIRE);
    if (plen) fn(s.panic_buf, plen);
}

template <class Fn>
inline void dump_problems(Fn&& fn) noexcept {
    format_header(fn, "GiraOS Elite — Triagem Rapida (Erros, Avisos, Anomalias de UI, Stalls e Panicos)");
    if (in_panic()) {
        State& s = st();
        if (!s.prob_wrapped) {
            if (s.prob_len) fn(s.prob_buf, s.prob_len);
        } else {
            fn(s.prob_buf + s.prob_ring_pos, PROBLEM_CAP - s.prob_ring_pos);
            fn(s.prob_buf, s.prob_ring_pos);
        }
        size_t plen = __atomic_load_n(&s.panic_len, __ATOMIC_ACQUIRE);
        if (plen) fn(s.panic_buf, plen);
        return;
    }
    gira::IrqSpinGuard guard(st().lock);
    State& s = st();
    if (!s.prob_wrapped) {
        if (s.prob_len) {
            fn(s.prob_buf, s.prob_len);
        } else {
            static const char none[] = "(nenhum erro, aviso ou anomalia registrada ate o momento)\n";
            fn(none, sizeof(none) - 1);
        }
    } else {
        static const char gap[] = "[... problemas mais antigos rotacionados (> 64 KiB) ...]\n";
        fn(gap, sizeof(gap) - 1);
        fn(s.prob_buf + s.prob_ring_pos, PROBLEM_CAP - s.prob_ring_pos);
        fn(s.prob_buf, s.prob_ring_pos);
    }
    size_t plen = __atomic_load_n(&s.panic_len, __ATOMIC_ACQUIRE);
    if (plen) fn(s.panic_buf, plen);
}

inline void reset_for_tests() noexcept {
    __atomic_store_n(&panic_flag(), 0u, __ATOMIC_SEQ_CST);
    gira::IrqSpinGuard guard(st().lock);
    State& s = st();
    s.main_len = 0;
    s.main_ring_pos = MAIN_HEAD;
    s.main_wrapped = false;
    s.prob_len = 0;
    s.prob_ring_pos = 0;
    s.prob_wrapped = false;
    s.panic_len = 0;
    s.stats = Stats{};
    s.click_tr = ClickTracker{};
    s.dirty = false;
    s.urgent_flush = false;
    s.boot_flushed = false;
    s.rotated_once = false;
    s.last_urgent_ms = 0;
    s.machine_banner[0] = '\0';
}

} // namespace flightlog

#define FLOG_ASSERT(cond, detail_msg) \
    do { if (!(cond)) ::flightlog::log_invariant(__FILE__, __LINE__, #cond, (detail_msg)); } while (0)

#define FLOG_MISROUTE(where_str, expected_str, actual_str, detail_msg) \
    ::flightlog::log_misroute((where_str), (expected_str), (actual_str), (detail_msg))
