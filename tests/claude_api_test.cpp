// Nucleo do cliente do Claude (net/claude_api.hpp): requisicao, resposta, ferramentas, erros.
// As respostas abaixo tem o formato da API de Mensagens (type/content/stop_reason). Nada de rede.
#include <cstdio>
#include <cstring>
#include <string>
#include "../net/claude_api.hpp"

static int p = 0, f = 0;
#define CHECK(c, m) do { if (c) ++p; else { ++f; std::printf("[FAIL] %s (linha %d)\n", m, __LINE__); } } while (0)

static uint8_t g_arena[64u << 20];
static std::string S(const kbuf& b) { return std::string(b.data ? b.data : "", b.size); }

int main() {
    kheap().init(g_arena, sizeof(g_arena));
    using namespace claude;

    // -- escape JSON e UTF-8
    {
        kbuf o;
        append_json_string(o, "a\"b\\c\n\t\x01z");
        CHECK(S(o) == "\"a\\\"b\\\\c\\n\\t\\u0001z\"", "escape de aspas, barra, controles");
        kbuf u; append_json_string(u, "a\xC3\xA7\xE2\x82\xAC" "z");   // ç €
        CHECK(S(u) == "\"a\xC3\xA7\xE2\x82\xAC" "z\"", "UTF-8 valido passa");
        kbuf b; append_json_string(b, "x\xFF\xC3(y\xE2\x82");        // invalidos e truncado
        CHECK(S(b).find('\xFF') == std::string::npos && S(b).find("?") != std::string::npos, "UTF-8 invalido vira '?'");
        kbuf ov; append_json_string(ov, "\xE0\x80\x80|\xED\xA0\x80|\xF4\x90\x80\x80|\xF0\x9F\x98\x80");   // longa, substituto, >10FFFF, emoji ok
        CHECK(S(ov).find("\xE0\x80") == std::string::npos && S(ov).find("\xED\xA0") == std::string::npos && S(ov).find("\xF4\x90") == std::string::npos
              && S(ov).find("\xF0\x9F\x98\x80") != std::string::npos, "UTF-8 estrito (RFC 3629)");
        Reply re; const char* em = "{\"type\":\"error\",\"error\":{\"type\":\"x\"}}";
        CHECK(!parse_reply(em, std::strlen(em), re, Format::ANTHROPIC) && std::string(re.error) == "API: erro sem mensagem", "erro sem mensagem tem texto");
        o.release(); u.release(); b.release();
    }

    // -- resposta de texto
    {
        Reply r;
        const char* body = "{\"id\":\"msg_1\",\"type\":\"message\",\"role\":\"assistant\",\"model\":\"claude-sonnet-5-5\","
            "\"content\":[{\"type\":\"text\",\"text\":\"Ol\\u00e1, tudo bem?\"}],\"stop_reason\":\"end_turn\","
            "\"usage\":{\"input_tokens\":10,\"output_tokens\":6}}";
        CHECK(parse_reply(body, strlen(body), r) && r.ok && r.stop == Stop::END_TURN && S(r.text) == "Ol\xC3\xA1, tudo bem?",
              "resposta de texto: unicode e end_turn");
        CHECK(r.ncalls == 0, "resposta de texto: sem ferramentas");
    }

    // -- pedido de ferramenta, ida e volta no historico
    {
        Reply r;
        const char* body = "{\"type\":\"message\",\"role\":\"assistant\",\"content\":["
            "{\"type\":\"text\",\"text\":\"Vou ver o log.\"},"
            "{\"type\":\"tool_use\",\"id\":\"toolu_01A\",\"name\":\"shell\",\"input\":{\"command\":\"ls /disco\",\"timeout\":5,\"flags\":[1,true,null]}}],"
            "\"stop_reason\":\"tool_use\"}";
        CHECK(parse_reply(body, strlen(body), r) && r.stop == Stop::TOOL_USE && r.ncalls == 1, "tool_use lido");
        CHECK(std::string(r.calls[0].id) == "toolu_01A" && std::string(r.calls[0].name) == "shell", "id e nome da ferramenta");
        CHECK(S(r.calls[0].input) == "{\"command\":\"ls /disco\",\"timeout\":5,\"flags\":[1,true,null]}", "input reescrito igual");
        Conversation c;
        CHECK(c.add_user_text("liste o /disco") && c.add_assistant(r), "historico: user + assistant");
        CHECK(c.begin_tool_results() && c.add_tool_result("toolu_01A", "a.txt\nb \"x\"", 11, false) && c.end_tool_results(), "historico: tool_result");
        kbuf req;
        CHECK(c.build_request(req, "claude-sonnet-5-5", 1500, "Voce e o dev do GiraOS.", "[{\"name\":\"shell\"}]"), "build_request");
        json::Doc d;
        CHECK(d.parse(req.data, req.size), "requisicao e JSON valido");
        CHECK(std::string(d.str(d.path("model"))) == "claude-sonnet-5-5" && d.num(d.path("max_tokens")) == 1500, "model e max_tokens");
        CHECK(std::string(d.str(d.path("system"))) == "Voce e o dev do GiraOS.", "system");
        CHECK(d.count(d.path("messages")) == 3, "tres mensagens");
        CHECK(std::string(d.str(d.path("messages.1.content.1.type"))) == "tool_use" &&
              std::string(d.str(d.path("messages.1.content.1.input.command"))) == "ls /disco", "tool_use preservado no historico");
        CHECK(std::string(d.str(d.path("messages.2.role"))) == "user" &&
              std::string(d.str(d.path("messages.2.content.0.tool_use_id"))) == "toolu_01A" &&
              std::string(d.str(d.path("messages.2.content.0.content"))) == "a.txt\nb \"x\"", "tool_result casa com o tool_use_id");
        req.release();
    }

    // -- erro de ferramenta marca is_error
    {
        Conversation c; kbuf req;
        c.add_user_text("x");
        c.begin_tool_results(); c.add_tool_result("t1", "falhou", 6, true); c.end_tool_results();
        c.build_request(req, nullptr, 100, nullptr, nullptr);
        json::Doc d; d.parse(req.data, req.size);
        CHECK(d.boolean(d.path("messages.1.content.0.is_error")) && std::string(d.str(d.path("model"))) == DEFAULT_MODEL,
              "tool_result de erro e modelo padrao");
        req.release();
    }

    // -- mais de MAX_CALLS ferramentas
    {
        std::string body = "{\"content\":[";
        for (int i = 0; i < 6; ++i) { if (i) body += ","; body += "{\"type\":\"tool_use\",\"id\":\"t" + std::to_string(i) + "\",\"name\":\"shell\",\"input\":{}}"; }
        body += "],\"stop_reason\":\"tool_use\"}";
        Reply r;
        CHECK(parse_reply(body.data(), body.size(), r) && r.ncalls == (int)MAX_CALLS && r.dropped_calls == 2 &&
              std::string(r.dropped_ids[0]) == "t4", "ferramentas alem do limite sao registradas para recusa");
    }

    // -- erros
    {
        Reply r1; const char* e = "{\"type\":\"error\",\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid x-api-key\"}}";
        CHECK(!parse_reply(e, strlen(e), r1) && std::string(r1.error) == "API: invalid x-api-key", "erro da API (chave invalida)");
        Reply r2; const char* g = "<html>502</html>";
        CHECK(!parse_reply(g, strlen(g), r2) && r2.error[0], "corpo que nao e JSON");
        Reply r3; const char* h = "{\"type\":\"message\"}";
        CHECK(!parse_reply(h, strlen(h), r3), "sem content");
        Reply r4; const char* m = "{\"content\":[{\"type\":\"tool_use\",\"id\":\"a\",\"name\":\"shell\",\"input\":{}}],\"stop_reason\":\"max_tokens\"}";
        CHECK(!parse_reply(m, strlen(m), r4) && std::string(r4.error).find("limite") != std::string::npos, "tool_use cortado por max_tokens");
        Reply r5; const char* n = "{\"content\":[{\"type\":\"tool_use\",\"name\":\"shell\",\"input\":{}}],\"stop_reason\":\"tool_use\"}";
        CHECK(!parse_reply(n, strlen(n), r5), "tool_use sem id");
    }

    // -- o texto digitado nunca quebra o JSON
    {
        Conversation c; kbuf req;
        c.add_user_text("linha1\nlinha2 \"q\" \\ \xFF fim");
        c.build_request(req, nullptr, 10, nullptr, nullptr);
        json::Doc d;
        CHECK(d.parse(req.data, req.size), "mensagem do usuario com lixo continua JSON valido");
        req.release();
    }

    // -- OpenAI-compativel: resposta de texto, tool_calls, erro, conversa
    {
        Reply r;
        const char* body = "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"Ol\\u00e1\"},\"finish_reason\":\"stop\"}]}";
        CHECK(parse_reply(body, strlen(body), r, Format::OPENAI) && r.stop == Stop::END_TURN && S(r.text) == "Ol\xC3\xA1", "OpenAI: texto");
        Reply e; const char* eb = "{\"error\":{\"message\":\"Invalid API Key\",\"code\":401}}";
        CHECK(!parse_reply(eb, strlen(eb), e, Format::OPENAI) && std::string(e.error) == "API: Invalid API Key", "OpenAI: erro");
        Reply e2; const char* eb2 = "[{\"error\":{\"code\":400,\"message\":\"API key not valid\"}}]";
        CHECK(!parse_reply(eb2, strlen(eb2), e2, Format::OPENAI) && std::string(e2.error) == "API: API key not valid", "OpenAI: erro em lista (Gemini)");
        Reply e3; const char* eb3 = "{\"error\":\"model not found\"}";
        CHECK(!parse_reply(eb3, strlen(eb3), e3, Format::OPENAI) && std::string(e3.error) == "API: model not found", "OpenAI: erro em texto (Ollama)");
        Reply p2; const char* parts = "{\"choices\":[{\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"a\"},{\"type\":\"text\",\"text\":\"b\"}]},\"finish_reason\":\"stop\"}]}";
        CHECK(parse_reply(parts, strlen(parts), p2, Format::OPENAI) && S(p2.text) == "ab", "OpenAI: content em partes");
        Reply tc;
        const char* tb = "{\"choices\":[{\"message\":{\"content\":\"vou\",\"tool_calls\":[{\"id\":\"c1\",\"type\":\"function\",\"function\":{\"name\":\"shell\",\"arguments\":\"{\\\"command\\\":\\\"ls\\\"}\"}}]},\"finish_reason\":\"tool_calls\"}]}";
        CHECK(parse_reply(tb, strlen(tb), tc, Format::OPENAI) && tc.stop == Stop::TOOL_USE && tc.ncalls == 1 && S(tc.calls[0].input) == "{\"command\":\"ls\"}", "OpenAI: tool_calls");
        Conversation c; c.set_format(Format::OPENAI);
        c.add_user_text("liste"); c.add_assistant(tc);
        c.begin_tool_results(); c.add_tool_result("c1", "falhou", 6, true); c.end_tool_results();
        kbuf req; ToolSpec sp[] = {{"shell", "roda", "{\"type\":\"object\"}"}}; kbuf tj; build_tools_json(Format::OPENAI, sp, 1, tj);
        CHECK(c.build_request(req, "m", 100, "sys", tj.data), "OpenAI: build_request");
        json::Doc d; CHECK(d.parse(req.data, req.size), "OpenAI: requisicao e JSON valido");
        CHECK(std::string(d.str(d.path("messages.0.role"))) == "system" && std::string(d.str(d.path("messages.1.role"))) == "user" &&
              std::string(d.str(d.path("messages.2.tool_calls.0.function.arguments"))) == "{\"command\":\"ls\"}" &&
              std::string(d.str(d.path("messages.3.role"))) == "tool" && std::string(d.str(d.path("messages.3.content"))) == "ERRO: falhou" &&
              d.count(d.path("messages")) == 4, "OpenAI: mensagens system/user/assistant/tool");
        CHECK(std::string(d.str(d.path("tools.0.function.name"))) == "shell" && d.path("system") < 0, "OpenAI: tools como function; sem campo system solto");
        kbuf aj; build_tools_json(Format::ANTHROPIC, sp, 1, aj);
        json::Doc d2; d2.parse(aj.data, aj.size);
        CHECK(std::string(d2.str(d2.path("0.name"))) == "shell" && d2.path("0.input_schema") >= 0, "Anthropic: tools com input_schema");
        req.release(); tj.release(); aj.release();
    }
    std::printf("[claude_api] PASS=%d FAIL=%d\n", p, f);
    return f ? 1 : 0;
}
