#pragma once
// GiraOS Elite v4.8 — Laco do agente Claude: envia a conversa, le a resposta, executa as ferramentas do proprio
// GiraOS (com confirmacao para as que mudam algo) e continua ate o Claude terminar. Transporte e ferramentas sao
// interfaces: em producao, ui/apps/app_claude.hpp liga net::http::Client e as funcoes do sistema; no teste, falsos.
//
// Seguranca: a chave da API vive so em RAM (nunca vai ao transcript, ao log ou ao disco) e e zerada ao destruir.
// Ferramentas que alteram algo (needs_confirm) so rodam depois de confirm(true). No maximo MAX_STEPS rodadas por
// pergunta (um laco de ferramentas nao pode gastar creditos sem fim). cancel() aborta a requisicao em voo.
// LIMITE: sem streaming (ver claude_api.hpp); a conversa inteira e reenviada a cada rodada (sem poda de historico).
#include "ai_providers.hpp"

namespace claude {

struct HttpPost {
    enum class St : uint8_t { PENDING, DONE, FAILED };
    virtual ~HttpPost() = default;
    virtual bool start(const char* url, const char* headers, const char* body, size_t len) = 0;
    virtual St poll() = 0;
    virtual int status() const = 0;                       // codigo HTTP, quando DONE
    virtual const char* body(size_t& n) const = 0;
    virtual const char* error() const = 0;                // quando FAILED
    virtual void cancel() = 0;
};

struct Tools {
    virtual ~Tools() = default;
    virtual const ToolSpec* specs(size_t& n) const = 0;   // definicoes; a biblioteca gera o JSON de cada formato
    virtual bool needs_confirm(const char* name, const char* input_json) const = 0;
    // Piloto automatico: acoes de escopo seguro que dispensam a confirmacao (so valem com set_autopilot(true)).
    virtual bool auto_ok(const char*, const char*) const { return false; }
    virtual bool run(const char* name, const char* input_json, kbuf& out) = 0;   // false = erro (vai com is_error)
    virtual const char* describe(const char* name, const char* input_json, char* buf, size_t cap) const {
        (void)input_json; kstd::strcpy_safe(buf, name, cap); return buf;
    }
};

class Agent {
public:
    enum class State : uint8_t { IDLE, THINKING, NEED_CONFIRM, FAILED };
    static constexpr int MAX_STEPS = 12;
    static constexpr size_t MAX_TOOL_OUT = 8192;

    constexpr Agent(HttpPost* http, Tools* tools) : http_(http), tools_(tools) {}   // constexpr: vive no desktop (.bss)
    ~Agent() { wipe_key(); transcript_.release(); req_.release(); }

    void set_key(const char* k) { wipe_key(); kstd::strcpy_safe(key_, k ? k : "", sizeof(key_)); }
    bool has_key() const { return key_[0] != 0; }
    // Escolhe o provedor: formato, endereco, modelo padrao e cabecalho. Troca o formato do historico: so vale com a
    // conversa vazia (outro provedor nao entende o historico do primeiro), entao zera a conversa.
    void set_provider(const Provider* p) {
        prov_ = p;
        kstd::strcpy_safe(url_, p ? p->url : API_URL, sizeof(url_));
        kstd::strcpy_safe(model_, p ? p->model : "", sizeof(model_));
        conv_.set_format(p ? p->fmt : Format::ANTHROPIC);
        new_chat();
    }
    const Provider* provider() const { return prov_; }
    void set_url(const char* u) { kstd::strcpy_safe(url_, u ? u : "", sizeof(url_)); }
    void set_model(const char* m) { kstd::strcpy_safe(model_, m ? m : "", sizeof(model_)); }
    void set_system(const char* s) { system_ = s; }
    void set_autopilot(bool on) { autopilot_ = on; }
    bool autopilot() const { return autopilot_; }
    State state() const { return state_; }
    const char* error() const { return error_; }
    const kbuf& transcript() const { return transcript_; }
    uint32_t steps() const { return steps_; }
    const char* pending_description() const { return pending_desc_; }
    uint32_t version() const { return version_; }

    void new_chat() { cancel(); conv_.clear(); transcript_.clear(); error_[0] = 0; state_ = State::IDLE; ++version_; }
    void cancel() {
        const bool busy = state_ == State::THINKING || state_ == State::NEED_CONFIRM;
        if (state_ == State::THINKING && http_) http_->cancel();
        // Parar na caixa de autorizacao: o historico ja tem os tool_use; fecha cada um com erro, senao a proxima
        // mensagem cai dentro de um tool_result aberto e toda requisicao seguinte volta 400.
        if (state_ == State::NEED_CONFIRM && results_open_) {
            for (int i = next_call_; i < reply_.ncalls; ++i) conv_.add_tool_result(reply_.calls[i].id, "cancelado pelo usuario", 22, true);
            for (int i = 0; i < reply_.dropped_calls && i < 8; ++i) conv_.add_tool_result(reply_.dropped_ids[i], "cancelado pelo usuario", 22, true);
            conv_.end_tool_results();
            results_open_ = false;
        }
        if (busy) { drop_reply(); state_ = State::IDLE; line("[cancelado]"); }
    }

    // `shown`: texto curto que aparece no transcrito no lugar de `text` (pedidos longos embutidos no app).
    bool send(const char* text, const char* shown = nullptr) {
        if (state_ != State::IDLE && state_ != State::FAILED) return false;
        if (!url_[0] || (prov_ && prov_->editable_url && kstd::streq(url_, "https://"))) { fail("falta o endereco do servico: abra a aba Conectar"); return false; }
        // Chave opcional em servidor local e em "Outro" (endereco editavel, sem pagina de chave do provedor).
        const bool key_optional = prov_ && (prov_->auth == Auth::NONE || (prov_->editable_url && !prov_->key_url[0]));
        if (!key_[0] && !key_optional) { fail("falta a chave da API: abra a aba Conectar"); return false; }
        if (!text || !text[0]) return false;
        error_[0] = 0;
        steps_ = 0;
        if (!conv_.add_user_text(text)) { fail("sem memoria"); return false; }
        lit(transcript_, "\nVoce: "); const char* sh = shown ? shown : text; transcript_.append(sh, kstd::strlen(sh)); lit(transcript_, "\n");
        ++version_;
        return start_request();
    }

    // Chamado a cada tick da UI.
    void tick() {
        if (state_ != State::THINKING) return;
        const HttpPost::St s = http_->poll();
        if (s == HttpPost::St::PENDING) return;
        if (s == HttpPost::St::FAILED) { fail(http_->error()); return; }
        size_t n = 0;
        const char* b = http_->body(n);
        if (!parse_reply(b, n, reply_, prov_ ? prov_->fmt : Format::ANTHROPIC)) {
            char m[240];
            const int code = http_->status();
            kstd::strcpy_safe(m, reply_.error, sizeof(m));
            if (code == 401) kstd::strcpy_safe(m, "chave da API invalida ou sem permissao (401)", sizeof(m));
            else if (code == 429) kstd::strcpy_safe(m, "limite de uso da API atingido (429): aguarde um pouco", sizeof(m));
            else if (code == 529 || code == 503) kstd::strcpy_safe(m, "a API esta sobrecarregada: tente de novo", sizeof(m));
            drop_reply();
            fail(m);
            return;
        }
        if (reply_.text.size) { lit(transcript_, "\nAssistente: "); transcript_.append(reply_.text.data, reply_.text.size); lit(transcript_, "\n"); }
        conv_.add_assistant(reply_);
        ++version_;
        if (reply_.stop != Stop::TOOL_USE || (reply_.ncalls == 0 && reply_.dropped_calls == 0)) { drop_reply(); state_ = State::IDLE; return; }
        if (steps_ >= MAX_STEPS) {   // o historico precisa de um tool_result para cada tool_use: fecha com erro e para
            conv_.begin_tool_results();
            for (int i = 0; i < reply_.ncalls; ++i) conv_.add_tool_result(reply_.calls[i].id, "limite de rodadas atingido", 26, true);
            for (int i = 0; i < reply_.dropped_calls && i < 8; ++i) conv_.add_tool_result(reply_.dropped_ids[i], "limite de rodadas atingido", 26, true);
            conv_.end_tool_results();
            drop_reply();
            fail("limite de rodadas de ferramentas atingido (12)");
            return;
        }
        next_call_ = 0;
        results_open_ = false;
        advance_tools();
    }

    // Resposta do usuario ao pedido de confirmacao.
    void confirm(bool yes) {
        if (state_ != State::NEED_CONFIRM) return;
        ToolCall& c = reply_.calls[next_call_];
        if (yes) run_call(c);
        else {
            lit(transcript_, "[recusado pelo usuario]\n");
            conv_.add_tool_result(c.id, "o usuario recusou esta acao", 27, true);
        }
        ++next_call_;
        state_ = State::THINKING;
        advance_tools();
    }

private:
    void advance_tools() {
        for (; next_call_ < reply_.ncalls; ++next_call_) {
            ToolCall& c = reply_.calls[next_call_];
            if (!results_open_) { conv_.begin_tool_results(); results_open_ = true; }
            if (tools_->needs_confirm(c.name, c.input.data) && !(autopilot_ && tools_->auto_ok(c.name, c.input.data))) {
                tools_->describe(c.name, c.input.data, pending_desc_, sizeof(pending_desc_));
                lit(transcript_, "[pede permissao] "); transcript_.append(pending_desc_, kstd::strlen(pending_desc_)); lit(transcript_, "\n");
                state_ = State::NEED_CONFIRM;
                ++version_;
                return;
            }
            run_call(c);
        }
        if (!results_open_) { conv_.begin_tool_results(); results_open_ = true; }
        for (int i = 0; i < reply_.dropped_calls && i < 8; ++i)   // pedidos alem do limite: o historico precisa de todos
            conv_.add_tool_result(reply_.dropped_ids[i], "ferramentas demais numa resposta; peca uma de cada vez", 54, true);
        conv_.end_tool_results();
        results_open_ = false;
        drop_reply();
        ++steps_;
        ++version_;
        start_request();
    }

    void run_call(ToolCall& c) {
        char d[320];
        tools_->describe(c.name, c.input.data, d, sizeof(d));
        lit(transcript_, "[ferramenta] "); transcript_.append(d, kstd::strlen(d)); lit(transcript_, "\n");
        kbuf out;
        const bool ok = tools_->run(c.name, c.input.data, out);
        if (out.size > MAX_TOOL_OUT) { out.size = MAX_TOOL_OUT; lit(out, "\n[saida truncada em 8 KiB]"); }
        conv_.add_tool_result(c.id, out.data ? out.data : "", out.size, !ok);
        out.release();
    }

    bool start_request() {
        const Format fmt = prov_ ? prov_->fmt : Format::ANTHROPIC;
        size_t nspec = 0;
        const ToolSpec* sp = tools_->specs(nspec);
        kbuf tj;
        if (!build_tools_json(fmt, sp, nspec, tj) ||
            !conv_.build_request(req_, model_[0] ? model_ : DEFAULT_MODEL, max_tokens_, system_, tj.data)) { tj.release(); fail("sem memoria"); return false; }
        tj.release();
        char hdr[320];
        build_headers(prov_ ? *prov_ : PROVIDERS[0], key_, hdr, sizeof(hdr));
        const bool ok = http_->start(url_, hdr, req_.data, req_.size);
        secure_zero(hdr, sizeof(hdr));
        if (!ok) { fail("nao foi possivel iniciar a requisicao (sem rede?)"); return false; }
        state_ = State::THINKING;
        return true;
    }
    void drop_reply() { reply_.~Reply(); new (&reply_) Reply(); next_call_ = 0; results_open_ = false; }
    void fail(const char* m) {
        kstd::strcpy_safe(error_, m, sizeof(error_));
        lit(transcript_, "[erro] "); transcript_.append(m, kstd::strlen(m)); lit(transcript_, "\n");
        state_ = State::FAILED;
        ++version_;
    }
    void line(const char* s) { transcript_.append(s, kstd::strlen(s)); lit(transcript_, "\n"); ++version_; }
    void wipe_key() { secure_zero(key_, sizeof(key_)); }

    HttpPost* http_;
    Tools* tools_;
    Conversation conv_;
    Reply reply_;
    kbuf transcript_, req_;
    char key_[160]{};
    char url_[160] = "https://api.anthropic.com/v1/messages";
    char model_[64]{};
    const Provider* prov_ = nullptr;
    const char* system_ = nullptr;
    uint32_t max_tokens_ = 1500;
    State state_ = State::IDLE;
    char error_[240]{};
    char pending_desc_[320]{};
    int next_call_ = 0;
    bool results_open_ = false;
    bool autopilot_ = false;
    uint32_t steps_ = 0;
    uint32_t version_ = 0;
};

} // namespace claude
