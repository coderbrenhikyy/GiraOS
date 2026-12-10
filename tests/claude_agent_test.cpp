// Laco do agente Claude (net/claude_agent.hpp) com transporte e ferramentas falsos.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../net/claude_agent.hpp"

static int p = 0, f = 0;
#define CHECK(c, m) do { if (c) ++p; else { ++f; std::printf("[FAIL] %s (linha %d)\n", m, __LINE__); } } while (0)
static uint8_t g_arena[64u << 20];

struct FakeHttp : claude::HttpPost {
    std::vector<std::string> replies;       // uma por requisicao
    std::vector<int> codes;
    std::vector<std::string> sent_bodies, sent_headers;
    size_t idx = 0; bool pending = false, fail_next = false, canceled = false; std::string cur; int code = 200;
    bool start(const char*, const char* h, const char* b, size_t n) override {
        sent_headers.push_back(h); sent_bodies.push_back(std::string(b, n));
        if (idx >= replies.size()) return false;
        cur = replies[idx]; code = idx < codes.size() ? codes[idx] : 200; ++idx; pending = true; return true;
    }
    St poll() override { if (!pending) return St::PENDING; pending = false; return fail_next ? St::FAILED : St::DONE; }
    int status() const override { return code; }
    const char* body(size_t& n) const override { n = cur.size(); return cur.data(); }
    const char* error() const override { return "sem conexao"; }
    void cancel() override { canceled = true; pending = false; }
};
struct FakeTools : claude::Tools {
    std::vector<std::string> ran;
    const claude::ToolSpec* specs(size_t& n) const override {
        static const claude::ToolSpec S[] = {{"shell", "roda um comando", "{\"type\":\"object\",\"properties\":{\"command\":{\"type\":\"string\"}}}"},
                                             {"read_file", "le um arquivo", "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}}}"}};
        n = 2; return S;
    }
    bool needs_confirm(const char* n, const char*) const override { return std::string(n) == "shell"; }
    bool auto_ok(const char*, const char* in) const override { return std::string(in).find("ls") != std::string::npos; }
    bool run(const char* n, const char* in, kbuf& out) override {
        ran.push_back(std::string(n) + " " + in);
        if (std::string(n) == "boom") { claude::lit(out, "deu ruim"); return false; }
        if (std::string(n) == "big") { for (int i = 0; i < 2000; ++i) claude::lit(out, "0123456789"); return true; }
        claude::lit(out, "resultado-ok"); return true;
    }
    const char* describe(const char* n, const char* in, char* b, size_t cap) const override {
        kstd::strcpy_safe(b, n, cap); kstd::strcat_safe(b, ": ", cap); kstd::strcat_safe(b, in, cap); return b;
    }
};

static std::string tool_reply(const char* id, const char* name, const char* input, const char* txt = "") {
    return std::string("{\"content\":[") + (txt[0] ? std::string("{\"type\":\"text\",\"text\":\"") + txt + "\"}," : "") +
           "{\"type\":\"tool_use\",\"id\":\"" + id + "\",\"name\":\"" + name + "\",\"input\":" + input + "}],\"stop_reason\":\"tool_use\"}";
}
static const char* END = "{\"content\":[{\"type\":\"text\",\"text\":\"pronto\"}],\"stop_reason\":\"end_turn\"}";
static void pump(claude::Agent& a, int n = 50) { for (int i = 0; i < n && a.state() == claude::Agent::State::THINKING; ++i) a.tick(); }
static bool has(const claude::Agent& a, const char* s) { return std::string(a.transcript().data ? a.transcript().data : "").find(s) != std::string::npos; }

int main() {
    kheap().init(g_arena, sizeof(g_arena));
    using claude::Agent;

    { // sem chave
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        CHECK(!a.send("oi") && a.state() == Agent::State::FAILED && has(a, "chave"), "sem chave: recusa e explica");
    }
    { // conversa simples + cabecalhos
        FakeHttp h; FakeTools t; Agent a(&h, &t); h.replies = {END};
        a.set_key("sk-ant-SEGREDO"); a.set_system("voce e o dev");
        CHECK(a.send("oi") && a.state() == Agent::State::THINKING, "envia");
        pump(a);
        CHECK(a.state() == Agent::State::IDLE && has(a, "Voce: oi") && has(a, "Assistente: pronto"), "texto vai ao transcript");
        CHECK(h.sent_headers[0].find("x-api-key: sk-ant-SEGREDO") != std::string::npos &&
              h.sent_headers[0].find("anthropic-version: 2023-06-01") != std::string::npos, "cabecalhos da API");
        CHECK(h.sent_bodies[0].find("SEGREDO") == std::string::npos && !has(a, "SEGREDO"), "a chave nao vai no corpo nem no transcript");
        CHECK(h.sent_bodies[0].find("\"system\":\"voce e o dev\"") != std::string::npos, "system enviado");
    }
    { // ferramenta sem confirmacao, depois resposta final
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        h.replies = {tool_reply("t1", "read_file", "{\"path\":\"/disco/a\"}", "vou ler"), END};
        a.set_key("k"); a.send("leia"); pump(a);
        CHECK(a.state() == Agent::State::IDLE && t.ran.size() == 1 && t.ran[0] == "read_file {\"path\":\"/disco/a\"}", "ferramenta de leitura roda sozinha");
        CHECK(h.sent_bodies.size() == 2 && h.sent_bodies[1].find("\"tool_use_id\":\"t1\"") != std::string::npos &&
              h.sent_bodies[1].find("resultado-ok") != std::string::npos, "o resultado volta na segunda requisicao");
        CHECK(a.steps() == 1 && has(a, "[ferramenta] read_file"), "passos e transcript");
    }
    { // confirmacao: aceita
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        h.replies = {tool_reply("t1", "shell", "{\"command\":\"ls\"}"), END};
        a.set_key("k"); a.send("rode"); pump(a);
        CHECK(a.state() == Agent::State::NEED_CONFIRM && t.ran.empty() && has(a, "[pede permissao] shell"), "shell espera confirmacao e nao roda");
        CHECK(std::string(a.pending_description()).find("ls") != std::string::npos, "descricao do que vai rodar");
        a.confirm(true); pump(a);
        CHECK(a.state() == Agent::State::IDLE && t.ran.size() == 1, "confirmado: roda e continua");
    }
    { // piloto automatico: so o escopo seguro dispensa confirmacao
        FakeHttp h; FakeTools t; Agent a(&h, &t); h.replies = {tool_reply("t1", "shell", "{\"command\":\"ls /disco\"}"), END, tool_reply("t2", "shell", "{\"command\":\"rm x\"}")};
        a.set_key("k"); a.set_autopilot(true); a.send("audite"); pump(a);
        CHECK(a.state() == Agent::State::IDLE && t.ran.size() == 1, "autopiloto: acao segura roda sozinha");
        a.send("agora"); pump(a);
        CHECK(a.state() == Agent::State::NEED_CONFIRM && t.ran.size() == 1, "autopiloto: acao fora do escopo ainda pede");
        Agent b(&h, &t); h.idx = 0; h.replies = {tool_reply("t1", "shell", "{\"command\":\"ls /disco\"}"), END};
        b.set_key("k"); b.send("x"); pump(b);
        CHECK(b.state() == Agent::State::NEED_CONFIRM, "autopiloto desligado: sempre pede");
    }
    { // Parar na caixa de autorizacao fecha os tool_use: a mensagem seguinte gera JSON valido
        FakeHttp h; FakeTools t; Agent a(&h, &t); h.replies = {tool_reply("t1", "shell", "{\"command\":\"rm x\"}"), END};
        a.set_key("k"); a.send("faca"); pump(a);
        CHECK(a.state() == Agent::State::NEED_CONFIRM, "pede autorizacao");
        a.cancel();
        CHECK(a.state() == Agent::State::IDLE && t.ran.empty(), "cancelado sem rodar");
        a.send("oi"); pump(a);
        const std::string& body = h.sent_bodies.back();
        json::Doc d;
        CHECK(d.parse(body.data(), body.size()), "requisicao depois do cancelamento e JSON valido");
        CHECK(body.find("cancelado pelo usuario") != std::string::npos && body.find("\"tool_use_id\":\"t1\"") != std::string::npos, "tool_use t1 recebeu resultado");
        CHECK(a.state() == Agent::State::IDLE && has(a, "Assistente: pronto"), "conversa segue normal");
    }
    { // confirmacao: recusa
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        h.replies = {tool_reply("t1", "shell", "{\"command\":\"rm -rf /\"}"), END};
        a.set_key("k"); a.send("apague"); pump(a); a.confirm(false); pump(a);
        CHECK(t.ran.empty() && a.state() == Agent::State::IDLE, "recusado: nada roda e a conversa continua");
        CHECK(h.sent_bodies[1].find("\"is_error\":true") != std::string::npos && h.sent_bodies[1].find("recusou") != std::string::npos,
              "o Claude fica sabendo da recusa (tool_result com erro)");
    }
    { // duas ferramentas na mesma resposta: uma mensagem com os dois resultados
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        std::string two = "{\"content\":[{\"type\":\"tool_use\",\"id\":\"a\",\"name\":\"read_file\",\"input\":{}},"
                          "{\"type\":\"tool_use\",\"id\":\"b\",\"name\":\"read_file\",\"input\":{}}],\"stop_reason\":\"tool_use\"}";
        h.replies = {two, END};
        a.set_key("k"); a.send("x"); pump(a);
        const std::string& b2 = h.sent_bodies[1];
        CHECK(t.ran.size() == 2 && b2.find("\"tool_use_id\":\"a\"") != std::string::npos && b2.find("\"tool_use_id\":\"b\"") != std::string::npos, "dois resultados");
    }
    { // ferramenta com erro e saida enorme
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        h.replies = {tool_reply("t1", "boom", "{}"), tool_reply("t2", "big", "{}"), END};
        a.set_key("k"); a.send("x"); pump(a);
        CHECK(h.sent_bodies[1].find("\"is_error\":true") != std::string::npos, "falha de ferramenta marca is_error");
        CHECK(h.sent_bodies[2].find("[saida truncada em 8 KiB]") != std::string::npos && h.sent_bodies[2].size() < 20000, "saida grande e truncada em 8 KiB");
    }
    { // erros da API
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        h.replies = {"{\"type\":\"error\",\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid x-api-key\"}}"}; h.codes = {401};
        a.set_key("ruim"); a.send("oi"); pump(a);
        CHECK(a.state() == Agent::State::FAILED && std::string(a.error()).find("401") != std::string::npos, "401: chave invalida");
        h.replies = {"{\"type\":\"error\",\"error\":{\"message\":\"rate\"}}"}; h.codes = {429}; h.idx = 0;
        CHECK(a.send("de novo") && (pump(a), std::string(a.error()).find("429") != std::string::npos), "depois do erro da para tentar de novo (429)");
        FakeHttp h2; Agent b(&h2, &t); h2.replies = {END}; h2.fail_next = true; b.set_key("k"); b.send("oi"); pump(b);
        CHECK(b.state() == Agent::State::FAILED && has(b, "sem conexao"), "falha de rede");
    }
    { // limite de rodadas
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        for (int i = 0; i < 20; ++i) h.replies.push_back(tool_reply("t", "read_file", "{}"));
        a.set_key("k"); a.send("loop"); pump(a, 500);
        CHECK(a.state() == Agent::State::FAILED && t.ran.size() == 12 && std::string(a.error()).find("limite") != std::string::npos, "para em 12 rodadas");
    }
    { // cancelar e nova conversa
        FakeHttp h; FakeTools t; Agent a(&h, &t); h.replies = {END, END};
        a.set_key("k"); a.send("oi"); a.cancel();
        CHECK(h.canceled && a.state() == Agent::State::IDLE && has(a, "[cancelado]"), "cancelar aborta a requisicao");
        a.new_chat();
        CHECK(!a.transcript().size && a.send("outra"), "nova conversa limpa o historico");
    }

    { // provedor OpenAI-compativel (Groq): cabecalho Bearer, formato de ferramentas, tool_calls e role=tool
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        const claude::Provider* g = claude::find_provider("groq");
        a.set_provider(g); a.set_key("gsk_SEGREDO"); a.set_system("seja breve");
        h.replies = {"{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":null,\"tool_calls\":[{\"id\":\"call_9\",\"type\":\"function\","
                     "\"function\":{\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\\\"/disco/x\\\"}\"}}]},\"finish_reason\":\"tool_calls\"}]}",
                     "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"feito\"},\"finish_reason\":\"stop\"}]}"};
        a.send("leia"); pump(a);
        CHECK(a.state() == Agent::State::IDLE && t.ran.size() == 1 && t.ran[0] == "read_file {\"path\":\"/disco/x\"}", "OpenAI: tool_calls roda a ferramenta com os argumentos");
        CHECK(h.sent_headers[0].find("Authorization: Bearer gsk_SEGREDO") != std::string::npos && h.sent_headers[0].find("x-api-key") == std::string::npos, "OpenAI: cabecalho Bearer");
        CHECK(h.sent_bodies[0].find("\"type\":\"function\",\"function\":{\"name\":\"shell\"") != std::string::npos &&
              h.sent_bodies[0].find("\"role\":\"system\",\"content\":\"seja breve\"") != std::string::npos &&
              h.sent_bodies[0].find("input_schema") == std::string::npos, "OpenAI: tools no formato function e system como 1a mensagem");
        CHECK(h.sent_bodies[1].find("\"role\":\"tool\",\"tool_call_id\":\"call_9\"") != std::string::npos &&
              h.sent_bodies[1].find("\"tool_calls\":[{\"id\":\"call_9\"") != std::string::npos, "OpenAI: historico com tool_calls e role=tool");
        CHECK(has(a, "Assistente: feito"), "OpenAI: texto final");
    }
    { // servidor local: sem chave, sem cabecalho de autenticacao; erro OpenAI
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        a.set_provider(claude::find_provider("local")); a.set_url("http://10.0.0.5:11434/v1/chat/completions");
        h.replies = {"{\"error\":{\"message\":\"model not found\"}}"}; h.codes = {404};
        CHECK(a.send("oi"), "local: nao exige chave");
        pump(a);
        CHECK(h.sent_headers[0].find("Authorization") == std::string::npos && a.state() == Agent::State::FAILED && has(a, "model not found"), "local: sem Authorization e mostra o erro do servidor");
        FakeHttp h2; Agent b(&h2, &t); b.set_provider(claude::find_provider("custom"));
        CHECK(!b.send("oi") && has(b, "endereco"), "custom sem endereco: explica o que falta");
    }
    { // ferramenta sem id (servidores locais) e arguments como objeto
        FakeHttp h; FakeTools t; Agent a(&h, &t);
        a.set_provider(claude::find_provider("local")); a.set_url("http://x/v1/chat/completions");
        h.replies = {"{\"choices\":[{\"message\":{\"content\":\"\",\"tool_calls\":[{\"function\":{\"name\":\"read_file\",\"arguments\":{\"path\":\"/a\"}}}]},\"finish_reason\":\"stop\"}]}",
                     "{\"choices\":[{\"message\":{\"content\":\"ok\"},\"finish_reason\":\"stop\"}]}"};
        a.send("x"); pump(a);
        CHECK(t.ran.size() == 1 && t.ran[0] == "read_file {\"path\":\"/a\"}" && h.sent_bodies[1].find("\"tool_call_id\":\"call_0\"") != std::string::npos,
              "sem id: gera call_0; arguments como objeto");
    }
    { // tabela de provedores
        CHECK(claude::N_PROVIDERS >= 8 && claude::find_provider("claude")->fmt == claude::Format::ANTHROPIC && !claude::find_provider("nada"), "tabela e busca");
        bool steps_ok = true;
        for (size_t i = 0; i < claude::N_PROVIDERS; ++i) {
            const claude::Provider& pr = claude::PROVIDERS[i];
            int n = 0; while (n < 5 && pr.steps[n]) ++n;
            steps_ok = steps_ok && n >= 3 && pr.name[0] && pr.summary[0] && pr.tip[0] && pr.url[0] && (pr.auth == claude::Auth::NONE || pr.editable_url || pr.key_url[0]);
        }
        CHECK(steps_ok, "todo provedor tem nome, resumo, dica, endereco e passo a passo (3+ passos)");
    }
    std::printf("[claude_agent] PASS=%d FAIL=%d\n", p, f);
    return f ? 1 : 0;
}
