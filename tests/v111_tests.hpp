#pragma once
// GiraOS Elite v1.11: luz noturna, filtros de cor, lupa, captura de tela, historico da area de
// transferencia e "Nao perturbe" que guarda no historico.
#include "../ui/display_fx.hpp"
#include "../ui/clip_history.hpp"

namespace v111 {
inline int32_t ch(uint32_t v, int s) { return static_cast<int32_t>((v >> s) & 255); }
inline uint32_t rgb(int r, int g, int b) { return 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b); }
}  // namespace v111

// Testes puros (grupo "v111" do modo unit)
void test_v111_unit() {
    using namespace v111;
    printf("== v1.11: pos-processamento de tela e area de transferencia ==\n");
    // --- luz noturna
    int32_t g = 0, b = 0;
    CHECK(dfx::night_kelvin(0) == 6500 && dfx::night_kelvin(50) == 4600 && dfx::night_kelvin(100) == 2700 && dfx::night_kelvin(200) == 2700,
          "v1.11 luz noturna: T = 6500 - 38 s (6500 K desligada, 4600 K em 50%, 2700 K em 100%, saturada)");
    dfx::night_gains(6500, g, b); bool id = g == 256 && b == 256;
    dfx::night_gains(2700, g, b); bool warm = g == 170 && b == 89;
    dfx::night_gains(5000, g, b); bool mid = g == 229 && b == 209;   // 4500..5500: 221 + 17*500/1000, 190 + 39*500/1000
    CHECK(id && warm && mid, "v1.11 luz noturna: ganhos Q8 nos pontos de Tanner Helland e interpolacao linear (5000 K = 229/209)");
    bool mono = true; int32_t pg = 999, pb = 999;
    for (int s = 0; s <= 100; ++s) { dfx::night_gains(dfx::night_kelvin(static_cast<uint8_t>(s)), g, b); if (g > pg || b > pb || b > g) mono = false; pg = g; pb = b; }
    CHECK(mono, "v1.11 luz noturna: verde e azul caem de forma monotona com a intensidade e o azul cai mais que o verde");

    dfx::Processor P;
    P.configure(0, dfx::NONE);
    bool ident = !P.color_active();
    uint32_t seed = 12345;
    for (int i = 0; i < 2000 && ident; ++i) { seed = seed * 1664525u + 1013904223u; uint32_t v = seed | 0xFF000000u; if (P.apply(v) != v) ident = false; }
    CHECK(ident, "v1.11 filtros: desligados = identidade exata (2000 cores aleatorias)");
    P.configure(100, dfx::NONE);
    uint32_t w = P.apply(rgb(255, 255, 255));
    CHECK(ch(w, 16) == 255 && ch(w, 8) == 169 && ch(w, 0) == 89, "v1.11 luz noturna 100%: branco vira (255,169,89) = 2700 K de Helland (255,169,87)/(255,254,250)");
    P.configure(0, dfx::GRAY);
    uint32_t gr = P.apply(rgb(255, 0, 0)), gg = P.apply(rgb(0, 255, 0)), gw = P.apply(rgb(255, 255, 255));
    CHECK(ch(gr, 16) == 54 && ch(gr, 8) == 54 && ch(gg, 0) == 182 && ch(gw, 0) == 255, "v1.11 tons de cinza: luma Rec. 709 (vermelho 54, verde 182, branco 255)");
    P.configure(0, dfx::INVERT);
    CHECK(P.apply(rgb(0x12, 0x34, 0x56)) == rgb(0xED, 0xCB, 0xA9) && P.apply(P.apply(rgb(7, 200, 99))) == rgb(7, 200, 99), "v1.11 cores invertidas: 255 - c e involucao");
    P.configure(0, dfx::CONTRAST);
    CHECK(ch(P.apply(rgb(128, 200, 20)), 16) == 128 && ch(P.apply(rgb(128, 200, 20)), 8) == 236 && ch(P.apply(rgb(128, 200, 20)), 0) == 0,
          "v1.11 alto contraste: 128 fixo, 200 -> 236, 20 -> 0 (ganho 1,5 saturado)");
    P.configure(0, dfx::DEUTAN);
    bool neutral = true;
    for (int x = 0; x < 256; x += 5) if (P.apply(rgb(x, x, x)) != rgb(x, x, x)) neutral = false;
    uint32_t red = P.apply(rgb(200, 60, 60));
    CHECK(neutral && ch(red, 0) > 60 && ch(red, 16) == 200, "v1.11 correcao vermelho/verde: cinzas intactos e o erro do vermelho vai para o azul");
    CHECK(P.configure(0, dfx::DEUTAN) == false && P.configure(0, dfx::GRAY) == true && P.configure(0, 99) == true && P.filter() == dfx::NONE,
          "v1.11 filtros: configure so informa mudanca real; filtro invalido vira 'nenhum'");
    // --- lupa
    bool fixed = true;
    static const int32_t QS[4] = {384, 512, 768, 1024};
    for (int32_t q : QS)
        for (int32_t c = 0; c < 1366; c += 61) {
            int32_t o = dfx::Zoom::origin(c, 1366, q);
            int32_t view = 1366 * 256 / q;
            if (o < 0 || o + view > 1366) fixed = false;
            int32_t back = (c - o) * q / 256;   // onde o ponto c aparece na tela
            if (back < c - q / 256 - 1 || back > c + 1) fixed = false;   // arredondamento: no maximo 1 pixel da fonte
        }
    CHECK(fixed, "v1.11 lupa: origem c - c/z mantem o ponto sob o ponteiro parado (erro <= 1 pixel da fonte) e nunca sai da tela");

    // --- historico da area de transferencia
    ClipHistory H;
    kbuf cb;
    cb.append("primeiro"); H.observe(cb);
    CHECK(!H.observe(cb) && H.count() == 1, "v1.11 area de transferencia: o mesmo conteudo nao duplica");
    cb.clear(); cb.append("segundo"); H.observe(cb);
    cb.clear(); cb.append("primeiro"); H.observe(cb);
    CHECK(H.count() == 2 && kstd::streq(H.text(0), "primeiro") && kstd::streq(H.text(1), "segundo"), "v1.11 area de transferencia: repetido sobe para o topo");
    H.toggle_pin(1);   // fixa "segundo"
    for (int i = 0; i < 20; ++i) { cb.clear(); cb.append("item "); cb.append_u64(static_cast<uint64_t>(i)); H.observe(cb); }
    bool kept = false;
    for (int i = 0; i < H.count(); ++i) if (kstd::streq(H.text(i), "segundo") && H.pinned(i)) kept = true;
    CHECK(H.count() == ClipHistory::MAX && kept && kstd::streq(H.text(0), "item 19"), "v1.11 area de transferencia: limite de 12, o fixado nunca sai");
    char pv[8];
    kbuf u; u.append("ação\nsegunda linha"); H.observe(u);
    H.preview(0, pv, sizeof(pv));   // "ação" = 6 bytes
    char pv2[5];
    H.preview(0, pv2, sizeof(pv2)); // cabe "aç" (3 bytes) + metade do "ã": nao pode cortar o UTF-8
    CHECK(kstd::streq(pv, "ação") && kstd::streq(pv2, "aç"), "v1.11 area de transferencia: previa so da 1a linha e sem cortar UTF-8");
    kbuf dst;
    int idx = -1;
    for (int i = 0; i < H.count(); ++i) if (kstd::streq(H.text(i), "segundo")) idx = i;
    H.paste_to(idx, dst);
    CHECK(kstd::streq(dst.c_str(), "segundo") && kstd::streq(H.text(0), "segundo") && !H.observe(dst), "v1.11 area de transferencia: colar do historico copia e sobe o item, sem duplicar");
    H.clear_unpinned();
    CHECK(H.count() == 1 && H.pinned(0), "v1.11 area de transferencia: 'limpar tudo' preserva os fixados");
    kbuf big; for (int i = 0; i < 20000; ++i) big.push('x');
    H.observe(big);
    CHECK(H.size(0) == ClipHistory::MAX_BYTES, "v1.11 area de transferencia: textos enormes ficam limitados a 8 KB no historico");
    H.release_all(); cb.release(); u.release(); dst.release(); big.release();
}

// Cenario na area de trabalho (modo scenario)
void test_v111_showcase(Sim& s) {
    using namespace v111;
    DesktopEnvironment& d = kernel_desktop();
    Compositor& g = kernel_compositor();
    OmniFS& fs = kernel_fs();
    printf("== v1.11: cenario ==\n");
    close_all();
    settle();

    // captura de tela inteira (Ctrl+Shift+3)
    chord('#', Mod::CTRL | Mod::SHIFT);
    settle();
    CHECK(d.last_screenshot().ok, "v1.11 Ctrl+Shift+3 dispara a captura");
    // comparacao exata: captura direta, sem nenhum quadro entre ela e a leitura do backbuffer
    d.take_screenshot(false);
    const scap::Result r1 = d.last_screenshot();
    int n1 = r1.ok ? fs.resolve(r1.path, OmniFS::ROOT) : -1;
    bool png_ok = false, same = false;
    if (n1 >= 0) {
        img::Image im; const char* err = nullptr;
        png_ok = img::decode_png(reinterpret_cast<const uint8_t*>(fs.node(n1).content), static_cast<size_t>(fs.node(n1).size_bytes), im, &err) &&
                 im.w == static_cast<int32_t>(g.width()) && im.h == static_cast<int32_t>(g.height());
        if (png_ok) {
            int diff = 0;
            for (int i = 0; i < 400; ++i) { int32_t x = (i * 97) % im.w, y = (i * 61) % im.h; if ((im.px[y * im.w + x] & 0xFFFFFF) != (g.pixel_raw(x, y) & 0xFFFFFF)) ++diff; }
            same = diff == 0;
            printf("    [diag] captura %dx%d %zu bytes diferencas=%d %s\n", im.w, im.h, r1.bytes, diff, r1.path);
        }
        im.release();
    }
    CHECK(r1.ok && n1 >= 0 && png_ok, "v1.11 captura (Ctrl+Shift+3): PNG da tela inteira em Imagens/Capturas, decodificado com o tamanho da tela");
    CHECK(same, "v1.11 captura: pixels do PNG iguais ao quadro da tela (400 amostras)");
    CHECK(kstd::starts_with(r1.path, "/usuarios/admin/Imagens/Capturas/Captura ") && d.history_count() > 0 && has_c(d.history_msg(0), "Capturas"),
          "v1.11 captura: nome no estilo do macOS e aviso no historico");
    // janela em foco (v1.12: Ctrl+Shift+5; Ctrl+Shift+4 virou selecao de area)
    key(Key::F4);
    settle();
    chord('%', Mod::CTRL | Mod::SHIFT);
    settle();
    Rect tw = d.window_rect(WIN_TERMINAL);
    const scap::Result r2 = d.last_screenshot();
    printf("    [diag] janela foco=%d rect=%d,%d %dx%d captura ok=%d %dx%d %s\n", d.focused_window(), tw.x, tw.y, tw.w, tw.h, r2.ok, r2.w, r2.h, r2.path);
    CHECK(r2.ok && r2.w == kstd::min_i32(tw.w, static_cast<int32_t>(g.width()) - kstd::max_i32(0, tw.x)) && r2.h > 0 && r2.h <= tw.h && !kstd::streq(r2.path, r1.path),
          "v1.11 captura da janela (Ctrl+Shift+5): so a janela em foco, em outro arquivo");
    d.run_command("captura");
    printf("    [diag] comando captura ok=%d %s\n", d.last_screenshot().ok, d.last_screenshot().path);
    CHECK(d.last_screenshot().ok && !kstd::streq(d.last_screenshot().path, r2.path), "v1.11 comando 'captura' no terminal");
    close_all();
    settle();

    // historico da area de transferencia (Win+V)
    clipboard().clear(); clipboard().append("Olá do GiraOS"); run_ms(40);
    clipboard().clear(); clipboard().append("https://giraos.test/v1.11"); run_ms(40);
    chord('v', Mod::SUPER);
    settle();
    CHECK(d.popup() == Popup::CLIPBOARD && d.clip_history().count() >= 2 && kstd::streq(d.clip_history().text(0), "https://giraos.test/v1.11"),
          "v1.11 Win+V abre o historico com os dois textos copiados (mais recente no topo)");
    shot(s, "v111_area_de_transferencia");
    key(Key::DOWN);
    key(Key::ENTER);
    settle();
    CHECK(d.popup() == Popup::NONE && kstd::streq(clipboard().c_str(), "Olá do GiraOS"), "v1.11 Win+V: seta + Enter recoloca o item na area de transferencia");

    // luz noturna (Ctrl+Alt+N) so na tela; captura e backbuffer intactos
    uint32_t px0 = g.pixel_raw(20, static_cast<int32_t>(g.height()) / 2);
    chord('n', Mod::CTRL | Mod::ALT);
    settle();
    int32_t x = 20, y = static_cast<int32_t>(g.height()) / 2;
    uint32_t raw = g.pixel_raw(x, y), shown = g.shown_pixel(x, y);
    CHECK(kernel_settings().night_light == 50 && g.fx_buffer_ok() && raw == px0 && ch(shown, 0) < ch(raw, 0) + 1 && (ch(raw, 0) < 8 || ch(shown, 0) < ch(raw, 0)) && ch(shown, 16) == ch(raw, 16),
          "v1.11 luz noturna (Ctrl+Alt+N): azul reduzido so na tela, backbuffer intacto");
    shot(s, "v111_luz_noturna");
    key(Key::F9);
    settle();
    CHECK(d.popup() == Popup::CONTROL, "v1.11 central de controle com luz noturna, filtro, lupa e captura");
    shot(s, "v111_central_de_controle");
    key(Key::ESC);
    d.run_command("luz desligar");
    settle();
    CHECK(kernel_settings().night_light == 0 && g.shown_pixel(x, y) == g.pixel_raw(x, y), "v1.11 comando 'luz desligar' restaura as cores exatas");

    // filtro de cor (Win+Ctrl+C = tons de cinza)
    chord('c', Mod::CTRL | Mod::SUPER);
    settle();
    bool grayok = true;
    for (int i = 0; i < 200; ++i) { uint32_t v = g.shown_pixel((i * 37) % static_cast<int32_t>(g.width()), (i * 23) % static_cast<int32_t>(g.height())); if (ch(v, 16) != ch(v, 8) || ch(v, 8) != ch(v, 0)) grayok = false; }
    CHECK(kernel_settings().color_filter == dfx::GRAY && grayok, "v1.11 Win+Ctrl+C: tela em tons de cinza (200 amostras R=G=B)");
    shot(s, "v111_tons_de_cinza");
    d.run_command("filtro invertido");
    settle();
    uint32_t a = g.pixel_raw(x, y), bsh = g.shown_pixel(x, y);
    CHECK(kernel_settings().color_filter == dfx::INVERT && (bsh & 0xFFFFFF) == ((~a) & 0xFFFFFF), "v1.11 comando 'filtro invertido'");
    d.run_command("filtro nenhum");
    settle();

    // lupa (Win + / Win - / Win+Esc)
    move_to(s, static_cast<int32_t>(g.width()) / 2, static_cast<int32_t>(g.height()) / 2); run_ms(40);
    chord('+', Mod::SUPER);
    chord('+', Mod::SUPER);
    settle();
    CHECK(d.zoom_level() == 512 && g.zoom_q8() == 512, "v1.11 lupa: Win + duas vezes = 2x");
    shot(s, "v111_lupa_2x");
    chord('-', Mod::SUPER);
    settle();
    CHECK(d.zoom_level() == 384, "v1.11 lupa: Win - volta para 1,5x");
    key(Key::ESC, Mod::SUPER);
    settle();
    CHECK(d.zoom_level() == 256 && g.zoom_q8() == 256 && g.shown_pixel(x, y) == g.pixel_raw(x, y), "v1.11 lupa: Win+Esc desliga e a tela volta exata");

    // Nao perturbe guarda no historico
    d.set_dnd(true);
    int32_t h0 = d.history_count(), t0 = d.active_toasts();
    d.notify("Teste", "aviso silencioso v1.11");
    CHECK(d.active_toasts() == t0 && (d.history_count() == h0 + 1 || h0 == 8) && kstd::streq(d.history_msg(0), "aviso silencioso v1.11"),
          "v1.11 Nao perturbe: aviso nao aparece, mas fica no historico (defeito da v1.10 corrigido)");
    d.set_dnd(false);

    // atalhos novos na ajuda
    key(Key::F1);
    settle();
    shot(s, "v111_atalhos");
    key(Key::ESC);
    settle();
}

