// Testes Goose (GiraOS Elite v2.1): cursor ocioso, bem-estar, teclado
// virtual e extensao v2.1 do instalador. Estilo host_sim: CHECK + printf,
// relogio simulado, sem hardware. Cobertura NOVA — nao duplica os 23
// cenarios de tests/installer_audit.cpp (que testam o instalador v1.8 em
// si); aqui sao testados os acrescimos v2.1 (pre-verificacao, progresso
// com cancelamento, snapshot/rollback GPT, resumo e `instalar`).
// O executor (run_goose_tests.cpp) define CHECK/printf antes de incluir.
#include "../ui/cursor_idle.hpp"
#include "../ui/wellness.hpp"
#include "../ui/vkeyboard.hpp"
#include "../ui/apps/installer_v21.hpp"

namespace goose_t {

using namespace cursoridle;
using namespace wellness;
using namespace vkeyboard;
using namespace installer_v21;

// ---------- cursor ocioso ----------
void test_cursor_idle() {
    printf("-- Cursor ocioso (esconde apos inatividade, nunca em arraste/selecao)\n");
    IdleCursor c;
    cursoridle::Config cfg{};
    c.init(cfg, 0);
    CHECK(!c.hidden(), "cursor: visivel no inicio");
    c.tick(2999);
    CHECK(!c.hidden(), "cursor: ainda visivel com 2999 ms de inatividade");
    c.tick(3000);
    CHECK(c.hidden(), "cursor: some aos 3000 ms (padrao)");
    c.on_activity(5000);
    CHECK(!c.hidden(), "cursor: qualquer atividade mostra de novo");
    c.tick(7999);
    CHECK(!c.hidden(), "cursor: atividade reinicia o prazo");
    c.tick(8000);
    CHECK(c.hidden(), "cursor: some 3000 ms apos a ultima atividade");

    // Tempo configuravel.
    c.init(cfg, 0);
    c.set_idle_timeout_ms(1000, 0);
    c.tick(999);
    CHECK(!c.hidden(), "cursor: timeout de 1000 ms respeitado (999 ms)");
    c.tick(1000);
    CHECK(c.hidden(), "cursor: timeout de 1000 ms respeitado (1000 ms)");

    // Arraste: nunca some; o prazo recomeca ao soltar.
    c.init(cfg, 0);
    c.set_dragging(true, 0);
    c.tick(60000);
    CHECK(!c.hidden(), "cursor: nao some durante arraste, mesmo parado 60 s");
    c.set_dragging(false, 60000);
    c.tick(62999);
    CHECK(!c.hidden(), "cursor: apos soltar, 2999 ms ainda visivel");
    c.tick(63000);
    CHECK(c.hidden(), "cursor: apos soltar, some 3000 ms depois");

    // Selecao de texto: mesma regra do arraste.
    c.init(cfg, 0);
    c.set_selecting(true, 0);
    c.tick(60000);
    CHECK(!c.hidden(), "cursor: nao some durante selecao de texto");
    c.set_selecting(false, 60000);
    c.on_activity(61000);   // tecla durante a selecao mostra o cursor
    CHECK(!c.hidden(), "cursor: tecla reaparece o cursor");
    c.tick(64000);
    CHECK(c.hidden(), "cursor: some 3000 ms apos a tecla");

    // Desligado ou timeout 0: nunca some.
    cursoridle::Config off{};
    off.enabled = false;
    c.init(off, 0);
    c.tick(3600000);
    CHECK(!c.hidden(), "cursor: desligado nunca some");
    cursoridle::Config zero{};
    zero.idle_ms = 0;
    c.init(zero, 0);
    c.tick(3600000);
    CHECK(!c.hidden(), "cursor: timeout 0 nunca some");

    // Relogio que volta no tempo nao esconde o cursor (a ultima atividade
    // passa a ser o instante do relogio que voltou: 12000 - 5000 = 7000).
    c.init(cfg, 10000);
    c.tick(5000);
    CHECK(!c.hidden(), "cursor: relogio para tras nao esconde");
    CHECK(c.idle_for_ms(12000) == 7000, "cursor: idle_for_ms mede desde a ultima atividade");
}

// ---------- bem-estar ----------
void test_wellness() {
    printf("-- Bem-estar (pausa, agua, refeicao; sem ser invasivo)\n");
    wellness::Config cfg{};
    Assistant w;
    const uint64_t MIN = 60000ULL;
    w.init(cfg, 0, 0, 8 * 60);   // dia 0, 08:00
    CHECK(w.tick(49 * MIN, 0, 8 * 60 + 49, false, false) == Kind::NONE, "bem-estar: nada antes dos 50 min");
    CHECK(w.tick(50 * MIN, 0, 8 * 60 + 50, false, false) == Kind::PAUSE, "bem-estar: pausa devida aos 50 min");
    CHECK(w.pending() == Kind::PAUSE, "bem-estar: lembrete fica pendente");
    CHECK(w.tick(51 * MIN, 0, 8 * 60 + 51, false, false) == Kind::NONE, "bem-estar: no maximo 1 lembrete pendente por vez");
    CHECK(w.tick(95 * MIN, 0, 8 * 60 + 95, false, false) == Kind::NONE, "bem-estar: agua nao atropela a pausa pendente");
    w.acknowledge(Kind::PAUSE, 51 * MIN, 0);
    CHECK(w.pending() == Kind::NONE, "bem-estar: 'feito' limpa o pendente");
    CHECK(w.tick(90 * MIN, 0, 8 * 60 + 90, false, false) == Kind::WATER, "bem-estar: agua devida aos 90 min");
    w.acknowledge(Kind::WATER, 90 * MIN, 0);
    CHECK(w.tick(101 * MIN, 0, 8 * 60 + 101, false, false) == Kind::PAUSE, "bem-estar: pausa reinicia 50 min apos ser feita");

    // "Agora nao" adia 15 min e o lembrete volta.
    w.init(cfg, 0, 0, 8 * 60);
    CHECK(w.tick(50 * MIN, 0, 8 * 60 + 50, false, false) == Kind::PAUSE, "bem-estar: pausa devida (adiamento)");
    w.snooze(50 * MIN);
    CHECK(w.pending() == Kind::NONE, "bem-estar: 'agora nao' limpa o pendente");
    CHECK(w.tick(64 * MIN, 0, 8 * 60 + 64, false, false) == Kind::NONE, "bem-estar: adiado por 15 min (14 min depois: nada)");
    CHECK(w.tick(65 * MIN, 0, 8 * 60 + 65, false, false) == Kind::PAUSE, "bem-estar: adiado volta aos 15 min");

    // Refeicao: uma vez por dia em cada horario; "ja comi" nao repete.
    // (Config so com refeicao, para pausa/agua nao interferirem.)
    wellness::Config meals_only{};
    meals_only.pause_every_min = 0;
    meals_only.water_every_min = 0;
    w.init(meals_only, 0, 0, 11 * 60);
    CHECK(w.tick(60 * MIN, 0, 12 * 60, false, false) == Kind::MEAL, "bem-estar: almoco as 12:00");
    w.acknowledge(Kind::MEAL, 60 * MIN, 0);
    CHECK(w.tick(120 * MIN, 0, 13 * 60, false, false) == Kind::NONE, "bem-estar: almoco nao repete no mesmo dia");
    CHECK(w.tick(120 * MIN, 1, 12 * 60, false, false) == Kind::MEAL, "bem-estar: almoco volta no dia seguinte");
    w.acknowledge(Kind::MEAL, 120 * MIN, 1);
    CHECK(w.tick(7 * 60 * MIN, 1, 19 * 60, false, false) == Kind::MEAL, "bem-estar: jantar as 19:00");

    // Refeicao adiada ("agora nao") NAO se perde: volta depois de 15 min.
    w.init(meals_only, 0, 0, 11 * 60);
    CHECK(w.tick(60 * MIN, 0, 12 * 60, false, false) == Kind::MEAL, "bem-estar: almoco devido (adiamento)");
    w.snooze(60 * MIN);
    CHECK(w.tick(70 * MIN, 0, 12 * 60 + 10, false, false) == Kind::NONE, "bem-estar: almoco adiado nao dispara antes do prazo");
    CHECK(w.tick(75 * MIN, 0, 12 * 60 + 15, false, false) == Kind::MEAL, "bem-estar: almoco adiado volta aos 15 min");
    w.acknowledge(Kind::MEAL, 75 * MIN, 0);
    CHECK(w.tick(80 * MIN, 0, 12 * 60 + 20, false, false) == Kind::NONE, "bem-estar: almoco feito apos adiar nao repete");

    // Horario de silencio/noturno: nada dispara; devido aparece ao acabar.
    w.init(cfg, 0, 0, 21 * 60);
    CHECK(w.tick(50 * MIN, 0, 22 * 60, false, false) == Kind::NONE, "bem-estar: silencio as 22:00 suprime a pausa");
    CHECK(w.tick(9 * 60 * MIN, 0, 23 * 60, false, false) == Kind::NONE, "bem-estar: silencio as 23:00 suprime");
    CHECK(w.tick(10 * 60 * MIN, 1, 7 * 60, false, false) == Kind::PAUSE, "bem-estar: pausa devida aparece as 07:00, fim do silencio");
    CHECK(w.in_quiet_hours(22 * 60) && w.in_quiet_hours(3 * 60) && !w.in_quiet_hours(12 * 60),
          "bem-estar: horario de silencio vira a meia-noite (22:00-07:00)");

    // Video em tela cheia e chamada adiam a exibicao, nao apagam.
    w.init(cfg, 0, 0, 8 * 60);
    CHECK(w.tick(50 * MIN, 0, 8 * 60 + 50, true, false) == Kind::NONE, "bem-estar: nunca interrompe video em tela cheia");
    CHECK(w.tick(50 * MIN, 0, 8 * 60 + 50, false, true) == Kind::NONE, "bem-estar: nunca interrompe chamada");
    CHECK(w.tick(50 * MIN, 0, 8 * 60 + 50, false, false) == Kind::PAUSE, "bem-estar: pausa aparece quando video/chamada acaba");

    // Modo silencioso: conta, nao mostra.
    wellness::Config sil{};
    sil.silent = true;
    w.init(sil, 0, 0, 8 * 60);
    CHECK(w.tick(50 * MIN, 0, 8 * 60 + 50, false, false) == Kind::NONE, "bem-estar: modo silencioso nao mostra lembrete");

    // Textos em pt-BR existem para os tres tipos.
    CHECK(title_for(Kind::PAUSE)[0] && body_for(Kind::PAUSE)[0] &&
          title_for(Kind::WATER)[0] && body_for(Kind::WATER)[0] &&
          title_for(Kind::MEAL)[0] && body_for(Kind::MEAL)[0],
          "bem-estar: titulos e textos em pt-BR para pausa/agua/refeicao");

    // Persistencia: ida e volta do texto.
    w.init(cfg, 0, 0, 8 * 60);
    w.acknowledge(Kind::PAUSE, 51 * MIN, 0);
    w.acknowledge(Kind::WATER, 90 * MIN, 0);
    char buf[256];
    w.serialize(buf, sizeof(buf));
    Assistant w2;
    w2.init(cfg, 0, 0, 8 * 60);
    CHECK(w2.parse(buf), "bem-estar: parse reconhece o texto serializado");
    CHECK(w2.ms_until_next(90 * MIN) == w.ms_until_next(90 * MIN),
          "bem-estar: serialize/parse preserva os contadores");
    Assistant w3;
    w3.init(cfg, 0, 0, 8 * 60);
    CHECK(w3.ms_until_next(0) == 50 * MIN, "bem-estar: ms_until_next e o menor intervalo (pausa 50 min)");
    CHECK(!w2.parse("lixo sem igual"), "bem-estar: parse rejeita texto sem campos");
}

// ---------- teclado virtual ----------
const KeyDef* find_cp(Layer layer, uint32_t cp) {
    for (int r = 0; r < ROW_COUNT; ++r) {
        int n = 0;
        const KeyDef* row_k = row(layer, r, n);
        for (int i = 0; i < n; ++i)
            if (row_k[i].special == Special::NONE && row_k[i].cp == cp) return &row_k[i];
    }
    return nullptr;
}
const KeyDef* find_special(Layer layer, Special s) {
    for (int r = 0; r < ROW_COUNT; ++r) {
        int n = 0;
        const KeyDef* row_k = row(layer, r, n);
        for (int i = 0; i < n; ++i)
            if (row_k[i].special == s) return &row_k[i];
    }
    return nullptr;
}

void test_vkeyboard() {
    printf("-- Teclado virtual (layout pt-BR, acentos mortos, navegacao, touch)\n");
    // Layout completo: letras, numeros, cedilha, acentos mortos.
    for (char c = 'a'; c <= 'z'; ++c)
        CHECK(find_cp(Layer::LETTERS, static_cast<uint32_t>(c)) != nullptr, "teclado: letra presente no layout");
    for (char c = '0'; c <= '9'; ++c)
        CHECK(find_cp(Layer::LETTERS, static_cast<uint32_t>(c)) != nullptr, "teclado: digito presente no layout");
    CHECK(find_cp(Layer::LETTERS, 0x00E7) != nullptr, "teclado: cedilha (ç) no layout");
    CHECK(find_special(Layer::LETTERS, Special::DEAD_ACUTE) && find_special(Layer::LETTERS, Special::DEAD_GRAVE) &&
          find_special(Layer::LETTERS, Special::DEAD_CIRC) && find_special(Layer::LETTERS, Special::DEAD_TILDE) &&
          find_special(Layer::LETTERS, Special::DEAD_DIAERESIS),
          "teclado: os 5 acentos mortos estao no layout");
    // Navegacao completa.
    CHECK(find_special(Layer::LETTERS, Special::LEFT) && find_special(Layer::LETTERS, Special::RIGHT) &&
          find_special(Layer::LETTERS, Special::UP) && find_special(Layer::LETTERS, Special::DOWN) &&
          find_special(Layer::LETTERS, Special::HOME) && find_special(Layer::LETTERS, Special::END) &&
          find_special(Layer::LETTERS, Special::PGUP) && find_special(Layer::LETTERS, Special::PGDN) &&
          find_special(Layer::LETTERS, Special::TAB) && find_special(Layer::LETTERS, Special::ESC),
          "teclado: setas, Home/End, PgUp/PgDn, Tab e Esc no layout");
    CHECK(find_special(Layer::LETTERS, Special::SHIFT) && find_special(Layer::LETTERS, Special::CAPS) &&
          find_special(Layer::LETTERS, Special::ALTGR) && find_special(Layer::LETTERS, Special::BACKSPACE) &&
          find_special(Layer::LETTERS, Special::DELETE_KEY) && find_special(Layer::LETTERS, Special::ENTER) &&
          find_special(Layer::LETTERS, Special::TO_SYMBOLS) && find_special(Layer::LETTERS, Special::HIDE),
          "teclado: Shift/Caps/AltGr/Apagar/Del/Enter/simbolos/ocultar no layout");
    // Simbolos: camada de simbolos tem os sinais basicos.
    CHECK(find_cp(Layer::SYMBOLS, '!') && find_cp(Layer::SYMBOLS, '@') && find_cp(Layer::SYMBOLS, '#') &&
          find_cp(Layer::SYMBOLS, '$') && find_cp(Layer::SYMBOLS, '%') && find_cp(Layer::SYMBOLS, '&') &&
          find_cp(Layer::SYMBOLS, '*') && find_cp(Layer::SYMBOLS, '?') && find_cp(Layer::SYMBOLS, '='),
          "teclado: camada de simbolos tem ! @ # $ % & * ? =");

    Keyboard kb;
    Output o{};
    // Letra simples e Shift de um toque.
    o = kb.press(*find_cp(Layer::LETTERS, 'a'));
    CHECK(o.type == Output::Type::CHAR && o.cp == 'a', "teclado: 'a' emite 'a'");
    kb.press(*find_special(Layer::LETTERS, Special::SHIFT));
    o = kb.press(*find_cp(Layer::LETTERS, 'b'));
    CHECK(o.type == Output::Type::CHAR && o.cp == 'B', "teclado: Shift+b emite 'B'");
    o = kb.press(*find_cp(Layer::LETTERS, 'c'));
    CHECK(o.cp == 'c', "teclado: Shift e de um toque so (proxima tecla volta minuscula)");
    // Caps Lock.
    kb.press(*find_special(Layer::LETTERS, Special::CAPS));
    o = kb.press(*find_cp(Layer::LETTERS, 'd'));
    CHECK(o.cp == 'D', "teclado: Caps+d emite 'D'");
    o = kb.press(*find_cp(Layer::LETTERS, 'e'));
    CHECK(o.cp == 'E', "teclado: Caps fica ligado ate desligar");
    kb.press(*find_special(Layer::LETTERS, Special::CAPS));
    o = kb.press(*find_cp(Layer::LETTERS, 'f'));
    CHECK(o.cp == 'f', "teclado: Caps desligado volta minuscula");
    // Shift sobre digito.
    kb.press(*find_special(Layer::LETTERS, Special::SHIFT));
    o = kb.press(*find_cp(Layer::LETTERS, '1'));
    CHECK(o.cp == '!', "teclado: Shift+1 emite '!'");
    // Acentos mortos: composicao pt-BR.
    kb.press(*find_special(Layer::LETTERS, Special::DEAD_ACUTE));
    o = kb.press(*find_cp(Layer::LETTERS, 'a'));
    CHECK(o.type == Output::Type::CHAR && o.cp == 0x00E1, "teclado: ´+a emite á");
    kb.press(*find_special(Layer::LETTERS, Special::DEAD_TILDE));
    o = kb.press(*find_cp(Layer::LETTERS, 'a'));
    CHECK(o.cp == 0x00E3, "teclado: ~+a emite ã");
    kb.press(*find_special(Layer::LETTERS, Special::DEAD_GRAVE));
    o = kb.press(*find_cp(Layer::LETTERS, 'e'));
    CHECK(o.cp == 0x00E8, "teclado: `+e emite è");
    kb.press(*find_special(Layer::LETTERS, Special::DEAD_CIRC));
    o = kb.press(*find_cp(Layer::LETTERS, 'o'));
    CHECK(o.cp == 0x00F4, "teclado: ^+o emite ô");
    kb.press(*find_special(Layer::LETTERS, Special::DEAD_DIAERESIS));
    o = kb.press(*find_cp(Layer::LETTERS, 'u'));
    CHECK(o.cp == 0x00FC, "teclado: ¨+u emite ü");
    CHECK(compose(DEAD_ACUTE, 'A') == 0x00C1 && compose(DEAD_TILDE, 'O') == 0x00D5 &&
          compose(DEAD_TILDE, 'n') == 0x00F1, "teclado: composicao tambem vale para maiusculas e ñ");
    // Acento morto sem composicao: emite o acento e a letra.
    kb.press(*find_special(Layer::LETTERS, Special::DEAD_ACUTE));
    o = kb.press(*find_cp(Layer::LETTERS, 'x'));
    CHECK(o.cp == DEAD_ACUTE && o.cp2 == 'x', "teclado: ´+x emite o acento e a letra");
    // Acento morto duas vezes: emite o proprio acento.
    kb.press(*find_special(Layer::LETTERS, Special::DEAD_CIRC));
    o = kb.press(*find_special(Layer::LETTERS, Special::DEAD_CIRC));
    CHECK(o.type == Output::Type::CHAR && o.cp == DEAD_CIRC, "teclado: ^^ emite o acento circunflexo");
    // Cedilha direta e AltGr.
    o = kb.press(*find_cp(Layer::LETTERS, 0x00E7));
    CHECK(o.cp == 0x00E7, "teclado: tecla ç emite ç");
    kb.press(*find_special(Layer::LETTERS, Special::ALTGR));
    o = kb.press(*find_cp(Layer::LETTERS, 'e'));
    CHECK(o.cp == 0x20AC, "teclado: AltGr+e emite €");
    // Troca de camada e volta.
    kb.press(*find_special(Layer::LETTERS, Special::TO_SYMBOLS));
    CHECK(kb.layer() == Layer::SYMBOLS, "teclado: botao de simbolos troca a camada");
    o = kb.press(*find_cp(Layer::SYMBOLS, '!'));
    CHECK(o.cp == '!', "teclado: camada de simbolos emite '!'");
    kb.press(*find_special(Layer::SYMBOLS, Special::TO_LETTERS));
    CHECK(kb.layer() == Layer::LETTERS, "teclado: ABC volta para as letras");
    // Edicao e navegacao saem como ACTION.
    o = kb.press(*find_special(Layer::LETTERS, Special::BACKSPACE));
    CHECK(o.type == Output::Type::ACTION && o.action == Special::BACKSPACE, "teclado: Apagar sai como acao");
    o = kb.press(*find_special(Layer::LETTERS, Special::DELETE_KEY));
    CHECK(o.type == Output::Type::ACTION && o.action == Special::DELETE_KEY, "teclado: Del sai como acao");
    o = kb.press(*find_special(Layer::LETTERS, Special::ENTER));
    CHECK(o.type == Output::Type::ACTION && o.action == Special::ENTER, "teclado: Enter sai como acao");
    o = kb.press(*find_special(Layer::LETTERS, Special::LEFT));
    CHECK(o.type == Output::Type::ACTION && o.action == Special::LEFT, "teclado: seta esquerda sai como acao");
    o = kb.press(*find_special(Layer::LETTERS, Special::HOME));
    CHECK(o.type == Output::Type::ACTION && o.action == Special::HOME, "teclado: Home sai como acao");
    CHECK(Keyboard::is_navigation(Special::LEFT) && Keyboard::is_navigation(Special::PGDN) && Keyboard::is_navigation(Special::ESC) &&
          !Keyboard::is_navigation(Special::ENTER) && !Keyboard::is_navigation(Special::NONE),
          "teclado: is_navigation classifica setas/Home/PgDn/Esc");
    // Deteccao automatica de touch.
    CHECK(should_show(true, 0, true), "teclado: modo automatico + toque + foco = mostra");
    CHECK(!should_show(false, 0, true), "teclado: modo automatico sem toque = nao mostra");
    CHECK(should_show(false, 1, true), "teclado: modo 'sempre' mostra mesmo sem toque");
    CHECK(!should_show(true, 2, true), "teclado: modo 'nunca' nao mostra mesmo com toque");
    CHECK(!should_show(true, 0, false), "teclado: sem campo de texto em foco = nao mostra");
    FocusHook hook;
    CHECK(!hook.visible(0), "teclado: gancho de foco comeca invisivel");
    hook.note_touch_event();
    hook.on_text_field_focus(true);
    CHECK(hook.visible(0), "teclado: toque + foco pelo gancho = visivel");
    hook.on_text_field_focus(false);
    CHECK(!hook.visible(0), "teclado: perder o foco esconde");
}

// ---------- instalador v2.1 ----------
// Disco falso em RAM (256 setores de 512 B) para snapshot/rollback.
static uint8_t g_fake_disk[256 * 512];
static bool fake_read(void* ctx, uint64_t lba, uint32_t n, void* buf) {
    (void)ctx;
    if (lba + n > 256) return false;
    memcpy(buf, g_fake_disk + static_cast<size_t>(lba) * 512, static_cast<size_t>(n) * 512);
    return true;
}
static bool fake_write(void* ctx, uint64_t lba, uint32_t n, const void* buf) {
    (void)ctx;
    if (lba + n > 256) return false;
    memcpy(g_fake_disk + static_cast<size_t>(lba) * 512, buf, static_cast<size_t>(n) * 512);
    return true;
}
static bool fake_flush(void* ctx) { (void)ctx; return true; }
static DiskIo fake_io() {
    DiskIo io{};
    io.read = fake_read; io.write = fake_write; io.flush = fake_flush;
    io.sectors = 256; io.sector_bytes = 512;
    return io;
}
static void fake_disk_fill() {
    for (size_t i = 0; i < sizeof(g_fake_disk); ++i)
        g_fake_disk[i] = static_cast<uint8_t>((i * 7 + 3) & 0xFF);
}

static PrecheckInput good_precheck() {
    static const uint8_t payload[] = {'a', 'b', 'c'};
    PrecheckInput in{};
    in.disk_present = true;
    in.disk_total_mib = 256;
    in.required_mib = 40;
    in.payload = payload;
    in.payload_size = 3;
    in.payload_pe_valid = true;
    in.battery_pct = 80;
    in.on_ac = false;
    in.min_battery_pct = 20;
    return in;
}

// Backend falso: simula install_to_disk() (progresso por etapas + erro).
struct FakeBackend {
    int calls = 0;
    bool fail = false;
    bool corrupt_disk = false;      // simula escrita parcial antes de falhar
    bool cancel_during = false;     // pede cancelamento no meio da copia
    ProgressTracker* tr = nullptr;
    static Outcome run(void* ctx, void (*progress_cb)(void*, int, const char*), void* progress_ctx) {
        auto* self = static_cast<FakeBackend*>(ctx);
        ++self->calls;
        progress_cb(progress_ctx, 15, "Gravando Protective MBR e cabecalhos GPT (Primario + Backup)...");
        if (self->corrupt_disk) {
            uint8_t lixo[512];
            for (size_t i = 0; i < sizeof(lixo); ++i) lixo[i] = 0xFF;
            fake_write(nullptr, 1, 1, lixo);
            fake_write(nullptr, 2, 1, lixo);
        }
        progress_cb(progress_ctx, 68, "Gravando carregador EFI/BOOT/BOOTX64.EFI...");
        if (self->cancel_during && self->tr) self->tr->request_cancel();
        progress_cb(progress_ctx, 92, "Verificando integridade SHA-256 de BOOTX64.EFI no disco...");
        Outcome o{};
        if (self->fail) {
            kstd::strcpy_safe(o.error, "Falha simulada na gravacao.", sizeof(o.error));
            return o;
        }
        o.ok = true;
        o.files_copied = 3;
        o.bytes_written = 123456;
        o.sha256_verified = true;
        kstd::strcpy_safe(o.efi_sha256_hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", sizeof(o.efi_sha256_hex));
        return o;
    }
};

// Relogio falso para o resumo: 1a leitura 1000 ms, depois 9000 ms.
static uint64_t g_fake_clock_vals[2] = {1000, 9000};
static int g_fake_clock_i = 0;
static uint64_t fake_clock(void*) {
    uint64_t v = g_fake_clock_vals[g_fake_clock_i < 2 ? g_fake_clock_i : 1];
    ++g_fake_clock_i;
    return v;
}

// Sink de linhas que acumula o texto (para conferir o resumo).
struct CapSink {
    char buf[2048] = "";
    static void line(void* ctx, const char* text) {
        auto* self = static_cast<CapSink*>(ctx);
        kstd::strcat_safe(self->buf, text, sizeof(self->buf));
        kstd::strcat_safe(self->buf, "\n", sizeof(self->buf));
    }
};

void test_installer_v21() {
    printf("-- Instalador v2.1 (pre-verificacao, cancelamento, rollback, resumo, `instalar`)\n");
    // SHA-256 real do kernel: SHA-256("abc") conhecido.
    char hex[65];
    static const uint8_t abc[] = {'a', 'b', 'c'};
    sha256_hex_of(abc, 3, hex);
    CHECK(kstd::streq(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "instalador: SHA-256 do payload usa o SHA-256 real do kernel");
    CHECK(hex_equal_ci("BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD", hex),
          "instalador: comparacao de SHA-256 nao diferencia caixa");
    CHECK(!hex_equal_ci("00", hex) && !hex_equal_ci(hex, "ba7816bf"),
          "instalador: comparacao de SHA-256 rejeita hex curto/divergente");
    CHECK(required_mib_for(96 * 1024) == 38, "instalador: espaco minimo = 36 MiB + payload + 1 MiB de margem");

    // Pre-verificacao: caso bom e cada recusa.
    {
        PrecheckResult r = run_prechecks(good_precheck());
        CHECK(r.ok && r.sha_computed, "instalador: pre-verificacao aprova o caso bom");
    }
    {
        PrecheckInput in = good_precheck(); in.disk_present = false;
        CHECK(!run_prechecks(in).ok, "instalador: pre-verificacao recusa disco ausente");
    }
    {
        PrecheckInput in = good_precheck(); in.disk_read_only = true;
        CHECK(!run_prechecks(in).ok, "instalador: pre-verificacao recusa disco somente leitura");
    }
    {
        PrecheckInput in = good_precheck(); in.disk_is_boot_device = true;
        CHECK(!run_prechecks(in).ok, "instalador: pre-verificacao recusa o disco de boot como destino");
    }
    {
        PrecheckInput in = good_precheck(); in.disk_total_mib = 10;
        CHECK(!run_prechecks(in).ok, "instalador: pre-verificacao recusa disco pequeno demais");
    }
    {
        PrecheckInput in = good_precheck(); in.payload = nullptr; in.payload_size = 0;
        CHECK(!run_prechecks(in).ok, "instalador: pre-verificacao recusa payload ausente");
    }
    {
        PrecheckInput in = good_precheck(); in.payload_pe_valid = false;
        CHECK(!run_prechecks(in).ok, "instalador: pre-verificacao recusa payload PE invalido");
    }
    {
        PrecheckInput in = good_precheck();
        in.expected_sha256_hex = "0000000000000000000000000000000000000000000000000000000000000000";
        CHECK(!run_prechecks(in).ok, "instalador: pre-verificacao recusa SHA-256 divergente");
    }
    {
        PrecheckInput in = good_precheck();
        in.expected_sha256_hex = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        CHECK(run_prechecks(in).ok, "instalador: pre-verificacao aprova SHA-256 esperado igual");
    }
    {
        PrecheckInput in = good_precheck(); in.battery_pct = 10;
        PrecheckResult r = run_prechecks(in);
        CHECK(!r.ok && kstd::contains(r.error, "10"), "instalador: bateria 10% sem CA recusa (minimo 20%)");
    }
    {
        PrecheckInput in = good_precheck(); in.battery_pct = 10; in.on_ac = true;
        CHECK(run_prechecks(in).ok, "instalador: bateria 10% COM carregador aprova");
    }
    {
        PrecheckInput in = good_precheck(); in.battery_pct = -1;
        PrecheckResult r = run_prechecks(in);
        CHECK(r.ok && r.battery_warning, "instalador: bateria sem telemetria avisa, mas nao inventa numero nem recusa");
    }

    // Classificacao de etapa a partir do texto do instalador v1.13.
    CHECK(stage_from_text("Calculando tabela de particoes GPT UEFI...") == Stage::PRECHECK,
          "instalador: 'Calculando...' classifica como pre-verificacao");
    CHECK(stage_from_text("Gravando Protective MBR e cabecalhos GPT (Primario + Backup)...") == Stage::GPT,
          "instalador: texto de GPT classifica como GPT");
    CHECK(stage_from_text("Formatando EFI System Partition (FAT32 + FSInfo + FAT1/FAT2)...") == Stage::FORMAT_ESP,
          "instalador: texto de ESP classifica como formatacao");
    CHECK(stage_from_text("Gravando carregador EFI/BOOT/BOOTX64.EFI...") == Stage::COPY_EFI,
          "instalador: texto de EFI classifica como copia");
    CHECK(stage_from_text("Gravando configuracao giraos.cfg...") == Stage::COPY_CFG,
          "instalador: texto de cfg classifica como configuracao");
    CHECK(stage_from_text("Copiando arquivos iniciais para /disco...") == Stage::COPY_FILES,
          "instalador: texto de copia classifica como arquivos");
    CHECK(stage_from_text("Verificando integridade SHA-256 de BOOTX64.EFI no disco...") == Stage::VERIFY,
          "instalador: texto de SHA-256 classifica como verificacao");
    CHECK(kstd::streq(stage_name(Stage::ROLLED_BACK), "Revertido") &&
          kstd::streq(stage_name(Stage::PRECHECK), "Verificacao pre-instalacao"),
          "instalador: nomes de etapa em pt-BR");

    // Progresso: historico de etapas e cancelamento.
    {
        ProgressTracker tr;
        tr.begin();
        CHECK(tr.on_progress(5, "Calculando tabela de particoes GPT UEFI..."), "instalador: progresso sem cancelamento segue");
        CHECK(tr.stage() == Stage::PRECHECK && tr.pct() == 5, "instalador: progresso registra etapa e %");
        tr.on_progress(15, "Gravando Protective MBR e cabecalhos GPT (Primario + Backup)...");
        CHECK(tr.stage() == Stage::GPT && tr.history_count() == 2, "instalador: historico registra a troca de etapa");
        tr.request_cancel();
        CHECK(tr.cancel_requested() && !tr.on_progress(30, "Formatando EFI System Partition (FAT32 + FSInfo + FAT1/FAT2)..."),
              "instalador: apos pedir cancelamento, on_progress sinaliza parada");
    }

    // Snapshot/rollback GPT sobre o disco falso.
    {
        fake_disk_fill();
        DiskIo io = fake_io();
        GptSnapshot snap{};
        char err[128] = "";
        CHECK(take_snapshot(io, snap, err, sizeof(err)) && snap.valid, "instalador: snapshot GPT captura cabecalhos");
        uint8_t lixo[512];
        for (size_t i = 0; i < sizeof(lixo); ++i) lixo[i] = 0xEE;
        CHECK(fake_write(nullptr, 1, 1, lixo) && fake_write(nullptr, 255, 1, lixo), "instalador: corrupcao simulada apos snapshot");
        CHECK(g_fake_disk[512] == 0xEE, "instalador: disco falso corrompido de proposito");
        CHECK(restore_snapshot(io, snap, err, sizeof(err)), "instalador: rollback restaura a GPT");
        CHECK(g_fake_disk[512] != 0xEE && g_fake_disk[255 * 512] != 0xEE, "instalador: bytes originais voltam apos rollback");
        DiskIo tiny = fake_io(); tiny.sectors = 10;
        GptSnapshot bad{};
        CHECK(!take_snapshot(tiny, bad, err, sizeof(err)) && !bad.valid, "instalador: snapshot recusa disco pequeno demais");
        GptSnapshot wrong{};
        wrong.valid = true; wrong.sectors = 999;
        CHECK(!restore_snapshot(io, wrong, err, sizeof(err)), "instalador: rollback recusa snapshot de outro disco");
    }

    // Fluxo completo com backend falso.
    {
        fake_disk_fill();
        uint8_t antes[512];
        memcpy(antes, g_fake_disk + 512, 512);
        FakeBackend be{};
        CapSink cap{};
        LineSink sink{&cap, CapSink::line};
        ProgressTracker tr;
        InstallRequest req{};
        req.io = fake_io();
        req.precheck = good_precheck();
        req.backend.ctx = &be;
        req.backend.run = FakeBackend::run;
        req.sink = &sink;
        req.tracker = &tr;
        g_fake_clock_i = 0;
        req.now_ms_fn = fake_clock;
        Outcome o = install_flow(req);
        CHECK(kstd::contains(cap.buf, "Tempo: 8 s"),
              "instalador: resumo mede a duracao com o relogio injetado (8 s)");
        CHECK(o.ok && be.calls == 1 && o.files_copied == 3 && o.bytes_written == 123456,
              "instalador: fluxo bom instala e relata arquivos/bytes");
        CHECK(o.sha256_verified && tr.stage() == Stage::DONE && tr.pct() == 100,
              "instalador: fluxo bom termina em DONE 100% com SHA verificado");
        CHECK(kstd::contains(cap.buf, "concluida") && kstd::contains(cap.buf, "123456"),
              "instalador: resumo pos-instalacao em pt-BR com arquivos e bytes");
        CHECK(memcmp(antes, g_fake_disk + 512, 512) == 0, "instalador: fluxo bom nao altera a GPT alem do esperado");
    }
    {
        // Pre-verificacao falha: o backend nem e chamado, nada e gravado.
        fake_disk_fill();
        FakeBackend be{};
        CapSink cap{};
        LineSink sink{&cap, CapSink::line};
        InstallRequest req{};
        req.io = fake_io();
        req.precheck = good_precheck();
        req.precheck.battery_pct = 5;
        req.backend.ctx = &be;
        req.backend.run = FakeBackend::run;
        req.sink = &sink;
        Outcome o = install_flow(req);
        CHECK(!o.ok && be.calls == 0, "instalador: pre-verificacao falha nao chama o backend");
        CHECK(kstd::contains(o.error, "5"), "instalador: erro de bateria chega ao resultado");
    }
    {
        // Falha no meio: rollback restaura a GPT e o resumo avisa.
        fake_disk_fill();
        FakeBackend be{};
        be.fail = true;
        be.corrupt_disk = true;
        CapSink cap{};
        LineSink sink{&cap, CapSink::line};
        InstallRequest req{};
        req.io = fake_io();
        req.precheck = good_precheck();
        req.backend.ctx = &be;
        req.backend.run = FakeBackend::run;
        req.sink = &sink;
        Outcome o = install_flow(req);
        CHECK(!o.ok && o.rolled_back && !o.rollback_failed, "instalador: falha no meio faz rollback da GPT");
        CHECK(g_fake_disk[512] != 0xFF, "instalador: bytes corrompidos pelo backend voltam apos rollback");
        CHECK(kstd::contains(cap.buf, "FALHOU") && kstd::contains(cap.buf, "rollback"),
              "instalador: resumo de falha menciona o rollback");
    }
    {
        // Cancelamento antes de gravar: nada e instalado.
        fake_disk_fill();
        FakeBackend be{};
        ProgressTracker tr;
        tr.begin();
        tr.request_cancel();
        CapSink cap{};
        LineSink sink{&cap, CapSink::line};
        InstallRequest req{};
        req.io = fake_io();
        req.precheck = good_precheck();
        req.backend.ctx = &be;
        req.backend.run = FakeBackend::run;
        req.sink = &sink;
        req.tracker = &tr;
        Outcome o = install_flow(req);
        CHECK(!o.ok && o.cancelled && be.calls == 0, "instalador: cancelamento na pre-verificacao nao grava nada");
        CHECK(kstd::contains(cap.buf, "Cancelada") || kstd::contains(cap.buf, "cancelada"),
              "instalador: resumo de cancelamento avisa que nada foi alterado");
    }
    {
        // Cancelamento tardio (durante a copia): a instalacao boa e mantida
        // e o resumo diz isso, em vez de fingir que reverteu.
        fake_disk_fill();
        FakeBackend be{};
        be.cancel_during = true;
        ProgressTracker tr;
        be.tr = &tr;
        CapSink cap{};
        LineSink sink{&cap, CapSink::line};
        InstallRequest req{};
        req.io = fake_io();
        req.precheck = good_precheck();
        req.backend.ctx = &be;
        req.backend.run = FakeBackend::run;
        req.sink = &sink;
        req.tracker = &tr;
        Outcome o = install_flow(req);
        CHECK(o.ok && o.cancelled && !o.rolled_back, "instalador: cancelamento tardio mantem a instalacao boa");
        CHECK(kstd::contains(cap.buf, "cancelamento tardio"), "instalador: resumo explica o cancelamento tardio");
    }

    // Parser do comando `instalar`.
    {
        InstallArgs a{};
        const char* argv1[] = {"instalar", "2"};
        CHECK(parse_install_args(2, argv1, a) && a.valid && a.target_index == 2 && a.verify_sha,
              "instalador: 'instalar 2' aceita o alvo com SHA ligado");
        const char* argv2[] = {"instalar", "0", "--sem-sha", "--bateria-min", "30"};
        CHECK(parse_install_args(5, argv2, a) && a.target_index == 0 && !a.verify_sha && a.min_battery_pct == 30,
              "instalador: flags --sem-sha e --bateria-min 30");
        const char* argv3[] = {"instalar"};
        CHECK(!parse_install_args(1, argv3, a), "instalador: 'instalar' sem alvo mostra uso");
        const char* argv4[] = {"instalar", "x"};
        CHECK(!parse_install_args(2, argv4, a), "instalador: alvo nao numerico rejeitado");
        const char* argv5[] = {"instalar", "0", "--bateria-min", "150"};
        CHECK(!parse_install_args(4, argv5, a), "instalador: --bateria-min fora de 0..100 rejeitado");
        const char* argv6[] = {"instalar", "0", "--nada"};
        CHECK(!parse_install_args(3, argv6, a), "instalador: opcao desconhecida rejeitada");
    }
}

} // namespace goose_t

void test_goose() {
    printf("== Goose (instalador v2.1, cursor ocioso, bem-estar, teclado virtual)\n");
    goose_t::test_cursor_idle();
    goose_t::test_wellness();
    goose_t::test_vkeyboard();
    goose_t::test_installer_v21();
}
