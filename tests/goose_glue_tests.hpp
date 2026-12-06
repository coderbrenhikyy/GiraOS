// Testes da cola do Goose v2.1: GooseConfig (goose.txt), WellnessBridge
// (bem-estar -> bilhete do Gaspar), ActionToast (Feito / Agora nao) e
// FullscreenVideo (video em tela cheia). Mesmo estilo de
// tests/goose_tests.hpp: CHECK + printf, relogio simulado, sem hardware.
// O executor (run_goose_tests.cpp) define CHECK/printf antes de incluir.
#include "../ui/goose_glue.hpp"

namespace gooseglue_t {

using namespace gooseglue;
using namespace wellness;

// ---------- GooseConfig: goose.txt ----------
void test_goose_config() {
    printf("-- Cola do Goose (config goose.txt, bilhete do Gaspar, toast com acoes, video em tela cheia)\n");
    GooseConfig c{};
    char buf[512] = "";
    c.serialize(buf, sizeof(buf));
    CHECK(kstd::contains(buf, "cursor_idle_ms=3000"), "glue: goose.txt traz cursor_idle_ms=3000");
    CHECK(kstd::contains(buf, "pausa_min=50"), "glue: goose.txt traz pausa_min=50");
    CHECK(kstd::contains(buf, "agua_min=90"), "glue: goose.txt traz agua_min=90");
    CHECK(kstd::contains(buf, "refeicao=720,1140"), "glue: goose.txt traz refeicao=720,1140");
    CHECK(kstd::contains(buf, "silencio=1320,420"), "glue: goose.txt traz silencio=1320,420");
    CHECK(kstd::contains(buf, "adiar_min=15"), "glue: goose.txt traz adiar_min=15");
    CHECK(kstd::contains(buf, "bem_estar_silencioso=0"), "glue: goose.txt traz bem_estar_silencioso=0");

    GooseConfig d{};
    CHECK(d.parse(buf), "glue: parse do proprio serialize() aceita o texto");
    CHECK(d.cursor_idle_ms == 3000 && d.pause_every_min == 50 && d.water_every_min == 90,
          "glue: parse restaura cursor/pausa/agua");
    CHECK(d.meal_minutes[0] == 720 && d.meal_minutes[1] == 1140 && d.meal_minutes[2] == -1,
          "glue: parse restaura refeicao 720,1140 e fecha os slots vazios");
    CHECK(d.quiet_from_min == 1320 && d.quiet_to_min == 420, "glue: parse restaura silencio 22:00-07:00");
    CHECK(d.snooze_min == 15 && !d.silent, "glue: parse restaura adiar_min e silencioso=0");

    GooseConfig e{};
    CHECK(e.parse("cursor_idle_ms=1000\npausa_min=0\nbem_estar_silencioso=1\nlixo_sem_igual\n"),
          "glue: parse parcial aceita campos validos e ignora linha sem '='");
    CHECK(e.cursor_idle_ms == 1000 && e.pause_every_min == 0 && e.silent,
          "glue: parse parcial aplica cursor 1000, pausa desligada e silencioso");
    CHECK(e.water_every_min == 90, "glue: campo ausente mantem o padrao (agua 90)");
    GooseConfig f{};
    CHECK(!f.parse("nada aqui\nnem aqui"), "glue: texto sem campo conhecido e rejeitado");
    CHECK(!f.parse(nullptr), "glue: parse(nullptr) e rejeitado");
    GooseConfig g{};
    CHECK(g.parse("cursor_idle_ms=999999\npausa_min=9999\n"), "glue: texto com campos fora da faixa e aceito, mas os valores sao recusados");
    CHECK(g.cursor_idle_ms == 3000 && g.pause_every_min == 50,
          "glue: valor fora da faixa nao sobrescreve o padrao");

    // apply_to() liga a configuracao aos dois objetos reais.
    Assistant a;
    a.init(c.to_wellness_config(), 0, 0, 600);
    cursoridle::IdleCursor cur;
    cur.init(cursoridle::Config{}, 0);
    GooseConfig h{};
    h.cursor_idle_ms = 1000;
    h.pause_every_min = 0;
    h.apply_to(a, cur, 0);
    CHECK(cur.config().idle_ms == 1000, "glue: apply_to() aplica o timeout do cursor");
    CHECK(a.config().pause_every_min == 0, "glue: apply_to() aplica pausa desligada no bem-estar");
}

// ---------- WellnessBridge: bem-estar -> bilhete do Gaspar ----------
void test_wellness_bridge() {
    // Sink de teste: guarda o texto do bilhete entregue pelo Gaspar.
    struct LocalSink {
        char buf[128] = "";
        bool called = false;
        static void fn(void* ctx, const char* text) {
            auto* s = static_cast<LocalSink*>(ctx);
            kstd::strcpy_safe(s->buf, text, sizeof(s->buf));
            s->called = true;
        }
    };
    LocalSink sink_state{};
    NoteSink sink{};
    sink.ctx = &sink_state;
    sink.bring_note = LocalSink::fn;

    WellnessBridge b{};
    CHECK(!b.maybe_deliver(Kind::NONE, sink), "glue: bridge nao entrega lembrete NONE");
    CHECK(!sink_state.called, "glue: bridge nao chama o sink para NONE");
    CHECK(b.maybe_deliver(Kind::PAUSE, sink), "glue: bridge entrega a pausa como bilhete");
    CHECK(sink_state.called, "glue: sink foi chamado na entrega");
    CHECK(kstd::contains(sink_state.buf, "Hora de uma pausa"), "glue: bilhete traz o titulo da pausa");
    CHECK(kstd::contains(sink_state.buf, "alongue-se"), "glue: bilhete traz o corpo da pausa");
    size_t len = 0;
    while (sink_state.buf[len]) ++len;
    CHECK(len <= 119, "glue: bilhete cabe em Companion::Note.text[120] (<=119)");
    CHECK(b.has_pending() && b.pending_kind() == Kind::PAUSE, "glue: bridge marca o lembrete como pendente");
    sink_state.called = false;
    CHECK(!b.maybe_deliver(Kind::WATER, sink), "glue: bridge nao entrega outro lembrete com um pendente");
    CHECK(!sink_state.called, "glue: segundo lembrete nao chama o sink enquanto ha pendente");
    b.on_answered();
    CHECK(!b.has_pending(), "glue: on_answered() libera o proximo lembrete");
    CHECK(b.maybe_deliver(Kind::MEAL, sink), "glue: apos resposta, a refeicao e entregue");
    CHECK(kstd::contains(sink_state.buf, "Voce ja comeu alguma coisa?"), "glue: bilhete da refeicao pergunta se ja comeu");

    // note_text_for(): todos os tipos cabem no bilhete.
    for (int i = 1; i <= 3; ++i) {
        char t[128] = "";
        note_text_for(static_cast<Kind>(i), t, sizeof(t));
        size_t n = 0;
        while (t[n]) ++n;
        CHECK(n > 0 && n <= 119, "glue: note_text_for cabe no bilhete para todos os tipos");
    }
    char empty[8] = "x";
    note_text_for(Kind::NONE, empty, sizeof(empty));
    CHECK(empty[0] == 0, "glue: note_text_for(NONE) produz texto vazio");
}

// ---------- ActionToast: Feito / Agora nao ----------
void test_action_toast() {
    Assistant a;
    Config cfg{};
    a.init(cfg, 0, 0, 600);
    // Forca uma pausa devida e pendente.
    Kind k = a.tick(50 * 60000ULL, 0, 650, false, false);
    CHECK(k == Kind::PAUSE && a.pending() == Kind::PAUSE, "glue: pausa fica pendente para o toast");
    ActionToast t{};
    t.show(k, 50 * 60000ULL, 30000);
    CHECK(t.state() == ToastState::SHOWN && t.kind() == Kind::PAUSE, "glue: toast mostra a pausa");
    CHECK(t.tick(50 * 60000ULL + 29999) == ToastState::SHOWN, "glue: toast ainda visivel antes do TTL");
    t.press_done(a, 50 * 60000ULL + 10000, 0);
    CHECK(t.state() == ToastState::DONE, "glue: 'Feito' marca o toast como DONE");
    CHECK(a.pending() == Kind::NONE, "glue: 'Feito' limpa o pendente no Assistant");
    // ms_until_next() e o minimo entre pausa e agua: com agua ligada, o
    // proximo e a agua (devida aos 90 min, faltando 39min50s). Para medir
    // so a pausa, desliga-se a agua na configuracao.
    CHECK(a.ms_until_next(50 * 60000ULL + 10000) == (90 * 60000ULL - (50 * 60000ULL + 10000)),
          "glue: ms_until_next e o minimo (agua) apos o 'Feito' da pausa");
    {
        Config cfg_pause_only{};
        cfg_pause_only.water_every_min = 0;
        Assistant ap;
        ap.init(cfg_pause_only, 0, 0, 600);
        Kind kp = ap.tick(50 * 60000ULL, 0, 650, false, false);
        ActionToast tp{};
        tp.show(kp, 50 * 60000ULL, 30000);
        tp.press_done(ap, 50 * 60000ULL + 10000, 0);
        CHECK(ap.ms_until_next(50 * 60000ULL + 10000) == 50 * 60000ULL,
              "glue: 'Feito' reinicia o contador da pausa (so pausa ligada)");
    }

    // Agora nao: adia e o lembrete volta sozinho.
    Assistant b;
    b.init(cfg, 0, 0, 600);
    Kind k2 = b.tick(50 * 60000ULL, 0, 650, false, false);
    ActionToast t2{};
    t2.show(k2, 50 * 60000ULL, 30000);
    t2.press_snooze(b, 50 * 60000ULL + 5000);
    CHECK(t2.state() == ToastState::SNOOZED, "glue: 'Agora nao' marca o toast como SNOOZED");
    CHECK(b.pending() == Kind::NONE, "glue: 'Agora nao' limpa o pendente no Assistant");
    CHECK(b.tick(50 * 60000ULL + 6000, 0, 650, false, false) == Kind::NONE,
          "glue: lembrete adiado nao volta antes dos 15 min");
    CHECK(b.tick(50 * 60000ULL + 5000 + 15 * 60000ULL, 0, 665, false, false) == Kind::PAUSE,
          "glue: lembrete adiado volta apos 15 min");

    // Expirar sem resposta nao apaga o lembrete no Assistant.
    Assistant c;
    c.init(cfg, 0, 0, 600);
    Kind k3 = c.tick(50 * 60000ULL, 0, 650, false, false);
    ActionToast t3{};
    t3.show(k3, 50 * 60000ULL, 30000);
    CHECK(t3.tick(50 * 60000ULL + 30000) == ToastState::EXPIRED, "glue: toast expira apos o TTL sem resposta");
    CHECK(c.pending() == Kind::PAUSE, "glue: expirar o toast nao apaga o pendente no Assistant");
    // Botoes sem toast visivel nao fazem nada.
    ActionToast t4{};
    t4.press_done(c, 0, 0);
    t4.press_snooze(c, 0);
    CHECK(t4.state() == ToastState::IDLE, "glue: botoes sem toast visivel nao mudam nada");
}

// ---------- FullscreenVideo ----------
void test_fullscreen_video() {
    CHECK(!fullscreen_video_active(nullptr, 0), "glue: sem janelas, sem video em tela cheia");
    WindowInfo none[1] = {};
    CHECK(!fullscreen_video_active(none, 1), "glue: janela vazia nao e video em tela cheia");
    WindowInfo w[3] = {};
    w[0] = WindowInfo{true, false, true};   // player aberto, nao maximizado
    w[1] = WindowInfo{false, true, true};   // terminal maximizado: nao e midia
    w[2] = WindowInfo{true, true, false};   // camera maximizada, mas fechada
    CHECK(!fullscreen_video_active(w, 3), "glue: midia nao maximizada / nao-midia maximizada / fechada nao contam");
    w[0].maximized = true;
    CHECK(fullscreen_video_active(w, 3), "glue: player aberto e maximizado conta como video em tela cheia");
    w[0].open = false;
    CHECK(!fullscreen_video_active(w, 3), "glue: player fechado deixa de contar");
}

} // namespace gooseglue_t

void test_goose_glue() {
    printf("== Cola do Goose v2.1 (goose.txt, bilhete do Gaspar, toast com acoes, video em tela cheia)\n");
    gooseglue_t::test_goose_config();
    gooseglue_t::test_wellness_bridge();
    gooseglue_t::test_action_toast();
    gooseglue_t::test_fullscreen_video();
}
