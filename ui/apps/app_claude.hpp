#pragma once
// Assistente (v4.8): conversa com uma IA — o Claude ou provedores com plano gratuito — que enxerga o GiraOS por
// ferramentas (ler/listar arquivos, ver o registro de voo; shell e gravar arquivo SO com a sua autorizacao).
//
// Tres abas: Conversa, Conectar (passo a passo por provedor, onde pegar a chave, testar) e Dicas.
// A chave da API fica so na memoria (colar com Ctrl+V): nunca vai ao disco; salva-se apenas provedor, modelo e
// endereco em /usuarios/admin/assistente.cfg. LIMITES: sem streaming; a resposta aparece inteira.
#include "../app_base.hpp"
#include "../line_edit.hpp"
#include "../../net/net.hpp"
#include "../../net/http.hpp"
#include "claude_tools.hpp"

// Transporte real: net::http::Client sobre net::stack() (POST com cabecalhos e corpo).
class AssistenteHttp final : public claude::HttpPost {
public:
    bool start(const char* url, const char* headers, const char* body, size_t len) override {
        c_.start_ex(net::stack(), url, "POST", headers, body, len, nullptr);
        return c_.state() != net::http::Client::State::FAILED;
    }
    St poll() override {
        c_.poll(net::stack());
        const auto s = c_.state();
        return s == net::http::Client::State::DONE ? St::DONE : s == net::http::Client::State::FAILED ? St::FAILED : St::PENDING;
    }
    int status() const override { return c_.status(); }
    const char* body(size_t& n) const override { n = c_.body().size; return c_.body().data ? c_.body().data : ""; }
    const char* error() const override { return c_.error()[0] ? c_.error() : "falha de rede"; }
    void cancel() override { c_.cancel(net::stack()); }
private:
    net::http::Client c_{};
};

class ClaudeApp final : public App {
public:
    enum Ctrl : int32_t {
        C_TAB = 1,                       // 1..3
        C_PROV = 10,                     // 10..10+N_PROVIDERS
        C_KEYPAGE = 30, C_TEST = 31, C_USE = 32, C_SEND = 33, C_CANCEL = 34, C_NEW = 35, C_ALLOW = 36, C_DENY = 37,
        C_F_KEY = 40, C_F_MODEL = 41, C_F_URL = 42, C_F_INPUT = 43, C_SHOWKEY = 44,
        C_EX = 50,                       // 50..52 exemplos
        C_GO_CONNECT = 60, C_AUDIT = 61, C_AUTO = 62
    };

    constexpr ClaudeApp() : agent_(&http_, &tools_) {}

    void attach(const AppEnv& e) override { App::attach(e); tools_.bind(e.fs, e.desk); }
    void on_open() override { if (!loaded_) load_config(); if (!ready() && tab_ == 0 && !agent_.transcript().size) tab_ = 1; }
    bool animating() const override { return agent_.state() == claude::Agent::State::THINKING; }

    void tick(uint64_t now) override {
        now_ = now;
        agent_.tick();
        if (agent_.version() != seen_) { seen_ = agent_.version(); if (!testing_) follow_ = true; redraw(); }
        if (testing_ && agent_.state() != claude::Agent::State::THINKING && agent_.state() != claude::Agent::State::NEED_CONFIRM) finish_test();
    }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL) && (ev.cp == 'v' || ev.cp == 'V')) { return paste(); }
        if (tab_ == 1) {
            const claude::Provider& P = claude::PROVIDERS[sel_];
            if (selall_ && (ev.key == Key::CHAR || ev.key == Key::BACKSPACE) && !(ev.mods & Mod::CTRL)) {   // "selecionar tudo" ao clicar no campo
                if (key_.focus) key_.clear(); else if (url_.focus) url_.clear(); else if (model_.focus) model_.clear();
                if (ev.key == Key::BACKSPACE) { selall_ = false; redraw(); return true; }
            }
            selall_ = false;
            LineEdit<160>* f160[2] = {&key_, &url_};
            for (LineEdit<160>* f : f160) { if (f == &url_ && !P.editable_url) continue; if (f->focus) { int r = f->key(ev); if (r == 2) f->focus = false; if (r) { redraw(); return true; } } }
            if (model_.focus) { int r = model_.key(ev); if (r) { redraw(); return true; } }
            return false;
        }
        if (tab_ == 0) {
            if (agent_.state() == claude::Agent::State::NEED_CONFIRM) {
                if (ev.key == Key::CHAR && !(ev.mods & Mod::CTRL) && (ev.cp == 's' || ev.cp == 'S' || ev.cp == 'y' || ev.cp == 'Y')) { agent_.confirm(true); redraw(); return true; }
                if (ev.key == Key::CHAR && !(ev.mods & Mod::CTRL) && (ev.cp == 'n' || ev.cp == 'N')) { agent_.confirm(false); redraw(); return true; }
            }
            input_.focus = true;
            const int r = input_.key(ev);
            if (r == 2) send();
            if (r == 3) { input_.focus = true; agent_.cancel(); }
            if (r) { redraw(); return true; }
        }
        return false;
    }

    void wheel(int32_t d) override {
        if (tab_ == 0) { follow_ = false; scroll_lines_ = kstd::max_i32(0, scroll_lines_ - d * 3); }
        else conn_scroll_ = kstd::clamp_i32(conn_scroll_ - d * 40, 0, 2000);
        redraw();
    }

    void click(int32_t c, int32_t, int32_t) override {
        key_.focus = model_.focus = url_.focus = false;
        selall_ = false;
        if (c >= C_TAB && c < C_TAB + 3) { tab_ = c - C_TAB; if (tab_ == 0) input_.focus = true; conn_scroll_ = 0; }
        else if (c >= C_PROV && c < C_PROV + static_cast<int32_t>(claude::N_PROVIDERS)) select_provider(c - C_PROV);
        else if (c == C_KEYPAGE) { const char* u = claude::PROVIDERS[sel_].key_url; if (u[0] && env_.desk) env_.desk->open_url(u); }
        else if (c == C_TEST) test();
        else if (c == C_USE) { use_provider(); if (ready()) { tab_ = 0; input_.focus = true; if (!audited_) audit(); } }
        else if (c == C_SEND) send();
        else if (c == C_CANCEL) agent_.cancel();
        else if (c == C_NEW) { agent_.new_chat(); scroll_lines_ = 0; follow_ = true; }
        else if (c == C_ALLOW) agent_.confirm(true);
        else if (c == C_DENY) agent_.confirm(false);
        else if (c == C_F_KEY) { key_.focus = true; selall_ = true; }
        else if (c == C_F_MODEL) { model_.focus = true; selall_ = true; }
        else if (c == C_F_URL) { url_.focus = true; selall_ = true; }
        else if (c == C_F_INPUT) input_.focus = true;
        else if (c == C_SHOWKEY) show_key_ = !show_key_;
        else if (c >= C_EX && c < C_EX + 3) { input_.set(EXEMPLOS[c - C_EX]); send(); }
        else if (c == C_GO_CONNECT) tab_ = 1;
        else if (c == C_AUDIT) audit();
        else if (c == C_AUTO) { auto_ = !auto_; agent_.set_autopilot(auto_); save_config(); }
        redraw();
    }

    void render(Ui& ui, Rect b, bool) override {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        const int32_t pad = ui.px(14);
        // cabecalho: titulo, provedor ativo e estado
        Rect bar{b.x + pad, b.y + ui.px(10), b.w - 2 * pad, ui.px(32)};
        static constexpr const char* ABAS[3] = {"Conversa", "Conectar", "Dicas"};
        Rect seg{bar.x, bar.y, kstd::min_i32(ui.px(330), bar.w * 3 / 5), bar.h};
        ui.segmented(seg, ABAS, 3, tab_, Hit::APP, app_ctrl(WIN_CLAUDE, C_TAB));
        char st[96];
        status_text(st, sizeof(st));
        const int32_t sx = seg.right() + ui.px(12);
        int32_t sr = bar.right();
        if (tab_ == 0 && ready() && bar.w > ui.px(760)) {
            const bool idle = agent_.state() == claude::Agent::State::IDLE || agent_.state() == claude::Agent::State::FAILED;
            Rect au{bar.right() - ui.px(112), bar.y, ui.px(112), bar.h}, pi{au.x - ui.px(8) - ui.px(150), bar.y, ui.px(150), bar.h};
            ui.button(au, "Auditoria", Hit::APP, app_ctrl(WIN_CLAUDE, C_AUDIT), Ui::Btn::PRIMARY, 0xFFFF, idle);
            ui.button(pi, auto_ ? "Piloto: ligado" : "Piloto: desligado", Hit::APP, app_ctrl(WIN_CLAUDE, C_AUTO), auto_ ? Ui::Btn::SECONDARY : Ui::Btn::SUBTLE);
            sr = pi.x - ui.px(8);
        }
        if (sr - sx > ui.px(80)) g.text(sx, g.vcenter(bar, ui.font(Type::caption)), st, ready() ? t.text2 : t.orange, ui.font(Type::caption), sr - sx);
        Rect body{b.x, bar.bottom() + ui.px(10), b.w, b.bottom() - bar.bottom() - ui.px(10)};
        g.set_clip(body);
        if (tab_ == 0) conversa(ui, body);
        else if (tab_ == 1) conectar(ui, body);
        else dicas(ui, body);
        g.reset_clip();
    }

private:
    static constexpr const char* EXEMPLOS[3] = {
        "Liste o que tem na pasta /disco e me explique.",
        "Leia o registro de voo (problemas) e diga se ha erros importantes.",
        "Explique em poucas linhas o que e o GiraOS e como ele esta funcionando agora."};
    // Auditoria: o modelo e quem decide o que investigar; o app so garante o ponto de partida e as regras.
    static constexpr const char* AUDIT_PROMPT =
        "Faca uma AUDITORIA COMPLETA do GiraOS agora. 1) Chame audit_report e leia tudo. 2) Se algo parecer suspeito, aprofunde com "
        "flight_log, list_dir, read_file ou shell somente-leitura (sys, ps, audit, bateria, ls). 3) Responda com uma lista curta: "
        "para cada achado, gravidade (ALTA/MEDIA/BAIXA), a evidencia exata (cite a linha) e a correcao. 4) Problemas de configuracao "
        "ou de estado (arquivos em /disco ou /usuarios) voce pode corrigir com as ferramentas, explicando antes. 5) Problemas de "
        "CODIGO ou visuais no sistema nao podem ser corrigidos aqui (nao ha compilador no GiraOS): junte todos em UM pacote com "
        "save_update (nome auditoria-001, auditoria-002...), com um resumo e, para cada correcao, um bloco no formato "
        "## `caminho/arquivo` seguido de um bloco de codigo com <<<<<<< BUSCAR, =======, >>>>>>> SUBSTITUIR. Nao invente caminhos nem "
        "trechos: so proponha o que a evidencia sustenta. Se nao houver problemas, diga isso. NUNCA proponha nem aplique mudancas "
        "em hardware (carregador da bateria, radio Wi-Fi/Bluetooth, inicializacao de PCI/USB): isso so pode ser feito com aprovacao humana "
        "e teste no aparelho. Liste-os como 'pendente de aprovacao humana'.";
    static constexpr const char* SYSTEM =
        "Voce e o assistente do GiraOS, um sistema operacional proprio rodando no notebook do usuario. Responda em portugues, "
        "de forma curta e clara. Use as ferramentas para ver o estado real do sistema em vez de supor. Nunca invente o que "
        "uma ferramenta devolveu. Antes de pedir shell ou gravar arquivo, explique o motivo em uma frase; o usuario precisa autorizar. "
        "Nao ha ferramenta para apagar arquivos. Com o Piloto automatico ligado, so leitura via shell e gravar em /disco/assistente/ "
        "dispensam a confirmacao; o resto continua pedindo. Seja honesto: se nao tem evidencia, nao afirme.";

    bool ready() const { const claude::Provider& P = claude::PROVIDERS[active_]; return configured_ && (agent_.has_key() || P.auth == claude::Auth::NONE || (P.editable_url && !P.key_url[0])); }
    void status_text(char* o, size_t cap) const {
        const claude::Provider& P = claude::PROVIDERS[active_];
        kstd::strcpy_safe(o, P.name, cap);
        if (!configured_) kstd::strcat_safe(o, " · nao conectado", cap);
        else if (agent_.state() == claude::Agent::State::THINKING) kstd::strcat_safe(o, " · pensando…", cap);
        else if (agent_.state() == claude::Agent::State::NEED_CONFIRM) kstd::strcat_safe(o, " · aguardando sua autorizacao", cap);
        else if (agent_.state() == claude::Agent::State::FAILED) kstd::strcat_safe(o, " · erro", cap);
        else kstd::strcat_safe(o, " · pronto", cap);
    }

    // ---------------------------------------------------------------- acoes
    bool paste() {
        kbuf& cb = clipboard();
        if (!cb.size) return false;
        LineEdit<160>* f = key_.focus ? &key_ : url_.focus ? &url_ : nullptr;
        if (f) { char t[160]; size_t n = 0; for (size_t i = 0; i < cb.size && n + 1 < sizeof(t); ++i) if (static_cast<uint8_t>(cb.data[i]) >= 0x20) t[n++] = cb.data[i]; t[n] = 0; f->set(t); secure_zero(t, sizeof(t)); redraw(); return true; }
        if (model_.focus) { char t[64]; size_t n = 0; for (size_t i = 0; i < cb.size && n + 1 < sizeof(t); ++i) if (static_cast<uint8_t>(cb.data[i]) >= 0x20) t[n++] = cb.data[i]; t[n] = 0; model_.set(t); redraw(); return true; }
        if (tab_ == 0 && input_.focus) { char t[480]; size_t n = 0; for (size_t i = 0; i < cb.size && n + 1 < sizeof(t); ++i) t[n++] = cb.data[i] == '\n' ? ' ' : cb.data[i]; t[n] = 0; input_.set(t); redraw(); return true; }
        return false;
    }
    void select_provider(int i) {
        sel_ = i;
        const claude::Provider& P = claude::PROVIDERS[i];
        model_.set(P.model); url_.set(P.url);
        test_msg_[0] = 0; conn_scroll_ = 0;
    }
    void use_provider() {
        const claude::Provider& P = claude::PROVIDERS[sel_];
        active_ = sel_;
        if (agent_.provider() != &P) agent_.set_provider(&P);   // trocar de provedor zera a conversa; o mesmo nao
        agent_.set_model(model_.buf[0] ? model_.buf : P.model);
        agent_.set_url(url_.buf[0] ? url_.buf : P.url);
        agent_.set_key(key_.buf);
        agent_.set_system(SYSTEM); agent_.set_autopilot(auto_);
        configured_ = key_.len > 0 || P.auth == claude::Auth::NONE || (P.editable_url && !P.key_url[0]);
        save_config();
    }
    void test() {
        const auto st = agent_.state();
        if (st == claude::Agent::State::THINKING || st == claude::Agent::State::NEED_CONFIRM) {
            kstd::strcpy_safe(test_msg_, "Aguarde a resposta atual terminar (ou toque em Parar na aba Conversa).", sizeof(test_msg_));
            return;
        }
        use_provider();
        test_had_chat_ = agent_.transcript().size > 0;
        test_msg_[0] = 0;
        if (!configured_) { kstd::strcpy_safe(test_msg_, "Cole a chave primeiro (passo 3 da lista).", sizeof(test_msg_)); return; }
        testing_ = agent_.send("Responda somente com a palavra: ok");
        if (!testing_) kstd::strcpy_safe(test_msg_, agent_.error(), sizeof(test_msg_));
        else kstd::strcpy_safe(test_msg_, "Testando a conexao…", sizeof(test_msg_));
    }
    void finish_test() {
        testing_ = false;
        if (agent_.state() == claude::Agent::State::IDLE) kstd::strcpy_safe(test_msg_, "Conexao OK! Va para a aba Conversa.", sizeof(test_msg_));
        else { kstd::strcpy_safe(test_msg_, "Falhou: ", sizeof(test_msg_)); kstd::strcat_safe(test_msg_, agent_.error(), sizeof(test_msg_)); }
        if (!test_had_chat_) agent_.new_chat();   // nao apaga uma conversa que ja existia
        redraw();
    }
    void audit() {
        if (!ready()) { tab_ = 1; return; }
        audited_ = true;
        agent_.set_autopilot(auto_);
        if (agent_.send(AUDIT_PROMPT, "Auditoria completa do sistema")) { scroll_lines_ = 0; follow_ = true; }
        tab_ = 0;
    }
    void send() {
        if (!input_.len) return;
        if (!ready()) { tab_ = 1; return; }
        if (agent_.send(input_.buf)) { input_.clear(); scroll_lines_ = 0; follow_ = true; }
        input_.focus = true;
    }

    // ---------------------------------------------------------------- configuracao (sem a chave)
    void save_config() {
        if (!env_.fs) return;
        const int dir = env_.fs->mkdirs(OmniFS::ROOT, "/usuarios/admin");
        if (dir < 0) return;
        char t[480];
        kstd::strcpy_safe(t, "provedor=", sizeof(t)); kstd::strcat_safe(t, claude::PROVIDERS[active_].id, sizeof(t));
        kstd::strcat_safe(t, "\nmodelo=", sizeof(t)); kstd::strcat_safe(t, model_.buf, sizeof(t));
        kstd::strcat_safe(t, "\nendereco=", sizeof(t)); kstd::strcat_safe(t, url_.buf, sizeof(t)); kstd::strcat_safe(t, auto_ ? "\npiloto=1\n" : "\npiloto=0\n", sizeof(t));
        int f = env_.fs->find_child(dir, "assistente.cfg");
        if (f < 0) env_.fs->create_bin(dir, "assistente.cfg", false, t, kstd::strlen(t));
        else env_.fs->write_bin(f, t, kstd::strlen(t), false);
    }
    void load_config() {
        loaded_ = true;
        select_provider(0);
        if (!env_.fs) return;
        // /usuarios/admin primeiro; senao /disco (a particao GIRAOS_DATA aparece no Windows: da para editar la, sem digitar na tela)
        int f = env_.fs->resolve("/usuarios/admin/assistente.cfg", OmniFS::ROOT);
        if (f < 0) f = env_.fs->resolve("/disco/assistente.cfg", OmniFS::ROOT);
        if (f < 0) return;
        char t[480]; size_t got = 0;
        const size_t n = env_.fs->node(f).size_bytes < sizeof(t) - 1 ? static_cast<size_t>(env_.fs->node(f).size_bytes) : sizeof(t) - 1;
        if (!env_.fs->read_stream(f, 0, t, n, got)) return;
        t[got] = 0;
        auto val = [&](const char* k, char* out, size_t cap) {
            const size_t kl = kstd::strlen(k);
            for (const char* p = t; *p; ) {
                if (kstd::starts_with(p, k) && p[kl] == '=') { p += kl + 1; size_t i = 0; while (*p && *p != '\n' && i + 1 < cap) out[i++] = *p++; out[i] = 0; return true; }
                while (*p && *p != '\n') ++p;
                if (*p) ++p;
            }
            return false;
        };
        char id[24], m[64], u[160], pl[8];
        if (val("piloto", pl, sizeof(pl))) auto_ = pl[0] != '0';
        if (val("provedor", id, sizeof(id))) for (size_t i = 0; i < claude::N_PROVIDERS; ++i) if (kstd::streq(claude::PROVIDERS[i].id, id)) { select_provider(static_cast<int>(i)); active_ = sel_; }
        if (val("modelo", m, sizeof(m)) && m[0]) model_.set(m);
        if (val("endereco", u, sizeof(u)) && u[0]) url_.set(u);
        agent_.set_provider(&claude::PROVIDERS[active_]);
        agent_.set_model(model_.buf); agent_.set_url(url_.buf); agent_.set_system(SYSTEM); agent_.set_autopilot(auto_);
        configured_ = claude::PROVIDERS[active_].auth == claude::Auth::NONE;   // a chave nao e salva: pede de novo
    }

    // ---------------------------------------------------------------- telas
    static int32_t lh(Ui& ui) { return ui.px(19); }

    void conversa(Ui& ui, Rect body) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const int32_t pad = ui.px(14);
        const bool conf = agent_.state() == claude::Agent::State::NEED_CONFIRM;
        const bool busy = agent_.state() == claude::Agent::State::THINKING;
        // linha de entrada (embaixo)
        const int32_t ih = ui.px(36);
        Rect in{body.x + pad, body.bottom() - ih - ui.px(10), body.w - 2 * pad, ih};
        const int32_t bw = kstd::min_i32(ui.px(92), kstd::max_i32(1, (in.w - ui.px(16)) / 5));
        Rect send_r{in.right() - bw, in.y, bw, ih}, new_r{in.right() - 2 * bw - ui.px(8), in.y, bw, ih};
        Rect field{in.x, in.y, new_r.x - in.x - ui.px(8), ih};
        ui.text_field(field, input_.buf, ready() ? "Escreva sua pergunta e aperte Enter" : "Conecte um provedor na aba Conectar", input_.focus && !conf, 0xFFFF, (now_ / 500) % 2 == 0);
        ui.hot(field, Hit::APP, app_ctrl(WIN_CLAUDE, C_F_INPUT));
        ui.button(new_r, "Nova", Hit::APP, app_ctrl(WIN_CLAUDE, C_NEW), Ui::Btn::SECONDARY, 0xFFFF, !busy);
        if (busy || conf) ui.button(send_r, "Parar", Hit::APP, app_ctrl(WIN_CLAUDE, C_CANCEL), Ui::Btn::DANGER);
        else ui.button(send_r, "Enviar", Hit::APP, app_ctrl(WIN_CLAUDE, C_SEND), Ui::Btn::PRIMARY, 0xFFFF, input_.len > 0);
        int32_t bottom = in.y - ui.px(8);
        // pedido de autorizacao
        if (conf) {
            const int32_t ch = kstd::min_i32(ui.px(96), kstd::max_i32(0, bottom - body.y));
            Rect box{in.x, bottom - ch, in.w, ch};
            g.fill_round(box, ui.px(10), t.card); g.stroke_round(box, ui.px(10), t.orange, 1.6f);
            g.text(box.x + ui.px(12), box.y + ui.px(8), "O assistente quer fazer isto e precisa da sua autorizacao:", t.text, ui.font(Type::body_med), box.w - ui.px(24));
            g.text_wrapped({box.x + ui.px(12), box.y + ui.px(28), box.w - ui.px(24), ui.px(34)}, agent_.pending_description(), t.text2, ui.font(Type::caption), 0, ui.px(16));
            Rect no{box.right() - ui.px(100), box.bottom() - ui.px(34), ui.px(88), ui.px(28)}, yes{no.x - ui.px(100), no.y, ui.px(92), ui.px(28)};
            ui.button(yes, "Permitir (S)", Hit::APP, app_ctrl(WIN_CLAUDE, C_ALLOW), Ui::Btn::PRIMARY);
            ui.button(no, "Recusar (N)", Hit::APP, app_ctrl(WIN_CLAUDE, C_DENY), Ui::Btn::SECONDARY);
            bottom = box.y - ui.px(8);
        }
        Rect log{body.x + pad, body.y, body.w - 2 * pad, kstd::max_i32(0, bottom - body.y)};
        if (log.h < lh(ui)) return;   // janela pequena demais em escala alta: sobra so a entrada
        const kbuf& tr = agent_.transcript();
        if (!tr.size) { boas_vindas(ui, log); return; }
        // transcrito rolavel: ancorado no fim; a roda sobe
        const Font f = ui.font(Type::body);
        const int32_t lineh = lh(ui);
        const int32_t total = g.wrap_count(log.w - ui.px(10), tr.data, f);
        const int32_t vis = kstd::max_i32(1, log.h / lineh);
        const int32_t max_skip = kstd::max_i32(0, total - vis);
        if (follow_) scroll_lines_ = 0;
        scroll_lines_ = kstd::clamp_i32(scroll_lines_, 0, max_skip);
        g.text_wrapped({log.x, log.y, log.w - ui.px(10), log.h}, tr.data, t.text, f, max_skip - scroll_lines_, lineh);
        if (total > vis) ui.scrollbar({log.right() - ui.px(6), log.y, ui.px(4), log.h}, total, vis, max_skip - scroll_lines_);
        if (busy) g.text(log.x, log.bottom() - lineh, ((now_ / 400) % 3 == 0) ? "pensando." : ((now_ / 400) % 3 == 1) ? "pensando.." : "pensando...", t.text3, ui.font(Type::caption));
    }

    void boas_vindas(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        int32_t y = r.y + ui.px(8);
        g.text(r.x, y, "Ola! Eu sou o assistente do GiraOS.", t.text, ui.font(Type::subtitle), r.w); y += ui.px(30);
        const char* msg = ready() ? "Posso ver arquivos, ler o registro de voo e, com a sua autorizacao, rodar comandos. Experimente:"
                                  : "Para comecar, conecte um provedor de IA. Tem opcoes gratuitas, e eu te guio passo a passo.";
        const int32_t used = g.text_wrapped({r.x, y, r.w, ui.px(44)}, msg, t.text2, ui.font(Type::body), 0, lh(ui));
        y += kstd::max_i32(1, used) * lh(ui) + ui.px(12);
        if (!ready()) { ui.button({r.x, y, ui.px(220), ui.px(38)}, "Conectar um provedor", Hit::APP, app_ctrl(WIN_CLAUDE, C_GO_CONNECT), Ui::Btn::PRIMARY); return; }
        ui.button({r.x, y, kstd::min_i32(r.w, ui.px(520)), ui.px(38)}, "Auditoria completa do sistema (recomendado)", Hit::APP, app_ctrl(WIN_CLAUDE, C_AUDIT), Ui::Btn::PRIMARY);
        y += ui.px(48);
        for (int i = 0; i < 3; ++i) {
            ui.button({r.x, y, kstd::min_i32(r.w, ui.px(520)), ui.px(34)}, EXEMPLOS[i], Hit::APP, app_ctrl(WIN_CLAUDE, C_EX + i), Ui::Btn::SECONDARY);
            y += ui.px(42);
        }
    }

    void conectar(Ui& ui, Rect body) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const int32_t pad = ui.px(14);
        const int32_t lw = kstd::min_i32(ui.px(250), body.w * 2 / 5);
        // lista de provedores
        int32_t y = body.y;
        g.text(body.x + pad, y, "ESCOLHA UM PROVEDOR", t.text3, ui.font(11, Weight::SEMIBOLD), lw); y += ui.px(20);
        for (size_t i = 0; i < claude::N_PROVIDERS; ++i) {
            const claude::Provider& P = claude::PROVIDERS[i];
            Rect rr{body.x + pad, y, lw - pad, ui.px(34)};
            ui.button(rr, P.name, Hit::APP, app_ctrl(WIN_CLAUDE, C_PROV + static_cast<int32_t>(i)), static_cast<int>(i) == sel_ ? Ui::Btn::PRIMARY : Ui::Btn::SUBTLE);
            if (P.free_tier) g.fill_round({rr.x + ui.px(9), rr.y + rr.h / 2 - ui.px(4), ui.px(8), ui.px(8)}, ui.px(4), t.green);
            y += ui.px(38);
        }
        g.text_wrapped({body.x + pad, y + ui.px(4), lw - pad, ui.px(40)}, "Ponto verde = tem plano gratuito (os limites mudam: confira no site do provedor).", t.text3, ui.font(Type::caption), 0, ui.px(16));
        // detalhes
        const claude::Provider& P = claude::PROVIDERS[sel_];
        Rect panel{body.x + lw + pad, body.y, body.w - lw - 2 * pad, body.h};
        g.set_clip(panel.intersect(g.clip()));
        int32_t py = panel.y - conn_scroll_;
        const int32_t pw = panel.w;
        g.text(panel.x, py, P.name, t.text, ui.font(Type::title), pw); py += ui.px(30);
        if (P.free_tier) { g.text(panel.x, py, "TEM PLANO GRATUITO", t.green, ui.font(11, Weight::SEMIBOLD), pw); py += ui.px(18); }
        int32_t n = g.text_wrapped({panel.x, py, pw, ui.px(60)}, P.summary, t.text2, ui.font(Type::body), 0, lh(ui));
        py += kstd::max_i32(1, n) * lh(ui) + ui.px(10);
        g.text(panel.x, py, "PASSO A PASSO", t.text3, ui.font(11, Weight::SEMIBOLD), pw); py += ui.px(20);
        for (int i = 0; i < 5 && P.steps[i]; ++i) {
            char num[8]; num[0] = static_cast<char>('1' + i); num[1] = '.'; num[2] = 0;
            g.text(panel.x, py, num, t.accent, ui.font(Type::body_med), ui.px(20));
            n = g.text_wrapped({panel.x + ui.px(22), py, pw - ui.px(22), ui.px(40)}, P.steps[i], t.text, ui.font(Type::body), 0, lh(ui));
            py += kstd::max_i32(1, n) * lh(ui) + ui.px(6);
        }
        if (P.key_url[0]) { ui.button({panel.x, py, kstd::min_i32(ui.px(250), pw), ui.px(32)}, "Abrir a pagina da chave", Hit::APP, app_ctrl(WIN_CLAUDE, C_KEYPAGE), Ui::Btn::SECONDARY); py += ui.px(42); }
        // campos
        const bool need_key = P.auth != claude::Auth::NONE;
        if (need_key) {
            g.text(panel.x, py, P.key_hint[0] ? "Chave da API (comeca com " : "Chave da API", t.text2, ui.font(Type::caption), pw);
            if (P.key_hint[0]) { const int32_t kx = panel.x + g.text_width("Chave da API (comeca com ", ui.font(Type::caption)); g.text(kx, py, P.key_hint, t.text2, ui.font(Type::caption), pw); g.text(kx + g.text_width(P.key_hint, ui.font(Type::caption)), py, ")", t.text2, ui.font(Type::caption), 20); }
            py += ui.px(18);
            char mask[170]; size_t i = 0;
            if (show_key_) kstd::strcpy_safe(mask, key_.buf, sizeof(mask));
            else { for (; i < static_cast<size_t>(key_.len) && i + 1 < sizeof(mask); ++i) mask[i] = '*'; mask[i] = 0; }
            Rect kf{panel.x, py, pw - ui.px(84), ui.px(34)};
            ui.text_field(kf, mask, "Cole com Ctrl+V", key_.focus, 0xFFFF, (now_ / 500) % 2 == 0);
            ui.hot(kf, Hit::APP, app_ctrl(WIN_CLAUDE, C_F_KEY));
            ui.button({kf.right() + ui.px(8), py, ui.px(76), ui.px(34)}, show_key_ ? "Ocultar" : "Mostrar", Hit::APP, app_ctrl(WIN_CLAUDE, C_SHOWKEY), Ui::Btn::SUBTLE);
            py += ui.px(44);
        }
        g.text(panel.x, py, "Modelo", t.text2, ui.font(Type::caption), pw); py += ui.px(18);
        Rect mf{panel.x, py, pw, ui.px(34)};
        ui.text_field(mf, model_.buf, P.model[0] ? P.model : "nome do modelo", model_.focus, 0xFFFF, (now_ / 500) % 2 == 0);
        ui.hot(mf, Hit::APP, app_ctrl(WIN_CLAUDE, C_F_MODEL));
        py += ui.px(44);
        if (P.editable_url) {
            g.text(panel.x, py, "Endereco do servico", t.text2, ui.font(Type::caption), pw); py += ui.px(18);
            Rect uf{panel.x, py, pw, ui.px(34)};
            ui.text_field(uf, url_.buf, "https://...", url_.focus, 0xFFFF, (now_ / 500) % 2 == 0);
            ui.hot(uf, Hit::APP, app_ctrl(WIN_CLAUDE, C_F_URL));
            py += ui.px(44);
        }
        if (pw >= ui.px(340)) {
            ui.button({panel.x, py, ui.px(150), ui.px(36)}, "Testar conexao", Hit::APP, app_ctrl(WIN_CLAUDE, C_TEST), Ui::Btn::SECONDARY, 0xFFFF, !testing_);
            ui.button({panel.x + ui.px(160), py, ui.px(170), ui.px(36)}, "Usar este provedor", Hit::APP, app_ctrl(WIN_CLAUDE, C_USE), Ui::Btn::PRIMARY);
            py += ui.px(46);
        } else {   // painel estreito (janela pequena ou escala alta): um embaixo do outro, na largura do painel
            ui.button({panel.x, py, pw, ui.px(36)}, "Testar conexao", Hit::APP, app_ctrl(WIN_CLAUDE, C_TEST), Ui::Btn::SECONDARY, 0xFFFF, !testing_);
            py += ui.px(44);
            ui.button({panel.x, py, pw, ui.px(36)}, "Usar este provedor", Hit::APP, app_ctrl(WIN_CLAUDE, C_USE), Ui::Btn::PRIMARY);
            py += ui.px(46);
        }
        if (test_msg_[0]) { const bool ok = kstd::starts_with(test_msg_, "Conexao OK"); g.text_wrapped({panel.x, py, pw, ui.px(44)}, test_msg_, ok ? t.green : (testing_ ? t.text2 : t.orange), ui.font(Type::body_med), 0, lh(ui)); py += ui.px(46); }
        n = g.text_wrapped({panel.x, py, pw, ui.px(60)}, P.tip, t.text3, ui.font(Type::caption), 0, ui.px(16));
        g.set_clip(g.clip());
    }

    void dicas(Ui& ui, Rect body) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        struct Bloco { const char* titulo; const char* texto; };
        static constexpr Bloco B[] = {
            {"O QUE O ASSISTENTE FAZ", "Conversa em portugues e usa ferramentas do GiraOS: lista pastas, le arquivos, le o registro de voo (a caixa-preta com erros e avisos) e, SO com a sua autorizacao, roda comandos no terminal e grava arquivos em /disco e /usuarios."},
            {"AUDITORIA E ATUALIZACAO", "O botao Auditoria faz a IA ler o registro de voo e o estado do sistema, listar achados por gravidade e corrigir o que for configuracao ou arquivo. Correcao de CODIGO nao e aplicada aqui (o GiraOS nao tem compilador): a IA salva um pacote .md em /disco/assistente/atualizacoes/, que voce leva ao PC (pasta GIRAOS_DATA no Windows) e aplica com tools/giradev, que compila e testa antes de gerar a nova versao. Piloto: ligado = so leitura e gravar em /disco/assistente/ rodam sozinhos; o resto sempre pergunta."},
            {"EXEMPLOS PARA PEDIR", "\"Veja o registro de voo e me diga o que deu errado no boot.\"  ·  \"Crie um arquivo /disco/lista.txt com 3 ideias de projeto.\"  ·  \"Rode 'bench' e me explique o resultado.\""},
            {"SEGURANCA", "A chave da API fica so na memoria e some quando voce desliga. Toda acao que muda algo mostra uma caixa laranja: leia e escolha Permitir (S) ou Recusar (N). Nao envie senhas nem dados pessoais para provedores gratuitos: eles podem guardar as conversas."},
            {"SE DER ERRO", "401: chave errada ou sem credito. 429: limite do plano gratuito, espere um minuto. Sem conexao: confira a rede (Wi-Fi, cabo ou celular via USB) e se a hora do sistema esta certa. Modelos pequenos erram ao usar ferramentas: troque o nome do modelo na aba Conectar."},
            {"ATALHOS", "Ctrl+V cola a chave. Enter envia. S ou N respondem a um pedido de autorizacao. A roda do mouse rola a conversa. Parar cancela a resposta em andamento."},
        };
        const int32_t pad = ui.px(18);
        int32_t y = body.y + ui.px(6) - conn_scroll_;
        for (const Bloco& bl : B) {
            g.text(body.x + pad, y, bl.titulo, t.text3, ui.font(11, Weight::SEMIBOLD), body.w - 2 * pad); y += ui.px(20);
            const int32_t n = g.text_wrapped({body.x + pad, y, body.w - 2 * pad, ui.px(80)}, bl.texto, t.text, ui.font(Type::body), 0, lh(ui));
            y += kstd::max_i32(1, n) * lh(ui) + ui.px(16);
        }
    }

    AssistenteHttp http_;
    claude::GiraTools tools_;
    claude::Agent agent_;
    LineEdit<160> key_, url_;
    LineEdit<64> model_;
    LineEdit<480> input_;
    int tab_ = 0, sel_ = 0, active_ = 0;
    int32_t scroll_lines_ = 0, conn_scroll_ = 0;
    bool selall_ = false;
    bool auto_ = true, audited_ = false, test_had_chat_ = false;   // piloto ligado por padrao: so dispensa confirmacao no escopo seguro (claude_tools.hpp)
    bool follow_ = true, show_key_ = false, configured_ = false, loaded_ = false, testing_ = false;
    char test_msg_[200] = "";
    uint32_t seen_ = 0;
    uint64_t now_ = 0;
};
