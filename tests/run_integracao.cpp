// GiraOS Elite v2.2 — Harness standalone da frente INTEGRACAO.
//
// Cobre, contra a arvore PATCHEADA (src-v2.2 + patches desta frente):
//   P-01  IDE: open_workspace vazio/nulo, guarda nula, close_tab, regressao UBSan
//   Editores: VideoEditorApp e PhotoEditorApp (estado, teclas, tick, render,
//             round-trip .vedit, importacao de midia, presets/undo)
//   Desktop/Shell: `veditor`/`foto` abrem as janelas; dispatch shelldrv
//             (tv cabo, radio fm, wifi/bt status) e `perf` ao vivo
//   Boot: cache::detect() + soc::tune() + gpu::detect() via hal::init (host)
//   Persistencia: catalogo de fotos, presets de radio, EPG de TV em /disco
//   Perf: classificar_ao_vivo() e painel com resolucao/GPU detectados
//   ConnectApp: modelos connectui ligados aos gerentes do Shell
//
// Compilar (a partir da raiz da arvore, ex. /tmp/v22work):
//   g++ -std=c++20 -O1 -g -fno-exceptions -fno-rtti -fno-math-errno
//       -Wall -Wextra -Werror -fsanitize=address,undefined
//       -fno-sanitize-recover=undefined
//       kernel/main.cpp arch/host/hal_host.cpp tests/run_integracao.cpp
//       tests/sock_bridge.cpp -o /tmp/run_integracao
// Rodar:
//   /tmp/run_integracao [fixtures]   (default: build/fixtures; sem fixtures,
//                                     os testes que precisam delas sao pulados
//                                     com nota, nunca inventados)
// Saida: "[PASS]/[FALHA] ..." por verificacao + totais; exit 0 se tudo passa.
#include "../kernel/kernel.hpp"
#include "../arch/host/hal_host.hpp"
#include "../arch/gpu.hpp"
#include "../arch/cache.hpp"
#include "../arch/soc.hpp"
#include "../kernel/cache_tune.hpp"
#include "../kernel/photo/catalog_store.hpp"
#include "../kernel/photo/catalog.hpp"
#include "../arch/radio_fm.hpp"
#include "../arch/tv_cable.hpp"
#include "../ui/perf_panel.hpp"
#include "../ui/shell_perf.hpp"
#include "../ui/desktop.hpp"
#include "../ui/ide.hpp"
#include "../ui/apps/app_video_editor_ui.hpp"
#include "../ui/apps/app_photo_editor.hpp"

extern "C" {
void* malloc(size_t);
void  free(void*);
void* memcpy(void*, const void*, size_t);
void* memset(void*, int, size_t);
int   printf(const char*, ...);
int   fflush(void*);
int   open(const char*, int, ...);
long  write(int, const void*, size_t);
int   close(int);
long  read(int, void*, size_t);
}

static int g_pass = 0, g_fail = 0, g_skip = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; printf("[PASS] %s\n", msg); } \
    else { ++g_fail; printf("[FALHA] %s (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)
#define SKIP(msg) do { ++g_skip; printf("[PULO] %s\n", msg); } while (0)

static const char* g_fixtures = "build/fixtures";

static bool has(const char* hay, const char* needle) {
    if (!hay || !needle) return false;
    size_t n = kstd::strlen(needle);
    if (!n) return true;
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i] == needle[i]) ++i;
        if (i == n) return true;
    }
    return false;
}

// Le um arquivo do hospedeiro para um kbuf (mesmo desenho do host_sim).
static bool host_read(const char* rel, kbuf& out) {
    char path[512];
    kstd::strcpy_safe(path, g_fixtures, sizeof(path));
    kstd::strcat_safe(path, "/", sizeof(path));
    kstd::strcat_safe(path, rel, sizeof(path));
    int fd = open(path, 0);
    if (fd < 0) return false;
    out.clear();
    char tmp[65536];
    for (;;) {
        long n = read(fd, tmp, sizeof(tmp));
        if (n <= 0) break;
        out.append(tmp, static_cast<size_t>(n));
    }
    close(fd);
    return true;
}

static int load_disk(OmniFS& fs) {
    kbuf lst;
    if (!host_read("disk.lst", lst)) return 0;
    int disco = fs.resolve("/disco", 0);
    int files = 0;
    const char* p = lst.c_str();
    while (*p) {
        char line[256]; size_t k = 0;
        while (*p && *p != '\n' && k < 255) line[k++] = *p++;
        line[k] = 0;
        if (*p) ++p;
        if (!k) continue;
        if (line[k - 1] == '/') { line[k - 1] = 0; fs.mkdirs(disco, line); continue; }
        char rel[300] = "disk/";
        kstd::strcat_safe(rel, line, sizeof(rel));
        kbuf b;
        if (!host_read(rel, b)) continue;
        char leaf[64];
        int parent = fs.resolve_parent(line, disco, leaf, sizeof(leaf));
        if (parent >= 0 && fs.create_bin(parent, leaf, false, b.c_str(), b.size) >= 0) ++files;
        b.release();
    }
    lst.release();
    return files;
}

// ------------------------------------------------------------------ ambiente
static BootInfo g_bi{};
static uint32_t* g_vram = nullptr;
static MemoryManager g_mm{};
static Compositor g_gfx{};
static Settings g_settings{};
static SystemStats g_stats{};
static Console g_con{};
static TaskScheduler g_sched{};
static audio::Player g_player{};

static void setup_env(int w, int h) {
    memset(&g_bi, 0, sizeof(g_bi));
    g_bi.total_ram_bytes = 8ULL << 30;
    g_bi.usable_ram_bytes = 8ULL << 30;
    g_vram = static_cast<uint32_t*>(malloc(static_cast<size_t>(w) * static_cast<size_t>(h) * 4));
    memset(g_vram, 0, static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    g_bi.fb.base_addr = reinterpret_cast<uint64_t>(g_vram);
    g_bi.fb.size_bytes = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4;
    g_bi.fb.width = static_cast<uint32_t>(w);
    g_bi.fb.height = static_cast<uint32_t>(h);
    g_bi.fb.pixels_per_scanline = static_cast<uint32_t>(w);
    g_bi.fb.pixel_order = PixelOrder::BGRX;
    void* ram = malloc(32 << 20);
    g_mm.init_raw(ram, 32 << 20, 32 << 20, 32 << 20);
    g_gfx.init(g_bi.fb, g_mm);
    hal::init(g_bi);
}

static Ui make_ui(Compositor& g, const Theme& th, HotRect* hots, int32_t* nhot, int32_t maxhot) {
    Ui ui;
    ui.g = &g;
    ui.t = &th;
    ui.pct = 100;
    ui.now_ms = 1000;
    ui.hot_list = hots;
    ui.hot_count = nhot;
    ui.hot_max = maxhot;
    return ui;
}

static bool any_pixel_differs(Compositor& g, uint32_t bg_packed) {
    for (int32_t y = 0; y < static_cast<int32_t>(g.height()); y += 4)
        for (int32_t x = 0; x < static_cast<int32_t>(g.width()); x += 4)
            if (g.pixel(x, y) != bg_packed) return true;
    return false;
}

static InputEvent ev_key(Key k, uint8_t mods = 0, uint32_t cp = 0) {
    InputEvent e{};
    e.type = InputEvent::Type::KEY;
    e.key = k;
    e.mods = mods;
    e.cp = cp;
    return e;
}

// ------------------------------------------------------------------ P-01: IDE
static void test_p01_ide() {
    printf("\n== P-01: IDE (guarda nula) ==\n");
    OmniFS fs;
    BootInfo bi{};
    fs.init(bi, "x86_64", "host");
    ShellContext ctx;
    ctx.fs = &fs;
    ide::Studio st;
    st.init(ctx);
    // Regressao do crash (host_sim.cpp:1169): diretorio inexistente.
    CHECK(!st.open_workspace(-1), "P-01: open_workspace(-1) devolve false");
    CHECK(st.active_tab() == nullptr, "P-01: active_tab() nulo apos falha (sem deref)");
    CHECK(st.tab_count() == 0, "P-01: nenhuma aba aberta apos falha");
    // Teclas e render no estudio vazio nao podem travar nem dereferenciar nulo.
    {
        st.handle_key(ev_key(Key::F5));
        st.handle_key(ev_key(Key::CHAR, 0, 'x'));
        Compositor g;
        MemoryManager mm;
        void* ram = malloc(4 << 20);
        mm.init_raw(ram, 4 << 20, 4 << 20, 4 << 20);
        FramebufferInfo fb{};
        auto* vr = static_cast<uint32_t*>(malloc(320 * 200 * 4));
        fb.base_addr = reinterpret_cast<uint64_t>(vr);
        fb.width = 320; fb.height = 200; fb.pixels_per_scanline = 320; fb.pixel_order = PixelOrder::BGRX;
        g.init(fb, mm);
        Theme th = make_theme(true, 0);
        st.render(g, {0, 0, 320, 200}, true, th, 1);
        CHECK(true, "P-01: F5/tecla/render no estudio vazio nao travam");
        free(vr);
        free(ram);
    }
    // Diretorio vazio (so subdiretorio, sem arquivo legivel).
    {
        int d = fs.mkdirs(OmniFS::ROOT, "/vazio");
        fs.mkdirs(d, "sub");
        CHECK(!st.open_workspace(d), "P-01: diretorio sem arquivo legivel devolve false");
        CHECK(st.active_tab() == nullptr, "P-01: active_tab() continua nulo");
    }
    // Diretorio com um unico .txt: o fallback abre o primeiro arquivo.
    {
        int d = fs.mkdirs(OmniFS::ROOT, "/txt");
        fs.create(d, "nota.txt", false, "ola\n");
        CHECK(st.open_workspace(d), "P-01: diretorio com .txt abre o fallback");
        CHECK(st.active_tab() != nullptr && st.tab_count() == 1, "P-01: uma aba apos fallback");
    }
    // Integridade do close_tab: fechar a aba 0 (via clique no botao X da
    // aba) nao move a ativa para outra aba. Sem a correcao, a ativa caia
    // para b.c; com ela, continua em c.c (mesmo node). Geometria do
    // render (escala 1, janela 800x600): barra de ferramentas 40 px,
    // arvore 220 px; aba 0 em x=220, botao X em x=tr.right()-24.
    {
        ide::Studio st2;
        st2.init(ctx);
        int d = fs.mkdirs(OmniFS::ROOT, "/tres");
        int n1 = fs.create(d, "a.c", false, "int a;\n");
        int n2 = fs.create(d, "b.c", false, "int b;\n");
        int n3 = fs.create(d, "c.c", false, "int c;\n");
        CHECK(st2.open_file(n1) && st2.open_file(n2) && st2.open_file(n3), "P-01: abre 3 arquivos");
        CHECK(st2.tab_count() == 3 && st2.active_tab() != nullptr, "P-01: 3 abas, ativa presente");
        int ativa_antes = st2.active_tab()->node;
        Compositor g;
        MemoryManager mm;
        void* ram = malloc(4 << 20);
        mm.init_raw(ram, 4 << 20, 4 << 20, 4 << 20);
        FramebufferInfo fb{};
        auto* vr = static_cast<uint32_t*>(malloc(800 * 600 * 4));
        fb.base_addr = reinterpret_cast<uint64_t>(vr);
        fb.width = 800; fb.height = 600; fb.pixels_per_scanline = 800; fb.pixel_order = PixelOrder::BGRX;
        g.init(fb, mm);
        Theme th = make_theme(true, 0);
        st2.render(g, {0, 0, 800, 600}, true, th, 1);
        // Botao X da aba 0: aba comeca em x=220, largura ~=81, X em ~277..293, y ~49..65.
        st2.click(285, 57, 2000);
        CHECK(st2.tab_count() == 2, "P-01: fechar aba 0 deixa 2 abas");
        CHECK(st2.active_tab() != nullptr && st2.active_tab()->node == ativa_antes,
              "P-01: fechar aba anterior nao move a aba ativa");
        free(vr);
        free(ram);
    }
    // Com fixtures: o workspace real abre o ponto de entrada (mesma
    // verificacao do grupo `ide` do host_sim).
    {
        OmniFS fsf;
        fsf.init(bi, "x86_64", "host");
        int n = load_disk(fsf);
        if (n <= 0) { SKIP("P-01: sem fixtures, workspace real nao testado aqui (ver grupo ide)"); return; }
        ide::Studio st3;
        ShellContext ctx3;
        ctx3.fs = &fsf;
        st3.init(ctx3);
        int dir = fsf.resolve("/disco/repos/c_app", 0);
        CHECK(dir >= 0, "P-01: /disco/repos/c_app presente com fixtures");
        if (dir < 0) return;
        bool opened = st3.open_workspace(dir);
        CHECK(opened && st3.active_tab(), "P-01: workspace real abre ao menos uma aba");
        if (!st3.active_tab()) return;
        CHECK(st3.tab_count() == 1 && kstd::streq(fsf.node(st3.active_tab()->node).name, "main.c"),
              "P-01: workspace real abre main.c como ponto de entrada");
    }
}

// ------------------------------------------------------------------ editores
static void test_editores() {
    printf("\n== Editores (video/foto) ==\n");
    OmniFS fs;
    BootInfo bi{};
    fs.init(bi, "x86_64", "host");
    AppEnv env;
    env.fs = &fs;
    env.settings = &g_settings;
    env.stats = &g_stats;
    env.info = &g_bi;
    env.desk = nullptr;

    // ---- VideoEditorApp
    {
        VideoEditorApp app;
        app.attach(env);
        app.on_open();
        CHECK(app.ready(), "video: on_open deixa o app pronto");
        CHECK(app.state().tl.ntracks == 5, "video: projeto padrao tem 5 faixas (V1/V2/A1/A2/T1)");
        CHECK(app.state().tl.width == 1920 && app.state().tl.height == 1080, "video: projeto padrao 1920x1080");
        CHECK(app.state().tl.tb.fps_num == 24, "video: projeto padrao 24 qps");
        // SPLIT sem clipe selecionado: erro registrado, sem crash.
        app.apply(veditor_app::Action::SPLIT);
        CHECK(app.error()[0] != 0, "video: SPLIT sem clipe registra erro (sem travar)");
        // Espaco alterna reproducao; tick avanca o playhead a 24 qps.
        int64_t p0 = app.playhead();
        app.key(ev_key(Key::CHAR, 0, ' '));
        CHECK(app.state().play == veditor_app::PlayState::PLAYING, "video: Espaco inicia a reproducao");
        app.tick(1000);
        app.tick(2000);
        CHECK(app.playhead() > p0, "video: tick() avanca o playhead durante a reproducao");
        app.key(ev_key(Key::CHAR, 0, ' '));
        CHECK(app.state().play != veditor_app::PlayState::PLAYING, "video: Espaco pausa a reproducao");
        // Round-trip .vedit: serializa, grava, reabre e confere o projeto.
        {
            char buf[65536];
            size_t need = 0;
            CHECK(veditor::serialize(app.state().tl, buf, sizeof buf, need), "video: serialize() do projeto padrao");
            int disco = fs.resolve("/disco", 0);
            int node = fs.create_bin(disco, "teste.vedit", false, buf, kstd::strlen(buf));
            CHECK(node >= 0, "video: .vedit gravado no OmniFS");
            VideoEditorApp app2;
            app2.attach(env);
            app2.on_open();
            CHECK(app2.open_node(node), "video: open_node() reabre o .vedit");
            CHECK(kstd::streq(app2.state().tl.name, app.state().tl.name) && app2.state().tl.ntracks == 5,
                  "video: projeto reaberto tem mesmo nome e 5 faixas");
            // Botao Exportar abre o painel de exportacao; enfileirar um
            // trabalho 720p e cancela-lo funciona (RenderQueue real).
            app2.click(VideoEditorApp::C_EXPORT, 0, 0);
            CHECK(app2.state().panel == veditor_app::Panel::EXPORT, "video: botao Exportar abre o painel");
            {
                vrender::ExportPreset p720 = vrender::preset_720p();
                CHECK(veditor_app::queue_job(app2.state(), p720, 240, "teste720"),
                      "video: queue_job() enfileira exportacao 720p");
                CHECK(app2.state().queue.njobs == 1, "video: fila tem 1 trabalho");
                app2.apply(veditor_app::Action::EXPORT_CANCEL);
                CHECK(app2.state().queue.jobs[0].state != vrender::JobState::RUNNING,
                      "video: cancelar exportacao nao deixa trabalho rodando");
            }
        }
        // Importacao de midia a partir de PPM gerado no OmniFS (sem
        // depender de fixture: as fixtures nao tem foto).
        {
            static const uint8_t ppm[] = {'P', '6', '\n', '2', ' ', '2', '\n', '2', '5', '5', '\n',
                                          255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0};
            int disco = fs.resolve("/disco", 0);
            int node = fs.create_bin(disco, "mini.ppm", false, ppm, sizeof(ppm));
            CHECK(node >= 0, "video: PPM 2x2 criado no OmniFS");
            VideoEditorApp app3;
            app3.attach(env);
            app3.on_open();
            CHECK(app3.open_node(node), "video: importa imagem PPM como midia");
            CHECK(app3.source_count() >= 1, "video: fonte importada registrada");
            CHECK(app3.state().tl.tracks[0].nclips >= 1, "video: clipe de 96 quadros na faixa V1");
        }
    }
    // ---- PhotoEditorApp (PPM gerado no OmniFS — sem depender de fixture)
    {
        OmniFS fsf;
        fsf.init(bi, "x86_64", "host");
        static const uint8_t ppm[] = {'P', '6', '\n', '2', ' ', '2', '\n', '2', '5', '5', '\n',
                                      255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0};
        int disco = fsf.resolve("/disco", 0);
        int node = fsf.create_bin(disco, "mini.ppm", false, ppm, sizeof(ppm));
        CHECK(node >= 0, "foto: PPM 2x2 criado no OmniFS");
        PhotoEditorApp app;
        AppEnv envf = env;
        envf.fs = &fsf;
        app.attach(envf);
        CHECK(app.open_node(node), "foto: open_node() abre PPM gerado");
        CHECK(app.preview_w() == 2, "foto: preview decodificado 2x2");
        app.apply_preset(0);
        app.undo();
        app.redo();
        CHECK(app.preview_w() == 2, "foto: preset + undo + redo mantem o preview 2x2");
    }
}

// Render real das duas janelas (Compositor + Theme + hot list).
static void test_render_apps() {
    printf("\n== Render das janelas (video/foto) ==\n");
    OmniFS fs;
    BootInfo bi{};
    fs.init(bi, "x86_64", "host");
    AppEnv env;
    env.fs = &fs;
    env.settings = &g_settings;
    env.stats = &g_stats;
    env.info = &g_bi;
    env.desk = nullptr;
    Theme th = make_theme(true, 0);
    static HotRect hots[512];
    int32_t nhot = 0;
    uint32_t bg = g_gfx.pack(Palette::OLED_BLACK);
    {
        VideoEditorApp app;
        app.attach(env);
        app.on_open();
        g_gfx.fill_rect(0, 0, g_gfx.width(), g_gfx.height(), Palette::OLED_BLACK);
        nhot = 0;
        Ui ui = make_ui(g_gfx, th, hots, &nhot, 512);
        app.render(ui, {0, 0, static_cast<int32_t>(g_gfx.width()), static_cast<int32_t>(g_gfx.height())}, true);
        CHECK(any_pixel_differs(g_gfx, bg), "video: render desenha pixels (nao e tela vazia)");
        CHECK(nhot > 0, "video: render registra areas clicaveis (hot list)");
    }
    {
        // Com imagem aberta (PPM gerado): toolbar + paineis com botoes.
        static const uint8_t ppm[] = {'P', '6', '\n', '2', ' ', '2', '\n', '2', '5', '5', '\n',
                                      255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0};
        int disco = fs.resolve("/disco", 0);
        int node = fs.create_bin(disco, "mini.ppm", false, ppm, sizeof(ppm));
        PhotoEditorApp app;
        app.attach(env);
        CHECK(node >= 0 && app.open_node(node), "foto: PPM aberto antes do render");
        g_gfx.fill_rect(0, 0, g_gfx.width(), g_gfx.height(), Palette::OLED_BLACK);
        nhot = 0;
        Ui ui = make_ui(g_gfx, th, hots, &nhot, 512);
        app.render(ui, {0, 0, static_cast<int32_t>(g_gfx.width()), static_cast<int32_t>(g_gfx.height())}, true);
        CHECK(any_pixel_differs(g_gfx, bg), "foto: render desenha pixels (nao e tela vazia)");
        CHECK(nhot > 0, "foto: render registra areas clicaveis (hot list)");
    }
}

// ------------------------------------------------------------------ desktop
static void test_desktop_shell() {
    printf("\n== Desktop/Shell (veditor/foto) ==\n");
    OmniFS fs;
    fs.init(g_bi, "x86_64", "host");
    if (load_disk(fs) <= 0) { SKIP("desktop: sem fixtures, probe com .vedit pulado (comandos sem arquivo seguem)"); }
    static DesktopEnvironment desk;
    desk.init(g_bi, g_mm, g_sched, fs, g_settings, g_stats, g_con, g_gfx, &g_player);
    CHECK(desk.app(WIN_VEDITOR) != nullptr, "desktop: VideoEditorApp registrado (WIN_VEDITOR=23)");
    CHECK(desk.app(WIN_PHOTO_EDITOR) != nullptr, "desktop: PhotoEditorApp registrado (WIN_PHOTO_EDITOR=24)");
    desk.run_command("veditor");
    CHECK(desk.focused_window() == WIN_VEDITOR, "desktop: `veditor` abre a janela do editor de video");
    CHECK(desk.veditor().ready(), "desktop: editor de video pronto apos abrir");
    desk.run_command("foto");
    CHECK(desk.focused_window() == WIN_PHOTO_EDITOR, "desktop: `foto` abre a janela do editor de foto");
    // Abrir um .vedit real pelo Shell.
    {
        veditor::Timeline tl;
        tl.width = 1280; tl.height = 720;
        kstd::strcpy_safe(tl.name, "Probe", sizeof(tl.name));
        tl.add_track(veditor::TrackKind::VIDEO, "V1");
        char buf[4096];
        size_t need = 0;
        CHECK(veditor::serialize(tl, buf, sizeof buf, need), "desktop: serialize() do projeto probe");
        int disco = fs.resolve("/disco", 0);
        int node = fs.create_bin(disco, "probe.vedit", false, buf, kstd::strlen(buf));
        CHECK(node >= 0, "desktop: probe.vedit criado");
        desk.run_command("veditor /disco/probe.vedit");
        CHECK(desk.focused_window() == WIN_VEDITOR, "desktop: `veditor /disco/probe.vedit` abre a janela");
        CHECK(kstd::streq(desk.veditor().state().tl.name, "Probe"),
              "desktop: projeto probe carregado no editor");
    }
    // Central de Conectividade ligada aos gerentes do Shell.
    {
        connectui::TabModel rm = desk.connect_app().driver_tab_model(ConnectApp::T_RADIO);
        CHECK(rm.n >= 2 && kstd::streq(rm.lines[0].label, "Sintonizador") && has(rm.lines[0].value, "nao detectado"),
              "connect: modelo radio sem sintonizador diz 'nao detectado'");
        connectui::TabModel tm = desk.connect_app().driver_tab_model(ConnectApp::T_TV);
        CHECK(tm.n >= 2 && has(tm.lines[0].value, "nao detectado"),
              "connect: modelo TV sem sintonizador diz 'nao detectado'");
        // Render da aba Radio com o cartao do sintonizador: sem crash.
        Theme th = make_theme(true, 0);
        static HotRect hots[512];
        int32_t nhot = 0;
        Ui ui = make_ui(g_gfx, th, hots, &nhot, 512);
        desk.connect_app().set_tab(ConnectApp::T_RADIO);
        desk.connect_app().render(ui, {0, 0, 800, 600}, true);
        desk.connect_app().set_tab(ConnectApp::T_TV);
        desk.connect_app().render(ui, {0, 0, 800, 600}, true);
        CHECK(true, "connect: render das abas Radio/TV com cartao do sintonizador nao trava");
    }
}

// ------------------------------------------------------------------ persistencia
static void test_persistencia() {
    printf("\n== Persistencia (/disco) ==\n");
    OmniFS fs;
    BootInfo bi{};
    fs.init(bi, "x86_64", "host");
    // Catalogo de fotos: ida e volta (API real: colecao por id, metodos por caminho).
    {
        edcat::Catalog c;
        int32_t col = c.add_collection("Ferias");
        CHECK(col >= 0, "persist: colecao criada");
        CHECK(c.add("/disco/fotos/praia.png", col), "persist: entrada adicionada ao catalogo");
        CHECK(c.rate("/disco/fotos/praia.png", 5), "persist: nota 5 aplicada");
        CHECK(c.set_flag("/disco/fotos/praia.png", edcat::Flag::PICK), "persist: flag PICK aplicada");
        CHECK(c.tag("/disco/fotos/praia.png", "praia"), "persist: palavra-chave aplicada");
        CHECK(persist::save_catalog(fs, c), "persist: catalogo salvo em /disco");
        edcat::Catalog c2;
        int n = persist::load_catalog(fs, c2);
        CHECK(n == 1, "persist: catalogo restaurado com 1 entrada");
        CHECK(c2.count_filtered(-1, -1, edcat::Flag::NONE, -1, false) == 1, "persist: entrada restaurada contavel");
        edcat::Entry* en = c2.find("/disco/fotos/praia.png");
        CHECK(en && en->rating == 5 && en->flag == edcat::Flag::PICK,
              "persist: nota e flag sobreviveram a ida e volta");
    }
    // Presets de radio: ida e volta + arquivo ausente.
    {
        radiofm::Presets p;
        radiofm::Station s{};
        s.freq_khz = 95500;
        s.band = radiofm::Band::FM;
        s.signal = 80;
        s.stereo = true;
        kstd::strcpy_safe(s.name, "Teste FM", sizeof(s.name));
        CHECK(p.save(3, s), "persist: preset 3 salvo em memoria");
        CHECK(persist::save_radio_presets(fs, p), "persist: presets salvos em /disco");
        radiofm::Presets p2;
        int n = persist::load_radio_presets(fs, p2);
        CHECK(n == 1, "persist: 1 preset restaurado");
        const radiofm::Station* r = p2.recall(3);
        CHECK(r && r->freq_khz == 95500 && kstd::streq(r->name, "Teste FM"),
              "persist: preset restaurado com frequencia e nome");
        OmniFS fs2;
        fs2.init(bi, "x86_64", "host");
        radiofm::Presets p3;
        CHECK(persist::load_radio_presets(fs2, p3) == -1, "persist: sem arquivo, load devolve -1");
    }
    // EPG de TV: ida e volta + linha malformada ignorada.
    {
        persist::EpgGuide g;
        tvcable::EitEvent ev{};
        ev.service_id = 7;
        ev.event_id = 42;
        ev.start_unix = 1796000000;
        ev.duration_s = 3600;
        kstd::strcpy_safe(ev.title, "Jornal", sizeof(ev.title));
        kstd::strcpy_safe(ev.text, "Noticias", sizeof(ev.text));
        CHECK(g.add(ev), "persist: evento EPG adicionado");
        CHECK(persist::save_epg(fs, g), "persist: EPG salvo em /disco");
        persist::EpgGuide g2;
        int n = persist::load_epg(fs, g2);
        CHECK(n == 1 && g2.n == 1, "persist: EPG restaurado com 1 evento");
        CHECK(g2.ev[0].event_id == 42 && kstd::streq(g2.ev[0].title, "Jornal"),
              "persist: evento EPG restaurado com titulo");
        // Linha malformada no arquivo: ignorada e contada, sem quebrar o resto.
        int disco = fs.resolve("/disco", 0);
        int cfg = fs.resolve("/disco/config", 0);
        (void)disco;
        int node = fs.find_child(cfg, "tv_epg.txt");
        CHECK(node >= 0, "persist: arquivo EPG existe para o teste de linha ruim");
        if (node >= 0) {
            CHECK(fs.write_bin(node, "LINHA RUIM SEM CAMPOS\n", 22, true) == FsError::OK,
                  "persist: acrescenta linha ruim ao arquivo EPG");
            persist::EpgGuide g3;
            int skipped = 0;
            int n3 = persist::load_epg(fs, g3, &skipped);
            CHECK(n3 == 1 && skipped >= 1, "persist: linha malformada ignorada e contada");
        }
    }
}

// ------------------------------------------------------------------ perf ao vivo
static void test_perf_vivo() {
    printf("\n== Perf ao vivo ==\n");
    // Classificador ao vivo: so regras com entrada medida.
    {
        shellperf::Medidas m;
        CHECK(shellperf::classificar_ao_vivo(m) == perf::Gargalo::Nenhum,
              "perf: sem medidas, gargalo Nenhum (nunca palpite)");
        m.quadro_ms = 20.0; m.cpu_pct = 85.0;
        CHECK(shellperf::classificar_ao_vivo(m) == perf::Gargalo::Cpu,
              "perf: quadro 20 ms + CPU 85% classifica CPU");
        m.quadro_ms = 8.0; m.cpu_pct = 85.0;
        CHECK(shellperf::classificar_ao_vivo(m) == perf::Gargalo::Nenhum,
              "perf: quadro rapido nao e gargalo mesmo com CPU alta");
        m.quadro_ms = 20.0; m.cpu_pct = 40.0; m.mem_util_pct = 97.0;
        CHECK(shellperf::classificar_ao_vivo(m) == perf::Gargalo::Memoria,
              "perf: memoria >= 95% classifica Memoria");
        m.mem_util_pct = -1; m.fila_travada = true;
        CHECK(shellperf::classificar_ao_vivo(m) == perf::Gargalo::FilaEntrada,
              "perf: fila travada classifica FilaEntrada");
    }
    // Painel com deteccao ao vivo: resolucao e GPU reais aparecem.
    {
        char buf[640];
        perf::format_painel(buf, sizeof buf, perf::Perfil::Medio, 16.6, -1.0,
                            perf::Gargalo::Cpu, 1280, 720, "GOP (fallback)");
        CHECK(has(buf, "1280x720"), "perf: painel mostra resolucao detectada 1280x720");
        CHECK(has(buf, "GOP (fallback)"), "perf: painel mostra GPU detectada");
        CHECK(has(buf, "CPU"), "perf: painel mostra o gargalo classificado");
        CHECK(has(buf, "n/d"), "perf: app sem medicao continua 'n/d'");
        perf::format_painel(buf, sizeof buf, perf::Perfil::Medio, 16.6, -1.0,
                            perf::Gargalo::Nenhum, 0, 0, nullptr);
        CHECK(has(buf, "n/d (sem deteccao)"), "perf: sem GPU detectada, painel diz 'n/d (sem deteccao)'");
    }
}

// ------------------------------------------------------------------ shell dispatch
static void test_shell_dispatch() {
    printf("\n== Shell (dispatch) ==\n");
    OmniFS fs;
    fs.init(g_bi, "x86_64", "host");
    static Console con;
    static Shell sh;
    static audio::Player pl;
    pl.init(&fs, hal::audio_sink());
    ShellContext ctx;
    ctx.info = &g_bi;
    ctx.fs = &fs;
    ctx.settings = &g_settings;
    ctx.stats = &g_stats;
    ctx.gfx = &g_gfx;
    ctx.player = &pl;
    sh.init(ctx, &con);
    auto run = [&](const char* c) { con.clear(); sh.execute(c); };
    auto said = [&](const char* needle) {
        for (int32_t i = 0; i < con.line_count(); ++i) { Tone tn; if (has(con.text_at(i, tn), needle)) return true; }
        return false;
    };
    run("veditor");
    CHECK(sh.take_action() == ShellAction::OPEN_VEDITOR, "shell: `veditor` -> OPEN_VEDITOR");
    run("foto");
    CHECK(sh.take_action() == ShellAction::OPEN_PHOTO, "shell: `foto` -> OPEN_PHOTO");
    run("video");
    CHECK(sh.take_action() == ShellAction::OPEN_VEDITOR, "shell: `video` (alias) -> OPEN_VEDITOR");
    run("photo");
    CHECK(sh.take_action() == ShellAction::OPEN_PHOTO, "shell: `photo` (alias) -> OPEN_PHOTO");
    run("veditor /nao/existe.vedit");
    CHECK(said("nao encontrado") || said("não encontrado") || said("nao existe"),
          "shell: `veditor` com caminho inexistente avisa, sem acao");
    CHECK(sh.take_action() == ShellAction::NONE, "shell: caminho inexistente nao dispara acao");
    run("tv cabo scan");
    CHECK(said("sintonizador"), "shell: `tv cabo scan` sem tuner responde com honestidade");
    run("tv cabo epg");
    CHECK(said("nao armazenada") || said("EPG"), "shell: `tv cabo epg` explica que EPG nao e armazenado");
    run("radio fm preset 1");
    CHECK(said("Preset vazio."), "shell: `radio fm preset 1` vazio responde 'Preset vazio.'");
    // MHz inteiro: decimal ("95.5") mostra o uso por desenho do shelldrv.
    run("radio fm 95");
    CHECK(said("nenhum sintonizador"), "shell: `radio fm` sem tuner responde com honestidade");
    run("radio fm scan");
    CHECK(said("nenhum sintonizador"), "shell: `radio fm scan` sem tuner responde com honestidade");
    run("wifi status");
    CHECK(said("Wi-Fi: sem dispositivo"), "shell: `wifi status` sem radio responde 'sem dispositivo'");
    run("bt status");
    CHECK(said("Bluetooth: sem controlador"), "shell: `bt status` sem controlador responde 'sem controlador'");
    // `perf` ao vivo: quadro e CPU medidos, resolucao e GPU detectados.
    g_stats.frame_us = 16600;
    g_stats.cpu_pct_x10 = 850;
    run("perf");
    CHECK(said("16 ms"), "shell: `perf` mostra quadro medido (16 ms)");
    CHECK(said("CPU"), "shell: `perf` classifica gargalo CPU ao vivo");
    CHECK(said("1280x720"), "shell: `perf` mostra resolucao real do framebuffer");
    CHECK(said("GOP (fallback)"), "shell: `perf` mostra GPU detectada no boot");
    g_stats.frame_us = 0;
    g_stats.cpu_pct_x10 = 0;
}

// ------------------------------------------------------------------ boot hooks
static void test_boot_hooks() {
    printf("\n== Boot (cache/soc/GPU) ==\n");
    // hal::init() ja rodou em setup_env(): cache detectada por CPUID real,
    // soc::tune() aplicado e gpu::detect() com fallback GOP.
    CHECK(cache::topology().detected, "boot: cache L1/L2/L3 detectada no host (CPUID real)");
    CHECK(cache::l1d_size() > 0 && cache::l2_size() > 0, "boot: L1d e L2 com tamanho > 0");
    CHECK(soc::tune().prefetch >= 128 && soc::tune().prefetch <= 512,
          "boot: soc::tune().prefetch dentro de [128, 512] apos deteccao");
    CHECK(gpu::info().kind == gpu::Kind::GOP_FALLBACK, "boot: GPU = GOP_FALLBACK no host (sem PCI, com framebuffer)");
    CHECK(gpu::info().gop_fb, "boot: gpu::info() registra framebuffer GOP presente");
    char gl[160];
    gpu::format_gpu(gl, sizeof gl);
    CHECK(has(gl, "GOP"), "boot: format_gpu() descreve o fallback GOP");
    char tl[160];
    CHECK(cache_tune::format_tune(tl, sizeof tl), "boot: format_tune() formata o tune de cache/soc");
    CHECK(has(tl, "Cache:"), "boot: format_tune() comeca com 'Cache:'");
    printf("  [info] tune: %s\n  [info] gpu: %s\n", tl, gl);
}

int main(int argc, char** argv) {
    static void* arena = malloc(768ULL << 20);
    kheap().init(arena, 768ULL << 20);
    if (argc >= 2) g_fixtures = argv[1];
    printf("== GiraOS v2.2 — harness INTEGRACAO ==\n  fixtures: %s\n", g_fixtures);
    setup_env(1280, 720);
    test_p01_ide();
    test_editores();
    test_render_apps();
    test_desktop_shell();
    test_persistencia();
    test_perf_vivo();
    test_shell_dispatch();
    test_boot_hooks();
    printf("\n== Totais: %d aprovadas, %d falhas, %d pulos ==\n", g_pass, g_fail, g_skip);
    return g_fail ? 1 : 0;
}
