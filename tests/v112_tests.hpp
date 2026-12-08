#pragma once
// GiraOS Elite v1.12: luz noturna agendada (horario e por do sol), lupa bilinear, captura por
// selecao de area, gravacao de tela em GIF, area de transferencia persistente e navegacao por
// teclado com anel de foco na central de controle.
#include "../ui/night_schedule.hpp"
#include "../ui/screen_rec.hpp"

namespace v112 {
inline int32_t ch(uint32_t v, int s) { return static_cast<int32_t>((v >> s) & 255); }
inline int32_t iabs(int32_t v) { return v < 0 ? -v : v; }
// distancia circular em minutos
inline int32_t dmin(int32_t a, int32_t b) { int32_t d = iabs(a - b) % 1440; return d > 720 ? 1440 - d : d; }
inline wallclock::DateTime at(int32_t y, uint32_t mo, uint32_t d, uint32_t h, uint32_t mi) { wallclock::DateTime t{}; t.year = y; t.month = mo; t.day = d; t.hour = h; t.minute = mi; return t; }
inline int gif_frames(const uint8_t* d, size_t n, int32_t& w, int32_t& h) {
    void* mem = kmalloc(sizeof(img::GifPlayer));
    if (!mem) return -1;
    img::GifPlayer* g = new (mem) img::GifPlayer();
    const char* err = nullptr;
    int fc = -1;
    if (g->open(d, n, &err)) { fc = g->frame_count(); w = g->width(); h = g->height(); }
    g->release();
    kfree(mem);
    return fc;
}
}  // namespace v112

void test_v112_unit() {
    using namespace v112;
    printf("== v1.12: agenda solar, lupa bilinear, gravacao e persistencia ==\n");
    // --- acos por Newton
    double worst = 0;
    for (int i = -1000; i <= 1000; i += 7) {
        double x = i / 1000.0, e = kmath::fabs(kmath::cos(nsched::acos_d(x)) - x);
        if (e > worst) worst = e;
    }
    CHECK(worst < 1e-9 && nsched::acos_d(1.0) == 0.0 && kmath::fabs(nsched::acos_d(0.0) - kmath::PI / 2) < 1e-12,
          "v1.12 acos (Newton sobre cos): |cos(acos x) - x| < 1e-9 em [-1, 1]");
    // --- nascer/por do sol contra tabelas publicadas (tolerancia de 6 min)
    nsched::SunTimes rio = nsched::sun_times(nsched::day_of_year(2026, 12, 5), -22.9, -43.2, -180);
    printf("    [diag] Rio 05/12: nasce %d:%02d poe %d:%02d\n", rio.rise_min / 60, rio.rise_min % 60, rio.set_min / 60, rio.set_min % 60);
    CHECK(!rio.polar_day && !rio.polar_night && dmin(rio.rise_min, 5 * 60 + 4) <= 6 && dmin(rio.set_min, 18 * 60 + 28) <= 6,
          "v1.12 sol no Rio em 05/12: nasce ~05:04 e se poe ~18:28 (UTC-3)");
    nsched::SunTimes lon = nsched::sun_times(nsched::day_of_year(2026, 6, 21), 51.5, -0.13, 60);
    printf("    [diag] Londres 21/06: nasce %d:%02d poe %d:%02d\n", lon.rise_min / 60, lon.rise_min % 60, lon.set_min / 60, lon.set_min % 60);
    CHECK(dmin(lon.rise_min, 4 * 60 + 43) <= 6 && dmin(lon.set_min, 21 * 60 + 21) <= 6, "v1.12 sol em Londres no solsticio de junho: ~04:43 e ~21:21 (BST)");
    nsched::SunTimes eq = nsched::sun_times(nsched::day_of_year(2026, 3, 20), 0.0, 0.0, 0);
    int32_t len = nsched::fwd(eq.rise_min, eq.set_min);
    CHECK(len >= 12 * 60 && len <= 12 * 60 + 12, "v1.12 equador no equinocio: dia de 12 h + refracao (ate 12 min)");
    nsched::SunTimes tn = nsched::sun_times(nsched::day_of_year(2026, 12, 21), 69.6, 18.9, 60);
    nsched::SunTimes td = nsched::sun_times(nsched::day_of_year(2026, 6, 21), 69.6, 18.9, 120);
    CHECK(tn.polar_night && !tn.polar_day && td.polar_day && !td.polar_night, "v1.12 Tromsø: noite polar em dezembro e sol da meia-noite em junho");
    // --- janela com rampa de 30 min (atravessando a meia-noite)
    int32_t a = 22 * 60, b = 7 * 60;
    CHECK(nsched::window_factor(23 * 60, a, b) == 256 && nsched::window_factor(22 * 60 + 15, a, b) == 128 && nsched::window_factor(6 * 60 + 45, a, b) == 128 &&
          nsched::window_factor(12 * 60, a, b) == 0 && nsched::window_factor(a, a, b) == 0 && nsched::window_factor(b, a, b) == 0 && nsched::window_factor(3 * 60, a, a) == 0,
          "v1.12 agenda: janela 22:00-07:00 com rampa linear de 30 min nas bordas, vazia fora e com inicio = fim");
    bool mono = true; int32_t prev = -1;
    for (int32_t m = a; m < a + 30; ++m) { int32_t f = nsched::window_factor(m % 1440, a, b); if (f < prev) mono = false; prev = f; }
    CHECK(mono, "v1.12 agenda: a rampa de entrada nunca recua");
    // --- intensidade efetiva e "ate a proxima borda"
    Settings st;
    st.night_mode = nsched::FIXED; st.night_from = 88; st.night_to = 28; st.night_light = 60;
    CHECK(nsched::effective(st, at(2026, 12, 5, 23, 30)) == 60 && nsched::effective(st, at(2026, 12, 5, 13, 0)) == 0 &&
          nsched::effective(st, at(2026, 12, 5, 13, 0), 1) == 60 && nsched::effective(st, at(2026, 12, 5, 23, 30), 0) == 0 &&
          nsched::effective(st, at(2026, 12, 5, 22, 15)) == 30,
          "v1.12 agenda: 60% dentro, 0 fora, forcar ligar/desligar e metade da intensidade no meio da rampa");
    st.night_mode = nsched::MANUAL; st.night_light = 42;
    CHECK(nsched::effective(st, at(2026, 12, 5, 13, 0)) == 42 && nsched::effective(st, at(2026, 12, 5, 13, 0), 0) == 42, "v1.12 modo manual ignora agenda e override (compativel com a v1.11)");
    st.night_mode = nsched::SUN; st.night_lat = -23; st.night_lon = -43; st.tz_offset_min = -180; st.night_light = 50;
    CHECK(nsched::effective(st, at(2026, 12, 5, 12, 0)) == 0 && nsched::effective(st, at(2026, 12, 5, 22, 0)) == 50 && nsched::in_window(st, at(2026, 12, 5, 2, 0)),
          "v1.12 por do sol no Rio: desligada ao meio-dia, ligada as 22:00 e ainda dentro as 02:00");
    // --- configuracoes v7 na NVRAM
    Settings s1;
    s1.night_mode = 2; s1.night_from = 80; s1.night_to = 24; s1.night_lat = -23; s1.night_lon = -43; s1.zoom_smooth = false;
    PersistedSettings p = s1.to_persisted();
    Settings s2; s2.load(p);
    PersistedSettings p6 = p; p6.version = 6;
    Settings s3; s3.load(p6);
    PersistedSettings bad = p; bad.night_mode = 9; bad.night_from = 200; bad.night_lat = 120; bad.night_lon_lo = 0x00; bad.night_lon_hi = 0x10;   // lon 4096
    Settings s4; s4.load(bad);
    CHECK(p.version >= 7 && s2.night_mode == 2 && s2.night_from == 80 && s2.night_to == 24 && s2.night_lat == -23 && s2.night_lon == -43 && !s2.zoom_smooth,
          "v1.12 NVRAM v7: modo, horario, latitude e longitude negativas e lupa ida e volta");
    CHECK(s3.night_mode == 0 && s3.night_lon == -43 && s3.zoom_smooth && s4.night_mode == 0 && s4.night_from == 88 && s4.night_lat == -23 && s4.night_lon == -43,
          "v1.12 NVRAM: registro v6 usa os padroes e valores fora da faixa sao rejeitados");
    // --- lupa bilinear
    CHECK(dfx::lerp_px(0xFF102030u, 0xFFF0E0D0u, 0) == 0xFF102030u && dfx::lerp_px(0xFF000000u, 0xFFFFFFFFu, 128) == 0xFF7F7F7Fu &&
          dfx::lerp_px(0xFFFF00FFu, 0xFFFF00FFu, 200) == 0xFFFF00FFu && dfx::lerp_px(0xFF00FF00u, 0xFF00FF00u, 77) == 0xFF00FF00u,
          "v1.12 lupa bilinear: extremos exatos, meio do preto ao branco = 127 e sem vazamento entre canais");
    bool lin = true;
    for (uint32_t f = 0; f < 256; f += 3) { uint32_t v = dfx::lerp_px(0xFF000000u, 0xFFFFFFFFu, f); if (static_cast<uint32_t>(ch(v, 8)) != (255 * f) >> 8) lin = false; }
    CHECK(lin && dfx::bilinear(0xFF000000u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF000000u, 128, 128) == 0xFF7F7F7Fu, "v1.12 lupa bilinear: interpolacao linear em todos os pesos e centro do xadrez = cinza medio");
    // --- gravacao: escala
    CHECK(srec::scale_for(1366, 768) == 3 && 1366 / 3 == 455 && srec::scale_for(640, 480) == 1 && srec::scale_for(3840, 2160) == 6 && 3840 / 6 <= img::GifEncoder::MAX_DIM && srec::scale_for(1, 1) == 1,
          "v1.12 gravacao: reducao s = teto(max/640) (1366x768 -> 455x256; 4K -> 640x360, sempre <= 1024)");
    // --- area de transferencia persistente
    ClipHistory H;
    kbuf cb;
    cb.append("senha123"); H.observe(cb);
    cb.clear(); cb.append("linha 1\nlinha 2 com ç"); H.observe(cb);
    cb.clear(); cb.append("fixado antigo"); H.observe(cb);
    H.toggle_pin(0); H.toggle_pin(1);   // fixa "fixado antigo" e o texto de 2 linhas
    kbuf ser; H.serialize(ser);
    ClipHistory R;
    int got = R.parse(ser.data, ser.size);
    bool order = got == 2 && kstd::streq(R.text(0), H.text(0)) && kstd::streq(R.text(1), H.text(1)) && R.pinned(0) && R.pinned(1);
    bool nopass = true;
    for (size_t i = 0; i + 8 <= ser.size; ++i) if (memcmp(ser.data + i, "senha123", 8) == 0) nopass = false;
    CHECK(order && nopass && H.dirty, "v1.12 area de transferencia: fixados (com quebra de linha e UTF-8) voltam na mesma ordem; nao fixados nunca vao ao disco");
    bool safe = true;
    for (size_t cut = 0; cut < ser.size; ++cut) { ClipHistory T; int k = T.parse(ser.data, cut); if (k < 0 || k > 2 || T.count() > ClipHistory::MAX) safe = false; T.release_all(); }
    uint32_t seed = 99;
    for (int it = 0; it < 300; ++it) {
        kbuf f; f.append("GCLIP1\n", 7);
        int n = 1 + it % 60;
        for (int i = 0; i < n; ++i) { seed = seed * 1103515245u + 12345u; char c = static_cast<char>("0123456789\nab"[(seed >> 16) % 13]); f.push(c); }
        ClipHistory T; T.parse(f.data, f.size); if (T.count() > ClipHistory::MAX) safe = false; T.release_all(); f.release();
    }
    CHECK(safe && R.parse("XCLIP1\n3\nabc\n", 14) == 0, "v1.12 area de transferencia: arquivo truncado em todas as posicoes e 300 arquivos aleatorios sem erro de memoria");
    H.release_all(); R.release_all(); cb.release(); ser.release();
    // --- texto com sinal
    char t[32] = ""; kstd::cat_i64(t, -43, sizeof(t)); char t2[32] = ""; kstd::cat_i64(t2, static_cast<int64_t>(-9223372036854775807LL - 1), sizeof(t2));
    CHECK(kstd::streq(t, "-43") && kstd::streq(t2, "-9223372036854775808"), "v1.12 cat_i64: negativos e INT64_MIN sem estouro");
}

void test_v112_showcase(Sim& s) {
    using namespace v112;
    DesktopEnvironment& d = kernel_desktop();
    Compositor& g = kernel_compositor();
    OmniFS& fs = kernel_fs();
    printf("== v1.12: cenario ==\n");
    close_all();
    key(Key::F4);   // terminal aberto: a area selecionada tem conteudo variado
    settle();

    // --- captura por selecao de area (Ctrl+Shift+4)
    char prev[160]; kstd::strcpy_safe(prev, d.last_screenshot().path, sizeof(prev));
    chord('$', Mod::CTRL | Mod::SHIFT);
    settle();
    CHECK(d.area_selecting(), "v1.12 Ctrl+Shift+4 abre a selecao de area (macOS)");
    move_to(s, 300, 200, 0);
    move_to(s, 300, 200, 1);
    move_to(s, 600, 380, 1);
    run_ms(40);
    shot(s, "v112_selecao_de_area");
    move_to(s, 800, 500, 1);
    move_to(s, 800, 500, 0);
    run_ms(300);   // o flash branco da captura (180 ms) precisa acabar antes de comparar com a tela
    const scap::Result ra = d.last_screenshot();
    bool dims = false, same = false;
    int na = ra.ok ? fs.resolve(ra.path, OmniFS::ROOT) : -1;
    if (na >= 0) {
        img::Image im; const char* err = nullptr;
        if (img::decode_png(reinterpret_cast<const uint8_t*>(fs.node(na).content), static_cast<size_t>(fs.node(na).size_bytes), im, &err)) {
            dims = im.w == 501 && im.h == 301;
            int diff = 0;
            for (int i = 0; i < 300 && dims; ++i) { int32_t x = (i * 89) % im.w, y = (i * 53) % im.h; if ((im.px[y * im.w + x] & 0xFFFFFF) != (g.pixel_raw(300 + x, 200 + y) & 0xFFFFFF)) ++diff; }
            same = dims && diff <= 3;   // cursor de texto do terminal pode piscar entre a captura e a leitura
            printf("    [diag] area %dx%d diferencas=%d %s\n", im.w, im.h, diff, ra.path);
        }
        im.release();
    }
    CHECK(!d.area_selecting() && ra.ok && !kstd::streq(ra.path, prev) && dims, "v1.12 captura de area: arrastar de (300,200) a (800,500) gera PNG 501x301");
    CHECK(same, "v1.12 captura de area: pixels iguais a tela, sem a moldura escura da selecao (300 amostras)");
    kstd::strcpy_safe(prev, d.last_screenshot().path, sizeof(prev));
    chord('s', Mod::SUPER | Mod::SHIFT);
    settle();
    bool win_sel = d.area_selecting();
    key(Key::ESC);
    settle();
    CHECK(win_sel && !d.area_selecting() && kstd::streq(d.last_screenshot().path, prev), "v1.12 Win+Shift+S abre a selecao (Windows) e Esc cancela sem salvar");
    // teclado: setas movem, Shift+setas redimensionam, Tab confirma
    move_to(s, 100, 120, 0);
    chord('$', Mod::CTRL | Mod::SHIFT);
    key(Key::RIGHT);                                   // ancora em (110,120)
    for (int i = 0; i < 5; ++i) key(Key::RIGHT, Mod::SHIFT);
    for (int i = 0; i < 3; ++i) key(Key::DOWN, Mod::SHIFT);
    key(Key::TAB);
    settle();
    CHECK(d.last_screenshot().ok && d.last_screenshot().w == 51 && d.last_screenshot().h == 31 && !kstd::streq(d.last_screenshot().path, prev),
          "v1.12 selecao pelo teclado: Shift+setas de 10 px e Tab confirmam 51x31 (acessivel sem mouse)");
    kstd::strcpy_safe(prev, d.last_screenshot().path, sizeof(prev));
    chord('$', Mod::CTRL | Mod::SHIFT);
    key(Key::ENTER);
    settle();
    CHECK(d.last_screenshot().ok && d.last_screenshot().w == static_cast<int32_t>(g.width()) && !kstd::streq(d.last_screenshot().path, prev), "v1.12 selecao: Enter captura a tela inteira");
    Rect tw = d.window_rect(WIN_TERMINAL);
    chord('$', Mod::CTRL | Mod::SHIFT);
    click_at(s, tw.x + tw.w / 2, tw.y + tw.h / 2);
    settle();
    CHECK(d.last_screenshot().ok && d.last_screenshot().h > 0 && d.last_screenshot().h <= tw.h && d.last_screenshot().w <= tw.w && d.last_screenshot().w >= tw.w - 2,
          "v1.12 selecao: clique sem arrastar captura a janela sob o ponteiro");

    // --- gravacao de tela (Win+Alt+R)
    d.set_record_format(srec::GIF);   // v1.13: o padrao passou a ser MP4; este teste cobre o GIF da v1.12
    chord('r', Mod::SUPER | Mod::ALT);
    CHECK(d.recording(), "v1.12 Win+Alt+R inicia a gravacao de tela");
    d.run_command("ls");
    run_ms(700);
    shot(s, "v112_gravando");
    int fr_live = d.recorder().frames();
    chord('r', Mod::SUPER | Mod::ALT);
    settle();
    const scap::Result rr = d.last_recording();
    int nr = rr.ok ? fs.resolve(rr.path, OmniFS::ROOT) : -1;
    int32_t gw = 0, gh = 0;
    int gf = nr >= 0 ? gif_frames(reinterpret_cast<const uint8_t*>(fs.node(nr).content), static_cast<size_t>(fs.node(nr).size_bytes), gw, gh) : -1;
    printf("    [diag] gravacao quadros ao vivo=%d arquivo=%d %dx%d %zu bytes %s\n", fr_live, gf, gw, gh, rr.bytes, rr.path);
    CHECK(!d.recording() && rr.ok && kstd::starts_with(rr.path, "/usuarios/admin/Vídeos/Gravações/Gravação ") && kstd::ends_with(rr.path, ".gif"),
          "v1.12 gravacao: Win+Alt+R de novo para e salva em Vídeos/Gravações");
    CHECK(gf >= 5 && gw == static_cast<int32_t>(g.width()) / srec::scale_for(static_cast<int32_t>(g.width()), static_cast<int32_t>(g.height())) && gh > 0,
          "v1.12 gravacao: GIF animado valido (decodificado), >= 5 quadros em 0,7 s e tamanho reduzido pela escala");
    d.set_record_format(srec::MP4);
    d.run_command("gravar");
    bool term_on = d.recording();
    run_ms(300);
    d.run_command("gravar");
    CHECK(term_on && !d.recording() && d.last_recording().ok && !kstd::streq(d.last_recording().path, rr.path), "v1.12 comando 'gravar' inicia e para pelo terminal");

    // --- luz noturna agendada (relogio do simulador: 29/11 por volta das 10:19 UTC, fuso 0)
    d.run_command("luz agendar 10:00 11:00");
    run_ms(1100);
    uint8_t ramp = d.night_now();
    printf("    [diag] agenda 10:00-11:00 intensidade efetiva=%u\n", ramp);
    int32_t x = 20, y = static_cast<int32_t>(g.height()) / 2;
    CHECK(kernel_settings().night_mode == nsched::FIXED && ramp > 0 && ramp < 50 && ch(g.shown_pixel(x, y), 0) <= ch(g.pixel_raw(x, y), 0),
          "v1.12 'luz agendar 10:00 11:00': ligada aos poucos (rampa de 30 min, abaixo dos 50%)");
    key(Key::F9);
    settle();
    shot(s, "v112_central_luz_agendada");
    key(Key::ESC);
    chord('n', Mod::CTRL | Mod::ALT);
    run_ms(1100);
    CHECK(d.night_now() == 0 && d.night_override() == 0, "v1.12 Ctrl+Alt+N na agenda: desliga ate a proxima borda (nao apaga a agenda)");
    d.run_command("luz agendar 22:00 07:00");
    run_ms(1100);
    CHECK(d.night_now() == 0 && d.night_override() == -1 && g.shown_pixel(x, y) == g.pixel_raw(x, y), "v1.12 agenda 22:00-07:00 de manha: desligada e cores exatas");
    d.run_command("luz sol -23 -43");
    run_ms(1100);
    CHECK(kernel_settings().night_mode == nsched::SUN && kernel_settings().night_lat == -23 && kernel_settings().night_lon == -43 && d.night_now() == 0,
          "v1.12 'luz sol -23 -43': modo por do sol com a posicao do Rio, desligada de dia");
    d.run_command("luz manual");
    d.run_command("luz desligar");
    run_ms(1100);
    CHECK(kernel_settings().night_mode == nsched::MANUAL && d.night_now() == 0, "v1.12 'luz manual' + 'luz desligar' voltam ao comportamento da v1.11");

    // --- lupa suave x nitida
    move_to(s, static_cast<int32_t>(g.width()) / 2, static_cast<int32_t>(g.height()) / 2); run_ms(40);
    for (int i = 0; i < 4; ++i) chord('+', Mod::SUPER);
    settle();
    auto distinct = [&]() {
        uint32_t seen[512]; int n = 0;
        for (int32_t yy = 200; yy < 560; yy += 12)
            for (int32_t xx = 300; xx < 1000; xx += 1) {
                uint32_t v = g.shown_pixel(xx, yy) & 0xFFFFFF; bool f = false;
                for (int k = 0; k < n; ++k) if (seen[k] == v) { f = true; break; }
                if (!f && n < 512) seen[n++] = v;
            }
        return n;
    };
    int smooth_n = distinct();
    shot(s, "v112_lupa_suave_4x");
    d.run_command("lupa nitida");
    settle();
    int sharp_n = distinct();
    printf("    [diag] lupa 4x cores distintas: suave=%d nitida=%d\n", smooth_n, sharp_n);
    CHECK(d.zoom_level() == 1024 && !g.zoom_smooth() && smooth_n > sharp_n, "v1.12 lupa 4x: a bilinear cria tons intermediarios que a nitida nao tem");
    d.run_command("lupa suave");
    key(Key::ESC, Mod::SUPER);
    settle();
    CHECK(g.zoom_smooth() && d.zoom_level() == 256 && g.shown_pixel(x, y) == g.pixel_raw(x, y), "v1.12 'lupa suave' e Win+Esc restauram a tela exata");

    // --- central de controle pelo teclado
    key(Key::F9);
    settle();
    bool tr0 = kernel_settings().transparency;
    key(Key::TAB); key(Key::TAB); key(Key::TAB); key(Key::TAB); key(Key::TAB); key(Key::TAB);   // foco no 6o mosaico (Transparencia; na v2.2 era o 3o — Bluetooth e Nao perturbe entraram antes dele)
    settle();
    shot(s, "v112_central_foco_teclado");
    key(Key::ENTER);
    settle();
    bool flipped = kernel_settings().transparency != tr0;
    key(Key::ENTER);
    settle();
    CHECK(d.popup() == Popup::CONTROL && flipped && kernel_settings().transparency == tr0, "v1.12 central de controle: Tab move o anel de foco e Enter aciona o mosaico");
    key(Key::DOWN); key(Key::DOWN); key(Key::DOWN); key(Key::DOWN);
    key(Key::ESC);
    settle();

    // --- area de transferencia: fixado sobrevive ao reinicio
    clipboard().clear(); clipboard().append("Fixado v1.12 — persistente"); run_ms(40);
    d.clip_history().toggle_pin(0);
    run_ms(40);
    int nf = fs.resolve("/disco/uso/area_transferencia.dat", OmniFS::ROOT);
    ClipHistory R;
    int got = nf >= 0 ? R.parse(fs.node(nf).content, static_cast<size_t>(fs.node(nf).size_bytes)) : -1;
    bool found = false;
    for (int i = 0; i < R.count(); ++i) if (kstd::streq(R.text(i), "Fixado v1.12 — persistente") && R.pinned(i)) found = true;
    CHECK(got >= 1 && found && !d.clip_history().dirty, "v1.12 Win+V: item fixado gravado em /disco/uso e relido como apos reiniciar");
    R.release_all();
    d.clip_history().toggle_pin(0);
    run_ms(40);

    key(Key::F1);
    settle();
    shot(s, "v112_atalhos");
    key(Key::ESC);
    close_all();
    settle();
}

