#pragma once
// Navegador Gira — renderizador HTML proprio do GiraOS Elite 1.0.
// Suporta: h1-h6, p, br, hr, a (links clicaveis), b/strong, i/em, code, pre,
// ul/ol/li, blockquote, img (PNG/BMP/PPM/QOI locais), table/tr/td/th, div,
// span, title; entidades nomeadas comuns e numericas; UTF-8.
// Paginas: gira://inicio (embutida), arquivos .html do OmniFS (caminhos
// absolutos e relativos) e sites http:// e https:// (TLS 1.3 com certificado
// validado) pela pilha de rede, carregados sem travar a interface. Texto com
// espacos na barra de enderecos vira busca (Google por padrao; DuckDuckGo e
// Bing selecionaveis na pagina inicial, gravado nas configuracoes).
//
// v1.2: abas (cada uma com historico, conexao e documento proprios; abas em
// segundo plano continuam carregando), favoritos com pastas e historico de
// navegacao gravados em /disco/navegador/ (persistidos no volume de boot quando
// o firmware permite), cadeado na barra de enderecos para paginas TLS validas.
#include "../app_base.hpp"
#include "../../kernel/image.hpp"
#include "../../net/net.hpp"
#include "../../net/http.hpp"

class BrowserApp final : public App {
public:
    static bool is_html(const char* name) { return archive::ends_with_ci(name, ".html") || archive::ends_with_ci(name, ".htm"); }

    bool open_node(int node) override {
        OmniFS& fs = *env_.fs;
        if (!fs.is_valid(node)) return false;
        char path[256];
        fs.build_path(node, path, sizeof(path));
        navigate(path, true);
        return true;
    }
    void on_open() override { if (!url_[0]) navigate("gira://inicio", true); }

    // ---------------------------------------------------------------- abas
    static constexpr int MAX_TABS = 6;
    int  tab_count() const { int n = 0; for (const auto& t : tabs_) n += t.used ? 1 : 0; return n; }
    int  active_tab() const { return active_; }
    const char* tab_title(int i) const { return (i >= 0 && i < MAX_TABS && tabs_[i].used) ? (i == active_ ? title_ : tabs_[i].title) : ""; }
    const char* tab_url(int i) const { return (i >= 0 && i < MAX_TABS && tabs_[i].used) ? (i == active_ ? url_ : tabs_[i].url) : ""; }
    bool tab_loading(int i) const { return i >= 0 && i < MAX_TABS && tabs_[i].used && tabs_[i].fetching; }
    // Abre uma aba nova (com o endereco dado ou a pagina inicial). false = limite atingido.
    bool new_tab(const char* target = nullptr) {
        int k = -1;
        for (int i = 0; i < MAX_TABS; ++i) if (!tabs_[i].used) { k = i; break; }
        if (k < 0) return false;
        save_view();
        tabs_[k].reset();
        tabs_[k].used = true;
        active_ = k;
        load_view();
        navigate(target ? target : "gira://inicio", false);
        if (!target) addr_focus_ = true;
        return true;
    }
    void switch_tab(int i) {
        if (i < 0 || i >= MAX_TABS || !tabs_[i].used || i == active_) return;
        save_view();
        active_ = i;
        load_view();
        redraw();
    }
    void close_tab(int i) {
        if (i < 0 || i >= MAX_TABS || !tabs_[i].used) return;
        if (tabs_[i].fetching) tabs_[i].fetch.cancel(net::stack());
        tabs_[i].fetch.release();
        tabs_[i].src.release();
        tabs_[i].used = false;
        if (i == active_) {
            int next = -1;
            for (int d = 1; d < MAX_TABS && next < 0; ++d) { if (i + d < MAX_TABS && tabs_[i + d].used) next = i + d; else if (i - d >= 0 && tabs_[i - d].used) next = i - d; }
            if (next < 0) { tabs_[i].reset(); tabs_[i].used = true; active_ = i; url_[0] = 0; title_[0] = 0; back_n_ = fwd_n_ = 0; navigate("gira://inicio", false); return; }
            active_ = next;
            load_view();
        }
        redraw();
    }
    void cycle_tab(int dir) {
        for (int d = 1; d <= MAX_TABS; ++d) { int k = ((active_ + dir * d) % MAX_TABS + MAX_TABS) % MAX_TABS; if (tabs_[k].used) { switch_tab(k); return; } }
    }

    // ---------------------------------------------------------------- favoritos
    static constexpr int MAX_FAV = 64;
    static constexpr const char* FOLDERS[4] = {"Geral", "Trabalho", "Estudos", "Lazer"};
    int  favorite_count() const { return nfav_; }
    const char* favorite_url(int i) const { return (i >= 0 && i < nfav_) ? favs_[i].url : ""; }
    const char* favorite_folder(int i) const { return (i >= 0 && i < nfav_) ? FOLDERS[favs_[i].folder % 4] : ""; }
    int  find_favorite(const char* u) const { for (int i = 0; i < nfav_; ++i) if (kstd::streq(favs_[i].url, u)) return i; return -1; }
    bool is_favorite() const { return find_favorite(url_) >= 0; }
    // Liga/desliga o favorito da pagina atual (Ctrl+D ou estrela).
    void toggle_favorite() {
        int i = find_favorite(url_);
        if (i >= 0) remove_favorite(i);
        else if (url_[0] && !kstd::starts_with(url_, "gira://") && nfav_ < MAX_FAV) {
            Fav& f = favs_[nfav_++];
            kstd::strcpy_safe(f.url, url_, sizeof(f.url));
            kstd::strcpy_safe(f.title, title_[0] ? title_ : url_, sizeof(f.title));
            f.folder = 0;
            save_favorites();
        }
        redraw();
    }
    void remove_favorite(int i) {
        if (i < 0 || i >= nfav_) return;
        for (int k = i; k < nfav_ - 1; ++k) favs_[k] = favs_[k + 1];
        --nfav_;
        save_favorites();
    }
    void move_favorite(int i, int folder) { if (i >= 0 && i < nfav_ && folder >= 0 && folder < 4) { favs_[i].folder = static_cast<uint8_t>(folder); save_favorites(); } }
    void raise_favorite(int i) { if (i > 0 && i < nfav_) { Fav t = favs_[i]; favs_[i] = favs_[i - 1]; favs_[i - 1] = t; save_favorites(); } }

    // ---------------------------------------------------------------- historico
    static constexpr int MAX_HIST = 200;
    int  history_count() const { return nhist_; }
    const char* history_url(int i) const { return (i >= 0 && i < nhist_) ? hist_[i].url : ""; }   // 0 = mais antigo
    void clear_history() { nhist_ = 0; save_history(); }
    // Rele favoritos e historico dos arquivos (ex.: depois de restaurar /disco).
    void reload_user_data() { loaded_files_ = true; load_favorites(); load_history(); }
    const char* url() const { return url_; }
    // [v2.2 fix] Foco em campo de texto do navegador (teclado virtual):
    // barra de endereco em edicao (find_open() ja existia).
    bool address_focused() const { return addr_focus_; }
    bool loading() const { return T().fetching; }
    void go_back_public() { go_back(); }
    // Equivale a digitar na barra de enderecos e apertar Enter.
    void type_address(const char* a) { kstd::strcpy_safe(addr_, a, sizeof(addr_)); addr_focus_ = false; submit_address(); }
    int  http_status() const { return last_status_; }
    bool secure() const { return secure_; }

    static constexpr const char* ENGINE_NAMES[3] = {"Google", "DuckDuckGo", "Bing"};
    int search_engine() const { return env_.settings ? env_.settings->search_engine % 3 : 0; }
    // Monta a URL de busca do mecanismo escolhido (consulta codificada em %XX, espaco = +).
    void search_url(const char* q, char* out, size_t cap) const {
        static constexpr const char* BASE[3] = {"https://www.google.com/search?q=", "https://html.duckduckgo.com/html/?q=", "https://www.bing.com/search?q="};
        kstd::strcpy_safe(out, BASE[search_engine()], cap);
        static constexpr char H[] = "0123456789ABCDEF";
        size_t o = kstd::strlen(out);
        for (const char* p = q; *p && o + 4 < cap; ++p) {
            uint8_t c = static_cast<uint8_t>(*p);
            bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
            if (c == ' ') out[o++] = '+';
            else if (plain) out[o++] = static_cast<char>(c);
            else { out[o++] = '%'; out[o++] = H[c >> 4]; out[o++] = H[c & 15]; }
        }
        out[o] = 0;
    }
    bool animating() const override { for (const auto& t : tabs_) if (t.used && t.fetching) return true; return false; }

    // Carregamento de paginas http:// em andamento (chamado a cada quadro).
    void tick(uint64_t) override {
        if (!loaded_files_ && env_.fs) { loaded_files_ = true; load_favorites(); load_history(); }
        net::Stack& s = net::stack();
        for (int i = 0; i < MAX_TABS; ++i) {
            Tab& tb = tabs_[i];
            if (!tb.used || !tb.fetching) continue;
            tb.fetch.poll(s);
            if (i != active_) {                                      // aba em segundo plano
                if (!tb.fetch.busy()) {
                    int keep = active_;
                    bool keep_focus = addr_focus_;
                    save_view(); active_ = i; load_view(); T().fetching = false; finish_fetch(); save_view();
                    active_ = keep; load_view(); addr_focus_ = keep_focus;
                    redraw();
                }
                continue;
            }
            if (F().busy()) {
                if (F().received() / 4096 != T().shown_rx / 4096) { T().shown_rx = F().received(); loading_page(); redraw(); }
                continue;
            }
            T().fetching = false;
            finish_fetch();
            redraw();
        }
    }
    const char* title() const { return title_; }
    int32_t link_count() const { return nlinks_; }
    const char* link(int32_t i) const { return (i >= 0 && i < nlinks_) ? links_[i] : ""; }
    int  zoom_pct() const { return zoom_; }
    bool find_open() const { return find_open_; }
    int  find_matches() const { return find_hits_; }
    bool source_open() const { return show_source_; }

    void navigate(const char* target, bool push) {
        char resolved[256];
        resolve(target, resolved, sizeof(resolved));
        if (push && url_[0]) {
            if (back_n_ == HIST) { for (int i = 0; i < HIST - 1; ++i) kstd::strcpy_safe(back_[i], back_[i + 1], sizeof(back_[i])); --back_n_; }
            kstd::strcpy_safe(back_[back_n_++], url_, sizeof(back_[0]));
            fwd_n_ = 0;
        }
        kstd::strcpy_safe(url_, resolved, sizeof(url_));
        kstd::strcpy_safe(addr_, resolved, sizeof(addr_));
        load();
        scroll_ = 0;
        redraw();                                                    // navegacao vinda de codigo (terminal, testes) tambem atualiza a tela
    }

    bool key(const InputEvent& ev) override {
        bool ctrl = (ev.mods & Mod::CTRL) != 0;
        if (ev.key == Key::F12) { show_source_ = !show_source_; src_scroll_ = 0; return true; }
        if (ev.key == Key::CHAR && ctrl) {
            uint32_t k = ev.cp | 0x20;
            if (k == 'l') { addr_focus_ = true; find_open_ = false; return true; }
            if (k == 't') { new_tab(); return true; }
            if (k == 'w') { close_tab(active_); return true; }
            if (k == 'r') { load(); return true; }
            if (k == 'd') { toggle_favorite(); return true; }
            if (k == 'h') { navigate("gira://historico", true); return true; }
            if (k == 'b') { navigate("gira://favoritos", true); return true; }
            if (k == 'f') { find_open_ = !find_open_; if (find_open_) { addr_focus_ = false; update_find_hits(); } return true; }
            if (k == 'u') { show_source_ = !show_source_; src_scroll_ = 0; return true; }
            if (ev.cp == '+' || ev.cp == '=') { zoom_ = kstd::min_i32(150, zoom_ + 10); return true; }
            if (ev.cp == '-') { zoom_ = kstd::max_i32(75, zoom_ - 10); return true; }
            if (ev.cp == '0') { zoom_ = 100; return true; }
            if (addr_focus_) {
                if (k == 'c') { kbuf& cb = clipboard(); cb.clear(); cb.append(addr_); return true; }
                if (k == 'a') { addr_[0] = 0; return true; }
                if (k == 'v') {
                    const kbuf& cb = clipboard();
                    for (size_t i = 0; i < cb.size && cb.data[i] != '\n' && cb.data[i] != '\r'; ++i) {
                        char ch[2] = {cb.data[i], 0};
                        kstd::strcat_safe(addr_, ch, sizeof(addr_));
                    }
                    return true;
                }
            }
        }
        if (ev.key == Key::TAB && ctrl) { cycle_tab((ev.mods & Mod::SHIFT) ? -1 : 1); return true; }
        if (find_open_) {
            if (ev.key == Key::ESC) { find_open_ = false; return true; }
            if (ev.key == Key::ENTER) { scroll_to_next_match(); return true; }
            if (ev.key == Key::BACKSPACE) {
                size_t n = kstd::strlen(find_q_);
                while (n > 0) { --n; bool cont = (static_cast<uint8_t>(find_q_[n]) & 0xC0) == 0x80; find_q_[n] = 0; if (!cont) break; }
                update_find_hits();
                return true;
            }
            if (ev.key == Key::CHAR && !ctrl) {
                char e[5]; int n = kstd::utf8_encode(ev.cp, e); e[n] = 0;
                kstd::strcat_safe(find_q_, e, sizeof(find_q_));
                update_find_hits();
                return true;
            }
            return true;
        }
        if (addr_focus_) {
            if (ev.key == Key::ENTER) { addr_focus_ = false; submit_address(); return true; }
            if (ev.key == Key::ESC) { addr_focus_ = false; kstd::strcpy_safe(addr_, url_, sizeof(addr_)); return true; }
            if (ev.key == Key::BACKSPACE) { size_t n = kstd::strlen(addr_); while (n > 0) { --n; bool cont = (static_cast<uint8_t>(addr_[n]) & 0xC0) == 0x80; addr_[n] = 0; if (!cont) break; } return true; }
            if (ev.key == Key::CHAR && !ctrl) { char e[5]; int n = kstd::utf8_encode(ev.cp, e); e[n] = 0; kstd::strcat_safe(addr_, e, sizeof(addr_)); return true; }
            return true;
        }
        if (show_source_) {
            if (ev.key == Key::ESC) { show_source_ = false; return true; }
            if (ev.key == Key::DOWN) { src_scroll_ += 3; return true; }
            if (ev.key == Key::UP) { src_scroll_ = kstd::max_i32(0, src_scroll_ - 3); return true; }
        }
        if (ev.key == Key::DOWN) { scroll_ += 40; return true; }
        if (ev.key == Key::UP) { scroll_ = kstd::max_i32(0, scroll_ - 40); return true; }
        if (ev.key == Key::PGDN || (ev.key == Key::CHAR && ev.cp == ' ')) { scroll_ += view_h_ - 60; return true; }
        if (ev.key == Key::PGUP) { scroll_ = kstd::max_i32(0, scroll_ - (view_h_ - 60)); return true; }
        if (ev.key == Key::HOME) { scroll_ = 0; return true; }
        if (ev.key == Key::END) { scroll_ = 1 << 28; return true; } // limitado ao fim no proximo desenho
        if (ev.key == Key::BACKSPACE || (ev.key == Key::LEFT && (ev.mods & Mod::ALT))) { go_back(); return true; }
        if (ev.key == Key::F5) { load(); return true; }
        return false;
    }
    void wheel(int32_t d) override {
        if (show_source_) src_scroll_ = kstd::max_i32(0, src_scroll_ - d * 3);
        else scroll_ = kstd::max_i32(0, scroll_ - d * 60);
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1) go_back();
        else if (ctrl == 2) go_forward();
        else if (ctrl == 3) load();
        else if (ctrl == 4) navigate("gira://inicio", true);
        else if (ctrl == 5) { addr_focus_ = true; find_open_ = false; }
        else if (ctrl == 7) toggle_favorite();
        else if (ctrl == 8) navigate("gira://favoritos", true);
        else if (ctrl == 9) navigate("gira://historico", true);
        else if (ctrl == 10) { find_open_ = !find_open_; if (find_open_) { addr_focus_ = false; update_find_hits(); } }
        else if (ctrl == 11) { show_source_ = !show_source_; src_scroll_ = 0; }
        else if (ctrl == 12) { zoom_ = zoom_ >= 140 ? 80 : zoom_ + 15; }
        else if (ctrl == 13) { find_open_ = false; }
        else if (ctrl == 14) { scroll_to_next_match(); }
        else if (ctrl >= 2000 && ctrl < 2000 + MAX_TABS) { addr_focus_ = false; switch_tab(ctrl - 2000); }
        else if (ctrl >= 2100 && ctrl < 2100 + MAX_TABS) close_tab(ctrl - 2100);
        else if (ctrl == 2200) new_tab();
        else if (ctrl >= 1000 && ctrl < 1000 + MAX_LINKS) { addr_focus_ = false; char l[256]; kstd::strcpy_safe(l, links_[ctrl - 1000], sizeof(l)); navigate(l, true); }
        else addr_focus_ = false;
    }

    void render(Ui& ui, Rect b, bool focused) override {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        // abas
        Rect strip = {b.x, b.y, b.w, ui.px(36)};
        g.fill_rect(strip, t.window_alt);
        {
            int32_t plus = ui.px(30);
            int n = tab_count();
            int32_t tw = kstd::min_i32(ui.px(220), (strip.w - plus - ui.px(16)) / (n ? n : 1));
            int32_t tx = strip.x + ui.px(8);
            Font tf = ui.font(12, Weight::MEDIUM);
            for (int i = 0; i < MAX_TABS; ++i) {
                if (!tabs_[i].used) continue;
                Rect tr = {tx, strip.y + ui.px(5), tw - ui.px(4), strip.h - ui.px(5)};
                bool act = i == active_;
                bool hv = ui.hot(tr, Hit::APP, app_ctrl(WIN_BROWSER, 2000 + i));
                g.fill_round(tr, ui.px(7), act ? (t.dark ? rgba(24, 24, 28) : rgba(255, 255, 255)) : (hv ? t.hover : t.window_alt), corner::TL | corner::TR);
                int32_t ix = tr.x + ui.px(10);
                if (tabs_[i].fetching) g.icon_center({ix, tr.y, ui.px(14), tr.h}, ui.px(12), gfont::ICON_REFRESH, t.accent);
                else g.icon_center({ix, tr.y, ui.px(14), tr.h}, ui.px(12), (i == active_ ? secure_ : tabs_[i].secure) ? gfont::ICON_LOCK : gfont::ICON_GLOBE, t.text3);
                int32_t cb = ui.px(22);
                const char* tt = tab_title(i);
                g.text(ix + ui.px(20), g.vcenter(tr, tf), tt[0] ? tt : "Nova aba", act ? t.text : t.text2, tf, tr.w - ui.px(30) - cb - ui.px(14));
                if (n > 1 || !kstd::starts_with(tab_url(i), "gira://inicio"))
                    ui.icon_button({tr.right() - cb - ui.px(4), tr.y + (tr.h - cb) / 2, cb, cb}, gfont::ICON_CLOSE, Hit::APP, app_ctrl(WIN_BROWSER, 2100 + i));
                tx += tw;
            }
            if (n < MAX_TABS) ui.icon_button({tx + ui.px(2), strip.y + ui.px(4), plus - ui.px(2), plus - ui.px(2)}, gfont::ICON_PLUS, Hit::APP, app_ctrl(WIN_BROWSER, 2200));
        }
        // barra do navegador
        Rect bar = {b.x, strip.bottom(), b.w, ui.px(50)};
        g.fill_rect(bar, t.window_alt);
        g.hline(bar.x, bar.right(), bar.bottom() - 1, t.divider);
        int32_t bs = ui.px(32), by = bar.y + (bar.h - bs) / 2, x = bar.x + ui.px(8);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_BROWSER, 1)); x += bs + ui.px(2);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_BROWSER, 2)); x += bs + ui.px(2);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_REFRESH, Hit::APP, app_ctrl(WIN_BROWSER, 3)); x += bs + ui.px(2);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_HOME, Hit::APP, app_ctrl(WIN_BROWSER, 4)); x += bs + ui.px(8);
        int32_t right_btns = 5 * (bs + ui.px(2)) + ui.px(8);
        Rect addr = {x, by, kstd::max_i32(ui.px(120), bar.right() - x - right_btns - ui.px(10)), bs};
        ui.hot(addr, Hit::APP, app_ctrl(WIN_BROWSER, 5));
        ui.text_field(addr, addr_, "Digite um endereço ou caminho de arquivo", addr_focus_ && focused,
                      kstd::starts_with(url_, "gira://") ? gfont::ICON_LOGO : (secure_ ? gfont::ICON_LOCK : (kstd::starts_with(url_, "http") ? gfont::ICON_GLOBE : gfont::ICON_FILE)),
                      !((ui.now_ms / 530) & 1));
        {
            int32_t rx = addr.right() + ui.px(8);
            bool fav = is_favorite();
            ui.icon_button({rx, by, bs, bs}, fav ? gfont::ICON_STAR_FILL : gfont::ICON_STAR, Hit::APP, app_ctrl(WIN_BROWSER, 7), fav, fav ? t.yellow : Color{0, 0, 0, 0});
            rx += bs + ui.px(2);
            ui.icon_button({rx, by, bs, bs}, gfont::ICON_SEARCH, Hit::APP, app_ctrl(WIN_BROWSER, 10), find_open_);
            rx += bs + ui.px(2);
            ui.icon_button({rx, by, bs, bs}, gfont::ICON_CODE, Hit::APP, app_ctrl(WIN_BROWSER, 11), show_source_);
            rx += bs + ui.px(2);
            ui.icon_button({rx, by, bs, bs}, gfont::ICON_LAYERS, Hit::APP, app_ctrl(WIN_BROWSER, 8));
            rx += bs + ui.px(2);
            ui.icon_button({rx, by, bs, bs}, gfont::ICON_CLOCK, Hit::APP, app_ctrl(WIN_BROWSER, 9));
        }

        int32_t top_y = bar.bottom();
        if (find_open_) {
            Rect fb = {b.x, top_y, b.w, ui.px(38)};
            g.fill_rect(fb, t.window_alt);
            g.hline(fb.x, fb.right(), fb.bottom() - 1, t.divider);
            Rect ffield = {fb.x + ui.px(12), fb.y + ui.px(5), kstd::min_i32(ui.px(280), fb.w - ui.px(220)), ui.px(28)};
            ui.text_field(ffield, find_q_, "Buscar na página… (Enter)", focused, gfont::ICON_SEARCH, !((ui.now_ms / 530) & 1));
            char info[48] = "";
            if (find_q_[0]) { kstd::cat_u64(info, static_cast<uint64_t>(find_hits_), sizeof(info)); kstd::strcat_safe(info, " ocorr.", sizeof(info)); }
            if (zoom_ != 100) { if (info[0]) kstd::strcat_safe(info, " · ", sizeof(info)); kstd::cat_u64(info, static_cast<uint64_t>(zoom_), sizeof(info)); kstd::strcat_safe(info, "%", sizeof(info)); }
            g.text(ffield.right() + ui.px(10), g.vcenter(fb, ui.font(Type::caption)), info, t.text2, ui.font(Type::caption));
            int32_t fbs = ui.px(26), fby = fb.y + ui.px(6);
            ui.icon_button({fb.right() - ui.px(12) - fbs, fby, fbs, fbs}, gfont::ICON_CLOSE, Hit::APP, app_ctrl(WIN_BROWSER, 13));
            ui.icon_button({fb.right() - ui.px(16) - 2 * fbs, fby, fbs, fbs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_BROWSER, 14));
            top_y = fb.bottom();
        }

        // pagina (+ inspetor de codigo-fonte opcional a direita)
        int32_t src_w = show_source_ ? kstd::min_i32(ui.px(380), b.w * 42 / 100) : 0;
        Rect page = {b.x, top_y, b.w - src_w, b.bottom() - top_y};
        g.fill_rect(page, t.dark ? rgba(24, 24, 28) : rgba(255, 255, 255));
        ui.hot(page, Hit::APP, app_ctrl(WIN_BROWSER, 6));
        view_h_ = page.h;
        int32_t pad = kstd::max_i32(ui.px(24), (page.w - ui.px(900)) / 2);
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, content_h_ + ui.px(48) - page.h));
        Rect saved = g.clip();
        g.set_clip(page.intersect(saved));
        int32_t h = layout(ui, {page.x + pad, page.y + ui.px(24) - scroll_, page.w - 2 * pad, 0}, page);
        g.set_clip(saved);
        if (h != content_h_) { content_h_ = h; if (env_.desk) env_.desk->request_redraw(); }
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, h + ui.px(48) - page.h));
        ui.scrollbar({page.right() - ui.px(8), page.y + ui.px(4), ui.px(4), page.h - ui.px(8)}, h + ui.px(48), page.h, scroll_);
        if (show_source_) render_source_inspector(ui, {page.right(), top_y, src_w, b.bottom() - top_y});
    }

private:
    static constexpr int HIST = 16;
    static constexpr int MAX_TOK = 6000;
    static constexpr int MAX_LINKS = 256;
    static constexpr int MAX_IMG = 16;

    enum TokType : uint8_t { T_WORD, T_SPACE, T_BR, T_BLOCK, T_HR, T_IMG, T_LI, T_PRE_LINE };
    enum Style : uint16_t { S_BOLD = 1, S_ITALIC = 2, S_CODE = 4, S_LINK = 8, S_PRE = 16, S_QUOTE = 32, S_TH = 64, S_SMALL = 128 };
    struct Tok { TokType type; uint8_t heading; uint8_t indent; uint16_t style; int16_t link; int16_t img; uint32_t off, len; int32_t number; };

    void go_back() {
        if (!back_n_) return;
        if (fwd_n_ < HIST) kstd::strcpy_safe(fwd_[fwd_n_++], url_, sizeof(fwd_[0]));
        char u[256];
        kstd::strcpy_safe(u, back_[--back_n_], sizeof(u));
        navigate(u, false);
    }
    void go_forward() {
        if (!fwd_n_) return;
        if (back_n_ < HIST) kstd::strcpy_safe(back_[back_n_++], url_, sizeof(back_[0]));
        char u[256];
        kstd::strcpy_safe(u, fwd_[--fwd_n_], sizeof(u));
        navigate(u, false);
    }

    static bool is_web(const char* u) { return net::http::starts_ci(u, "http://") || net::http::starts_ci(u, "https://"); }

    // Endereco digitado: sem esquema e com cara de dominio vira http://.
    void submit_address() {
        char a[256];
        const char* p = addr_;
        while (*p == ' ') ++p;
        kstd::strcpy_safe(a, p, sizeof(a));
        size_t n = kstd::strlen(a);
        while (n && a[n - 1] == ' ') a[--n] = 0;
        bool scheme = false, space = false, dot = false;
        for (size_t i = 0; i < n; ++i) { if (a[i] == ':' && a[i + 1] == '/' && a[i + 2] == '/') scheme = true; if (a[i] == ' ') space = true; if (a[i] == '.') dot = true; }
        if (!scheme && a[0] != '/' && !kstd::starts_with(a, "gira:") && !space && (dot || kstd::starts_with(a, "localhost"))) {
            char w[256] = "http://";
            kstd::strcat_safe(w, a, sizeof(w));
            navigate(w, true);
            return;
        }
        if (!scheme && a[0] && a[0] != '/' && !kstd::starts_with(a, "gira:")) {   // texto livre: busca
            char w[256];
            search_url(a, w, sizeof(w));
            navigate(w, true);
            return;
        }
        navigate(a, true);
    }

    // Resolve um alvo relativo ao documento atual.
    void resolve(const char* target, char* out, size_t n) const {
        if (kstd::starts_with(target, "gira://") || is_web(target)) {
            kstd::strcpy_safe(out, target, n);
            return;
        }
        if (kstd::starts_with(target, "file://")) { kstd::strcpy_safe(out, target + 7, n); return; }
        if (is_web(url_)) {                                          // links de uma pagina da web
            if (!net::http::resolve(url_, target, out, n)) kstd::strcpy_safe(out, target, n);
            return;
        }
        if (target[0] == '/') { kstd::strcpy_safe(out, target, n); return; }
        if (url_[0] == '/') {
            kstd::strcpy_safe(out, url_, n);
            char* slash = nullptr;
            for (char* p = out; *p; ++p) if (*p == '/') slash = p;
            if (slash) slash[1] = 0;
            const char* tp = target;
            while (kstd::starts_with(tp, "../")) {
                tp += 3;
                size_t L = kstd::strlen(out);
                if (L > 1) { out[L - 1] = 0; char* s2 = nullptr; for (char* p = out; *p; ++p) if (*p == '/') s2 = p; if (s2) s2[1] = 0; }
            }
            if (kstd::starts_with(tp, "./")) tp += 2;
            kstd::strcat_safe(out, tp, n);
            return;
        }
        kstd::strcpy_safe(out, target, n);
    }

    void clear_page() {
        nlinks_ = 0; ntok_ = 0; pool_.clear(); title_[0] = 0; content_h_ = 1 << 28;
        for (auto& im : imgs_) im.release();
        nimg_ = 0;
    }

    void load() {
        if (T().fetching) { F().cancel(net::stack()); T().fetching = false; }
        last_status_ = 0;
        clear_page();
        secure_ = false;
        if (kstd::starts_with(url_, "gira://inicio") || kstd::streq(url_, "gira://")) { start_page(); return; }
        if (kstd::starts_with(url_, "gira://favoritos")) { favorites_page(); return; }
        if (kstd::starts_with(url_, "gira://historico")) { history_page(); return; }
        if (kstd::starts_with(url_, "gira://buscador/")) {                // escolha do mecanismo de busca
            const char* n = url_ + 16;
            int e = kstd::streq(n, "duckduckgo") ? 1 : kstd::streq(n, "bing") ? 2 : 0;
            if (env_.settings) env_.settings->search_engine = static_cast<uint8_t>(e);
            kstd::strcpy_safe(url_, "gira://inicio", sizeof(url_));
            kstd::strcpy_safe(addr_, url_, sizeof(addr_));
            start_page();
            return;
        }
        if (is_web(url_)) {
            T().shown_rx = 0;
            F().start(net::stack(), url_);
            if (!F().busy()) { finish_fetch(); return; }          // falhou na hora (https, sem rede...)
            T().fetching = true;
            loading_page();
            return;
        }
        if (kstd::starts_with(url_, "gira://")) { error_page("Página interna desconhecida", "<p>Tente <a href=\"gira://inicio\">gira://inicio</a>.</p>"); return; }
        OmniFS& fs = *env_.fs;
        int n = fs.resolve(url_, OmniFS::ROOT);
        if (n < 0 || fs.node(n).is_dir) { error_page("Arquivo não encontrado", "<p>Verifique o caminho digitado na barra de endereços.</p>"); return; }
        const OmniNode& nd = fs.node(n);
        if (!is_html(nd.name)) {
            // texto puro: mostra em <pre>
            kbuf h;
            h.append("<title>"); h.append(nd.name); h.append("</title><pre>");
            for (uint64_t i = 0; i < nd.size_bytes && i < 200000; ++i) { char c = nd.content[i]; if (c == '<') h.append("&lt;"); else if (c == '&') h.append("&amp;"); else h.push(c); }
            h.append("</pre>");
            parse(h.data, h.size);
            h.release();
            add_history();
            return;
        }
        parse(nd.content, static_cast<size_t>(nd.size_bytes));
        add_history();
    }

    static void esc(kbuf& h, const char* s) {
        for (; *s; ++s) { if (*s == '<') h.append("&lt;"); else if (*s == '&') h.append("&amp;"); else if (*s == '"') h.append("&quot;"); else h.push(*s); }
    }

    void loading_page() {
        clear_page();
        kbuf h;
        h.append("<title>Carregando…</title><h1>Carregando…</h1><p><code>"); esc(h, url_); h.append("</code></p><p>");
        if (F().received()) { h.append_u64(F().received() >> 10); h.append(" KiB recebidos</p>"); }
        else h.append("Conectando ao servidor…</p>");
        parse(h.data, h.size);
        h.release();
    }

    void show_text(const char* name, const char* data, size_t n) {
        kbuf h;
        h.append("<title>"); esc(h, name); h.append("</title><pre>");
        for (size_t i = 0; i < n && i < 2000000; ++i) { char c = data[i]; if (c == '<') h.append("&lt;"); else if (c == '&') h.append("&amp;"); else h.push(c); }
        h.append("</pre>");
        parse(h.data, h.size);
        h.release();
    }

    void finish_fetch() {
        clear_page();
        if (F().state() != net::http::Client::State::DONE) {
            const char* e = F().error();
            kbuf b;
            const char* title = "Não foi possível abrir a página";
            if (has_sub(e, "conexao segura")) {
                title = "Conexão segura falhou";
                b.append("<p><b>"); esc(b, e); b.append(".</b></p><p>O GiraOS não abriu a página porque não conseguiu confirmar que o servidor é quem diz ser, "
                         "ou porque a conexão foi adulterada. Nenhum dado foi enviado ao site.</p><p><code>"); esc(b, url_); b.append("</code></p>");
            } else if (has_sub(e, "sem conexao") || has_sub(e, "placa")) {
                title = "Sem conexão com a internet";
                b.append("<p>"); esc(b, e); b.append(".</p><p>Veja o estado em <b>Ajustes → Rede</b> ou com o comando <code>rede</code> no terminal.</p>");
            } else {
                if (has_sub(e, "encontrar o servidor")) title = "Servidor não encontrado";
                b.append("<p>"); esc(b, e); b.append(".</p><p><code>"); esc(b, url_); b.append("</code></p>");
            }
            error_page(title, b.data ? b.data : "");
            b.release();
            F().release();
            return;
        }
        last_status_ = F().status();
        secure_ = F().secure();
        kstd::strcpy_safe(url_, F().url(), sizeof(url_));        // URL final, depois de redirecionamentos
        if (!addr_focus_) kstd::strcpy_safe(addr_, url_, sizeof(addr_));
        const char* ct = F().content_type();
        const kbuf& body = F().body();
        bool html = ct[0] ? (net::http::starts_ci(ct, "text/html") || net::http::starts_ci(ct, "application/xhtml")) : true;
        if (last_status_ >= 400 && body.size == 0) {
            char t[48] = "Erro HTTP ";
            kstd::cat_u64(t, static_cast<uint64_t>(last_status_), sizeof(t));
            error_page(t, "<p>O servidor respondeu com erro e sem conteúdo.</p>");
        } else if (html) parse(body.data ? body.data : "", body.size);
        else if (net::http::starts_ci(ct, "text/")) show_text(url_, body.data ? body.data : "", body.size);
        else {
            kbuf b;
            b.append("<p>O servidor enviou <code>"); esc(b, ct); b.append("</code>, que o navegador ainda não exibe.</p>");
            error_page("Tipo de conteúdo não suportado", b.data);
            b.release();
        }
        if (!title_[0]) { net::http::Url u; if (net::http::parse_url(url_, u)) kstd::strcpy_safe(title_, u.host, sizeof(title_)); }
        add_history();
        F().release();
    }

    static bool has_sub(const char* h, const char* n) {
        if (!h) return false;
        for (; *h; ++h) {
            size_t i = 0;
            while (n[i] && h[i] == n[i]) ++i;                    // para no NUL de qualquer um dos dois
            if (!n[i]) return true;
        }
        return false;
    }

    void error_page(const char* title, const char* body) {
        kbuf h;
        h.append("<title>"); h.append(title); h.append("</title><h1>"); h.append(title); h.append("</h1>"); h.append(body);
        h.append("<p><a href=\"gira://inicio\">Voltar à página inicial</a></p>");
        parse(h.data, h.size);
        h.release();
    }

    void start_page() {
        kbuf h;
        h.append("<title>Início</title><h1>Navegador Gira</h1>"
                 "<p>Renderizador HTML próprio do <b>" GIRAOS_NOME "</b>, escrito do zero: títulos, parágrafos, listas, tabelas, "
                 "<code>código</code>, citações, imagens PNG/BMP/PPM/QOI e links.</p>"
                 "<h2>Páginas neste computador</h2><ul>");
        OmniFS& fs = *env_.fs;
        size_t cap = fs.node_capacity();
        int found = 0;
        for (size_t i = 0; i < cap && found < 20; ++i) {
            int idx = static_cast<int>(i);
            if (!fs.is_valid(idx) || fs.node(idx).is_dir || !is_html(fs.node(idx).name)) continue;
            char p[256];
            fs.build_path(idx, p, sizeof(p));
            h.append("<li><a href=\""); h.append(p); h.append("\">"); h.append(p); h.append("</a></li>");
            ++found;
        }
        if (!found) h.append("<li>Nenhum arquivo .html encontrado. Coloque páginas em <code>giraos_disk/</code> no volume de boot.</li>");
        h.append("</ul><h2>Atalhos</h2><table><tr><th>Tecla</th><th>Ação</th></tr>"
                 "<tr><td>Ctrl+L</td><td>barra de endereços</td></tr><tr><td>Backspace</td><td>voltar</td></tr>"
                 "<tr><td>F5</td><td>recarregar</td></tr><tr><td>Espaço / PgDn</td><td>rolar a página</td></tr></table>"
                 "<blockquote>Sites <code>http://</code> e <code>https://</code> (TLS 1.3, certificado verificado) abrem pela rede: "
                 "Ctrl+L e digite o endereço. Texto com espaços vira busca.</blockquote>");
        h.append("<h2>Mecanismo de busca</h2><ul>");
        for (int i = 0; i < 3; ++i) {
            static constexpr const char* KEYS[3] = {"google", "duckduckgo", "bing"};
            h.append("<li>");
            if (i == search_engine()) { h.append("<b>"); h.append(ENGINE_NAMES[i]); h.append("</b> (atual)"); }
            else { h.append("<a href=\"gira://buscador/"); h.append(KEYS[i]); h.append("\">"); h.append(ENGINE_NAMES[i]); h.append("</a>"); }
            h.append("</li>");
        }
        h.append("</ul>"
                 "<hr><p><small>" GIRAOS_NOME " · Navegador Gira</small></p>");
        parse(h.data, h.size);
        h.release();
    }

    // ---------------------------------------------------------------- parser
    static bool tag_is(const char* t, size_t n, const char* name) {
        size_t k = kstd::strlen(name);
        if (n != k) return false;
        for (size_t i = 0; i < n; ++i) if (kstd::to_lower(t[i]) != name[i]) return false;
        return true;
    }
    static uint32_t entity(const char* s, size_t n) {
        struct E { const char* name; uint32_t cp; };
        static constexpr E T[] = {
            {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '}, {"copy", 0xA9}, {"reg", 0xAE},
            {"aacute", 0xE1}, {"eacute", 0xE9}, {"iacute", 0xED}, {"oacute", 0xF3}, {"uacute", 0xFA}, {"atilde", 0xE3}, {"otilde", 0xF5},
            {"ccedil", 0xE7}, {"agrave", 0xE0}, {"acirc", 0xE2}, {"ecirc", 0xEA}, {"ocirc", 0xF4}, {"Aacute", 0xC1}, {"Eacute", 0xC9},
            {"Ccedil", 0xC7}, {"Atilde", 0xC3}, {"middot", 0xB7}, {"bull", 0x2022}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013},
            {"rarr", 0x2192}, {"larr", 0x2190}, {"deg", 0xB0}, {"times", 0xD7}, {"euro", 0x20AC}, {"laquo", 0xAB}, {"raquo", 0xBB}, {"trade", 0x2122},
        };
        if (n >= 2 && s[0] == '#') {
            uint32_t v = 0;
            if (s[1] == 'x' || s[1] == 'X') { for (size_t i = 2; i < n; ++i) { char c = s[i]; v = v * 16 + static_cast<uint32_t>(c >= 'a' ? c - 'a' + 10 : (c >= 'A' ? c - 'A' + 10 : c - '0')); } }
            else for (size_t i = 1; i < n; ++i) v = v * 10 + static_cast<uint32_t>(s[i] - '0');
            return v && v < 0x110000 ? v : 0xFFFD;
        }
        for (const E& e : T) if (kstd::strlen(e.name) == n && memcmp(e.name, s, n) == 0) return e.cp;
        return 0;
    }

    Tok& add(TokType ty) {
        static Tok dummy;
        if (ntok_ >= MAX_TOK) return dummy;
        Tok& t = toks_[ntok_++];
        t = Tok{ty, heading_, static_cast<uint8_t>(indent_), style_, cur_link_, -1, static_cast<uint32_t>(pool_.size), 0, 0};
        return t;
    }
    void block() { if (ntok_ && toks_[ntok_ - 1].type != T_BLOCK) add(T_BLOCK); }
    void flush_word(kbuf& w) {
        if (!w.size) return;
        Tok& t = add(T_WORD);
        t.off = static_cast<uint32_t>(pool_.size);
        pool_.append(w.data, w.size);
        t.len = static_cast<uint32_t>(w.size);
        w.clear();
    }
    // Le um atributo da tag: o nome precisa comecar uma palavra (data-href nao vale por href),
    // aceita espacos em volta do '=', valor entre aspas simples/duplas ou sem aspas.
    static bool attr_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
    bool attr(const char* tag, size_t n, const char* name, char* out, size_t cap) {
        if (!cap) return false;
        out[0] = 0;
        size_t k = kstd::strlen(name);
        for (size_t i = 0; i + k < n; ++i) {
            if (i > 0 && !attr_space(tag[i - 1]) && tag[i - 1] != '/' && tag[i - 1] != '"' && tag[i - 1] != '\'') continue;
            bool m = true;
            for (size_t j = 0; j < k; ++j) if (kstd::to_lower(tag[i + j]) != name[j]) { m = false; break; }
            if (!m) continue;
            size_t p = i + k;
            while (p < n && attr_space(tag[p])) ++p;
            if (p >= n || tag[p] != '=') continue;
            ++p;
            while (p < n && attr_space(tag[p])) ++p;
            char q = 0;
            if (p < n && (tag[p] == '"' || tag[p] == '\'')) q = tag[p++];
            size_t o = 0;
            while (p < n && o + 1 < cap) {
                char c = tag[p];
                if (q ? c == q : (c == '>' || attr_space(c))) break;
                out[o++] = c;
                ++p;
            }
            out[o] = 0;
            return true;
        }
        return false;
    }

    // Todo documento exibido passa por aqui: guarda a fonte na aba (para trocar
    // de aba sem baixar de novo) e monta os tokens.
    void parse(const char* s, size_t n) {
        Tab& tb = T();
        if (s != tb.src.data) { tb.src.clear(); tb.src.append(s, n); }
        parse_doc(tb.src.data ? tb.src.data : "", tb.src.size);
    }
    void parse_doc(const char* s, size_t n) {
        style_ = 0; heading_ = 0; indent_ = 0; cur_link_ = -1; list_depth_ = 0;
        kbuf word;
        bool pre = false, skip = false, in_title = false;
        int ol_count[8]{};
        bool ol[8]{};
        size_t i = 0;
        while (i < n) {
            char c = s[i];
            if (c == '<') {
                if (n - i >= 4 && memcmp(s + i, "<!--", 4) == 0) {
                    size_t e = i + 4;
                    while (e + 2 < n && !(s[e] == '-' && s[e + 1] == '-' && s[e + 2] == '>')) ++e;
                    i = e + 3;
                    continue;
                }
                size_t e = i + 1;
                while (e < n && s[e] != '>') ++e;
                const char* tag = s + i + 1;
                size_t tl = e - i - 1;
                bool close = tl && tag[0] == '/';
                const char* nm = tag + (close ? 1 : 0);
                size_t nl = 0;
                while (nl < tl - (close ? 1 : 0) && nm[nl] != ' ' && nm[nl] != '/' && nm[nl] != '\n' && nm[nl] != '\t') ++nl;
                i = e + 1;
                if (tag_is(nm, nl, "script") || tag_is(nm, nl, "style") || tag_is(nm, nl, "head")) { if (!tag_is(nm, nl, "head")) skip = !close; continue; }
                if (tag_is(nm, nl, "title")) { in_title = !close; if (close) word.clear(); continue; }
                if (skip) continue;
                flush_word(word);
                if (tag_is(nm, nl, "br")) { add(T_BR); continue; }
                if (tag_is(nm, nl, "hr")) { block(); add(T_HR); continue; }
                if (tag_is(nm, nl, "p") || tag_is(nm, nl, "div") || tag_is(nm, nl, "section") || tag_is(nm, nl, "article") || tag_is(nm, nl, "header") || tag_is(nm, nl, "footer") || tag_is(nm, nl, "nav") || tag_is(nm, nl, "main")) { block(); continue; }
                if (nl == 2 && kstd::to_lower(nm[0]) == 'h' && nm[1] >= '1' && nm[1] <= '6') { block(); heading_ = close ? 0 : static_cast<uint8_t>(nm[1] - '0'); continue; }
                if (tag_is(nm, nl, "b") || tag_is(nm, nl, "strong")) { style_ = close ? (style_ & ~S_BOLD) : (style_ | S_BOLD); continue; }
                if (tag_is(nm, nl, "i") || tag_is(nm, nl, "em")) { style_ = close ? (style_ & ~S_ITALIC) : (style_ | S_ITALIC); continue; }
                if (tag_is(nm, nl, "small")) { style_ = close ? (style_ & ~S_SMALL) : (style_ | S_SMALL); continue; }
                if (tag_is(nm, nl, "code") || tag_is(nm, nl, "kbd") || tag_is(nm, nl, "tt")) { style_ = close ? (style_ & ~S_CODE) : (style_ | S_CODE); continue; }
                if (tag_is(nm, nl, "pre")) { block(); pre = !close; style_ = close ? (style_ & ~S_PRE) : (style_ | S_PRE); if (!close) add(T_PRE_LINE); continue; }
                if (tag_is(nm, nl, "blockquote")) { block(); style_ = close ? (style_ & ~S_QUOTE) : (style_ | S_QUOTE); indent_ += close ? -1 : 1; if (indent_ < 0) indent_ = 0; continue; }
                if (tag_is(nm, nl, "ul") || tag_is(nm, nl, "ol")) {
                    block();
                    if (!close && list_depth_ < 7) { ++list_depth_; ol[list_depth_] = tag_is(nm, nl, "ol"); ol_count[list_depth_] = 0; ++indent_; }
                    else if (close && list_depth_ > 0) { --list_depth_; if (indent_ > 0) --indent_; }
                    continue;
                }
                if (tag_is(nm, nl, "li")) { if (!close) { block(); Tok& t = add(T_LI); t.number = ol[list_depth_] ? ++ol_count[list_depth_] : 0; } continue; }
                if (tag_is(nm, nl, "tr")) { block(); continue; }
                if (tag_is(nm, nl, "td") || tag_is(nm, nl, "th")) {
                    if (!close) { if (ntok_ && toks_[ntok_ - 1].type != T_BLOCK) { kbuf sep; sep.append("│"); flush_word(sep); sep.release(); } if (tag_is(nm, nl, "th")) style_ |= S_TH; }
                    else style_ &= ~S_TH;
                    add(T_SPACE);
                    continue;
                }
                if (tag_is(nm, nl, "a")) {
                    if (!close) {
                        char href[256];
                        if (attr(tag, tl, "href", href, sizeof(href)) && nlinks_ < MAX_LINKS) { kstd::strcpy_safe(links_[nlinks_], href, sizeof(links_[0])); cur_link_ = static_cast<int16_t>(nlinks_++); style_ |= S_LINK; }
                    } else { cur_link_ = -1; style_ &= ~S_LINK; }
                    continue;
                }
                if (tag_is(nm, nl, "img") && !close) {
                    char src[256], alt[128];
                    alt[0] = 0;
                    attr(tag, tl, "alt", alt, sizeof(alt));
                    if (attr(tag, tl, "src", src, sizeof(src))) {
                        int16_t id = load_image(src);
                        if (id >= 0) { Tok& t = add(T_IMG); t.img = id; continue; }
                    }
                    if (alt[0]) { kbuf a; a.append("["); a.append(alt); a.append("]"); flush_word(a); a.release(); }
                    continue;
                }
                continue;
            }
            if (skip) { ++i; continue; }
            if (c == '&') {
                size_t e = i + 1;
                while (e < n && e - i < 10 && s[e] != ';' && s[e] != ' ' && s[e] != '<') ++e;
                if (e < n && s[e] == ';') {
                    uint32_t cp = entity(s + i + 1, e - i - 1);
                    if (cp) {
                        char enc[5]; int k = kstd::utf8_encode(cp, enc); enc[k] = 0;
                        if (in_title) {
                            kstd::strcat_safe(title_, enc, sizeof(title_));
                        } else if (cp == ' ' && !pre) { flush_word(word); add(T_SPACE); }
                        else { word.append(enc, static_cast<size_t>(k)); }
                        i = e + 1;
                        continue;
                    }
                }
            }
            if (in_title) { if (kstd::strlen(title_) + 1 < sizeof(title_) && c != '\n') { size_t L = kstd::strlen(title_); title_[L] = c; title_[L + 1] = 0; } ++i; continue; }
            if (pre) {
                if (c == '\n') { flush_word(word); add(T_PRE_LINE); }
                else if (c == ' ' || c == '\t') { flush_word(word); Tok& t = add(T_SPACE); t.len = c == '\t' ? 4 : 1; }
                else word.push(c);
                ++i;
                continue;
            }
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
                flush_word(word);
                if (ntok_ && toks_[ntok_ - 1].type != T_SPACE && toks_[ntok_ - 1].type != T_BLOCK && toks_[ntok_ - 1].type != T_BR && toks_[ntok_ - 1].type != T_LI) add(T_SPACE);
                ++i;
                continue;
            }
            word.push(c);
            ++i;
        }
        flush_word(word);
        word.release();
        if (find_open_) update_find_hits();
    }

    int16_t load_image(const char* src) {
        if (nimg_ >= MAX_IMG) return -1;
        char path[256];
        resolve(src, path, sizeof(path));
        OmniFS& fs = *env_.fs;
        int n = fs.resolve(path, OmniFS::ROOT);
        if (n < 0 || fs.node(n).is_dir) return -1;
        const char* err = nullptr;
        if (!img::decode(reinterpret_cast<const uint8_t*>(fs.node(n).content), static_cast<size_t>(fs.node(n).size_bytes), imgs_[nimg_], &err)) return -1;
        return static_cast<int16_t>(nimg_++);
    }

    // ---------------------------------------------------------------- layout + desenho
    static bool ci_contains(const char* hay, const char* needle) {
        if (!needle || !*needle) return false;
        size_t nl = kstd::strlen(needle);
        for (const char* p = hay; *p; ++p) {
            size_t i = 0;
            while (i < nl && p[i] && kstd::to_lower(p[i]) == kstd::to_lower(needle[i])) ++i;
            if (i == nl) return true;
        }
        return false;
    }
    void update_find_hits() {
        find_hits_ = 0;
        if (!find_q_[0]) return;
        for (int i = 0; i < ntok_; ++i) {
            if (toks_[i].type != T_WORD) continue;
            char wbuf[256];
            uint32_t len = toks_[i].len < sizeof(wbuf) - 1 ? toks_[i].len : static_cast<uint32_t>(sizeof(wbuf) - 1);
            memcpy(wbuf, pool_.data + toks_[i].off, len);
            wbuf[len] = 0;
            if (ci_contains(wbuf, find_q_)) ++find_hits_;
        }
    }
    void scroll_to_next_match() {
        if (!find_q_[0] || !find_hits_) return;
        find_idx_ = (find_idx_ + 1) % find_hits_;
        int target_scroll = (content_h_ > view_h_ ? (content_h_ - view_h_) : 0) * find_idx_ / kstd::max_i32(1, find_hits_);
        scroll_ = kstd::max_i32(0, target_scroll);
    }
    void render_source_inspector(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(r, t.window_alt);
        g.vline(r.x, r.y, r.bottom(), t.divider);
        Rect hdr = {r.x, r.y, r.w, ui.px(32)};
        g.fill_rect(hdr, t.card);
        g.hline(hdr.x, hdr.right(), hdr.bottom() - 1, t.divider);
        char htxt[96] = "Código-fonte HTML · ";
        kstd::cat_u64(htxt, T().src.size, sizeof(htxt));
        kstd::strcat_safe(htxt, " B", sizeof(htxt));
        g.text(hdr.x + ui.px(10), g.vcenter(hdr, ui.font(Type::caption)), htxt, t.text2, ui.font(Type::caption));
        Rect body = {r.x + ui.px(6), hdr.bottom() + ui.px(4), r.w - ui.px(12), r.bottom() - hdr.bottom() - ui.px(8)};
        Rect saved = g.clip();
        g.set_clip(body.intersect(saved));
        Font mf = ui.font(Font{12, Weight::REGULAR, true});
        int32_t lh = g.line_height(mf) + ui.px(2);
        const char* p = T().src.data ? T().src.data : "";
        const char* end = p + T().src.size;
        int32_t lno = 0;
        int32_t y = body.y;
        while (p < end && y < body.bottom()) {
            const char* nl = p;
            while (nl < end && *nl != '\n') ++nl;
            if (lno >= src_scroll_) {
                char num[12]; kstd::u64_to_str(static_cast<uint64_t>(lno + 1), num);
                g.text_right(body.x + ui.px(28), y, num, t.text3, mf);
                char ln[192];
                size_t cp = static_cast<size_t>(nl - p);
                if (cp >= sizeof(ln)) cp = sizeof(ln) - 1;
                memcpy(ln, p, cp); ln[cp] = 0;
                g.text(body.x + ui.px(34), y, ln, t.text, mf, body.w - ui.px(38));
                y += lh;
            }
            p = (nl < end) ? nl + 1 : end;
            ++lno;
        }
        g.set_clip(saved);
    }

    Font font_for(Ui& ui, const Tok& t) const {
        static constexpr uint16_t HS[7] = {15, 30, 24, 20, 17, 15, 14};
        uint16_t size = HS[t.heading <= 6 ? t.heading : 0];
        if (t.style & S_SMALL) size = 12;
        bool mono = (t.style & (S_CODE | S_PRE)) != 0;
        if (mono) size = 14;
        Weight w = (t.heading || (t.style & (S_BOLD | S_TH))) ? Weight::SEMIBOLD : Weight::REGULAR;
        bool serif = !mono && !t.heading && !(t.style & (S_TH | S_SMALL));
        if (serif) size = static_cast<uint16_t>(size + 2);
        size = static_cast<uint16_t>(kstd::clamp_i32(static_cast<int32_t>(size) * zoom_ / 100, 10, 44));
        return ui.font(Font{size, w, mono, serif ? gfont::Family::SERIF : gfont::Family::UI});
    }

    int32_t layout(Ui& ui, Rect area, Rect visible) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        Color txt = t.dark ? rgba(230, 230, 236) : rgba(28, 28, 34);
        Color link = t.dark ? rgba(110, 170, 255) : rgba(10, 100, 220);
        int32_t x0 = area.x, x = x0, y = area.y, line_h = ui.px(22), maxw = area.w;
        int32_t cur_indent = 0;
        bool line_start = true;
        nboxes_ = 0;
        auto newline = [&](int32_t extra) { y += line_h + extra; x = x0 + cur_indent; line_h = ui.px(22); line_start = true; };
        for (int i = 0; i < ntok_; ++i) {
            const Tok& tk = toks_[i];
            cur_indent = tk.indent * ui.px(26);
            if (x < x0 + cur_indent || (line_start && (tk.type == T_WORD || tk.type == T_LI))) x = x0 + cur_indent;
            if (tk.type == T_WORD || tk.type == T_IMG || tk.type == T_LI) line_start = false;
            Font f = font_for(ui, tk);
            int32_t lh = g.line_height(f) + ui.px(tk.heading ? 8 : 5);
            switch (tk.type) {
                case T_BLOCK: if (x > x0 + cur_indent) newline(ui.px(8)); else y += ui.px(6); break;
                case T_BR: newline(0); break;
                case T_PRE_LINE: newline(0); break;
                case T_HR:
                    if (x > x0 + cur_indent) newline(0);
                    y += ui.px(10);
                    g.hline(x0, x0 + maxw, y, t.divider);
                    y += ui.px(10);
                    break;
                case T_LI: {
                    if (x > x0 + cur_indent) newline(ui.px(2));
                    int32_t by = y + g.line_height(f) / 2;
                    if (tk.number) { char num[12] = ""; kstd::cat_u64(num, static_cast<uint64_t>(tk.number), sizeof(num)); kstd::strcat_safe(num, ".", sizeof(num)); g.text_right(x - ui.px(6), y, num, txt, f); }
                    else g.fill_circle(static_cast<float>(x - ui.px(12)), static_cast<float>(by), ui.px(3) * 1.0f, txt);
                    break;
                }
                case T_SPACE:                                         // espaco no inicio de linha quebrada nao conta (exceto em <pre>)
                    if (line_start && !(tk.style & S_PRE)) break;
                    x += g.text_width(" ", f) * static_cast<int32_t>(tk.len ? tk.len : 1);
                    break;
                case T_IMG: {
                    const img::Image& im = imgs_[tk.img];
                    if (!im.px) break;
                    int32_t w = kstd::min_i32(im.w * ui.pct / 100, maxw - cur_indent), h = static_cast<int32_t>(static_cast<int64_t>(im.h) * w / kstd::max_i32(1, im.w));
                    if (x > x0 + cur_indent) newline(ui.px(4));
                    Rect d = {x, y, w, h};
                    if (d.bottom() > visible.y && d.y < visible.bottom()) g.blit_scaled(d, im.px, im.w, im.h, im.w, im.has_alpha);
                    y += h + ui.px(8);
                    x = x0 + cur_indent;
                    break;
                }
                case T_WORD: {
                    char wbuf[512];
                    uint32_t len = tk.len < sizeof(wbuf) - 1 ? tk.len : static_cast<uint32_t>(sizeof(wbuf) - 1);
                    memcpy(wbuf, pool_.data + tk.off, len);
                    wbuf[len] = 0;
                    int32_t w = g.text_width(wbuf, f);
                    if (x + w > x0 + maxw && x > x0 + cur_indent && !(tk.style & S_PRE)) newline(0);
                    if (lh > line_h) line_h = lh;
                    bool vis = y + lh > visible.y && y < visible.bottom();
                    if (vis) {
                        if (tk.style & S_QUOTE) g.fill_rect(x0 + cur_indent - ui.px(14), y, ui.px(3), lh, t.accent);
                        if ((tk.style & S_CODE) && !(tk.style & S_PRE)) g.fill_round({x - ui.px(2), y + ui.px(1), w + ui.px(4), lh - ui.px(2)}, ui.px(4), t.dark ? rgba(255, 255, 255, 18) : rgba(0, 0, 0, 10));
                        if (find_open_ && find_q_[0] && ci_contains(wbuf, find_q_))
                            g.fill_round({x - ui.px(2), y + ui.px(1), w + ui.px(4), lh - ui.px(2)}, ui.px(3), with_alpha(t.yellow, 110));
                        Color c = tk.link >= 0 ? link : ((tk.style & S_ITALIC) ? t.text2 : (tk.heading ? (t.dark ? rgba(250, 250, 255) : rgba(10, 10, 16)) : txt));
                        g.text(x, y, wbuf, c, f);
                        if (tk.link >= 0) {
                            g.hline(x, x + w, y + g.metrics(f).ascent + ui.px(2), with_alpha(link, 160));
                            ui.hot({x, y, w + g.text_width(" ", f), lh}, Hit::APP, app_ctrl(WIN_BROWSER, 1000 + tk.link));
                        }
                    }
                    if (nboxes_ < MAX_BOXES) boxes_[nboxes_++] = {x, y, w};
                    x += w;
                    line_start = false;
                    break;
                }
            }
        }
        return y + line_h - area.y;
    }

public:
    // Caixas das palavras desenhadas no ultimo quadro (testes de layout).
    struct WordBox { int32_t x, y, w; };
    static constexpr int MAX_BOXES = 1024;
    int word_boxes(const WordBox*& out) const { out = boxes_; return nboxes_; }
private:
    WordBox boxes_[MAX_BOXES]{};
    int     nboxes_ = 0;

    char    url_[256]{};
    char    addr_[256]{};
    char    title_[96]{};
    bool    addr_focus_ = false;
    bool    find_open_ = false;
    char    find_q_[64]{};
    int     find_hits_ = 0;
    int     find_idx_ = 0;
    bool    show_source_ = false;
    int32_t src_scroll_ = 0;
    int     zoom_ = 100;
    char    back_[HIST][256]{};
    char    fwd_[HIST][256]{};
    int     back_n_ = 0, fwd_n_ = 0;
    int32_t scroll_ = 0, view_h_ = 400, content_h_ = 1 << 28;
    Tok     toks_[MAX_TOK]{};
    int     ntok_ = 0;
    kbuf    pool_{};
    char    links_[MAX_LINKS][256]{};
    int     nlinks_ = 0;
    img::Image imgs_[MAX_IMG]{};
    int     nimg_ = 0;
    uint16_t style_ = 0;
    uint8_t heading_ = 0;
    int     indent_ = 0, list_depth_ = 0;
    int16_t cur_link_ = -1;
    int      last_status_ = 0;
    bool     secure_ = false;

    // ---------------------------------------------------------------- estado por aba
    struct Tab {
        bool     used = false;
        char     url[256] = "", addr[256] = "", title[96] = "";
        char     back[HIST][256] = {}, fwd[HIST][256] = {};
        int      back_n = 0, fwd_n = 0;
        int32_t  scroll = 0;
        int      status = 0;
        bool     secure = false, fetching = false;
        uint64_t shown_rx = 0;
        kbuf     src{};                              // documento exibido (HTML)
        net::http::Client fetch{};
        void reset() { url[0] = addr[0] = title[0] = 0; back_n = fwd_n = 0; scroll = 0; status = 0; secure = fetching = false; shown_rx = 0; src.clear(); }
    };
    Tab  tabs_[MAX_TABS]{};
    int  active_ = 0;
    Tab& T() { if (!tabs_[active_].used) tabs_[active_].used = true; return tabs_[active_]; }
    const Tab& T() const { return tabs_[active_]; }
    net::http::Client& F() { return T().fetch; }

    void save_view() {
        Tab& t = T();
        kstd::strcpy_safe(t.url, url_, sizeof(t.url)); kstd::strcpy_safe(t.addr, addr_, sizeof(t.addr)); kstd::strcpy_safe(t.title, title_, sizeof(t.title));
        memcpy(t.back, back_, sizeof(back_)); memcpy(t.fwd, fwd_, sizeof(fwd_));
        t.back_n = back_n_; t.fwd_n = fwd_n_; t.scroll = scroll_; t.status = last_status_; t.secure = secure_;
    }
    void load_view() {
        Tab& t = T();
        kstd::strcpy_safe(url_, t.url, sizeof(url_)); kstd::strcpy_safe(addr_, t.addr, sizeof(addr_));
        memcpy(back_, t.back, sizeof(back_)); memcpy(fwd_, t.fwd, sizeof(fwd_));
        back_n_ = t.back_n; fwd_n_ = t.fwd_n; last_status_ = t.status; secure_ = t.secure;
        addr_focus_ = false;
        clear_page();
        parse_doc(t.src.data ? t.src.data : "", t.src.size);
        if (!title_[0]) kstd::strcpy_safe(title_, t.title, sizeof(title_));
        scroll_ = t.scroll;
    }

    // ---------------------------------------------------------------- favoritos e historico (arquivos)
    struct Fav { char url[256] = ""; char title[96] = ""; uint8_t folder = 0; };
    struct HistItem { char url[256] = ""; char title[96] = ""; int64_t when = 0; };
    Fav      favs_[MAX_FAV]{};
    int      nfav_ = 0;
    HistItem hist_[MAX_HIST]{};
    int      nhist_ = 0;
    bool     loaded_files_ = false;

    static void clean_field(char* s) { for (; *s; ++s) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' '; }
    int data_file(const char* name, bool create) {
        if (!env_.fs) return -1;
        OmniFS& fs = *env_.fs;
        int dir = create ? fs.mkdirs(OmniFS::ROOT, "/disco/navegador") : fs.resolve("/disco/navegador", OmniFS::ROOT);
        if (dir < 0) return -1;
        int n = fs.find_child(dir, name);
        if (n < 0 && create) n = fs.create(dir, name, false, "");
        return n;
    }
    void store(const char* name, const kbuf& b) {
        int n = data_file(name, true);
        if (n < 0) return;
        env_.fs->write_bin(n, b.data ? b.data : "", b.size, false);
        persist_to_boot_volume(*env_.fs, env_.info, n);
    }
    // Le linhas "campo1<TAB>campo2<TAB>campo3" de um arquivo de dados.
    template <typename F>
    void read_lines(const char* name, F&& fn) {
        int n = data_file(name, false);
        if (n < 0) return;
        const OmniNode& nd = env_.fs->node(n);
        const char* p = nd.content;
        const char* end = p + nd.size_bytes;
        while (p < end) {
            const char* e = p;
            while (e < end && *e != '\n') ++e;
            char line[400];
            size_t l = static_cast<size_t>(e - p) < sizeof(line) - 1 ? static_cast<size_t>(e - p) : sizeof(line) - 1;
            memcpy(line, p, l); line[l] = 0;
            char* f[3] = {line, nullptr, nullptr};
            int k = 1;
            for (char* q = line; *q && k < 3; ++q) if (*q == '\t') { *q = 0; f[k++] = q + 1; }
            if (k == 3) fn(f[0], f[1], f[2]);
            p = e + 1;
        }
    }
    void save_favorites() {
        kbuf b;
        for (int i = 0; i < nfav_; ++i) {
            char u[256], t[96];
            kstd::strcpy_safe(u, favs_[i].url, sizeof(u)); kstd::strcpy_safe(t, favs_[i].title, sizeof(t));
            clean_field(u); clean_field(t);
            b.append(FOLDERS[favs_[i].folder % 4]); b.push('\t'); b.append(t); b.push('\t'); b.append(u); b.push('\n');
        }
        store("favoritos.txt", b);
        b.release();
    }
    void load_favorites() {
        nfav_ = 0;
        read_lines("favoritos.txt", [&](const char* folder, const char* title, const char* u) {
            if (nfav_ >= MAX_FAV || !u[0]) return;
            Fav& f = favs_[nfav_++];
            f.folder = 0;
            for (uint8_t k = 0; k < 4; ++k) if (kstd::streq(folder, FOLDERS[k])) f.folder = k;
            kstd::strcpy_safe(f.title, title, sizeof(f.title));
            kstd::strcpy_safe(f.url, u, sizeof(f.url));
        });
    }
    void save_history() {
        kbuf b;
        for (int i = 0; i < nhist_; ++i) {
            char u[256], t[96];
            kstd::strcpy_safe(u, hist_[i].url, sizeof(u)); kstd::strcpy_safe(t, hist_[i].title, sizeof(t));
            clean_field(u); clean_field(t);
            b.append_u64(static_cast<uint64_t>(hist_[i].when)); b.push('\t'); b.append(t); b.push('\t'); b.append(u); b.push('\n');
        }
        store("historico.txt", b);
        b.release();
    }
    void load_history() {
        nhist_ = 0;
        read_lines("historico.txt", [&](const char* when, const char* title, const char* u) {
            if (!u[0]) return;
            if (nhist_ == MAX_HIST) { for (int i = 0; i < MAX_HIST - 1; ++i) hist_[i] = hist_[i + 1]; --nhist_; }
            HistItem& h = hist_[nhist_++];
            int64_t w = 0; kstd::parse_i64(when, w);
            h.when = w;
            kstd::strcpy_safe(h.title, title, sizeof(h.title));
            kstd::strcpy_safe(h.url, u, sizeof(h.url));
        });
    }
    void add_history() {
        if (!url_[0] || kstd::starts_with(url_, "gira://")) return;
        if (!loaded_files_ && env_.fs) { loaded_files_ = true; load_favorites(); load_history(); }
        if (nhist_ && kstd::streq(hist_[nhist_ - 1].url, url_)) { hist_[nhist_ - 1].when = now_epoch(); save_history(); return; }   // recarregar nao duplica
        if (nhist_ == MAX_HIST) { for (int i = 0; i < MAX_HIST - 1; ++i) hist_[i] = hist_[i + 1]; --nhist_; }
        HistItem& h = hist_[nhist_++];
        kstd::strcpy_safe(h.url, url_, sizeof(h.url));
        kstd::strcpy_safe(h.title, title_[0] ? title_ : url_, sizeof(h.title));
        h.when = now_epoch();
        save_history();
    }
    static int64_t now_epoch() { return net::stack().epoch_now(); }

    void favorites_page() {
        const char* q = url_ + 16;                                  // "gira://favoritos"
        int64_t a = -1, b2 = -1;
        auto num = [](const char* s, int64_t& v) { v = 0; if (*s < '0' || *s > '9') return false; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return true; };
        if (kstd::starts_with(q, "/remover/") && num(q + 9, a)) remove_favorite(static_cast<int>(a));
        else if (kstd::starts_with(q, "/subir/") && num(q + 7, a)) raise_favorite(static_cast<int>(a));
        else if (kstd::starts_with(q, "/pasta/") && num(q + 7, a)) {
            const char* s2 = q + 7; while (*s2 >= '0' && *s2 <= '9') ++s2;
            if (*s2 == '/' && num(s2 + 1, b2)) move_favorite(static_cast<int>(a), static_cast<int>(b2));
        }
        if (q[0]) { kstd::strcpy_safe(url_, "gira://favoritos", sizeof(url_)); kstd::strcpy_safe(addr_, url_, sizeof(addr_)); }
        kbuf h;
        h.append("<title>Favoritos</title><h1>Favoritos</h1>");
        if (!nfav_) h.append("<p>Nenhum favorito ainda. Abra uma página e aperte <b>Ctrl+D</b> ou a estrela da barra de endereços.</p>");
        for (int f = 0; f < 4; ++f) {
            bool any = false;
            for (int i = 0; i < nfav_; ++i) if (favs_[i].folder == f) any = true;
            if (!any) continue;
            h.append("<h2>"); h.append(FOLDERS[f]); h.append("</h2><ul>");
            for (int i = 0; i < nfav_; ++i) {
                if (favs_[i].folder != f) continue;
                h.append("<li><a href=\""); esc(h, favs_[i].url); h.append("\">"); esc(h, favs_[i].title); h.append("</a> <small>");
                esc(h, favs_[i].url); h.append(" · <a href=\"gira://favoritos/remover/"); h.append_u64(static_cast<uint64_t>(i)); h.append("\">remover</a>");
                if (i) { h.append(" · <a href=\"gira://favoritos/subir/"); h.append_u64(static_cast<uint64_t>(i)); h.append("\">subir</a>"); }
                for (int k = 0; k < 4; ++k) {
                    if (k == f) continue;
                    h.append(" · <a href=\"gira://favoritos/pasta/"); h.append_u64(static_cast<uint64_t>(i)); h.push('/'); h.append_u64(static_cast<uint64_t>(k));
                    h.append("\">→ "); h.append(FOLDERS[k]); h.append("</a>");
                }
                h.append("</small></li>");
            }
            h.append("</ul>");
        }
        h.append("<hr><p><small>Arquivo: /disco/navegador/favoritos.txt · Ctrl+B abre esta página</small></p>");
        parse(h.data, h.size);
        h.release();
    }

    void history_page() {
        if (kstd::streq(url_ + 16, "/limpar")) { clear_history(); kstd::strcpy_safe(url_, "gira://historico", sizeof(url_)); kstd::strcpy_safe(addr_, url_, sizeof(addr_)); }
        kbuf h;
        h.append("<title>Histórico</title><h1>Histórico</h1>");
        if (!nhist_) h.append("<p>Nenhuma página visitada ainda.</p>");
        int32_t last_day = -1;
        for (int i = nhist_ - 1; i >= 0; --i) {
            const HistItem& it = hist_[i];
            int32_t day = it.when > 0 ? static_cast<int32_t>(it.when / 86400) : -2;
            if (day != last_day) {
                if (last_day != -1) h.append("</ul>");
                h.append("<h2>");
                if (it.when > 0) { char d[64]; wallclock::format_date_long(wallclock::from_epoch(it.when), d, sizeof(d)); h.append(d); }
                else h.append("Data desconhecida");
                h.append("</h2><ul>");
                last_day = day;
            }
            h.append("<li>");
            if (it.when > 0) { char t[16]; wallclock::format_hms(wallclock::from_epoch(it.when), t, sizeof(t), false); h.append("<code>"); h.append(t); h.append("</code> "); }
            h.append("<a href=\""); esc(h, it.url); h.append("\">"); esc(h, it.title); h.append("</a> <small>"); esc(h, it.url); h.append("</small></li>");
        }
        if (nhist_) h.append("</ul><p><a href=\"gira://historico/limpar\">Limpar histórico</a></p>");
        h.append("<hr><p><small>Até 200 páginas · arquivo /disco/navegador/historico.txt · Ctrl+H abre esta página</small></p>");
        parse(h.data, h.size);
        h.release();
    }
};

