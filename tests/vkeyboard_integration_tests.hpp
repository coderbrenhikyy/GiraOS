// Testes de integracao do teclado virtual no caminho de producao
// (GiraOS Elite v2.2 — fix do teclado virtual).
//
// Antes do fix, ui/vkeyboard.hpp era logica pura sem nenhum uso em
// producao: so o proprio header e estes testes o referenciavam. Estes
// testes PROVAM o caminho real, sobre um DesktopEnvironment de verdade
// (mesmo padrao de tests/run_integracao.cpp: init proprio, Compositor
// com VRAM em malloc, relogio e entrada simulados):
//   (a) toque (InputEvent.source==1) + foco em campo -> should_show /
//       visible verdadeiro e render_scene desenha o teclado (flag +
//       pixel do framebuffer);
//   (b) toque numa tecla -> caractere chega ao campo focado ('ç', 'á'
//       via acento morto + 'a', Shift+'a'='A', Backspace, setas);
//   (c) touch_mode=2 -> nunca aparece; touch_mode=1 -> aparece sem
//       toque; sem foco -> nao aparece; Ocultar esconde ate o foco mudar.
// O executor (host_sim.cpp, grupo "vkeyboard") define CHECK/printf
// antes de incluir, como em tests/goose_tests.hpp.
#include "../ui/desktop.hpp"
#include "../ui/device_class.hpp"

namespace vkbint_t {

using namespace vkeyboard;

// Fileiras/colunas do layout LETTERS (ui/vkeyboard.hpp) usadas nos testes.
static constexpr int R_NUM = 0, R_TOP = 1, R_HOME = 2, R_BOTTOM = 3, R_SPACE = 4, R_NAV = 5;
static constexpr int C_BACKSPACE = 10;    // fileira 0
static constexpr int C_DEAD_ACUTE = 10;   // fileira 1
static constexpr int C_E = 2;             // fileira 1
static constexpr int C_A = 0;             // fileira 2
static constexpr int C_CEDILLA = 9;       // fileira 2
static constexpr int C_ENTER = 12;        // fileira 2
static constexpr int C_SHIFT = 0;         // fileira 3
static constexpr int C_LEFT = 3;          // fileira 4
static constexpr int C_HIDE = 5;          // fileira 4
static constexpr int C_ESC = 0;           // fileira 5
static constexpr int C_END = 4;           // fileira 5

struct Env {
    void* ram = nullptr;
    void* vram = nullptr;
    BootInfo bi{};
    MemoryManager mm{};
    Compositor gfx{};
    Settings settings{};
    SystemStats stats{};
    Console con{};
    TaskScheduler sched{};
    OmniFS fs{};
    DesktopEnvironment desk{};

    bool init() {
        devc::state().touch_seen = false;   // estado global: cenario comeca limpo
        ram = malloc(64 << 20);
        vram = malloc(1280 * 720 * 4);
        if (!ram || !vram) return false;
        mm.init_raw(ram, 64 << 20, 64 << 20, 64 << 20);
        bi.total_ram_bytes = 8ULL << 30;
        bi.usable_ram_bytes = 8ULL << 30;
        bi.fb.base_addr = reinterpret_cast<uint64_t>(vram);
        bi.fb.size_bytes = 1280ULL * 720 * 4;
        bi.fb.width = 1280;
        bi.fb.height = 720;
        bi.fb.pixels_per_scanline = 1280;
        bi.fb.pixel_order = PixelOrder::BGRX;
        gfx.init(bi.fb, mm);
        fs.init(bi, "x86_64", "host");
        // Sem animacao de abertura de janela: com animacao, o retangulo
        // "quente" do terminal segue o quadro animado (160 ms) e um toque
        // imediato apos focar pode errar o corpo da janela no teste.
        settings.animations = false;
        // Fonte vetorial: o motor e global; inicializa uma vez por processo.
        static bool font_done = false;
        if (!font_done) {
            static uint8_t* farena = static_cast<uint8_t*>(malloc(2 << 20));
            if (!farena) return false;
            gfont::engine().init(farena, 2 << 20);
            font_done = true;
        }
        desk.init(bi, mm, sched, fs, settings, stats, con, gfx, nullptr);
        desk.set_screen_for_test(SystemScreen::DESKTOP);
        return true;
    }

    // Toque absoluto (0..65535) como o de uma tela touch (source==1).
    void touch(int32_t x, int32_t y, uint8_t buttons) {
        InputEvent ev;
        ev.type = InputEvent::Type::MOUSE;
        ev.absolute = 1;
        ev.dx = static_cast<int32_t>((static_cast<int64_t>(x) * 65535) / 1279);
        ev.dy = static_cast<int32_t>((static_cast<int64_t>(y) * 65535) / 719);
        ev.buttons = buttons;
        ev.source = 1;
        desk.handle_input(ev);
    }
    void tap(int32_t x, int32_t y) { touch(x, y, 1); touch(x, y, 0); }
    // Toque no centro de uma tecla do teclado virtual.
    void tap_key(int r, int c) {
        Rect kr = desk.vkeyboard_key_rect_for_test(r, c);
        tap(kr.cx(), kr.cy());
    }
    // Toque no corpo do terminal (acima do teclado, abaixo da barra de titulo).
    void tap_terminal_body() {
        Rect t = desk.window_rect(WIN_TERMINAL);
        tap(t.cx(), t.y + 80);
    }
    uint32_t pixel_at(int32_t x, int32_t y) { return gfx.pixel(x, y); }
};

void run() {
    printf("-- Teclado virtual integrado ao desktop (caminho de producao)\n");
    static Env e;
    CHECK(e.init(), "vkb-int: ambiente (desktop + compositor 1280x720) inicializado");
    if (!e.desk.window_open(WIN_TERMINAL)) e.desk.focus_for_test(WIN_TERMINAL);
    CHECK(e.desk.focused_window() == WIN_TERMINAL, "vkb-int: terminal focado (campo de texto principal)");

    // (c1) touch_mode=1 ("sempre") mostra o teclado mesmo sem nenhum toque.
    e.settings.touch_mode = 1;
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: touch_mode=1 mostra sem toque");
    e.desk.render_for_test();
    CHECK(e.desk.vkeyboard_drawn(), "vkb-int: touch_mode=1 desenha o teclado no quadro");
    e.settings.touch_mode = 0;

    // (c2) Modo automatico sem toque: nao mostra. Mouse (source==2) nao conta como toque.
    CHECK(!devc::state().touch_seen, "vkb-int: nenhum toque visto ainda");
    CHECK(!e.desk.vkeyboard_visible_for_test(), "vkb-int: modo automatico sem toque = nao mostra");
    {
        InputEvent mv;
        mv.type = InputEvent::Type::MOUSE;
        mv.absolute = 1;
        mv.dx = 32768; mv.dy = 32768; mv.buttons = 0; mv.source = 2;
        e.desk.handle_input(mv);
    }
    CHECK(!devc::state().touch_seen, "vkb-int: evento de mouse (source==2) nao marca toque");
    CHECK(!e.desk.vkeyboard_visible_for_test(), "vkb-int: mouse nao faz o teclado aparecer no modo automatico");

    // (a) Toque no corpo do terminal -> touch_seen, teclado visivel e desenhado.
    e.tap_terminal_body();
    CHECK(devc::state().touch_seen, "vkb-int: toque (source==1) marca touch_seen");
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: toque + foco no terminal = teclado visivel");
    e.desk.render_for_test();
    CHECK(e.desk.vkeyboard_drawn(), "vkb-int: render desenha o teclado (flag)");
    {
        Rect kb = e.desk.vkeyboard_rect_for_test();
        CHECK(!kb.empty() && kb.bottom() == 720 && kb.y > 400, "vkb-int: teclado ocupa a parte inferior (y>400, ate 720)");
        Rect ka = e.desk.vkeyboard_key_rect_for_test(R_HOME, C_A);
        CHECK(!ka.empty() && ka.w > 40 && ka.h == 46, "vkb-int: tecla 'a' tem geometria plausivel");
        uint32_t key_px = e.pixel_at(ka.x + 3, ka.y + 3);
        CHECK(key_px == e.gfx.pack(e.desk.theme().card), "vkb-int: pixel da tecla 'a' no framebuffer = cor da tecla (desenho real)");
        Rect kshift = e.desk.vkeyboard_key_rect_for_test(R_BOTTOM, C_SHIFT);
        uint32_t shift_px = e.pixel_at(kshift.x + 3, kshift.y + 3);
        CHECK(shift_px == e.gfx.pack(e.desk.theme().card), "vkb-int: Shift inativo usa a cor normal da tecla");
    }

    // (b) Digitacao pelo teclado virtual no terminal.
    e.tap_key(R_HOME, C_CEDILLA);
    CHECK(kstd::contains(e.desk.shell().input(), "ç"), "vkb-int: toque na tecla ç insere ç no terminal");
    e.tap_key(R_TOP, C_DEAD_ACUTE);
    e.tap_key(R_HOME, C_A);
    CHECK(kstd::contains(e.desk.shell().input(), "á"), "vkb-int: acento morto ´ + a insere á no terminal");
    e.tap_key(R_BOTTOM, C_SHIFT);
    e.desk.render_for_test();
    {
        Rect kshift = e.desk.vkeyboard_key_rect_for_test(R_BOTTOM, C_SHIFT);
        CHECK(e.pixel_at(kshift.x + 3, kshift.y + 3) == e.gfx.pack(e.desk.theme().accent),
              "vkb-int: Shift ativo desenha a tecla com a cor de destaque");
    }
    e.tap_key(R_HOME, C_A);
    CHECK(kstd::contains(e.desk.shell().input(), "A"), "vkb-int: Shift + a insere A no terminal");
    CHECK(kstd::streq(e.desk.shell().input(), "çáA"), "vkb-int: entrada do terminal e exatamente 'çáA'");
    CHECK(e.desk.focused_window() == WIN_TERMINAL, "vkb-int: tocar nas teclas nao tira o foco do terminal");
    e.tap_key(R_NUM, C_BACKSPACE);
    CHECK(kstd::streq(e.desk.shell().input(), "çá"), "vkb-int: Apagar remove o ultimo caractere");
    // Setas: LEFT move o cursor, 'x' entra no meio; END volta ao fim.
    e.tap_key(R_SPACE, C_LEFT);
    CHECK(e.desk.shell().cursor_cp() == 1, "vkb-int: seta esquerda move o cursor do terminal");
    e.tap_key(R_BOTTOM, 2);   // tecla 'x' do teclado virtual
    CHECK(kstd::streq(e.desk.shell().input(), "çxá"), "vkb-int: 'x' virtual inserido na posicao do cursor ('çxá')");
    e.tap_key(R_NAV, C_END);
    CHECK(e.desk.shell().cursor_cp() == 3, "vkb-int: End move o cursor para o fim");
    e.tap_key(R_NUM, C_BACKSPACE);
    e.tap_key(R_NUM, C_BACKSPACE);
    e.tap_key(R_NUM, C_BACKSPACE);
    CHECK(e.desk.shell().input()[0] == 0, "vkb-int: tres Apagar esvaziam a entrada");
    e.tap_key(R_HOME, C_ENTER);
    CHECK(e.desk.shell().input()[0] == 0, "vkb-int: Enter do teclado virtual submete (entrada continua vazia)");

    // Teclado fisico continua funcionando como antes.
    e.desk.handle_input(make_key(Key::CHAR, 0, 'z'));
    CHECK(kstd::streq(e.desk.shell().input(), "z"), "vkb-int: teclado fisico continua inserindo no terminal");
    e.desk.handle_input(make_key(Key::BACKSPACE));
    CHECK(e.desk.shell().input()[0] == 0, "vkb-int: Backspace fisico continua funcionando");

    // (c3) Spotlight: campo de busca tambem recebe os caracteres do teclado virtual.
    e.desk.open_popup_for_test(Popup::SPOTLIGHT);
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: busca (Spotlight) em foco tambem mostra o teclado");
    e.tap_key(R_TOP, C_E);
    CHECK(kstd::streq(e.desk.spotlight_query(), "e"), "vkb-int: tecla 'e' chega a busca do Spotlight");
    e.tap_key(R_NUM, C_BACKSPACE);
    CHECK(e.desk.spotlight_query()[0] == 0, "vkb-int: Apagar apaga na busca do Spotlight");
    e.tap_key(R_NAV, C_ESC);
    CHECK(e.desk.popup() == Popup::NONE, "vkb-int: Esc do teclado virtual fecha o Spotlight");

    // (c4) Busca do Explorador: Ctrl+F fisico foca a busca; tecla virtual digita nela.
    e.desk.focus_for_test(WIN_EXPLORER);
    CHECK(!e.desk.vkeyboard_visible_for_test(), "vkb-int: Explorador focado (sem busca) nao mostra o teclado");
    e.desk.handle_input(make_key(Key::CHAR, Mod::CTRL, 'f'));
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: busca do Explorador em foco mostra o teclado");
    e.tap_key(R_TOP, C_E);
    CHECK(kstd::streq(e.desk.explorer_filter_for_test(), "e"), "vkb-int: tecla 'e' chega ao filtro de busca do Explorador");
    e.tap_key(R_NAV, C_ESC);
    CHECK(!e.desk.vkeyboard_visible_for_test(), "vkb-int: Esc sai da busca e esconde o teclado");

    // (c5) Notas e IDE sao campos de texto mapeados.
    e.desk.focus_for_test(WIN_NOTES);
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: Notas em foco mostra o teclado");
    e.desk.focus_for_test(WIN_IDE);
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: IDE em foco mostra o teclado");

    // (c6) touch_mode=2 ("nunca") nao mostra mesmo com toque + foco.
    e.desk.focus_for_test(WIN_TERMINAL);
    e.settings.touch_mode = 2;
    CHECK(!e.desk.vkeyboard_visible_for_test(), "vkb-int: touch_mode=2 nao mostra mesmo com toque+foco");
    e.desk.render_for_test();
    CHECK(!e.desk.vkeyboard_drawn(), "vkb-int: touch_mode=2 nao desenha o teclado");
    e.settings.touch_mode = 0;
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: voltar ao automatico reexibe com toque+foco");

    // (c7) Sem foco em campo de texto, nao aparece.
    e.desk.focus_for_test(WIN_EXPLORER);
    CHECK(!e.desk.vkeyboard_visible_for_test(), "vkb-int: sem campo de texto em foco = nao mostra");

    // (c8) Ocultar esconde ate tocar de novo no campo.
    e.desk.focus_for_test(WIN_TERMINAL);
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: terminal em foco mostra o teclado (antes de Ocultar)");
    e.tap_key(R_SPACE, C_HIDE);
    CHECK(!e.desk.vkeyboard_visible_for_test(), "vkb-int: tecla Ocultar esconde o teclado");
    e.desk.render_for_test();
    CHECK(!e.desk.vkeyboard_drawn(), "vkb-int: apos Ocultar, o quadro nao desenha o teclado");
    e.tap_terminal_body();
    CHECK(e.desk.vkeyboard_visible_for_test(), "vkb-int: tocar no campo de texto reexibe o teclado apos Ocultar");
    e.desk.render_for_test();
    CHECK(e.desk.vkeyboard_drawn(), "vkb-int: apos reexibir, o quadro volta a desenhar o teclado");
}

} // namespace vkbint_t

void test_vkeyboard_integration() {
    printf("== Teclado virtual integrado (producao) ==\n");
    vkbint_t::run();
}
