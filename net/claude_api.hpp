#pragma once
// GiraOS Elite v4.8 — Cliente de IA para o GiraOS: nucleo puro e testavel, em DOIS formatos de API:
//   Format::ANTHROPIC  API de Mensagens do Claude (POST /v1/messages; x-api-key; tool_use/tool_result).
//   Format::OPENAI     "chat completions" OpenAI-compativel (Gemini, Groq, OpenRouter, Mistral, Cerebras, Ollama...:
//                      Authorization: Bearer; tool_calls / mensagens role=tool).
//
//   Conversation  historico + build_request().      parse_reply  texto, pedidos de ferramenta, stop, erro da API.
//   build_tools_json  as mesmas ToolSpec viram o JSON de cada formato.
//
// Sem rede aqui: quem envia e quem le o corpo e o transporte (net/claude_agent.hpp).
// LIMITES: sem streaming (a resposta vem inteira; o http::Client desiste com 30 s sem dados, entao max_tokens
// padrao e 1500 — upgrade: SSE); sem imagens; no maximo MAX_CALLS ferramentas por resposta (as demais sao recusadas
// com um tool_result de erro, para o historico continuar valido). OpenAI: o erro de ferramenta vai com o prefixo
// "ERRO:" (o formato nao tem is_error).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../kernel/json.hpp"

namespace claude {

inline constexpr const char* API_URL = "https://api.anthropic.com/v1/messages";
inline constexpr const char* API_VERSION = "2023-06-01";
inline constexpr const char* DEFAULT_MODEL = "claude-sonnet-5-5";
inline constexpr size_t MAX_CALLS = 4;

enum class Format : uint8_t { ANTHROPIC, OPENAI };

// ---------------------------------------------------------------- JSON de saida
// Anexa um literal medindo-o pelo compilador (contar caracteres a mao ja errou um byte e quebrou o JSON).
template <size_t N> inline bool lit(kbuf& o, const char (&s)[N]) { return o.append(s, N - 1); }

// String JSON com aspas. Escapa ", \ e controles; bytes que nao formam UTF-8 valido viram '?' (a API recusa
// JSON com UTF-8 invalido, e saida de comando/arquivo binario nao pode derrubar a conversa).
inline bool append_json_string(kbuf& o, const char* s, size_t n) {
    if (!lit(o, "\"")) return false;
    size_t i = 0;
    while (i < n) {
        const uint8_t c = static_cast<uint8_t>(s[i]);
        char tmp[8];
        size_t tl = 0;
        if (c == '"' || c == '\\') { tmp[0] = '\\'; tmp[1] = static_cast<char>(c); tl = 2; }
        else if (c == '\n') { tmp[0] = '\\'; tmp[1] = 'n'; tl = 2; }
        else if (c == '\r') { tmp[0] = '\\'; tmp[1] = 'r'; tl = 2; }
        else if (c == '\t') { tmp[0] = '\\'; tmp[1] = 't'; tl = 2; }
        else if (c < 0x20 || c == 0x7F) {
            static const char H[] = "0123456789abcdef";
            tmp[0] = '\\'; tmp[1] = 'u'; tmp[2] = '0'; tmp[3] = '0'; tmp[4] = H[c >> 4]; tmp[5] = H[c & 15]; tl = 6;
        } else if (c < 0x80) { tmp[0] = static_cast<char>(c); tl = 1; }
        else {
            const size_t len = (c >= 0xF0 && c <= 0xF4) ? 4 : (c >= 0xE0 && c < 0xF0) ? 3 : (c >= 0xC2 && c < 0xE0) ? 2 : 0;
            bool ok = len != 0 && i + len <= n;
            for (size_t k = 1; ok && k < len; ++k) ok = (static_cast<uint8_t>(s[i + k]) & 0xC0) == 0x80;
            if (ok && len >= 3) {   // RFC 3629: sem formas longas, sem substitutos (D800-DFFF), nada acima de U+10FFFF
                const uint8_t b1 = static_cast<uint8_t>(s[i + 1]);
                if ((c == 0xE0 && b1 < 0xA0) || (c == 0xED && b1 > 0x9F) || (c == 0xF0 && b1 < 0x90) || (c == 0xF4 && b1 > 0x8F)) ok = false;
            }
            if (ok) { if (!o.append(s + i, len)) return false; i += len; continue; }
            tmp[0] = '?'; tl = 1;
        }
        if (!o.append(tmp, tl)) return false;
        ++i;
    }
    return lit(o, "\"");
}
inline bool append_json_string(kbuf& o, const char* s) { return append_json_string(o, s, kstd::strlen(s)); }

inline bool append_uint(kbuf& o, uint64_t v) {
    char r[24]; size_t rl = 0;
    do { r[rl++] = static_cast<char>('0' + v % 10); v /= 10; } while (v);
    char b[24]; size_t l = 0;
    while (rl) b[l++] = r[--rl];
    return o.append(b, l);
}

// Reescreve um no de um json::Doc como JSON (para devolver o "input" de um tool_use no historico).
inline bool write_json(const json::Doc& d, int32_t n, kbuf& o, int depth = 0) {
    if (n < 0 || depth > 24) return false;
    switch (d.type(n)) {
        case json::Type::NUL: return lit(o, "null");
        case json::Type::BOOL: return d.boolean(n) ? lit(o, "true") : lit(o, "false");
        case json::Type::NUM: {
            const double v = d.num(n);
            long long iv = static_cast<long long>(v);
            if (static_cast<double>(iv) != v) iv = 0;   // shortcut: so inteiros (as ferramentas nao usam fracoes)
            if (iv < 0) { if (!lit(o, "-")) return false; return append_uint(o, 0ull - static_cast<unsigned long long>(iv)); }
            return append_uint(o, static_cast<unsigned long long>(iv));
        }
        case json::Type::STR: return append_json_string(o, d.str(n), d.str_len(n));
        case json::Type::ARR: {
            if (!lit(o, "[")) return false;
            bool first = true;
            for (int32_t c = d.first(n); c >= 0; c = d.next(c)) {
                if ((!first && !lit(o, ",")) || !write_json(d, c, o, depth + 1)) return false;
                first = false;
            }
            return lit(o, "]");
        }
        case json::Type::OBJ: {
            if (!lit(o, "{")) return false;
            bool first = true;
            for (int32_t c = d.first(n); c >= 0; c = d.next(c)) {
                if (!first && !lit(o, ",")) return false;
                first = false;
                if (!append_json_string(o, d.key(c)) || !lit(o, ":") || !write_json(d, c, o, depth + 1)) return false;
            }
            return lit(o, "}");
        }
    }
    return false;
}

// ---------------------------------------------------------------- ferramentas
struct ToolSpec {
    const char* name;
    const char* desc;
    const char* schema;     // JSON Schema do input, como texto: {"type":"object","properties":{...},"required":[...]}
};
inline bool build_tools_json(Format f, const ToolSpec* s, size_t n, kbuf& o) {
    if (!lit(o, "[")) return false;
    for (size_t i = 0; i < n; ++i) {
        if (i && !lit(o, ",")) return false;
        if (f == Format::ANTHROPIC) {
            if (!lit(o, "{\"name\":") || !append_json_string(o, s[i].name) || !lit(o, ",\"description\":") ||
                !append_json_string(o, s[i].desc) || !lit(o, ",\"input_schema\":") || !o.append(s[i].schema, kstd::strlen(s[i].schema)) ||
                !lit(o, "}")) return false;
        } else {
            if (!lit(o, "{\"type\":\"function\",\"function\":{\"name\":") || !append_json_string(o, s[i].name) ||
                !lit(o, ",\"description\":") || !append_json_string(o, s[i].desc) || !lit(o, ",\"parameters\":") ||
                !o.append(s[i].schema, kstd::strlen(s[i].schema)) || !lit(o, "}}")) return false;
        }
    }
    return lit(o, "]");
}

// ---------------------------------------------------------------- resposta
struct ToolCall {
    char id[72] = "";
    char name[48] = "";
    kbuf input;                 // JSON do objeto de argumentos, como veio
};
enum class Stop : uint8_t { NONE, END_TURN, TOOL_USE, MAX_TOKENS, OTHER };
struct Reply {
    bool ok = false;            // false: erro de formato ou erro da API (ver error)
    Format fmt = Format::ANTHROPIC;
    Stop stop = Stop::NONE;
    kbuf text;                  // todo o texto concatenado
    ToolCall calls[MAX_CALLS];
    int ncalls = 0;
    int dropped_calls = 0;      // pedidos alem de MAX_CALLS (viram tool_result de erro)
    char dropped_ids[8][72] = {};
    char error[200] = "";
    kbuf assistant_json;        // ANTHROPIC: array "content" reescrito; OPENAI: a mensagem assistant inteira
    ~Reply() { text.release(); assistant_json.release(); for (auto& c : calls) c.input.release(); }
    Reply() = default;
    Reply(const Reply&) = delete;
    Reply& operator=(const Reply&) = delete;
};

inline void set_err(Reply& r, const char* a, const char* b = "") {
    kstd::strcpy_safe(r.error, a, sizeof(r.error));
    kstd::strcat_safe(r.error, b, sizeof(r.error));
}

// Guarda um pedido de ferramenta; alem de MAX_CALLS vira "dropped". Devolve false so em erro de memoria.
inline bool take_call(Reply& r, const char* id, const char* name, const json::Doc& d, int32_t input_node, const char* raw_args) {
    if (r.ncalls >= static_cast<int>(MAX_CALLS)) {
        if (r.dropped_calls < 8) kstd::strcpy_safe(r.dropped_ids[r.dropped_calls], id, 72);
        ++r.dropped_calls;
        return true;
    }
    ToolCall& c = r.calls[r.ncalls++];
    kstd::strcpy_safe(c.id, id, sizeof(c.id));
    kstd::strcpy_safe(c.name, name, sizeof(c.name));
    if (input_node >= 0) return write_json(d, input_node, c.input);
    return c.input.append(raw_args && raw_args[0] ? raw_args : "{}", kstd::strlen(raw_args && raw_args[0] ? raw_args : "{}"));
}

inline bool parse_reply_anthropic(const char* body, size_t len, Reply& r) {
    json::Doc d;
    if (!body || !d.parse(body, len)) { set_err(r, "resposta nao e JSON valido"); return false; }
    if (kstd::streq(d.str(d.path("type")), "error")) {
        set_err(r, "API: ", d.str(d.path("error.message")));
        if (!r.error[5]) set_err(r, "API: erro sem mensagem");
        return false;
    }
    const int32_t content = d.path("content");
    if (content < 0 || d.type(content) != json::Type::ARR) { set_err(r, "resposta sem \"content\""); return false; }
    const char* sr = d.str(d.path("stop_reason"));
    r.stop = kstd::streq(sr, "end_turn") ? Stop::END_TURN : kstd::streq(sr, "tool_use") ? Stop::TOOL_USE
           : kstd::streq(sr, "max_tokens") ? Stop::MAX_TOKENS : Stop::OTHER;
    lit(r.assistant_json, "[");
    bool first = true;
    for (int32_t b = d.first(content); b >= 0; b = d.next(b)) {
        const char* bt = d.str(d.get(b, "type"));
        if (kstd::streq(bt, "text")) {
            const int32_t t = d.get(b, "text");
            r.text.append(d.str(t), d.str_len(t));
            if (!first) lit(r.assistant_json, ",");
            lit(r.assistant_json, "{\"type\":\"text\",\"text\":");
            append_json_string(r.assistant_json, d.str(t), d.str_len(t));
            lit(r.assistant_json, "}");
            first = false;
        } else if (kstd::streq(bt, "tool_use")) {
            const char* id = d.str(d.get(b, "id"));
            const char* nm = d.str(d.get(b, "name"));
            if (!id[0] || !nm[0]) { set_err(r, "tool_use sem id ou name"); return false; }
            const int32_t in = d.get(b, "input");
            if (in < 0 || !take_call(r, id, nm, d, in, nullptr)) { set_err(r, "tool_use com input invalido"); return false; }
            if (!first) lit(r.assistant_json, ",");
            lit(r.assistant_json, "{\"type\":\"tool_use\",\"id\":");
            append_json_string(r.assistant_json, id);
            lit(r.assistant_json, ",\"name\":");
            append_json_string(r.assistant_json, nm);
            lit(r.assistant_json, ",\"input\":");
            if (!write_json(d, in, r.assistant_json)) lit(r.assistant_json, "{}");
            lit(r.assistant_json, "}");
            first = false;
        }
    }
    lit(r.assistant_json, "]");
    if (r.stop == Stop::MAX_TOKENS && r.ncalls) { set_err(r, "resposta cortada pelo limite de tokens no meio de uma ferramenta"); return false; }
    r.ok = true;
    return true;
}

// OpenAI-compativel: choices[0].message.{content, tool_calls[{id, function:{name, arguments}}]}, finish_reason.
inline bool parse_reply_openai(const char* body, size_t len, Reply& r) {
    json::Doc d;
    if (!body || !d.parse(body, len)) { set_err(r, "resposta nao e JSON valido"); return false; }
    int32_t err = d.path("error");
    if (err < 0 && d.type(d.root()) == json::Type::ARR) err = d.path("0.error");   // o Gemini as vezes devolve [ {error} ]
    if (err >= 0 && !d.is_null(err)) {
        const char* m = d.type(err) == json::Type::STR ? d.str(err) : d.str(d.get(err, "message"));
        set_err(r, "API: ", m[0] ? m : "erro sem mensagem");
        return false;
    }
    const int32_t msg = d.path("choices.0.message");
    if (msg < 0) { set_err(r, "resposta sem \"choices\""); return false; }
    // texto: string, ou lista de partes [{type:text,text}] (alguns provedores)
    const int32_t c = d.get(msg, "content");
    if (c >= 0 && d.type(c) == json::Type::STR) r.text.append(d.str(c), d.str_len(c));
    else if (c >= 0 && d.type(c) == json::Type::ARR)
        for (int32_t p = d.first(c); p >= 0; p = d.next(p)) { const int32_t t = d.get(p, "text"); if (t >= 0) r.text.append(d.str(t), d.str_len(t)); }
    const int32_t tcs = d.get(msg, "tool_calls");
    int serial = 0;
    if (tcs >= 0 && d.type(tcs) == json::Type::ARR) {
        for (int32_t tc = d.first(tcs); tc >= 0; tc = d.next(tc)) {
            const int32_t fn = d.get(tc, "function");
            const char* nm = d.str(d.get(fn, "name"));
            if (fn < 0 || !nm[0]) { set_err(r, "tool_call sem function.name"); return false; }
            char gen[24];
            const char* id = d.str(d.get(tc, "id"));
            if (!id[0]) { kstd::strcpy_safe(gen, "call_", sizeof(gen)); gen[5] = static_cast<char>('0' + serial % 10); gen[6] = 0; id = gen; }   // alguns servidores locais nao mandam id
            ++serial;
            const int32_t args = d.get(fn, "arguments");     // normalmente STRING com JSON; o Ollama as vezes manda objeto
            if (args >= 0 && d.type(args) == json::Type::OBJ) { if (!take_call(r, id, nm, d, args, nullptr)) { set_err(r, "arguments invalidos"); return false; } }
            else if (!take_call(r, id, nm, d, -1, args >= 0 ? d.str(args) : "")) { set_err(r, "arguments invalidos"); return false; }
        }
    }
    const char* fr = d.str(d.path("choices.0.finish_reason"));
    r.stop = kstd::streq(fr, "length") ? Stop::MAX_TOKENS : (r.ncalls || r.dropped_calls || kstd::streq(fr, "tool_calls")) ? Stop::TOOL_USE
           : (kstd::streq(fr, "stop") || !fr[0]) ? Stop::END_TURN : Stop::OTHER;
    if (r.stop == Stop::MAX_TOKENS && r.ncalls) { set_err(r, "resposta cortada pelo limite de tokens no meio de uma ferramenta"); return false; }
    // mensagem assistant para o historico (so as chamadas guardadas; as demais ficam de fora e viram erro mais adiante)
    lit(r.assistant_json, "{\"role\":\"assistant\",\"content\":");
    if (r.text.size) append_json_string(r.assistant_json, r.text.data, r.text.size); else lit(r.assistant_json, "null");
    if (r.ncalls) {
        lit(r.assistant_json, ",\"tool_calls\":[");
        for (int i = 0; i < r.ncalls; ++i) {
            if (i) lit(r.assistant_json, ",");
            lit(r.assistant_json, "{\"id\":"); append_json_string(r.assistant_json, r.calls[i].id);
            lit(r.assistant_json, ",\"type\":\"function\",\"function\":{\"name\":"); append_json_string(r.assistant_json, r.calls[i].name);
            lit(r.assistant_json, ",\"arguments\":"); append_json_string(r.assistant_json, r.calls[i].input.data, r.calls[i].input.size);
            lit(r.assistant_json, "}}");
        }
        lit(r.assistant_json, "]");
    }
    lit(r.assistant_json, "}");
    r.dropped_calls = 0;     // nao entraram no historico: nao ha tool_call para responder
    r.ok = true;
    return true;
}

inline bool parse_reply(const char* body, size_t len, Reply& r, Format f = Format::ANTHROPIC) {
    r.fmt = f;
    return f == Format::OPENAI ? parse_reply_openai(body, len, r) : parse_reply_anthropic(body, len, r);
}

// ---------------------------------------------------------------- conversa
class Conversation {
public:
    ~Conversation() { msgs_.release(); }
    void set_format(Format f) { fmt_ = f; }
    Format format() const { return fmt_; }
    void clear() { msgs_.clear(); n_ = 0; }
    size_t messages() const { return n_; }
    size_t bytes() const { return msgs_.size; }

    bool add_user_text(const char* text) {
        if (!sep() || !lit(msgs_, "{\"role\":\"user\",\"content\":") || !append_json_string(msgs_, text) || !lit(msgs_, "}")) return false;
        ++n_;
        return true;
    }
    bool add_assistant(const Reply& r) {
        if (!sep()) return false;
        if (fmt_ == Format::ANTHROPIC) {
            if (!lit(msgs_, "{\"role\":\"assistant\",\"content\":") || !msgs_.append(r.assistant_json.data, r.assistant_json.size) || !lit(msgs_, "}")) return false;
        } else if (!msgs_.append(r.assistant_json.data, r.assistant_json.size)) return false;
        ++n_;
        return true;
    }
    // Resultados das ferramentas. ANTHROPIC: UMA mensagem user com todos os tool_result (a API exige juntos).
    // OPENAI: uma mensagem role=tool por resultado.
    bool begin_tool_results() {
        first_result_ = true;
        if (fmt_ == Format::OPENAI) return true;
        return sep() && lit(msgs_, "{\"role\":\"user\",\"content\":[");
    }
    bool add_tool_result(const char* id, const char* content, size_t len, bool is_error) {
        if (fmt_ == Format::OPENAI) {
            if (!sep() || !lit(msgs_, "{\"role\":\"tool\",\"tool_call_id\":") || !append_json_string(msgs_, id) || !lit(msgs_, ",\"content\":")) return false;
            kbuf t;
            bool ok = true;
            if (is_error) ok = lit(t, "ERRO: ");
            ok = ok && t.append(content, len) && append_json_string(msgs_, t.data ? t.data : "", t.size) && lit(msgs_, "}");
            t.release();
            if (ok) ++n_;
            return ok;
        }
        if ((!first_result_ && !lit(msgs_, ",")) || !lit(msgs_, "{\"type\":\"tool_result\",\"tool_use_id\":") || !append_json_string(msgs_, id) ||
            !lit(msgs_, ",\"content\":") || !append_json_string(msgs_, content, len)) return false;
        if (is_error && !lit(msgs_, ",\"is_error\":true")) return false;
        first_result_ = false;
        return lit(msgs_, "}");
    }
    bool end_tool_results() {
        if (fmt_ == Format::OPENAI) return true;
        ++n_;
        return lit(msgs_, "]}");
    }

    // Corpo do POST. tools_json: array JSON ja no formato certo (build_tools_json) ou nullptr.
    bool build_request(kbuf& out, const char* model, uint32_t max_tokens, const char* system, const char* tools_json) const {
        out.clear();
        if (!lit(out, "{\"model\":") || !append_json_string(out, model && model[0] ? model : DEFAULT_MODEL) ||
            !lit(out, ",\"max_tokens\":") || !append_uint(out, max_tokens)) return false;
        if (fmt_ == Format::ANTHROPIC && system && system[0] && (!lit(out, ",\"system\":") || !append_json_string(out, system))) return false;
        if (tools_json && tools_json[0] && (!lit(out, ",\"tools\":") || !out.append(tools_json, kstd::strlen(tools_json)))) return false;
        if (!lit(out, ",\"messages\":[")) return false;
        bool any = false;
        if (fmt_ == Format::OPENAI && system && system[0]) {
            if (!lit(out, "{\"role\":\"system\",\"content\":") || !append_json_string(out, system) || !lit(out, "}")) return false;
            any = true;
        }
        if (any && msgs_.size && !lit(out, ",")) return false;
        return out.append(msgs_.data ? msgs_.data : "", msgs_.size) && lit(out, "]}");
    }

private:
    bool sep() { return msgs_.size == 0 || lit(msgs_, ","); }
    kbuf msgs_;
    size_t n_ = 0;
    bool first_result_ = true;
    Format fmt_ = Format::ANTHROPIC;
};

} // namespace claude
