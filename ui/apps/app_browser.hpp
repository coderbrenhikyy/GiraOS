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
    const char* url() const { return url_; }
    bool loading() const { return fetching_; }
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
    bool animating() const override { return fetching_; }

    // Carregamento de paginas http:// em andamento (chamado a cada quadro).
    void tick(uint64_t) override {
        if (!fetching_) return;
        net::Stack& s = net::stack();
        fetch_.poll(s);
        if (fetch_.busy()) {
            if (fetch_.received() / 4096 != shown_rx_ / 4096) { shown_rx_ = fetch_.received(); loading_page(); redraw(); }
            return;
        }
        fetching_ = false;
        finish_fetch();
        redraw();
    }
    const char* title() const { return title_; }
    int32_t link_count() const { return nlinks_; }
    const char* link(int32_t i) const { return (i >= 0 && i < nlinks_) ? links_[i] : ""; }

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
    }

    bool key(const InputEvent& ev) override {
        bool ctrl = (ev.mods & Mod::CTRL) != 0;
        if (ev.key == Key::CHAR && ctrl && (ev.cp | 0x20) == 'l') { addr_focus_ = true; return true; }
        if (addr_focus_) {
            if (ev.key == Key::ENTER) { addr_focus_ = false; submit_address(); return true; }
            if (ev.key == Key::ESC) { addr_focus_ = false; kstd::strcpy_safe(addr_, url_, sizeof(addr_)); return true; }
            if (ev.key == Key::BACKSPACE) { size_t n = kstd::strlen(addr_); while (n > 0) { --n; bool cont = (static_cast<uint8_t>(addr_[n]) & 0xC0) == 0x80; addr_[n] = 0; if (!cont) break; } return true; }
            if (ev.key == Key::CHAR && !ctrl) { char e[5]; int n = kstd::utf8_encode(ev.cp, e); e[n] = 0; kstd::strcat_safe(addr_, e, sizeof(addr_)); return true; }
            return true;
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
    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 60); }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1) go_back();
        else if (ctrl == 2) go_forward();
        else if (ctrl == 3) load();
        else if (ctrl == 4) navigate("gira://inicio", true);
        else if (ctrl == 5) { addr_focus_ = true; }
        else if (ctrl >= 1000 && ctrl < 1000 + MAX_LINKS) { addr_focus_ = false; char l[256]; kstd::strcpy_safe(l, links_[ctrl - 1000], sizeof(l)); navigate(l, true); }
        else addr_focus_ = false;
    }

    void render(Ui& ui, Rect b, bool focused) override {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        // barra do navegador
        Rect bar = {b.x, b.y, b.w, ui.px(50)};
        g.fill_rect(bar, t.window_alt);
        g.hline(bar.x, bar.right(), bar.bottom() - 1, t.divider);
        int32_t bs = ui.px(32), by = bar.y + (bar.h - bs) / 2, x = bar.x + ui.px(8);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_BROWSER, 1)); x += bs + ui.px(2);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_BROWSER, 2)); x += bs + ui.px(2);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_REFRESH, Hit::APP, app_ctrl(WIN_BROWSER, 3)); x += bs + ui.px(2);
        ui.icon_button({x, by, bs, bs}, gfont::ICON_HOME, Hit::APP, app_ctrl(WIN_BROWSER, 4)); x += bs + ui.px(8);
        Rect addr = {x, by, bar.right() - x - ui.px(10), bs};
        ui.hot(addr, Hit::APP, app_ctrl(WIN_BROWSER, 5));
        ui.text_field(addr, addr_, "Digite um endereço ou caminho de arquivo", addr_focus_ && focused,
                      kstd::starts_with(url_, "gira://") ? gfont::ICON_LOGO : (kstd::starts_with(url_, "http") ? gfont::ICON_GLOBE : gfont::ICON_FILE), !((ui.now_ms / 530) & 1));
        // pagina
        Rect page = {b.x, bar.bottom(), b.w, b.bottom() - bar.bottom()};
        g.fill_rect(page, t.dark ? rgba(24, 24, 28) : rgba(255, 255, 255));
        ui.hot(page, Hit::APP, app_ctrl(WIN_BROWSER, 6));
        view_h_ = page.h;
        int32_t pad = kstd::max_i32(ui.px(24), (page.w - ui.px(900)) / 2);
        // limita a rolagem ANTES do desenho (com a altura do quadro anterior) para
        // que os links registrados correspondam ao que esta na tela
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, content_h_ + ui.px(48) - page.h));
        Rect saved = g.clip();
        g.set_clip(page.intersect(saved));
        int32_t h = layout(ui, {page.x + pad, page.y + ui.px(24) - scroll_, page.w - 2 * pad, 0}, page);
        g.set_clip(saved);
        if (h != content_h_) { content_h_ = h; if (env_.desk) env_.desk->request_redraw(); }
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, h + ui.px(48) - page.h));
        ui.scrollbar({page.right() - ui.px(8), page.y + ui.px(4), ui.px(4), page.h - ui.px(8)}, h + ui.px(48), page.h, scroll_);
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
        if (fetching_) { fetch_.cancel(net::stack()); fetching_ = false; }
        last_status_ = 0;
        clear_page();
        secure_ = false;
        if (kstd::starts_with(url_, "gira://inicio") || kstd::streq(url_, "gira://")) { start_page(); return; }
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
            shown_rx_ = 0;
            fetch_.start(net::stack(), url_);
            if (!fetch_.busy()) { finish_fetch(); return; }          // falhou na hora (https, sem rede...)
            fetching_ = true;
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
            return;
        }
        parse(nd.content, static_cast<size_t>(nd.size_bytes));
    }

    static void esc(kbuf& h, const char* s) {
        for (; *s; ++s) { if (*s == '<') h.append("&lt;"); else if (*s == '&') h.append("&amp;"); else if (*s == '"') h.append("&quot;"); else h.push(*s); }
    }

    void loading_page() {
        clear_page();
        kbuf h;
        h.append("<title>Carregando…</title><h1>Carregando…</h1><p><code>"); esc(h, url_); h.append("</code></p><p>");
        if (fetch_.received()) { h.append_u64(fetch_.received() >> 10); h.append(" KiB recebidos</p>"); }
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
        if (fetch_.state() != net::http::Client::State::DONE) {
            const char* e = fetch_.error();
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
            fetch_.release();
            return;
        }
        last_status_ = fetch_.status();
        secure_ = fetch_.secure();
        kstd::strcpy_safe(url_, fetch_.url(), sizeof(url_));        // URL final, depois de redirecionamentos
        if (!addr_focus_) kstd::strcpy_safe(addr_, url_, sizeof(addr_));
        const char* ct = fetch_.content_type();
        const kbuf& body = fetch_.body();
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
        fetch_.release();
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
                 "<p>Renderizador HTML próprio do <b>GiraOS Elite 1.0</b>, escrito do zero: títulos, parágrafos, listas, tabelas, "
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
                 "<hr><p><small>GiraOS Elite 1.0 · Navegador Gira</small></p>");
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
    bool attr(const char* tag, size_t n, const char* name, char* out, size_t cap) {
        size_t k = kstd::strlen(name);
        for (size_t i = 0; i + k < n; ++i) {
            bool m = true;
            for (size_t j = 0; j < k; ++j) if (kstd::to_lower(tag[i + j]) != name[j]) { m = false; break; }
            if (!m || tag[i + k] != '=') continue;
            size_t p = i + k + 1;
            char q = (tag[p] == '"' || tag[p] == '\'') ? tag[p++] : ' ';
            size_t o = 0;
            while (p < n && tag[p] != q && tag[p] != '>' && o + 1 < cap) out[o++] = tag[p++];
            out[o] = 0;
            return true;
        }
        return false;
    }

    void parse(const char* s, size_t n) {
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
                        if (cp == ' ' && !pre) { flush_word(word); add(T_SPACE); }
                        else { char enc[5]; int k = kstd::utf8_encode(cp, enc); word.append(enc, static_cast<size_t>(k)); }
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
    Font font_for(Ui& ui, const Tok& t) const {
        static constexpr uint16_t HS[7] = {15, 30, 24, 20, 17, 15, 14};
        uint16_t size = HS[t.heading <= 6 ? t.heading : 0];
        if (t.style & S_SMALL) size = 12;
        bool mono = (t.style & (S_CODE | S_PRE)) != 0;
        if (mono) size = 14;
        Weight w = (t.heading || (t.style & (S_BOLD | S_TH))) ? Weight::SEMIBOLD : Weight::REGULAR;
        // Texto corrido em Source Serif 4 (leitura); titulos, tabelas e codigo em Inter/JetBrains Mono.
        bool serif = !mono && !t.heading && !(t.style & (S_TH | S_SMALL));
        if (serif) size = static_cast<uint16_t>(size + 2);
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
                case T_SPACE: x += g.text_width(" ", f) * static_cast<int32_t>(tk.len ? tk.len : 1); break;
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
                        Color c = tk.link >= 0 ? link : ((tk.style & S_ITALIC) ? t.text2 : (tk.heading ? (t.dark ? rgba(250, 250, 255) : rgba(10, 10, 16)) : txt));
                        g.text(x, y, wbuf, c, f);
                        if (tk.link >= 0) {
                            g.hline(x, x + w, y + g.metrics(f).ascent + ui.px(2), with_alpha(link, 160));
                            ui.hot({x, y, w + g.text_width(" ", f), lh}, Hit::APP, app_ctrl(WIN_BROWSER, 1000 + tk.link));
                        }
                    }
                    x += w;
                    break;
                }
            }
        }
        return y + line_h - area.y;
    }

    char    url_[256]{};
    char    addr_[256]{};
    char    title_[96]{};
    bool    addr_focus_ = false;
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
    net::http::Client fetch_{};
    bool     fetching_ = false;
    uint64_t shown_rx_ = 0;
    int      last_status_ = 0;
    bool     secure_ = false;
};
