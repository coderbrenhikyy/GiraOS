#pragma once
#include "../vfs.hpp"
#include "../audio/decoder.hpp" // placement new

// GiraForge CC — lexer e pre-processador C/C++ (subconjunto).
// #include "local.h" (relativo ao arquivo e ao projeto), <sistema> (ignorado: o
// runtime nativo fornece stdio/stdlib/string), #define objeto e funcao,
// #undef, #ifdef/#ifndef/#if/#elif/#else/#endif com defined() e aritmetica.
namespace forge::cc {

enum class T : uint8_t { END, ID, NUM, CHR, STR, OP };
struct Tok {
    T t;
    uint16_t file;     // indice do arquivo de origem
    int line;
    const char* p;     // texto (ID/OP) ou conteudo decodificado (STR)
    uint32_t len;
    uint64_t num;
    bool is_unsigned, is_long;
    bool bol;          // inicio de linha (para diretivas)
};

struct Macro {
    char name[64];
    bool fn;
    kvec<Tok> params;  // nomes dos parametros (ID)
    kvec<Tok> body;
};

struct Diag {
    char msg[256] = {0};
    int line = 0;
    char file[64] = {0};
    bool failed() const { return msg[0] != 0; }
};

class Preprocessor {
public:
    OmniFS* fs = nullptr;
    int project_dir = 0;
    Diag* diag = nullptr;
    kvec<char*> strings{};      // armazenamento de textos decodificados
    kvec<char*> file_names{};
    kvec<Macro> macros{};
    kvec<Tok> out{};
    uint32_t include_depth = 0;
    uint32_t files_read = 0;

    void release() {
        for (size_t i = 0; i < strings.size; ++i) kfree(strings[i]);
        strings.release();
        for (size_t i = 0; i < file_names.size; ++i) kfree(file_names[i]);
        file_names.release();
        for (size_t i = 0; i < macros.size; ++i) { macros[i].params.release(); macros[i].body.release(); }
        macros.release();
        out.release();
        once_.release();
    }

    void define(const char* name, const char* value) {
        Macro m{};
        kstd::strcpy_safe(m.name, name, sizeof(m.name));
        kvec<Tok> tmp;
        lex_text(value, kstd::strlen(value), 0, tmp);
        for (size_t i = 0; i < tmp.size; ++i) if (tmp[i].t != T::END) m.body.push(tmp[i]);
        tmp.release();
        add_macro(m);
    }

    // processa um arquivo do OmniFS (indice de no)
    bool process_file(int node) {
        if (diag->failed()) return false;
        if (++include_depth > 32) { fail("includes aninhados demais", 0); return false; }
        if (++files_read > 512) { fail("arquivos demais no projeto", 0); return false; }
        const OmniNode& n = fs->node(node);
        uint16_t fid = static_cast<uint16_t>(file_names.size);
        char* nm = static_cast<char*>(kmalloc(64));
        kstd::strcpy_safe(nm, n.name, 64);
        file_names.push(nm);
        kvec<Tok> toks;
        lex_text(n.content, n.size_bytes, fid, toks);
        int saved_node = cur_node_;
        cur_node_ = node;
        bool ok = !diag->failed() && run(toks, n.parent_idx);
        cur_node_ = saved_node;
        toks.release();
        --include_depth;
        return ok;
    }

    bool process_tokens(kvec<Tok>& toks, int dir) { return run(toks, dir); }

    // lexer de baixo nivel
    void lex_text(const char* s, size_t n, uint16_t fid, kvec<Tok>& toks) {
        const char* e = s + n;
        int line = 1;
        bool bol = true;
        while (s < e) {
            char c = *s;
            if (c == '\n') { ++line; ++s; bol = true; continue; }
            if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') { ++s; continue; }
            if (c == '\\' && s + 1 < e && (s[1] == '\n' || (s[1] == '\r' && s + 2 < e && s[2] == '\n'))) { s += s[1] == '\n' ? 2 : 3; ++line; continue; }
            if (c == '/' && s + 1 < e && s[1] == '/') { while (s < e && *s != '\n') ++s; continue; }
            if (c == '/' && s + 1 < e && s[1] == '*') { s += 2; while (s + 1 < e && !(s[0] == '*' && s[1] == '/')) { if (*s == '\n') ++line; ++s; } s += 2; continue; }
            Tok t{};
            t.file = fid;
            t.line = line;
            t.bol = bol;
            bol = false;
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
                const char* b = s;
                while (s < e && ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_')) ++s;
                // prefixos de string/char: L"", u8"" (tratados como strings estreitas)
                if (s < e && (*s == '"' || *s == '\'') && ((s - b == 1 && (*b == 'L' || *b == 'u' || *b == 'U')) || (s - b == 2 && b[0] == 'u' && b[1] == '8'))) { goto quoted; }
                t.t = T::ID; t.p = b; t.len = static_cast<uint32_t>(s - b);
                toks.push(t);
                continue;
            }
            if ((c >= '0' && c <= '9') || (c == '.' && s + 1 < e && s[1] >= '0' && s[1] <= '9')) {
                const char* b = s;
                uint64_t v = 0;
                if (c == '0' && s + 1 < e && (s[1] == 'x' || s[1] == 'X')) {
                    s += 2;
                    while (s < e) { char h = *s; int d = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1; if (d < 0) break; v = v * 16 + static_cast<uint64_t>(d); ++s; }
                } else if (c == '0' && s + 1 < e && (s[1] == 'b' || s[1] == 'B')) {
                    s += 2;
                    while (s < e && (*s == '0' || *s == '1')) v = v * 2 + static_cast<uint64_t>(*s++ - '0');
                } else if (c == '0') {
                    while (s < e && *s >= '0' && *s <= '7') v = v * 8 + static_cast<uint64_t>(*s++ - '0');
                } else {
                    while (s < e && *s >= '0' && *s <= '9') v = v * 10 + static_cast<uint64_t>(*s++ - '0');
                }
                if (s < e && (*s == '.' || *s == 'e' || *s == 'E')) { fail_at("ponto flutuante nao e suportado pelo GiraForge CC", fid, line); return; }
                while (s < e && (*s == 'u' || *s == 'U' || *s == 'l' || *s == 'L')) { if (*s == 'u' || *s == 'U') t.is_unsigned = true; else t.is_long = true; ++s; }
                if (s < e && ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z'))) {
                    if (*s == 'f' || *s == 'F') { fail_at("ponto flutuante nao e suportado pelo GiraForge CC", fid, line); return; }
                    fail_at("sufixo numerico invalido", fid, line); return;
                }
                t.t = T::NUM; t.p = b; t.len = static_cast<uint32_t>(s - b); t.num = v;
                toks.push(t);
                continue;
            }
            if (c == '"' || c == '\'') {
            quoted:
                char q = *s++;
                kbuf buf;
                while (s < e && *s != q) {
                    if (*s == '\n') { fail_at("string/caractere sem fechamento", fid, line); buf.release(); return; }
                    if (*s == '\\' && s + 1 < e) {
                        ++s;
                        char d = *s++;
                        switch (d) {
                            case 'n': buf.push('\n'); break; case 't': buf.push('\t'); break; case 'r': buf.push('\r'); break;
                            case '0': case '1': case '2': case '3': case '4': case '5': case '6': case '7': {
                                int v = d - '0';
                                for (int k = 0; k < 2 && s < e && *s >= '0' && *s <= '7'; ++k) v = v * 8 + (*s++ - '0');
                                buf.push(static_cast<char>(v));
                                break;
                            }
                            case 'x': { int v = 0; while (s < e) { char h = *s; int dd = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1; if (dd < 0) break; v = v * 16 + dd; ++s; } buf.push(static_cast<char>(v)); break; }
                            case 'a': buf.push('\a'); break; case 'b': buf.push('\b'); break; case 'f': buf.push('\f'); break; case 'v': buf.push('\v'); break;
                            case 'e': buf.push('\x1b'); break;
                            case '\n': ++line; break;
                            default: buf.push(d);
                        }
                        continue;
                    }
                    buf.push(*s++);
                }
                if (s >= e) { fail_at("string/caractere sem fechamento", fid, line); buf.release(); return; }
                ++s;
                if (q == '\'') {
                    if (!buf.size) { fail_at("caractere vazio", fid, line); buf.release(); return; }
                    t.t = T::CHR;
                    t.num = static_cast<uint64_t>(static_cast<int64_t>(static_cast<signed char>(buf.data[0])));
                    if (buf.size > 1) { uint64_t v = 0; for (size_t k = 0; k < buf.size && k < 4; ++k) v = (v << 8) | static_cast<uint8_t>(buf.data[k]); t.num = v; } // multichar
                    buf.release();
                } else {
                    t.t = T::STR;
                    t.len = static_cast<uint32_t>(buf.size);
                    char* st = static_cast<char*>(kmalloc(buf.size + 1));
                    memcpy(st, buf.c_str(), buf.size + 1);
                    strings.push(st);
                    t.p = st;
                    buf.release();
                }
                toks.push(t);
                continue;
            }
            static constexpr const char* OPS[] = {"<<=", ">>=", "...", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "::", "##"};
            bool m = false;
            for (const char* op : OPS) {
                size_t l = kstd::strlen(op);
                if (static_cast<size_t>(e - s) >= l && !memcmp(s, op, l)) { t.t = T::OP; t.p = s; t.len = static_cast<uint32_t>(l); s += l; toks.push(t); m = true; break; }
            }
            if (m) continue;
            const char* singles = "+-*/%<>=!&|^~?:;,.()[]{}#";
            bool ok = false;
            for (const char* q2 = singles; *q2; ++q2) if (*q2 == c) ok = true;
            if (!ok) { fail_at("caractere invalido no fonte", fid, line); return; }
            t.t = T::OP; t.p = s; t.len = 1; ++s;
            toks.push(t);
        }
        Tok end{};
        end.t = T::END;
        end.file = fid;
        end.line = line;
        end.bol = true;
        toks.push(end);
    }

private:
    kvec<int> once_{};
    int cur_node_ = -1;

    void fail(const char* m, int line) { if (!diag->failed()) { kstd::strcpy_safe(diag->msg, m, sizeof(diag->msg)); diag->line = line; if (file_names.size) kstd::strcpy_safe(diag->file, file_names.back(), sizeof(diag->file)); } }
    void fail_at(const char* m, uint16_t fid, int line) { if (!diag->failed()) { kstd::strcpy_safe(diag->msg, m, sizeof(diag->msg)); diag->line = line; if (fid < file_names.size) kstd::strcpy_safe(diag->file, file_names[fid], sizeof(diag->file)); } }
    static bool tok_is(const Tok& t, const char* s) { return (t.t == T::ID || t.t == T::OP) && t.len == kstd::strlen(s) && !memcmp(t.p, s, t.len); }

    Macro* find_macro(const Tok& t) {
        if (t.t != T::ID) return nullptr;
        for (size_t i = 0; i < macros.size; ++i) if (kstd::strlen(macros[i].name) == t.len && !memcmp(macros[i].name, t.p, t.len)) return &macros[i];
        return nullptr;
    }
    void add_macro(Macro& m) {
        for (size_t i = 0; i < macros.size; ++i) if (kstd::streq(macros[i].name, m.name)) { macros[i].params.release(); macros[i].body.release(); macros[i] = m; return; }
        macros.push(m);
    }
    void undef(const Tok& t) {
        for (size_t i = 0; i < macros.size; ++i) if (kstd::strlen(macros[i].name) == t.len && !memcmp(macros[i].name, t.p, t.len)) { macros[i].params.release(); macros[i].body.release(); macros.erase(i); return; }
    }

    // ------- avaliacao de #if
    struct CondEval {
        Preprocessor* pp;
        kvec<Tok>* v;
        size_t i;
        bool err = false;
        const Tok& peek() { return (*v)[i < v->size ? i : v->size - 1]; }
        bool is(const char* s) { return tok_is(peek(), s); }
        int64_t primary() {
            const Tok& t = peek();
            if (is("(")) { ++i; int64_t r = expr(); if (is(")")) ++i; else err = true; return r; }
            if (is("!")) { ++i; return !primary(); }
            if (is("-")) { ++i; return -primary(); }
            if (is("~")) { ++i; return ~primary(); }
            if (t.t == T::NUM || t.t == T::CHR) { ++i; return static_cast<int64_t>(t.num); }
            if (t.t == T::ID) {
                if (tok_is(t, "defined")) {
                    ++i;
                    bool par = is("(");
                    if (par) ++i;
                    bool d = pp->find_macro(peek()) != nullptr;
                    ++i;
                    if (par) { if (is(")")) ++i; else err = true; }
                    return d;
                }
                ++i;
                return 0; // identificador nao definido vale 0
            }
            err = true;
            ++i;
            return 0;
        }
        int64_t bin(int prec) {
            int64_t l = primary();
            for (;;) {
                const Tok& t = peek();
                if (t.t != T::OP) return l;
                struct P { const char* op; int p; };
                static constexpr P PS[] = {{"||", 1}, {"&&", 2}, {"|", 3}, {"^", 4}, {"&", 5}, {"==", 6}, {"!=", 6}, {"<", 7}, {">", 7}, {"<=", 7}, {">=", 7}, {"<<", 8}, {">>", 8}, {"+", 9}, {"-", 9}, {"*", 10}, {"/", 10}, {"%", 10}};
                int p = -1;
                const char* op = nullptr;
                for (const P& q : PS) if (tok_is(t, q.op)) { p = q.p; op = q.op; break; }
                if (p < prec || p < 0) return l;
                ++i;
                int64_t r = bin(p + 1);
                if (kstd::streq(op, "||")) l = l || r; else if (kstd::streq(op, "&&")) l = l && r; else if (kstd::streq(op, "|")) l |= r;
                else if (kstd::streq(op, "^")) l ^= r; else if (kstd::streq(op, "&")) l &= r; else if (kstd::streq(op, "==")) l = l == r;
                else if (kstd::streq(op, "!=")) l = l != r; else if (kstd::streq(op, "<")) l = l < r; else if (kstd::streq(op, ">")) l = l > r;
                else if (kstd::streq(op, "<=")) l = l <= r; else if (kstd::streq(op, ">=")) l = l >= r; else if (kstd::streq(op, "<<")) l = static_cast<int64_t>(static_cast<uint64_t>(l) << (r & 63));
                else if (kstd::streq(op, ">>")) l >>= (r & 63); else if (kstd::streq(op, "+")) l = static_cast<int64_t>(static_cast<uint64_t>(l) + static_cast<uint64_t>(r));
                else if (kstd::streq(op, "-")) l = static_cast<int64_t>(static_cast<uint64_t>(l) - static_cast<uint64_t>(r)); else if (kstd::streq(op, "*")) l = static_cast<int64_t>(static_cast<uint64_t>(l) * static_cast<uint64_t>(r));
                else if (kstd::streq(op, "/")) { if (!r) { err = true; return 0; } l /= r; } else if (kstd::streq(op, "%")) { if (!r) { err = true; return 0; } l %= r; }
            }
        }
        int64_t expr() {
            int64_t c = bin(1);
            if (is("?")) { ++i; int64_t a = expr(); if (is(":")) ++i; else err = true; int64_t b = expr(); return c ? a : b; }
            return c;
        }
    };

    // expande macros num trecho de linha (#if) — usa a mesma maquinaria
    bool eval_if(kvec<Tok>& line_toks, bool& result) {
        // substitui macros (exceto apos defined)
        kvec<Tok> ex;
        for (size_t i = 0; i < line_toks.size; ++i) {
            const Tok& t = line_toks[i];
            if (tok_is(t, "defined")) {
                ex.push(t);
                if (i + 1 < line_toks.size && tok_is(line_toks[i + 1], "(")) { ex.push(line_toks[++i]); if (i + 1 < line_toks.size) ex.push(line_toks[++i]); if (i + 1 < line_toks.size) ex.push(line_toks[++i]); }
                else if (i + 1 < line_toks.size) ex.push(line_toks[++i]);
                continue;
            }
            Macro* m = find_macro(t);
            if (m && !m->fn) { for (size_t k = 0; k < m->body.size; ++k) { Macro* m2 = find_macro(m->body[k]); if (m2 && !m2->fn && m2 != m) for (size_t j = 0; j < m2->body.size; ++j) ex.push(m2->body[j]); else ex.push(m->body[k]); } continue; }
            ex.push(t);
        }
        Tok end{}; end.t = T::END; ex.push(end);
        CondEval ce{this, &ex, 0};
        int64_t v = ce.expr();
        bool err = ce.err || ex[ce.i < ex.size ? ce.i : ex.size - 1].t != T::END;
        ex.release();
        result = v != 0;
        return !err;
    }

    // ------- expansao de macros
    bool expand(Macro* m, kvec<Tok>& src, size_t& i, kvec<Tok>& dst, int depth, const Tok& site) {
        if (depth > 64) { fail("expansao de macro recursiva", site.line); return false; }
        kvec<kvec<Tok>> args;
        if (m->fn) {
            if (i >= src.size || !tok_is(src[i], "(")) { dst.push(site); return true; } // nome sem ( nao expande
            ++i;
            int lvl = 0;
            kvec<Tok> cur;
            while (i < src.size && src[i].t != T::END) {
                const Tok& t = src[i];
                if (tok_is(t, "(")) ++lvl;
                if (tok_is(t, ")")) { if (lvl == 0) break; --lvl; }
                if (tok_is(t, ",") && lvl == 0) { args.push(cur); cur = kvec<Tok>(); ++i; continue; }
                cur.push(t);
                ++i;
            }
            if (i >= src.size || src[i].t == T::END) { fail("chamada de macro sem ')'", site.line); cur.release(); for (size_t k = 0; k < args.size; ++k) args[k].release(); args.release(); return false; }
            ++i;
            if (cur.size || args.size || m->params.size) args.push(cur); else cur.release();
            if (args.size != m->params.size) { fail("numero de argumentos de macro incorreto", site.line); for (size_t k = 0; k < args.size; ++k) args[k].release(); args.release(); return false; }
        }
        // substitui parametros e re-expande
        kvec<Tok> body;
        for (size_t k = 0; k < m->body.size; ++k) {
            const Tok& b = m->body[k];
            if (m->fn && tok_is(b, "#") && k + 1 < m->body.size) { // stringize
                int pi = param_index(m, m->body[k + 1]);
                if (pi >= 0) {
                    kbuf s;
                    for (size_t j = 0; j < args[static_cast<size_t>(pi)].size; ++j) { if (j) s.push(' '); const Tok& a = args[static_cast<size_t>(pi)][j]; s.append(a.p, a.len); }
                    char* st = static_cast<char*>(kmalloc(s.size + 1)); memcpy(st, s.c_str(), s.size + 1); strings.push(st);
                    Tok t = site; t.t = T::STR; t.p = st; t.len = static_cast<uint32_t>(s.size); t.bol = false;
                    body.push(t);
                    s.release();
                    ++k;
                    continue;
                }
            }
            if (tok_is(b, "##") && body.size && k + 1 < m->body.size) { // concatenacao de identificadores
                Tok lhs = body.back();
                const Tok& nb = m->body[++k];
                int pi = m->fn ? param_index(m, nb) : -1;
                Tok rhs = (pi >= 0 && args[static_cast<size_t>(pi)].size) ? args[static_cast<size_t>(pi)][0] : nb;
                kbuf s; s.append(lhs.p, lhs.len); s.append(rhs.p, rhs.len);
                char* st = static_cast<char*>(kmalloc(s.size + 1)); memcpy(st, s.c_str(), s.size + 1); strings.push(st);
                kvec<Tok> rl;
                lex_text(st, s.size, lhs.file, rl);
                body.size--;
                for (size_t j = 0; j < rl.size; ++j) if (rl[j].t != T::END) { rl[j].line = site.line; body.push(rl[j]); }
                rl.release();
                s.release();
                continue;
            }
            int pi = m->fn ? param_index(m, b) : -1;
            if (pi >= 0) { for (size_t j = 0; j < args[static_cast<size_t>(pi)].size; ++j) body.push(args[static_cast<size_t>(pi)][j]); continue; }
            body.push(b);
        }
        Tok end{}; end.t = T::END; body.push(end);
        // marca o macro como em expansao para evitar recursao infinita
        char saved = m->name[0];
        m->name[0] = '\x01';
        size_t j = 0;
        bool ok = true;
        while (ok && j < body.size && body[j].t != T::END) {
            Tok t = body[j++];
            t.line = site.line;
            t.file = site.file;
            Macro* mm = find_macro(t);
            if (mm) ok = expand(mm, body, j, dst, depth + 1, t);
            else dst.push(t);
        }
        m->name[0] = saved;
        body.release();
        for (size_t k = 0; k < args.size; ++k) args[k].release();
        args.release();
        return ok;
    }
    static int param_index(Macro* m, const Tok& t) {
        if (t.t != T::ID) return -1;
        for (size_t i = 0; i < m->params.size; ++i) if (m->params[i].len == t.len && !memcmp(m->params[i].p, t.p, t.len)) return static_cast<int>(i);
        return -1;
    }

    int find_include(const char* name, int dir) {
        int n = fs->resolve(name, dir);
        if (n >= 0 && !fs->node(n).is_dir) return n;
        n = fs->resolve(name, project_dir);
        if (n >= 0 && !fs->node(n).is_dir) return n;
        static constexpr const char* SUB[] = {"include", "src", "inc"};
        for (const char* s : SUB) {
            int d = fs->find_child(project_dir, s);
            if (d >= 0) { n = fs->resolve(name, d); if (n >= 0 && !fs->node(n).is_dir) return n; }
        }
        return -1;
    }

    bool run(kvec<Tok>& toks, int dir) {
        // pilha de condicionais: ativo / ja tomou ramo
        struct Cond { bool active; bool taken; bool parent_active; };
        Cond stack[64];
        int sp = 0;
        bool active = true;
        size_t i = 0;
        while (i < toks.size && toks[i].t != T::END && !diag->failed()) {
            Tok t = toks[i];
            if (t.bol && tok_is(t, "#")) {
                // coleta a linha da diretiva
                int line = t.line;
                ++i;
                kvec<Tok> ln;
                while (i < toks.size && toks[i].t != T::END && !(toks[i].bol)) ln.push(toks[i++]);
                const char* d = ln.size && ln[0].t == T::ID ? ln[0].p : "";
                uint32_t dl = ln.size ? ln[0].len : 0;
                auto dir_is = [&](const char* s) { return dl == kstd::strlen(s) && !memcmp(d, s, dl); };
                if (dir_is("ifdef") || dir_is("ifndef")) {
                    if (sp >= 63) { fail("#if aninhado demais", line); ln.release(); return false; }
                    bool def = ln.size > 1 && find_macro(ln[1]);
                    bool c = dir_is("ifdef") ? def : !def;
                    stack[sp++] = {active && c, c, active};
                    active = active && c;
                } else if (dir_is("if")) {
                    if (sp >= 63) { fail("#if aninhado demais", line); ln.release(); return false; }
                    bool c = false;
                    if (active) { kvec<Tok> rest; for (size_t k = 1; k < ln.size; ++k) rest.push(ln[k]); bool ok = eval_if(rest, c); rest.release(); if (!ok) { fail("expressao #if invalida", line); ln.release(); return false; } }
                    stack[sp++] = {active && c, c, active};
                    active = active && c;
                } else if (dir_is("elif")) {
                    if (!sp) { fail("#elif sem #if", line); ln.release(); return false; }
                    Cond& cd = stack[sp - 1];
                    bool c = false;
                    if (cd.parent_active && !cd.taken) { kvec<Tok> rest; for (size_t k = 1; k < ln.size; ++k) rest.push(ln[k]); bool ok = eval_if(rest, c); rest.release(); if (!ok) { fail("expressao #elif invalida", line); ln.release(); return false; } }
                    active = cd.parent_active && !cd.taken && c;
                    if (c) cd.taken = true;
                    cd.active = active;
                } else if (dir_is("else")) {
                    if (!sp) { fail("#else sem #if", line); ln.release(); return false; }
                    Cond& cd = stack[sp - 1];
                    active = cd.parent_active && !cd.taken;
                    cd.taken = true;
                    cd.active = active;
                } else if (dir_is("endif")) {
                    if (!sp) { fail("#endif sem #if", line); ln.release(); return false; }
                    active = stack[--sp].parent_active;
                } else if (!active) {
                    // ignorado
                } else if (dir_is("define")) {
                    if (ln.size < 2 || ln[1].t != T::ID) { fail("#define invalido", line); ln.release(); return false; }
                    Macro m{};
                    size_t nl = ln[1].len < 63 ? ln[1].len : 63;
                    memcpy(m.name, ln[1].p, nl);
                    m.name[nl] = 0;
                    size_t k = 2;
                    // macro funcao: '(' imediatamente apos o nome
                    if (ln.size > 2 && tok_is(ln[2], "(") && ln[2].p == ln[1].p + ln[1].len) {
                        m.fn = true;
                        k = 3;
                        while (k < ln.size && !tok_is(ln[k], ")")) { if (ln[k].t == T::ID) m.params.push(ln[k]); else if (tok_is(ln[k], "...")) { Tok va = ln[k]; va.t = T::ID; va.p = "__VA_ARGS__"; va.len = 11; m.params.push(va); } ++k; }
                        ++k;
                    }
                    for (; k < ln.size; ++k) m.body.push(ln[k]);
                    add_macro(m);
                } else if (dir_is("undef")) {
                    if (ln.size > 1) undef(ln[1]);
                } else if (dir_is("include")) {
                    if (ln.size > 1 && ln[1].t == T::STR) {
                        int inc = find_include(ln[1].p, dir);
                        if (inc < 0) { char m[200] = "arquivo incluido nao encontrado: "; kstd::strcat_safe(m, ln[1].p, sizeof(m)); fail(m, line); ln.release(); return false; }
                        bool skip = false;
                        for (size_t k = 0; k < once_.size; ++k) if (once_[k] == inc) skip = true;
                        if (!skip && !process_file(inc)) { ln.release(); return false; }
                    }
                    // <sistema>: o runtime embutido ja declara stdio/stdlib/string/iostream
                } else if (dir_is("pragma")) {
                    if (ln.size > 1 && tok_is(ln[1], "once")) once_.push(cur_node_);
                } else if (dir_is("error")) {
                    fail("#error encontrado no fonte", line); ln.release(); return false;
                }
                // #line, #warning e outras: ignoradas
                ln.release();
                continue;
            }
            ++i;
            if (!active) continue;
            Macro* m = find_macro(t);
            if (m) { if (!expand(m, toks, i, out, 0, t)) return false; continue; }
            out.push(t);
        }
        if (sp && !diag->failed()) { fail("#if sem #endif", 0); return false; }
        return !diag->failed();
    }
};
} // namespace forge::cc

