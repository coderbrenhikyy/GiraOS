#pragma once
// GiraOS Elite v4.5 — provas da frente de Acessibilidade + Wi-Fi/Bluetooth no simulador:
//   1. 100% teclado: em CADA app, todo controle clicavel (HotRect dentro da janela, exceto
//      superficies de arrastar/digitar) e alcancado so por Ctrl+F6/Tab/Shift+Tab, sem
//      armadilha (Esc devolve o teclado ao app; o ciclo volta ao inicio).
//   2. Arvore de acessibilidade: estrutura valida (papel, nome, estado, valor, pai/filhos),
//      montada dos widgets, e o Narrador fala exatamente a descricao do no focado.
//   3. Escala 100/125/150/200%: nenhum rotulo de botao/abas cortado e nenhum controle
//      sobreposto parcialmente a outro, em todos os apps.
//   4. Preferencias: alto contraste muda os pixels, movimento reduzido elimina o deslize,
//      tamanho de texto muda a escala real.
//   5. Toast "Bem-vindo…": texto cabe inteiro no retangulo (asserção de medida).
//   6. Wi-Fi como no Windows/macOS com um AP simulado no transporte do driver QCA9565:
//      redes reais (beacons 802.11 parseados), seguranca, conexao WPA2 nao bloqueante,
//      Desconectar, redes conhecidas, conectar automaticamente, esquecer.
//   7. Bluetooth: pareamento SSP com confirmacao numerica pela UI e Remover.
// Uso: giraos_sim a11y <dir> <w> <h> [fixtures]
#include "fake_ap.hpp"
#include "../ui/a11y.hpp"

namespace a11yt {

inline void tap(Key k, uint8_t mods = 0) { host_push(make_key(k, mods)); kernel_step(); kernel_step(); }

inline bool is_surface(Hit k) {
    switch (k) {
        case Hit::NONE: case Hit::WIN_TITLE: case Hit::WIN_BODY: case Hit::WIN_RESIZE: case Hit::TERM_BODY:
        case Hit::MENU_BG: case Hit::SPOT_BOX: case Hit::NOTIF: case Hit::DESKTOP_BG: case Hit::DOCK:
        case Hit::DOCK_START: case Hit::DOCK_SEARCH: case Hit::APP_ICON: case Hit::SNAP_ZONE:
        case Hit::MENUBAR_LOGO: case Hit::MENUBAR_MENU: case Hit::STATUS_CC: case Hit::STATUS_CLOCK: case Hit::STATUS_NET:
        case Hit::STATUS_VOL: case Hit::STATUS_SEARCH: case Hit::STATUS_POWER: case Hit::STATUS_REC: case Hit::STATUS_BT:
        case Hit::STATUS_GIRALINK: case Hit::OVERLAY_BG: case Hit::OVERLAY_BODY: case Hit::DESK_SWITCH: case Hit::DESK_ADD:
            return true;
        default: return false;
    }
}

struct Id { Hit k; int32_t a; };
inline bool same(const Id& x, const Id& y) { return x.k == y.k && x.a == y.a; }

// Universo independente: tudo que o mouse pode clicar dentro da janela 'id' no quadro atual.
inline int universe(DesktopEnvironment& d, int id, Id* out, int cap) {
    Rect wr = d.window_rect(id);
    const HotRect* h = d.hot_list();
    int n = 0;
    for (int32_t i = 0; i < d.hot_used() && n < cap; ++i) {
        if (h[i].r.empty() || is_surface(h[i].kind)) continue;
        int32_t cx = h[i].r.x + h[i].r.w / 2, cy = h[i].r.y + h[i].r.h / 2;
        if (!wr.contains(cx, cy)) continue;
        if (d.hit_at(cx, cy) != HitId{h[i].kind, h[i].arg}) continue;   // coberto por outro alvo: o mouse tambem nao alcanca
        Id x{h[i].kind, h[i].arg};
        bool dup = false;
        for (int k = 0; k < n && !dup; ++k) dup = same(out[k], x);
        if (!dup) out[n++] = x;
    }
    return n;
}

inline const char* hit_name(Hit k) { const char* f = a11y::fallback_name(k); return f[0] ? f : "?"; }

// ---------------------------------------------------------------- Wi-Fi: "ar" simulado
// Dois APs completos (WPA2 "Casa-GiraOS" e aberta "Cafe-Aberto") + dois so-beacon
// (WPA3 "Vizinho-WPA3" e WPA legado "Predio-WPA"). Os quadros passam pelo RadioTransport
// do driver QCA9565 exatamente como passariam pelo anel DMA.
struct Air {
    wifi_fake_ap::FakeAp casa, cafe;
    wifi_fake_ap::MockMmio mmio;
    uint8_t b_casa[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x01};
    uint8_t b_cafe[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x02};
    uint8_t b_viz[6]  = {0x02, 0x11, 0x22, 0x33, 0x44, 0x03};
    uint8_t b_wpa[6]  = {0x02, 0x11, 0x22, 0x33, 0x44, 0x04};
    bool casa_on = true;
    bool casa_hidden = false;   // SSID nao anunciado nos beacons; o AP continua respondendo ao probe dirigido
    int turn = 0; bool gap = false;
    static size_t rx(void* ctx, uint8_t* buf, size_t cap, int8_t* rssi) {
        Air* a = static_cast<Air*>(ctx);
        if (a->casa.rx_n) return wifi_fake_ap::FakeAp::rx_fn(&a->casa, buf, cap, rssi);
        if (a->cafe.rx_n) { size_t n = wifi_fake_ap::FakeAp::rx_fn(&a->cafe, buf, cap, rssi); if (rssi) *rssi = -71; return n; }
        if (a->gap) { a->gap = false; return 0; }        // um beacon por bombeada (o radio escuta 100 ms)
        a->gap = true;
        int t = a->turn++ % 4;
        if (t == 0 && (!a->casa_on || a->casa_hidden)) t = 1;
        static const char* S[4] = {"Casa-GiraOS", "Cafe-Aberto", "Vizinho-WPA3", "Predio-WPA"};
        const uint8_t* B[4] = {a->b_casa, a->b_cafe, a->b_viz, a->b_wpa};
        static const int SEC[4] = {1, 0, 2, 3};
        static const int8_t R[4] = {-45, -71, -80, -66};
        size_t n = wifi_fake_ap::build_beacon(buf, cap, S[t], B[t], 6, SEC[t]);
        if (rssi) *rssi = R[t];
        return n;
    }
    static bool tx(void* ctx, const uint8_t* f, size_t n) {
        Air* a = static_cast<Air*>(ctx);
        if (n < 10) return false;
        bool bc = f[4] == 0xFF && f[5] == 0xFF;
        if ((bc || !memcmp(f + 4, a->b_casa, 6)) && a->casa_on) wifi_fake_ap::FakeAp::tx_fn(&a->casa, f, n);
        if (bc || !memcmp(f + 4, a->b_cafe, 6)) wifi_fake_ap::FakeAp::tx_fn(&a->cafe, f, n);
        return true;
    }
    // AP manda deauth (sai do ar / reinicia): o driver recebe pelo mesmo caminho de RX
    void kick(const uint8_t* sta) {
        uint8_t f[32]; size_t n = wifi_fake_ap::build_mgmt_deauth(12, sta, b_casa, 3, f, sizeof(f));
        casa.drop_queued(); casa.enqueue(f, n);
    }
    wifi_qca95xx::RadioTransport transport() { wifi_qca95xx::RadioTransport t{}; t.ctx = this; t.tx_frame = &tx; t.rx_frame = &rx; return t; }
};

inline void sha_fn(const uint8_t* d, size_t n, uint8_t out[32]) { crypto::Sha256::hash(d, n, out); }
struct BtSink {
    uint8_t last[32] = {}; size_t len = 0; int sent = 0;
    static bool send(void* c, const uint8_t* p, size_t n) { BtSink* s = static_cast<BtSink*>(c); if (!p || n > sizeof(s->last)) return false; memcpy(s->last, p, n); s->len = n; ++s->sent; return true; }
};

}  // namespace a11yt

int a11y_suite(Sim& s) {
    using namespace a11yt;
    boot_sim(s);
    DesktopEnvironment& d = kernel_desktop();
    Compositor& g = kernel_compositor();
    Settings& st = kernel_settings();
    run_ms(2700);
    key(Key::ENTER); settle();
    CHECK(d.screen() == SystemScreen::DESKTOP, "a11y: area de trabalho");
    printf("== a11y %ux%u ==\n", s.w, s.h);

    // ------------------------------------------------ 5. toast "Bem-vindo…" cabe inteiro
    {
        run_ms(1200);   // fim do deslize de entrada: mede a posicao de repouso
        const auto& tf = d.toast_fit();
        printf("    [diag] toast: valido=%d cabe=%d linhas=%d ret=%d,%d %dx%d (precisa h=%d) titulo %d/%d px\n",
               tf.valid, tf.fits, tf.lines, tf.r.x, tf.r.y, tf.r.w, tf.r.h, tf.need_h, tf.title_w, tf.title_avail);
        shot(s, "a11y_toast_bem_vindo");
        CHECK(tf.valid && tf.fits && tf.r.right() <= static_cast<int32_t>(s.w) && tf.r.x >= 0 && tf.r.h >= tf.need_h,
              "a11y toast: 'Bem-vindo… Win/F10: Iniciar · Ctrl+Espaço: busca · F1: atalhos' cabe no retangulo (sem corte na borda direita)");
        CHECK(g.ellipsized == 0 || !kstd::contains(g.last_ellipsized, "Ctrl+Espa"), "a11y toast: a mensagem nao e encurtada com reticencias");
    }
    close_all();

    // ------------------------------------------------ 1. 100% teclado em cada app
    static Id U[2048];
    static Id R[2048];
    int apps = 0, apps_full = 0, total_u = 0, total_r = 0;
    char bad[512] = "";
    for (int id = 0; id < WIN_COUNT; ++id) {
        close_all();
        d.focus_for_test(id); run_ms(450);
        if (d.focused_window() != id) { printf("    [diag] app %s nao abriu no simulador (ignorado)\n", app_info(id).name); continue; }
        ++apps;
        d.request_redraw(); run_ms(60);
        tap(Key::F6, Mod::CTRL);                     // entra nos controles (funciona ate em Terminal/IDE/jogos)
        run_ms(40);
        int nu = universe(d, id, U, DesktopEnvironment::hot_capacity());
        int nr = 0;
        bool active = d.kf_active();
        Id first{d.kf_target().kind, d.kf_target().arg};
        if (active) R[nr++] = first;
        int steps = 0, guard = nu * 2 + 16;
        bool cycled = false;
        while (active && steps < guard) {
            tap(Key::TAB);
            ++steps;
            if (!d.kf_active()) { active = false; break; }
            Id x{d.kf_target().kind, d.kf_target().arg};
            if (same(x, first)) { cycled = true; break; }
            bool dup = false;
            for (int k = 0; k < nr && !dup; ++k) dup = same(R[k], x);
            if (!dup && nr < DesktopEnvironment::hot_capacity()) R[nr++] = x;
        }
        // depois do ciclo o universo pode ter sido redesenhado: refaz e compara
        nu = universe(d, id, U, DesktopEnvironment::hot_capacity());
        int miss = 0; char mname[96] = "";
        for (int i = 0; i < nu; ++i) {
            bool ok = false;
            for (int k = 0; k < nr && !ok; ++k) ok = same(U[i], R[k]);
            if (!ok) { if (!miss) { kstd::strcpy_safe(mname, hit_name(U[i].k), sizeof(mname)); kstd::strcat_safe(mname, " #", sizeof(mname)); kstd::cat_u64(mname, static_cast<uint64_t>(U[i].a & 0xFFFF), sizeof(mname)); } ++miss; }
        }
        // sem armadilha: Shift+Tab volta, Esc devolve o teclado ao app (a janela continua focada)
        int before = d.kf_index();
        tap(Key::TAB, Mod::SHIFT);
        bool back = !active || d.kf_index() != before || d.kf_count() <= 1;
        tap(Key::ESC); run_ms(30);
        bool released = !d.kf_active() && d.focused_window() == id;
        bool full = active && cycled && miss == 0 && back && released;
        printf("    [diag] teclado %-14s controles=%3d alcancados=%3d ciclo=%s volta=%s esc=%s%s%s\n", app_info(id).name, nu, nr,
               cycled ? "sim" : "NAO", back ? "sim" : "NAO", released ? "sim" : "NAO", miss ? " falta: " : "", miss ? mname : "");
        total_u += nu; total_r += (nr < nu ? nr : nu);
        if (full) ++apps_full;
        else { kstd::strcat_safe(bad, app_info(id).name, sizeof(bad)); kstd::strcat_safe(bad, " ", sizeof(bad)); }
    }
    printf("    [diag] 100%% teclado: %d de %d apps, %d controles no total, areas clicaveis em uso %d de %d%s%s\n",
           apps_full, apps, total_u, d.hot_used(), d.hot_capacity(), bad[0] ? ", falham: " : "", bad);
    CHECK(apps >= 25 && apps_full == apps, "a11y teclado: em TODOS os apps, todo controle clicavel e alcancado por Ctrl+F6/Tab/Shift+Tab, sem armadilha (Esc devolve)");
    close_all();

    // ------------------------------------------------ 2. arvore de acessibilidade + Narrador
    {
        d.toggle_narrator(); run_ms(40);
        d.focus_for_test(WIN_SETTINGS); run_ms(400);
        d.settings_app().go_page(SettingsApp::PAGE_ACCESSIBILITY); settle();
        tap(Key::F6, Mod::CTRL); run_ms(40);
        const a11y::Tree& t = d.a11y_tree();
        char why[96];
        bool valid = t.validate(why, sizeof(why));
        int fnode = d.a11y_focus_node();
        int win = fnode >= 0 ? t.nodes[fnode].parent : -1;
        char desc[160] = ""; a11y::describe(t, fnode, desc, sizeof(desc));
        int windows = 0, controls = 0, toggles = 0;
        for (int i = 0; i < t.n; ++i) {
            if (t.nodes[i].role == a11y::Role::WINDOW) ++windows;
            else if (t.nodes[i].role != a11y::Role::DESKTOP) ++controls;
            if (t.nodes[i].state & a11y::ST_CHECKABLE) ++toggles;
        }
        printf("    [diag] arvore: %d nos (%d janelas, %d controles, %d interruptores, %d sem rotulo proprio), valida=%d %s\n",
               t.n, windows, controls, toggles, t.unnamed, valid, why);
        printf("    [diag] no focado: '%s' (pai '%s') · Narrador: '%s'\n", desc, win >= 0 ? t.nodes[win].name : "-", d.last_spoken());
        CHECK(valid, "a11y arvore: estrutura valida (raiz, pai/filhos consistentes, todos alcancaveis, todos com nome)");
        CHECK(win >= 0 && t.nodes[win].role == a11y::Role::WINDOW && (t.nodes[win].state & a11y::ST_ACTIVE) && t.nodes[win].id.arg == WIN_SETTINGS,
              "a11y arvore: o controle focado e filho do no da janela ativa (Ajustes)");
        CHECK(fnode >= 0 && kstd::streq(d.last_spoken(), desc), "a11y Narrador: fala exatamente a descricao do no focado da arvore");
        for (int i = 0; i < t.n; ++i) if (kstd::streq(t.nodes[i].name, "Controle")) printf("    [diag]   sem nome: kind=%d arg=%d\n", static_cast<int>(t.nodes[i].id.kind), static_cast<int>(t.nodes[i].id.arg));
        CHECK(t.unnamed == 0, "a11y arvore: nenhum controle sem nome (rotulo do widget ou nome de reserva por tipo)");
        // anda ate o interruptor "Alto contraste" e liga pelo teclado: estado muda na arvore e e falado
        int hc = -1;
        for (int i = 0; i < 80 && hc < 0; ++i) {
            int fn = d.a11y_focus_node();
            if (fn >= 0 && kstd::contains(d.a11y_tree().nodes[fn].name, "Alto contraste")) hc = fn; else tap(Key::TAB);
        }
        uint8_t before = hc >= 0 ? d.a11y_tree().nodes[hc].state : 0;
        uint32_t p0 = 0; for (int i = 0; i < 4000; ++i) p0 = p0 * 31 + g.pixel(static_cast<int32_t>((i * 97) % s.w), static_cast<int32_t>((i * 61) % s.h));
        tap(Key::ENTER); settle();
        int fn = d.a11y_focus_node();
        uint8_t after = fn >= 0 ? d.a11y_tree().nodes[fn].state : 0;
        uint32_t p1 = 0; for (int i = 0; i < 4000; ++i) p1 = p1 * 31 + g.pixel(static_cast<int32_t>((i * 97) % s.w), static_cast<int32_t>((i * 61) % s.h));
        char d2[160] = ""; a11y::describe(d.a11y_tree(), fn, d2, sizeof(d2));
        printf("    [diag] Alto contraste: antes=%s depois=%s, filtro=%d, Narrador '%s', arvore '%s'\n", (before & a11y::ST_CHECKED) ? "ligado" : "desligado",
               (after & a11y::ST_CHECKED) ? "ligado" : "desligado", st.color_filter, d.last_spoken(), d2);
        shot(s, "a11y_alto_contraste");
        CHECK(hc >= 0 && !(before & a11y::ST_CHECKED) && (after & a11y::ST_CHECKED) && st.color_filter == dfx::CONTRAST && kstd::streq(d.last_spoken(), "ligado"),
              "a11y preferencias: Alto contraste liga pelo teclado, o estado muda na arvore e o Narrador diz 'ligado'");
        CHECK(p0 != p1, "a11y preferencias: alto contraste muda de fato os pixels da tela");
        d.set_color_filter(0); settle();
        tap(Key::ESC);
        d.toggle_narrator(); run_ms(40);
    }
    close_all();

    // ------------------------------------------------ 4. movimento reduzido e tamanho de texto
    {
        st.animations = true;
        d.notify("Teste", "aviso com animacao"); run_ms(16);
        int32_t slid = d.toast_fit().r.x;
        run_ms(400);
        int32_t final_x = d.toast_fit().r.x;
        st.animations = false;
        d.notify("Teste", "aviso sem animacao"); kernel_step(); kernel_step();
        int32_t rm_x = d.toast_fit().r.x;
        printf("    [diag] movimento: com animacao x=%d->%d; reduzido x=%d no 1o quadro\n", slid, final_x, rm_x);
        CHECK(slid > final_x && rm_x == final_x, "a11y preferencias: 'Reduzir movimento' mostra o aviso ja na posicao final (sem deslize)");
        key(Key::F10); kernel_step(); kernel_step();
        Rect sr = d.hit_rect(Hit::START_SEARCH, 0);
        run_ms(400);
        Rect sr2 = d.hit_rect(Hit::START_SEARCH, 0);
        CHECK(sr.y == sr2.y && !sr.empty(), "a11y preferencias: menu Iniciar abre sem animacao com movimento reduzido");
        key(Key::ESC);
        st.animations = true;
    }

    // ------------------------------------------------ 3. escala 100/125/150/200%
    {
        static const int PCT[4] = {100, 125, 150, 200};
        int fail_total = 0;
        for (int sc = 1; sc <= 4; ++sc) {
            st.ui_scale = static_cast<uint8_t>(sc);
            d.apply_appearance();   // mesmo caminho do botao 'Tamanho do texto' em Ajustes > Aparencia
            close_all(); settle();
            if (sc > d.max_ui_scale()) {
                // como no Windows: escala que deixaria a area logica < 1024x576 nao e oferecida
                printf("    [diag] escala %d%%: indisponivel em %ux%u (area logica %ux%u < 1024x576) -> fica em %d%%\n",
                       PCT[sc - 1], s.w, s.h, s.w * 100 / PCT[sc - 1], s.h * 100 / PCT[sc - 1], d.ui_pct());
                CHECK(d.ui_pct() == PCT[d.max_ui_scale() - 1], "a11y escala: escala acima do que a tela comporta e limitada a maior disponivel");
                continue;
            }
            CHECK(d.ui_pct() == PCT[sc - 1], "a11y escala: o tamanho de texto escolhido vira a escala real da interface");
            int clipped = 0, overlaps = 0, ell = 0, napps = 0;
            char first_bad[120] = "";
            for (int id = 0; id < WIN_COUNT; ++id) {
                close_all();
                d.focus_for_test(id); run_ms(380);
                if (d.focused_window() != id) continue;
                ++napps;
                g.ellipsized = 0;
                d.request_redraw(); run_ms(40);
                ell += static_cast<int>(g.ellipsized);
                if (d.clipped_labels()) {
                    printf("    [diag]   %d%% %s: %d rotulo(s) cortado(s), ultimo '%s'\n", PCT[sc - 1], app_info(id).name, d.clipped_labels(), d.last_clipped_label());
                    clipped += d.clipped_labels();
                    if (!first_bad[0]) { kstd::strcpy_safe(first_bad, app_info(id).name, sizeof(first_bad)); kstd::strcat_safe(first_bad, ": rotulo cortado '", sizeof(first_bad)); kstd::strcat_safe(first_bad, d.last_clipped_label(), sizeof(first_bad)); kstd::strcat_safe(first_bad, "'", sizeof(first_bad)); }
                }
                // sobreposicao: dois controles do app que se cruzam sem um conter o outro
                static int32_t idx[2048];
                int n = 0;
                {
                    const HotRect* h = d.hot_list();
                    for (int32_t i = 0; i < d.hot_used() && n < DesktopEnvironment::hot_capacity(); ++i)
                        if (!h[i].r.empty() && h[i].kind == Hit::APP && (h[i].arg >> 16) == id && !(h[i].state & HSTATE_FLOATING)) idx[n++] = i;
                    for (int a = 0; a < n; ++a)
                        for (int b = a + 1; b < n; ++b) {
                            Rect x = h[idx[a]].r, y = h[idx[b]].r;
                            Rect in = x.intersect(y);
                            if (in.empty() || in.w < 3 || in.h < 3) continue;
                            bool contain = (in.w == x.w && in.h == x.h) || (in.w == y.w && in.h == y.h);
                            if (!contain) {
                                ++overlaps;
                                printf("    [diag]   %d%% %s: sobrepoe '%s' %d,%d %dx%d x '%s' %d,%d %dx%d\n", PCT[sc - 1], app_info(id).name, h[idx[a]].label, x.x, x.y, x.w, x.h, h[idx[b]].label, y.x, y.y, y.w, y.h);
                                if (!first_bad[0]) { kstd::strcpy_safe(first_bad, app_info(id).name, sizeof(first_bad)); kstd::strcat_safe(first_bad, ": sobrepoe '", sizeof(first_bad)); kstd::strcat_safe(first_bad, h[idx[a]].label, sizeof(first_bad)); kstd::strcat_safe(first_bad, "' x '", sizeof(first_bad)); kstd::strcat_safe(first_bad, h[idx[b]].label, sizeof(first_bad)); kstd::strcat_safe(first_bad, "'", sizeof(first_bad)); }
                            }
                        }
                }
                if (sc == d.max_ui_scale() && (id == WIN_SETTINGS || id == WIN_CALC || id == WIN_NOTES)) {
                    char nm[48] = "a11y_escala200_"; kstd::cat_u64(nm, static_cast<uint64_t>(id), sizeof(nm)); shot(s, nm);
                }
            }
            printf("    [diag] escala %d%%: %d apps, rotulos de controle cortados=%d, controles sobrepostos=%d, textos encurtados com '…' (informativo)=%d%s%s\n",
                   PCT[sc - 1], napps, clipped, overlaps, ell, first_bad[0] ? " · 1o defeito: " : "", first_bad);
            fail_total += clipped + overlaps;
            char msg[120] = "a11y escala ";
            kstd::cat_u64(msg, static_cast<uint64_t>(PCT[sc - 1]), sizeof(msg));
            kstd::strcat_safe(msg, "%: nenhum rotulo de controle cortado e nenhum controle sobreposto em todos os apps", sizeof(msg));
            CHECK(clipped == 0 && overlaps == 0, msg);
            // toast tambem na escala
            d.notify("Bem-vindo ao GiraOS", "Win/F10: Iniciar · Ctrl+Espaço: busca · F1: atalhos"); run_ms(400);
            char m2[96] = "a11y escala "; kstd::cat_u64(m2, static_cast<uint64_t>(PCT[sc - 1]), sizeof(m2)); kstd::strcat_safe(m2, "%: toast cabe no retangulo", sizeof(m2));
            CHECK(d.toast_fit().valid && d.toast_fit().fits, m2);
        }
        st.ui_scale = 1; d.apply_appearance(); close_all(); settle();
        (void)fail_total;
    }

    // ------------------------------------------------ 6. Wi-Fi com AP simulado no transporte real do driver
    static Air air;   // escopo da funcao: a secao 8 (telas dedicadas) reutiliza o mesmo ar simulado
    {
        static const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x55, 0x58, 0x01};
        air.casa.configure("Casa-GiraOS", "senha-forte-123", false, air.b_casa);
        air.cafe.configure("Cafe-Aberto", "", true, air.b_cafe);
        auto& wf = wifi_ath9k::qca9565();
        bool up = wf.init(0x168C, 0x0036, wifi_qca95xx::MmioOps{&air.mmio, wifi_fake_ap::MockMmio::rd, wifi_fake_ap::MockMmio::wr}, mac);
        wf.bind_transport(air.transport());
        wf.bind_rng(wifi_qca95xx::RngOps{nullptr, wifi_fake_ap::TestRng::fill});
        wf.set_radio_enabled(true);
        CHECK(up && wf.initialized() && wf.radio_enabled(), "wifi: driver QCA9565 (168C:0036) inicializado com o transporte simulado");
        click_hit(s, Hit::STATUS_NET, 0); settle();
        CHECK(d.popup() == Popup::WIFI_FLYOUT, "wifi: clique no icone abre o painel");
        click_hit(s, Hit::WIFI_REFRESH, 0);
        run_ms(900);
        int found = 0; bool sec_ok = true;
        for (size_t i = 0; i < wf.scan_count(); ++i) {
            const auto& n = wf.scan_list()[i];
            printf("    [diag] rede: %-13s %4d dBm canal %u seguranca=%s%s\n", n.ssid, n.rssi_dbm, n.channel,
                   n.security == wifi_qca95xx::Security::OPEN ? "aberta" : (n.security == wifi_qca95xx::Security::WPA3_SAE ? "WPA3" : (n.wpa && !n.rsn ? "WPA" : "WPA2")), n.saved ? " salva" : "");
            if (kstd::streq(n.ssid, "Casa-GiraOS")) { ++found; sec_ok &= n.security == wifi_qca95xx::Security::WPA2_PSK; }
            if (kstd::streq(n.ssid, "Cafe-Aberto")) { ++found; sec_ok &= n.security == wifi_qca95xx::Security::OPEN; }
            if (kstd::streq(n.ssid, "Vizinho-WPA3")) { ++found; sec_ok &= n.security == wifi_qca95xx::Security::WPA3_SAE; }
            if (kstd::streq(n.ssid, "Predio-WPA")) { ++found; sec_ok &= n.wpa && !n.rsn; }
        }
        shot(s, "wifi_01_redes_disponiveis");
        CHECK(found == 4 && sec_ok, "wifi: lista as 4 redes ouvidas (beacons 802.11 parseados) com a seguranca certa: WPA2, aberta, WPA3, WPA");
        // a11y no painel: Tab percorre os controles do painel
        tap(Key::TAB); run_ms(30);
        CHECK(d.kf_active() && d.kf_target_win() == DesktopEnvironment::KF_POPUP, "wifi a11y: Tab entra nos controles do painel Wi-Fi");
        tap(Key::ESC);
        // conectar a rede WPA2: dialogo de senha, conexao nao bloqueante, IP via DHCP
        int casa = -1;
        for (size_t i = 0; i < wf.scan_count(); ++i) if (kstd::streq(wf.scan_list()[i].ssid, "Casa-GiraOS")) casa = static_cast<int>(i);
        click_hit(s, Hit::WIFI_NET_CLICK, casa); settle();
        shot(s, "wifi_02_senha");
        type("senha-forte-123");
        click_hit(s, Hit::WIFI_PASS_SHOW, 0); settle();
        bool shown = true;
        shot(s, "wifi_03_senha_visivel");
        uint64_t t0 = host_now_us();
        click_hit(s, Hit::WIFI_PASS_OK, 0);
        uint64_t blocked_ms = (host_now_us() - t0) / 1000;
        bool pend = d.wifi_connecting() || wf.connected();
        for (int i = 0; i < 60 && !wf.connected(); ++i) run_ms(50);
        run_ms(200);
        char ipb[24] = ""; net::format_ip(wf.ip(), ipb, sizeof(ipb));
        printf("    [diag] conexao: clique levou %llu ms (UI segue respondendo), conectado=%d ssid=%s ip=%s · msg '%s'\n",
               static_cast<unsigned long long>(blocked_ms), wf.connected(), wf.active_ssid(), ipb, d.wifi_message());
        shot(s, "wifi_04_conectado");
        CHECK(shown && pend && wf.connected() && wf.wpa2_active() && kstd::streq(wf.active_ssid(), "Casa-GiraOS") && wf.ip() == net::ipv4(192, 168, 1, 100),
              "wifi: conecta a WPA2 com senha (4-Way Handshake + DHCP 192.168.1.100) sem travar a interface");
        CHECK(kstd::contains(d.wifi_message(), "Conectado a Casa-GiraOS") && kstd::contains(d.wifi_message(), "192.168.1.100"), "wifi: painel mostra rede conectada e IP");
        CHECK(!d.hit_rect(Hit::WIFI_DISCONNECT, 0).empty(), "wifi: botao Desconectar visivel no cartao da rede conectada");
        int saved_slot = -1;
        for (size_t i = 0; i < wifi_ath9k::Ath9kPcieDriver::MAX_SAVED; ++i) if (wf.saved_list()[i].used && kstd::streq(wf.saved_list()[i].ssid, "Casa-GiraOS")) saved_slot = static_cast<int>(i);
        CHECK(saved_slot >= 0 && !d.hit_rect(Hit::WIFI_SAVED_AUTO, saved_slot).empty() && !d.hit_rect(Hit::WIFI_SAVED_FORGET, saved_slot).empty(),
              "wifi: rede entra em Redes conhecidas com 'Auto' e 'Esquecer'");
        // desconectar: nao reconecta sozinho a mesma rede (como no Windows)
        click_hit(s, Hit::WIFI_DISCONNECT, 0); run_ms(300);
        CHECK(!wf.connected() && air.casa.deauth_seen > 0, "wifi: Desconectar envia deauth e derruba a conexao");
        run_ms(16500);
        CHECK(!wf.connected(), "wifi: depois de Desconectar, nao reconecta sozinho a mesma rede");
        // reconexao automatica a rede conhecida quando ela reaparece (fora de alcance -> volta)
        click_hit(s, Hit::WIFI_SAVED_CONNECT, saved_slot);
        for (int i = 0; i < 60 && !wf.connected(); ++i) run_ms(50);
        CHECK(wf.connected(), "wifi: reconectar pela lista de redes conhecidas (senha salva, sem redigitar)");
        air.kick(mac); run_ms(200); air.casa_on = false;
        d.request_redraw(); run_ms(200);
        CHECK(!wf.connected(), "wifi: AP some (fora de alcance)");
        air.casa_on = true;
        air.casa.handshake_done = false; air.casa.has_ptk = false;
        bool auto_ok = false;
        for (int i = 0; i < 400 && !auto_ok; ++i) { run_ms(100); auto_ok = wf.connected(); }
        printf("    [diag] auto: conectado=%d msg '%s'\n", wf.connected(), d.wifi_message());
        shot(s, "wifi_05_reconexao_automatica");
        CHECK(auto_ok && kstd::streq(wf.active_ssid(), "Casa-GiraOS"), "wifi: conecta automaticamente a rede conhecida quando ela volta ao alcance");
        // desligar 'conectar automaticamente' e conferir que nao reconecta
        click_hit(s, Hit::WIFI_SAVED_AUTO, saved_slot); settle();
        CHECK(!wf.saved_list()[saved_slot].auto_connect, "wifi: 'Auto: nao' desliga a conexao automatica dessa rede");
        air.kick(mac); run_ms(200); air.casa_on = false; run_ms(200);
        air.casa_on = true; air.casa.handshake_done = false; air.casa.has_ptk = false;
        run_ms(20000);
        CHECK(!wf.connected(), "wifi: com 'Auto: nao', a rede conhecida nao conecta sozinha");
        shot(s, "wifi_06_auto_desligado");
        // rede aberta: conecta sem senha
        int cafe = -1;
        for (size_t i = 0; i < wf.scan_count(); ++i) if (kstd::streq(wf.scan_list()[i].ssid, "Cafe-Aberto")) cafe = static_cast<int>(i);
        click_hit(s, Hit::WIFI_NET_CLICK, cafe);
        for (int i = 0; i < 60 && !wf.connected(); ++i) run_ms(50);
        CHECK(wf.connected() && kstd::streq(wf.active_ssid(), "Cafe-Aberto"), "wifi: rede aberta conecta sem pedir senha");
        // WPA3-SAE: o driver tenta o SAE (H2E). O AP "Vizinho-WPA3" do ar e so beacon e nao
        // responde ao commit: nao conecta, e a mensagem e honesta (nunca "nao suportado").
        click_hit(s, Hit::WIFI_DISCONNECT, 0); run_ms(200);
        int viz = -1;
        for (size_t i = 0; i < wf.scan_count(); ++i) if (kstd::streq(wf.scan_list()[i].ssid, "Vizinho-WPA3")) viz = static_cast<int>(i);
        click_hit(s, Hit::WIFI_NET_CLICK, viz); settle();
        type("qualquer-senha"); click_hit(s, Hit::WIFI_PASS_OK, 0);
        for (int i = 0; i < 120 && d.wifi_connecting(); ++i) run_ms(50);
        printf("    [diag] WPA3: msg '%s'\n", d.wifi_message());
        CHECK(!wf.connected() && d.wifi_message()[0] && !kstd::contains(d.wifi_message(), "não é suportada"),
              "wifi: rede WPA3 tentada via SAE; AP so-beacon nao conecta e a mensagem nao diz 'nao suportado'");
        key(Key::ESC);
        // esquecer
        click_hit(s, Hit::STATUS_NET, 0); settle();
        if (d.popup() != Popup::WIFI_FLYOUT) { click_hit(s, Hit::STATUS_NET, 0); settle(); }
        click_hit(s, Hit::WIFI_SAVED_FORGET, saved_slot); settle();
        CHECK(!wf.saved_list()[saved_slot].used, "wifi: Esquecer remove a rede conhecida");
        shot(s, "wifi_07_esquecida");
        key(Key::ESC); settle();
    }

    // ------------------------------------------------ 7. Bluetooth: SSP pela UI + Remover
    {
        auto& bt = bt_stack::stack();
        static const uint8_t fw[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
        uint8_t sha[32]; sha_fn(fw, sizeof(fw), sha);
        if (!bt.firmware_loaded()) bt.init_with_firmware_verified_blob(0x0CF3, 0xE005, fw, sizeof(fw), sha, sha_fn);
        static BtSink sink; static btprof::CmdSink cs{}; cs.ctx = &sink; cs.send = &BtSink::send;
        bt.bind_ssp_sink(&cs);
        bt.set_powered(true);
        const uint8_t peer[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
        const uint8_t kb[6] = {0x11, 0x21, 0x31, 0x41, 0x51, 0x61};
        bt.add_discovered(peer, "Fone Gira", bt_stack::DeviceClass::AUDIO, -55, false);
        bt.add_discovered(kb, "Teclado BT", bt_stack::DeviceClass::KEYBOARD, -62, false);
        click_hit(s, Hit::STATUS_BT, 0); settle();
        CHECK(d.popup() == Popup::BT_FLYOUT, "bt: painel Bluetooth abre");
        int slot = -1;
        for (size_t i = 0; i < bt.max_devices(); ++i) if (bt.devices()[i].used && !memcmp(bt.devices()[i].bdaddr, peer, 6)) slot = static_cast<int>(i);
        shot(s, "bt_01_dispositivos");
        click_hit(s, Hit::BT_PAIR_CLICK, slot); settle();
        CHECK(sink.sent > 0, "bt: clicar no dispositivo inicia o pareamento SSP (Create Connection no HCI)");
        uint8_t cc[13] = {0x03, 11, 0x00, 0x42, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x01, 0x00};
        bt.feed_ssp_event(cc, 13, static_cast<uint32_t>(host_now_us() / 1000));
        uint8_t ucr[12] = {0x33, 10, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x40, 0xE2, 0x01, 0x00};
        bt.feed_ssp_event(ucr, 12, static_cast<uint32_t>(host_now_us() / 1000));
        d.request_redraw(); settle();
        shot(s, "bt_02_confirmar_codigo");
        CHECK(!d.hit_rect(Hit::BT_SSP_ACCEPT, 0).empty() && bt.ssp().numeric_value() == 123456, "bt: painel mostra o codigo 123456 com Confirmar/Recusar");
        click_hit(s, Hit::BT_SSP_ACCEPT, 0); settle();
        uint8_t spc[9] = {0x36, 7, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
        bt.feed_ssp_event(spc, 9, static_cast<uint32_t>(host_now_us() / 1000));
        uint8_t lkn[25] = {0x18, 23, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0x05};
        bt.feed_ssp_event(lkn, 25, static_cast<uint32_t>(host_now_us() / 1000));
        d.request_redraw(); settle();
        shot(s, "bt_03_pareado");
        CHECK(bt.is_paired(peer) && !d.hit_rect(Hit::BT_REMOVE, slot).empty(), "bt: Confirmar conclui o pareamento e o aparelho vai para Meus dispositivos com Remover");
        click_hit(s, Hit::BT_REMOVE, slot); settle();
        CHECK(!bt.is_paired(peer) && !bt.ssp().has_key(peer), "bt: Remover desfaz o pareamento e apaga a chave");
        shot(s, "bt_04_removido");
        key(Key::ESC); settle();
    }

    // ------------------------------------------------ 8. Telas dedicadas em tela cheia
    // Entrada unica (painel > "Abrir ... em tela cheia"), ordem por sinal, senha 8..63 no dialogo,
    // Desconectar, Esquecer (muda o driver e o cofre) e Bluetooth (pareamento e desconexao).
    {
        auto& wf = wifi_ath9k::qca9565();
        auto& bt = bt_stack::stack();
        // Procura um no da arvore de acessibilidade pelo controle (nome nao vazio e nao generico)
        auto named = [&](Hit k, int32_t arg) -> bool {
            const a11y::Tree& t = d.a11y_tree();
            const int i = t.find(HitId{k, arg});
            return i >= 0 && t.nodes[i].name[0] != 0 && !kstd::streq(t.nodes[i].name, "Controle");
        };
        auto has_page_window = [&](const char* nm) -> bool {
            const a11y::Tree& t = d.a11y_tree();
            for (int i = 0; i < t.n; ++i) if (t.nodes[i].role == a11y::Role::POPUP && kstd::streq(t.nodes[i].name, nm)) return true;
            return false;
        };
        // Rola a pagina ate o controle aparecer (Page Down) ou volta ao topo (Page Up)
        auto reveal = [&](Hit k, int32_t arg) -> bool {
            for (int i = 0; i < 10 && d.hit_rect(k, arg).empty(); ++i) { key(Key::PGDN); settle(); }
            return !d.hit_rect(k, arg).empty();
        };
        auto to_top = [&]() { for (int i = 0; i < 10; ++i) key(Key::PGUP); settle(); };
        auto index_of = [&](const char* ssid) -> int {
            for (size_t i = 0; i < wf.scan_count(); ++i) if (kstd::streq(wf.scan_list()[i].ssid, ssid)) return static_cast<int>(i);
            return -1;
        };

        // a) Entrada unica: o painel de Wi-Fi abre a mesma tela dedicada
        if (d.popup() != Popup::WIFI_FLYOUT) { click_hit(s, Hit::STATUS_NET, 0); settle(); }
        CHECK(d.popup() == Popup::WIFI_FLYOUT, "pagina: painel Wi-Fi aberto pelo icone");
        click_hit(s, Hit::PAGE_OPEN, 0); settle();
        CHECK(d.overlay() == Overlay::WIFI_PAGE, "pagina: 'Abrir Wi-Fi em tela cheia' abre a tela dedicada");
        CHECK(has_page_window("Wi-Fi"), "pagina: a arvore de acessibilidade traz a janela 'Wi-Fi'");
        CHECK(named(Hit::PAGE_BACK, 0) && named(Hit::WIFI_TOGGLE, 0) && named(Hit::WIFI_REFRESH, 0),
              "a11y: Voltar, interruptor e Atualizar tem nome");
        shot(s, "net_01_wifi_pagina");

        // b) Lista por sinal: a mais forte primeiro (a conectada nao aparece na lista)
        {
            struct P { int32_t y; int rssi; };
            P ps[32]{}; int np = 0;
            for (size_t i = 0; i < wf.scan_count() && np < 32; ++i) {
                const Rect r = d.hit_rect(Hit::WIFI_NET_CLICK, static_cast<int32_t>(i));
                if (!r.empty()) ps[np++] = P{r.y, wf.scan_list()[i].rssi_dbm};
            }
            bool ordered = np >= 3;
            for (int x = 0; x < np; ++x)
                for (int y = 0; y < np; ++y)
                    if (ps[x].y < ps[y].y && ps[x].rssi < ps[y].rssi) ordered = false;
            CHECK(ordered, "lista: redes em ordem de sinal (mais forte primeiro)");
        }

        // c0) A tentativa WPA3 da secao 7 (AP so-beacon) pode ainda estar pendente: "Cancelar conexão"
        //     tem de abortar de verdade no driver (antes so apagava o aviso e o proximo connect dava BUSY)
        if (d.wifi_connecting()) {
            CHECK(!d.hit_rect(Hit::WIFI_DISCONNECT, 0).empty(), "cancelar: 'Cancelar conexão' visivel durante a tentativa pendente");
            click_hit(s, Hit::WIFI_DISCONNECT, 0); settle();
            CHECK(!d.wifi_connecting() && wf.connect_state() == wifi_qca95xx::ConnState::IDLE,
                  "cancelar: a tentativa pendente e abortada no driver (estado IDLE)");
        }

        // c) Rede protegida e nao salva: dialogo de senha; Conectar so com 8..63 caracteres
        if (wf.connected()) { click_hit(s, Hit::WIFI_DISCONNECT, 0); run_ms(200); settle(); }
        click_hit(s, Hit::WIFI_NET_CLICK, index_of("Predio-WPA")); settle();
        CHECK(!d.hit_rect(Hit::WIFI_PASS_CANCEL, 0).empty(), "senha: dialogo abre para rede protegida nao salva");
        CHECK(d.hit_rect(Hit::WIFI_PASS_OK, 0).empty(), "senha: Conectar desabilitado com campo vazio");
        type("curta");
        CHECK(d.hit_rect(Hit::WIFI_PASS_OK, 0).empty(), "senha: 5 caracteres mantem Conectar desabilitado");
        type("-senha");   // 11 caracteres
        CHECK(!d.hit_rect(Hit::WIFI_PASS_OK, 0).empty(), "senha: 11 caracteres habilitam Conectar");
        shot(s, "net_02_wifi_senha");
        key(Key::ESC); settle();
        CHECK(d.overlay() == Overlay::WIFI_PAGE && d.hit_rect(Hit::WIFI_PASS_CANCEL, 0).empty(),
              "senha: Esc fecha so o dialogo; a tela Wi-Fi continua aberta");

        // d) Salvar pela pagina (senha digitada no dialogo) e Esquecer. A rede salva da secao 7 ja foi
        //    esquecida la, entao o dialogo a grava de novo. O cofre cifrado so abre com a senha da conta
        //    no login; neste cenario (Enter sem senha) ele fica travado e a rede fica so na RAM do driver:
        //    as checagens do cofre valem apenas quando ele esta destravado (aparece no [diag]).
        air.casa.handshake_done = false; air.casa.has_ptk = false;
        click_hit(s, Hit::WIFI_NET_CLICK, index_of("Casa-GiraOS")); settle();
        CHECK(!d.hit_rect(Hit::WIFI_PASS_CANCEL, 0).empty(), "salvas: rede protegida nao salva pede a senha no dialogo");
        type("senha-forte-123"); click_hit(s, Hit::WIFI_PASS_OK, 0);
        for (int i = 0; i < 200 && !wf.connected(); ++i) run_ms(50);
        settle();
        CHECK(wf.connected() && kstd::streq(wf.active_ssid(), "Casa-GiraOS"), "salvas: WPA2 conecta pelo dialogo com a senha digitada");
        int sl = -1;
        char sn[33] = "";
        for (size_t i = 0; i < wifi_qca95xx::Qca95xxPcieDriver::MAX_SAVED; ++i)
            if (wf.saved_list()[i].used) { sl = static_cast<int>(i); kstd::strcpy_safe(sn, wf.saved_list()[i].ssid, sizeof(sn)); break; }
        const bool vault_open = d.wifi_vault().unlocked();
        printf("    [diag] salvas: slot=%d cofre_desbloqueado=%d conectado=%d\n", sl, vault_open ? 1 : 0, wf.connected() ? 1 : 0);
        CHECK(sl >= 0, "salvas: a rede conectada pelo dialogo entra em Redes salvas");
        if (sl >= 0) {
            if (vault_open) CHECK(d.wifi_vault().contains(sn), "salvas: a rede esta no cofre antes de Esquecer");
            CHECK(reveal(Hit::WIFI_SAVED_FORGET, sl), "salvas: 'Esquecer' visivel na secao Redes salvas (rolagem)");
            click_hit(s, Hit::WIFI_SAVED_FORGET, sl); settle();
            CHECK(!wf.saved_list()[sl].used, "esquecer: a rede sai da lista salva do driver");
            if (vault_open) CHECK(!d.wifi_vault().contains(sn), "esquecer: a rede sai do cofre cifrado");
            shot(s, "net_03_wifi_esquecida");
        }
        to_top();

        // e) Conectar (rede aberta, sem senha) e Desconectar pela pagina
        click_hit(s, Hit::WIFI_NET_CLICK, index_of("Cafe-Aberto")); settle();
        for (int i = 0; i < 80 && !wf.connected(); ++i) run_ms(50);
        settle();
        printf("    [diag] aberta: conectado=%d estado='%s' msg='%s' overlay=%d\n", wf.connected() ? 1 : 0,
               wifi_qca95xx::conn_state_name(wf.connect_state()), d.wifi_message(), static_cast<int>(d.overlay()));
        CHECK(wf.connected() && kstd::streq(wf.active_ssid(), "Cafe-Aberto"), "conectar: rede aberta conecta pela pagina sem senha");
        shot(s, "net_04_wifi_conectada");
        click_hit(s, Hit::WIFI_DISCONNECT, 0); settle();
        CHECK(!wf.connected(), "desconectar: o botao da pagina desfaz o enlace");

        // e2) WPS pelo dialogo da rede, contra o roteador simulado com Registrar WSC (nunca um AP real):
        //     "WPS · botão" (PBC, nada a digitar) e "WPS · PIN" (campo = PIN de 8 digitos valido).
        {
            const int32_t t_now = static_cast<int32_t>(host_now_us() / 1000);
            air.casa.enable_wps("12345670");
            auto rearm = [&]() { air.casa.handshake_done = false; air.casa.has_ptk = false; air.casa.wps_done = false; };
            (void)wf.forget_network("Casa-GiraOS", static_cast<uint32_t>(t_now));
            rearm();
            click_hit(s, Hit::WIFI_NET_CLICK, index_of("Casa-GiraOS")); settle();
            CHECK(!d.hit_rect(Hit::PAGE_WIFI_WPS_PBC, 0).empty() && named(Hit::PAGE_WIFI_WPS_PBC, 0),
                  "wps: o dialogo oferece 'WPS · botão' com nome na arvore de acessibilidade");
            CHECK(d.hit_rect(Hit::PAGE_WIFI_WPS_PIN, 0).empty(), "wps: 'WPS · PIN' fica desabilitado com o campo vazio");
            shot(s, "net_05_wifi_wps_dialogo");
            click_hit(s, Hit::PAGE_WIFI_WPS_PBC, 0);
            for (int i = 0; i < 600 && !wf.connected(); ++i) run_ms(50);
            settle();
            CHECK(wf.connected() && kstd::streq(wf.active_ssid(), "Casa-GiraOS") && air.casa.wps_done,
                  "wps: o botao (PBC) conecta ao roteador simulado e o Registrar viu o WSC_Done");
            click_hit(s, Hit::WIFI_DISCONNECT, 0); settle();

            // PIN: verificador errado nao habilita; PIN do roteador diferente falha; PIN certo conecta
            (void)wf.forget_network("Casa-GiraOS", static_cast<uint32_t>(t_now));
            rearm();
            click_hit(s, Hit::WIFI_NET_CLICK, index_of("Casa-GiraOS")); settle();
            type("12345678");
            CHECK(d.hit_rect(Hit::PAGE_WIFI_WPS_PIN, 0).empty(), "wps: PIN com digito verificador errado mantem 'WPS · PIN' desabilitado");
            for (int i = 0; i < 8; ++i) key(Key::BACKSPACE);
            type("00000000");   // verificador valido, mas nao e o PIN do roteador (12345670)
            CHECK(!d.hit_rect(Hit::PAGE_WIFI_WPS_PIN, 0).empty(), "wps: PIN de 8 digitos com verificador valido habilita 'WPS · PIN'");
            click_hit(s, Hit::PAGE_WIFI_WPS_PIN, 0);
            for (int i = 0; i < 600 && d.wifi_connecting(); ++i) run_ms(50);
            settle();
            printf("    [diag] wps PIN errado: conectado=%d resultado='%s' msg='%s'\n", wf.connected() ? 1 : 0,
                   wifi_qca95xx::connect_result_name(wf.connect_result()), d.wifi_message());
            CHECK(!wf.connected() && wf.connect_result() == wifi_qca95xx::ConnectResult::WPS_FAILED,
                  "wps: PIN diferente do roteador falha com WPS_FAILED (sem conectar)");
            CHECK(d.wifi_message()[0] && !kstd::contains(d.wifi_message(), "00000000"),
                  "wps: a mensagem de falha existe e nao mostra o PIN");
            for (int i = 0; i < 8; ++i) key(Key::BACKSPACE);
            type("12345670");
            rearm();
            click_hit(s, Hit::PAGE_WIFI_WPS_PIN, 0);
            for (int i = 0; i < 600 && !wf.connected(); ++i) run_ms(50);
            settle();
            CHECK(wf.connected() && kstd::streq(wf.active_ssid(), "Casa-GiraOS") && air.casa.wps_done,
                  "wps: o PIN certo conecta ao roteador simulado");
            shot(s, "net_06_wifi_wps_conectada");
            click_hit(s, Hit::WIFI_DISCONNECT, 0); settle();
            CHECK(!wf.connected(), "wps: Desconectar desfaz o enlace obtido por WPS");

            // "Gerar PIN": o GiraOS cria o PIN (8 digitos, verificador valido) e o mostra; o usuario o digita
            // no roteador (aqui o Registrar simulado recebe o mesmo PIN). Cada toque gera um PIN novo.
            char gen_pin[2][9] = {};
            for (int round = 0; round < 2; ++round) {
                (void)wf.forget_network("Casa-GiraOS", static_cast<uint32_t>(t_now));
                rearm();
                click_hit(s, Hit::WIFI_NET_CLICK, index_of("Casa-GiraOS")); settle();
                CHECK(!d.hit_rect(Hit::PAGE_WIFI_WPS_GENPIN, 0).empty() && named(Hit::PAGE_WIFI_WPS_GENPIN, 0),
                      "wps: o dialogo oferece 'Gerar PIN' com nome na arvore de acessibilidade");
                air.casa.wps_hold_m1 = true;
                click_hit(s, Hit::PAGE_WIFI_WPS_GENPIN, 0);
                const char* gm = d.wifi_message();
                const size_t gl = std::strlen(gm);
                CHECK(gl > 8 && d.wifi_connecting(), "wps: 'Gerar PIN' inicia o WPS e mostra a mensagem com o PIN");
                if (gl >= 8) std::memcpy(gen_pin[round], gm + gl - 8, 8);
                CHECK(wps::pin_valid(gen_pin[round]), "wps: o PIN gerado tem 8 digitos e digito verificador valido");
                if (round == 0) shot(s, "net_07_wifi_wps_pin_gerado");
                air.casa.enable_wps(gen_pin[round]);
                air.casa.release_m1(gen_pin[round]);   // o usuario digitou no roteador o PIN que apareceu na tela
                for (int i = 0; i < 600 && !wf.connected(); ++i) run_ms(50);
                settle();
                CHECK(wf.connected() && kstd::streq(wf.active_ssid(), "Casa-GiraOS") && air.casa.wps_done,
                      "wps: o PIN gerado, digitado no roteador, conecta");
                click_hit(s, Hit::WIFI_DISCONNECT, 0); settle();
            }
            CHECK(std::memcmp(gen_pin[0], gen_pin[1], 8) != 0, "wps: cada toque em 'Gerar PIN' gera um PIN diferente");
            air.casa.enable_wps("12345670");

            // Teclado no dialogo da rede: Tab percorre os botoes (WPS inclusive) e fecha o ciclo, Shift+Tab volta,
            // Enter ativa o botao focado, Esc fecha o dialogo e so depois a tela.
            {
                // estado inicial explicito: depois do "Gerar PIN" a Casa ficou salva e pode reconectar sozinha
                if (wf.connected()) { click_hit(s, Hit::WIFI_DISCONNECT, 0); settle(); }
                (void)wf.forget_network("Casa-GiraOS", static_cast<uint32_t>(host_now_us() / 1000));
                rearm();
                for (int i = 0; i < 40 && wf.connected(); ++i) run_ms(50);
                for (int i = 0; i < 120 && index_of("Casa-GiraOS") < 0; ++i) {   // a lista pode ter sido refeita sem a Casa
                    if (i % 40 == 0) click_hit(s, Hit::WIFI_REFRESH, 0);
                    run_ms(50);
                }
                settle();
                click_hit(s, Hit::WIFI_NET_CLICK, index_of("Casa-GiraOS")); settle();
                printf("    [diag] teclado: casa=%d dialogo=%d conectado=%d msg='%s'\n", index_of("Casa-GiraOS"),
                       d.hit_rect(Hit::WIFI_PASS_CANCEL, 0).empty() ? 0 : 1, wf.connected() ? 1 : 0, d.wifi_message());
                bool pbc = false, gen = false, cancel = false, autoc = false, cycled = false;
                HitId first{};
                for (int i = 0; i < 24; ++i) {
                    tap(Key::TAB); run_ms(20);
                    const HitId t = d.kf_target();
                    if (i > 0 && t == first) { cycled = true; break; }
                    if (i == 0) first = t;
                    pbc |= t.kind == Hit::PAGE_WIFI_WPS_PBC; gen |= t.kind == Hit::PAGE_WIFI_WPS_GENPIN;
                    cancel |= t.kind == Hit::WIFI_PASS_CANCEL; autoc |= t.kind == Hit::PAGE_WIFI_DLG_AUTO;
                }
                CHECK(d.kf_active() && cycled, "teclado: Tab percorre os botoes do dialogo da rede e volta ao primeiro (sem armadilha)");
                CHECK(pbc && gen && cancel && autoc, "teclado: o ciclo do dialogo inclui 'WPS · botão', 'Gerar PIN', 'Conectar automaticamente' e 'Cancelar'");
                const HitId at = d.kf_target();
                tap(Key::TAB, Mod::SHIFT); run_ms(20);
                CHECK(d.kf_target() != at, "teclado: Shift+Tab volta ao controle anterior");
                for (int i = 0; i < 24 && d.kf_target().kind != Hit::PAGE_WIFI_WPS_GENPIN; ++i) { tap(Key::TAB); run_ms(20); }
                CHECK(d.kf_target().kind == Hit::PAGE_WIFI_WPS_GENPIN, "teclado: Tab chega em 'Gerar PIN'");
                tap(Key::ENTER); run_ms(60);
                CHECK(d.wifi_connecting(), "teclado: Enter em 'Gerar PIN' inicia o WPS");
                for (int i = 0; i < 600 && d.wifi_connecting(); ++i) run_ms(50);   // o PIN gerado nao e o do roteador: falha
                settle();
                CHECK(!wf.connected(), "teclado: o PIN gerado que nao foi digitado no roteador nao conecta");
                tap(Key::ESC); run_ms(40);
                CHECK(d.overlay() == Overlay::WIFI_PAGE && d.hit_rect(Hit::WIFI_PASS_CANCEL, 0).empty(),
                      "teclado: Esc fecha o dialogo e mantem a tela Wi-Fi aberta");
            }
        }
        // g) "Outra rede (oculta)…" (Windows: Rede oculta; macOS: Outra…; Android: Adicionar rede): o SSID nao aparece
        //    na varredura; o usuario digita o nome e a senha. O AP simulado so responde ao probe dirigido.
        {
            const int32_t t_h = static_cast<int32_t>(host_now_us() / 1000);
            air.casa_hidden = true;
            (void)wf.forget_network("Casa-GiraOS", static_cast<uint32_t>(t_h));
            air.casa.handshake_done = false; air.casa.has_ptk = false; air.casa.wps_done = false;
            click_hit(s, Hit::WIFI_REFRESH, 0);
            for (int i = 0; i < 100 && (wf.scanning() || i < 20); ++i) run_ms(50);
            settle();
            CHECK(index_of("Casa-GiraOS") < 0, "oculta: com o SSID nao anunciado, a rede nao aparece na lista");
            CHECK(!d.hit_rect(Hit::PAGE_WIFI_HIDDEN, 0).empty() && named(Hit::PAGE_WIFI_HIDDEN, 0),
                  "oculta: a tela oferece 'Outra rede (oculta)…' com nome na arvore de acessibilidade");
            click_hit(s, Hit::PAGE_WIFI_HIDDEN, 0); settle();
            CHECK(!d.hit_rect(Hit::PAGE_WIFI_FIELD_SSID, 0).empty() && !d.hit_rect(Hit::PAGE_WIFI_FIELD_PASS, 0).empty() &&
                  named(Hit::PAGE_WIFI_FIELD_SSID, 0) && named(Hit::PAGE_WIFI_FIELD_PASS, 0),
                  "oculta: o dialogo tem os campos 'Nome da rede' e 'Senha', ambos com nome na arvore de acessibilidade");
            CHECK(d.hit_rect(Hit::PAGE_WIFI_WPS_PBC, 0).empty(), "oculta: WPS nao e oferecido (precisa da rede na varredura)");
            CHECK(d.hit_rect(Hit::WIFI_PASS_OK, 0).empty(), "oculta: 'Conectar' fica desabilitado sem o nome da rede");
            shot(s, "net_08_wifi_oculta_dialogo");
            type("Casa-GiraOS");
            CHECK(!d.hit_rect(Hit::WIFI_PASS_OK, 0).empty(), "oculta: so o nome ja habilita 'Conectar' (senha vazia = rede aberta)");
            key(Key::ENTER);                         // Enter no nome passa para a senha
            type("senha-errada-1");
            click_hit(s, Hit::WIFI_PASS_OK, 0);
            for (int i = 0; i < 600 && d.wifi_connecting(); ++i) run_ms(50);
            settle();
            CHECK(!wf.connected(), "oculta: senha errada nao conecta");
            CHECK(d.wifi_message()[0] != 0 && !kstd::contains(d.wifi_message(), "senha-errada-1"), "oculta: a falha mostra mensagem, sem a senha");
            // refaz: o dialogo reabre vazio apos senha errada; o modo oculto precisa continuar acessivel pelo botao
            if (!d.hit_rect(Hit::WIFI_PASS_CANCEL, 0).empty()) { click_hit(s, Hit::WIFI_PASS_CANCEL, 0); settle(); }
            air.casa.handshake_done = false; air.casa.has_ptk = false;
            // a rede revelada pelo 1o probe dirigido ganha uma linha na lista e empurra o botao para fora da janela (640x480):
            // o usuario rola a pagina (Page Down); o teste faz o mesmo antes de clicar
            to_top(); (void)reveal(Hit::PAGE_WIFI_HIDDEN, 0);
            click_hit(s, Hit::PAGE_WIFI_HIDDEN, 0); settle();
            type("Casa-GiraOS"); key(Key::ENTER); type("senha-forte-123");
            CHECK(!d.hit_rect(Hit::WIFI_PASS_OK, 0).empty(), "oculta: nome + senha de 8..63 habilitam 'Conectar'");
            shot(s, "net_09_wifi_oculta_preenchido");
            click_hit(s, Hit::WIFI_PASS_OK, 0);
            for (int i = 0; i < 600 && !wf.connected(); ++i) run_ms(50);
            settle();
            CHECK(wf.connected() && kstd::streq(wf.active_ssid(), "Casa-GiraOS") && wf.wpa2_active(),
                  "oculta: nome e senha digitados conectam a rede nao anunciada (probe dirigido + WPA2)");
            click_hit(s, Hit::WIFI_DISCONNECT, 0); settle();
            CHECK(!wf.connected(), "oculta: Desconectar desfaz o enlace");
            air.casa_hidden = false;
        }
        key(Key::ESC); settle();
        CHECK(d.overlay() == Overlay::NONE, "pagina: Esc fecha a tela Wi-Fi");

        // f) Bluetooth: painel > "Abrir Bluetooth em tela cheia"; pareamento e desconexao na pagina
        const uint8_t peer[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
        if (d.popup() != Popup::BT_FLYOUT) { click_hit(s, Hit::STATUS_BT, 0); settle(); }
        click_hit(s, Hit::PAGE_OPEN, 1); settle();
        CHECK(d.overlay() == Overlay::BT_PAGE, "pagina BT: 'Abrir Bluetooth em tela cheia' abre a tela dedicada");
        CHECK(has_page_window("Bluetooth"), "pagina BT: janela 'Bluetooth' na arvore de acessibilidade");
        int slot = -1;
        for (size_t i = 0; i < bt.max_devices(); ++i) if (bt.devices()[i].used && !memcmp(bt.devices()[i].bdaddr, peer, 6)) slot = static_cast<int>(i);
        CHECK(slot >= 0, "pagina BT: aparelho do teste listado");
        if (slot >= 0 && !bt.is_paired(peer)) {
            CHECK(named(Hit::BT_PAIR_CLICK, slot), "a11y: 'Parear' com nome do aparelho");
            click_hit(s, Hit::BT_PAIR_CLICK, slot); settle();
            uint8_t cc[13] = {0x03, 11, 0x00, 0x42, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x01, 0x00};
            bt.feed_ssp_event(cc, 13, static_cast<uint32_t>(host_now_us() / 1000));
            uint8_t ucr[12] = {0x33, 10, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x40, 0xE2, 0x01, 0x00};
            bt.feed_ssp_event(ucr, 12, static_cast<uint32_t>(host_now_us() / 1000));
            d.request_redraw(); settle();
            CHECK(!d.hit_rect(Hit::BT_SSP_ACCEPT, 0).empty() && bt.ssp().numeric_value() == 123456,
                  "pagina BT: confirmacao SSP mostra o codigo 123456");
            shot(s, "net_05_bt_codigo");
            click_hit(s, Hit::BT_SSP_ACCEPT, 0); settle();
            uint8_t spc[9] = {0x36, 7, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
            bt.feed_ssp_event(spc, 9, static_cast<uint32_t>(host_now_us() / 1000));
            uint8_t lkn[25] = {0x18, 23, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0x05};
            bt.feed_ssp_event(lkn, 25, static_cast<uint32_t>(host_now_us() / 1000));
            d.request_redraw(); settle();
            CHECK(bt.is_paired(peer), "pagina BT: pareamento concluido pela confirmacao");
        }
        CHECK(netpg::bt_link_up(bt, peer), "pagina BT: enlace conectado enquanto a sessao SSP esta ativa");
        shot(s, "net_06_bt_pareado");
        click_hit(s, Hit::PAGE_BT_DISCONNECT, slot); settle();
        CHECK(!netpg::bt_link_up(bt, peer) && bt.is_paired(peer), "pagina BT: Desconectar derruba o enlace e mantem o pareamento");
        CHECK(kstd::contains(d.bt_message(), "pareamento foi mantido"), "pagina BT: mensagem de desconexao honesta");
        key(Key::ESC); settle();
        CHECK(d.overlay() == Overlay::NONE, "pagina BT: Esc fecha a tela Bluetooth");
    }
    return g_fail;
}
