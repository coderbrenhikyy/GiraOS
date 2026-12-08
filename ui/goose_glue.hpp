#pragma once
// Cola do Goose v2.1 — GiraOS Elite v2.1 (modulo goose-instalador).
//
// Fecha as pontas que a logica pura dos outros headers deixa em aberto,
// sem tocar em nenhuma arvore extraida. Tudo aqui e logica pura e
// testavel com relogio simulado (ver tests/goose_glue_tests.hpp):
//
//   1. GooseConfig: persistencia de /disco/uso/goose.txt (formato
//      chave=valor, uma linha por campo, como tempo.txt). Antes so o
//      formato estava descrito; aqui serialize()/parse() existem de fato.
//   2. WellnessBridge: entrega o lembrete de bem-estar como bilhete do
//      Gaspar (Companion::bring_note()), em vez de depender de um toast
//      com botoes que o desktop ainda nao tem. O bilhete cabe no limite
//      real do Companion (Note.text[120] -> no maximo 119 caracteres).
//      Regra anti-duplicata: enquanto o bem-estar estiver ativo, o
//      bilhete proprio de pausa do Companion (cfg.break_minutes) deve
//      ser desligado (0), senao o usuario recebe DOIS lembretes de pausa.
//   3. ActionToast: toast com os botoes "Feito" / "Agora nao" ligados a
//      wellness::Assistant (acknowledge/snooze). Quando o toast expira
//      sem resposta, o lembrete continua pendente no Assistant (nao e
//      apagado por baixo dos panos); o desktop pode reexibi-lo.
//   4. FullscreenVideo: decide se ha video em tela cheia a partir do
//      estado das janelas. APROXIMACAO HONESTA: nao existe flag unica de
//      "tela cheia" na v1.13/v2.0; o desktop mapeia as janelas de midia
//      (WIN_PLAYER, WIN_CAMERA, WIN_LUME, WIN_REVELA, WIN_STUDIO) e o
//      estado maximizado (Window.maximized) para este detector.
//
// Freestanding: so "../include/types.hpp" + "cursor_idle.hpp" +
// "wellness.hpp". Nao inclui companion.hpp nem desktop.hpp: a entrega
// do bilhete chega por NoteSink (ponteiro de funcao), como o DiskIo do
// instalador.
#include "../include/types.hpp"
#include "cursor_idle.hpp"
#include "wellness.hpp"

namespace gooseglue {

// ------------------------------------------------------------------ 1. config
struct GooseConfig {
    uint32_t cursor_idle_ms = 3000;   // 0 = nunca esconder sozinho
    uint32_t pause_every_min = 50;    // 0 = lembrete de pausa desligado
    uint32_t water_every_min = 90;    // 0 = lembrete de agua desligado
    int16_t  meal_minutes[4] = {12 * 60, 19 * 60, -1, -1};
    int16_t  quiet_from_min = 22 * 60;  // 22:00
    int16_t  quiet_to_min = 7 * 60;     // 07:00
    uint32_t snooze_min = 15;
    bool     silent = false;           // modo silencioso: conta, nao mostra

    wellness::Config to_wellness_config() const {
        wellness::Config c{};
        c.enabled = true;
        c.pause_every_min = pause_every_min;
        c.water_every_min = water_every_min;
        for (int i = 0; i < 4; ++i) c.meal_minutes[i] = meal_minutes[i];
        c.quiet_from_min = quiet_from_min;
        c.quiet_to_min = quiet_to_min;
        c.snooze_min = snooze_min;
        c.silent = silent;
        return c;
    }
    cursoridle::Config to_cursor_config() const {
        cursoridle::Config c{};
        c.idle_ms = cursor_idle_ms;
        c.enabled = true;
        return c;
    }
    // Aplica a configuracao carregada aos dois objetos ja em uso.
    void apply_to(wellness::Assistant& a, cursoridle::IdleCursor& c, uint64_t now_ms) const {
        a.set_config(to_wellness_config());
        c.set_config(to_cursor_config(), now_ms);
    }

    void serialize(char* out, size_t n) const {
        out[0] = 0;
        kstd::strcat_safe(out, "cursor_idle_ms=", n); kstd::cat_u64(out, cursor_idle_ms, n); kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "pausa_min=", n); kstd::cat_u64(out, pause_every_min, n); kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "agua_min=", n); kstd::cat_u64(out, water_every_min, n); kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "refeicao=", n);
        bool first = true;
        for (int i = 0; i < 4; ++i) {
            if (meal_minutes[i] < 0) continue;
            if (!first) kstd::strcat_safe(out, ",", n);
            first = false;
            kstd::cat_i64(out, meal_minutes[i], n);
        }
        kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "silencio=", n);
        kstd::cat_i64(out, quiet_from_min, n); kstd::strcat_safe(out, ",", n); kstd::cat_i64(out, quiet_to_min, n);
        kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "adiar_min=", n); kstd::cat_u64(out, snooze_min, n); kstd::strcat_safe(out, "\n", n);
        kstd::strcat_safe(out, "bem_estar_silencioso=", n); kstd::cat_u64(out, silent ? 1 : 0, n); kstd::strcat_safe(out, "\n", n);
    }

    // Devolve false se o texto nao tiver nenhum campo reconhecivel.
    // Campos ausentes mantem o valor atual (padrao ou ja carregado).
    bool parse(const char* text) {
        if (!text) return false;
        bool any = false;
        const char* p = text;
        while (*p) {
            const char* eol = p;
            while (*eol && *eol != '\n') ++eol;
            const char* eq = p;
            while (eq < eol && *eq != '=') ++eq;
            if (eq < eol) {
                char key[24] = "";
                size_t kl = static_cast<size_t>(eq - p);
                if (kl < sizeof(key)) {
                    for (size_t i = 0; i < kl; ++i) key[i] = p[i];
                    key[kl] = 0;
                    const char* val = eq + 1;
                    size_t vl = static_cast<size_t>(eol - val);
                    int64_t v = 0;
                    char tok[24] = "";
                    if (vl < sizeof(tok)) {
                        for (size_t i = 0; i < vl; ++i) tok[i] = val[i];
                        tok[vl] = 0;
                    }
                    if (kstd::streq(key, "refeicao")) {
                        int16_t slots[4] = {-1, -1, -1, -1};
                        int n = 0;
                        const char* q = tok;
                        while (*q && n < 4) {
                            char num[12] = "";
                            int m = 0;
                            while (*q && *q != ',' && m < 11) num[m++] = *q++;
                            num[m] = 0;
                            if (*q == ',') ++q;
                            int64_t iv = 0;
                            if (kstd::parse_i64(num, iv) && iv >= 0 && iv < 1440) slots[n++] = static_cast<int16_t>(iv);
                        }
                        if (n > 0) {
                            for (int i = 0; i < 4; ++i) meal_minutes[i] = slots[i];
                            any = true;
                        }
                    } else if (kstd::streq(key, "silencio")) {
                        // "1320,420": do / ate (aceita virar a meia-noite).
                        int64_t a = 0, b = 0;
                        const char* comma = tok;
                        while (*comma && *comma != ',') ++comma;
                        if (*comma == ',') {
                            char ta[12] = "", tb[12] = "";
                            size_t la = static_cast<size_t>(comma - tok);
                            if (la < sizeof(ta)) {
                                for (size_t i = 0; i < la; ++i) ta[i] = tok[i];
                                ta[la] = 0;
                            }
                            kstd::strcpy_safe(tb, comma + 1, sizeof(tb));
                            if (kstd::parse_i64(ta, a) && kstd::parse_i64(tb, b) &&
                                a >= 0 && a < 1440 && b >= 0 && b < 1440) {
                                quiet_from_min = static_cast<int16_t>(a);
                                quiet_to_min = static_cast<int16_t>(b);
                                any = true;
                            }
                        }
                    } else if (kstd::parse_i64(tok, v)) {
                        // Chave conhecida com valor fora da faixa: o texto
                        // E um goose.txt (any = true), mas o valor e
                        // recusado e o padrao/atual e mantido.
                        if (kstd::streq(key, "cursor_idle_ms")) { any = true; if (v >= 0 && v <= 600000) cursor_idle_ms = static_cast<uint32_t>(v); }
                        else if (kstd::streq(key, "pausa_min")) { any = true; if (v >= 0 && v <= 600) pause_every_min = static_cast<uint32_t>(v); }
                        else if (kstd::streq(key, "agua_min")) { any = true; if (v >= 0 && v <= 600) water_every_min = static_cast<uint32_t>(v); }
                        else if (kstd::streq(key, "adiar_min")) { any = true; if (v >= 0 && v <= 120) snooze_min = static_cast<uint32_t>(v); }
                        else if (kstd::streq(key, "bem_estar_silencioso")) { any = true; if (v == 0 || v == 1) silent = v != 0; }
                    }
                }
            }
            p = *eol ? eol + 1 : eol;
        }
        return any;
    }
};

// ------------------------------------------------------- 2. bem-estar -> Gaspar
// Texto do bilhete: "Titulo: corpo", truncado com seguranca para caber em
// Companion::Note.text[120] (119 caracteres + '\0'). O texto mais longo
// possivel ("Hora de uma pausa: Levante, alongue-se e descanse os olhos
// por alguns minutos.") tem 83 caracteres, dentro do limite.
inline void note_text_for(wellness::Kind k, char* out, size_t n) {
    out[0] = 0;
    if (k == wellness::Kind::NONE || n == 0) return;
    kstd::strcat_safe(out, wellness::title_for(k), n);
    kstd::strcat_safe(out, ": ", n);
    kstd::strcat_safe(out, wellness::body_for(k), n);
}

struct NoteSink {
    void* ctx = nullptr;
    void (*bring_note)(void* ctx, const char* text) = nullptr;
};

// Entrega um lembrete pendente como bilhete do Gaspar, uma unica vez por
// lembrete. Enquanto houver um bilhete sem resposta, nenhum outro e
// entregue (a mesma regra de "1 pendente por vez" do Assistant).
class WellnessBridge {
public:
    // Devolve true se um bilhete foi entregue agora.
    bool maybe_deliver(wellness::Kind k, const NoteSink& sink) {
        if (k == wellness::Kind::NONE) return false;
        if (pending_ != wellness::Kind::NONE) return false;   // ja ha um bilhete na rua
        if (!sink.bring_note) return false;
        char text[128] = "";
        note_text_for(k, text, sizeof(text));
        sink.bring_note(sink.ctx, text);
        pending_ = k;
        return true;
    }
    // O usuario respondeu (Feito ou Agora nao, no toast ou no bilhete):
    // libera a entrega do proximo lembrete.
    void on_answered() { pending_ = wellness::Kind::NONE; }
    bool has_pending() const { return pending_ != wellness::Kind::NONE; }
    wellness::Kind pending_kind() const { return pending_; }

private:
    wellness::Kind pending_ = wellness::Kind::NONE;
};

// ------------------------------------------------------- 3. toast com acoes
enum class ToastState : uint8_t { IDLE = 0, SHOWN, DONE, SNOOZED, EXPIRED };

class ActionToast {
public:
    void show(wellness::Kind k, uint64_t now_ms, uint32_t ttl_ms = 30000) {
        kind_ = k;
        shown_ms_ = now_ms;
        ttl_ms_ = ttl_ms;
        state_ = k == wellness::Kind::NONE ? ToastState::IDLE : ToastState::SHOWN;
    }
    // "Feito" / "Ja bebi" / "Ja comi": reinicia o contador daquele tipo.
    void press_done(wellness::Assistant& a, uint64_t now_ms, int32_t day_index) {
        if (state_ != ToastState::SHOWN) return;
        a.acknowledge(kind_, now_ms, day_index);
        state_ = ToastState::DONE;
        kind_ = wellness::Kind::NONE;
    }
    // "Agora nao": adia aquele tipo por snooze_min.
    void press_snooze(wellness::Assistant& a, uint64_t now_ms) {
        if (state_ != ToastState::SHOWN) return;
        a.snooze(now_ms);
        state_ = ToastState::SNOOZED;
        kind_ = wellness::Kind::NONE;
    }
    // Avanca o estado; expira apos o TTL sem resposta. Expirar NAO
    // apaga o lembrete no Assistant: ele continua pendente e o desktop
    // pode reexibir o toast (show() de novo) quando quiser.
    ToastState tick(uint64_t now_ms) {
        if (state_ == ToastState::SHOWN && ttl_ms_ > 0 && now_ms >= shown_ms_ + ttl_ms_) {
            state_ = ToastState::EXPIRED;
            kind_ = wellness::Kind::NONE;
        }
        return state_;
    }
    ToastState state() const { return state_; }
    wellness::Kind kind() const { return kind_; }
    uint64_t shown_ms() const { return shown_ms_; }

private:
    wellness::Kind kind_ = wellness::Kind::NONE;
    ToastState     state_ = ToastState::IDLE;
    uint64_t       shown_ms_ = 0;
    uint32_t       ttl_ms_ = 30000;
};

// ------------------------------------------- 4. video em tela cheia (aproximacao)
struct WindowInfo {
    bool is_media_window = false;  // WIN_PLAYER/WIN_CAMERA/WIN_LUME/WIN_REVELA/WIN_STUDIO
    bool maximized = false;        // Window.maximized do desktop
    bool open = false;
};

// Verdadeiro quando alguma janela de midia aberta esta maximizada. Nao
// existe flag de "tela cheia" na v1.13/v2.0: maximizado e a melhor
// aproximacao disponivel e esta documentada como tal.
inline bool fullscreen_video_active(const WindowInfo* wins, int n) {
    if (!wins) return false;
    for (int i = 0; i < n; ++i) {
        if (wins[i].open && wins[i].is_media_window && wins[i].maximized) return true;
    }
    return false;
}

} // namespace gooseglue
