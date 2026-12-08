#pragma once
#include "../vfs.hpp"
#include "../kmath.hpp"
#include "../audio/decoder.hpp" // placement new freestanding
#include "dtoa.hpp"

// GiraForge — motor de scripts: lexer (Python com INDENT/DEDENT e JavaScript),
// parser que gera AST, compilador AST -> bytecode e maquina virtual de pilha.
// Subconjunto suportado: numeros, strings, listas, dicionarios, funcoes,
// closures (captura por valor), classes (Python e JS, inclusive getters JS),
// if/elif/else, while, for-in/of, for(;;), break/continue, compreensao de lista,
// f-strings / template literals, desestruturacao, modulos (import/require) e
// a biblioteca essencial (print/console.log, len, range, sorted, map/filter...).
namespace forge {

enum class Lang : uint8_t { PYTHON, JS };

// ------------------------------------------------------------------ valores
enum class VT : uint8_t { NONE, UNDEF, BOOL, INT, FLOAT, STR, LIST, DICT, FUNC, NATIVE, CLASS, INSTANCE, MODULE, BOUND, ITER, RANGE, SUPER };

struct Obj;
struct Value {
    VT t = VT::NONE;
    union { int64_t i; double f; Obj* o; };
    Value() : i(0) {}
};
inline Value V_none() { return Value(); }
inline Value V_undef() { Value v; v.t = VT::UNDEF; return v; }
inline Value V_bool(bool b) { Value v; v.t = VT::BOOL; v.i = b; return v; }
inline Value V_int(int64_t x) { Value v; v.t = VT::INT; v.i = x; return v; }
inline Value V_float(double x) { Value v; v.t = VT::FLOAT; v.f = x; return v; }

class Vm;
using NativeFn = bool (*)(Vm&, Value self, Value* args, int argc, Value& out);

struct Code;
struct Obj {
    VT t;
    kbuf s;                        // STR, nome (FUNC/CLASS/MODULE)
    kvec<Value> items;             // LIST; DICT: chaves pares/valores impares; FUNC: capturas
    Code* code = nullptr;          // FUNC
    Obj* globals = nullptr;        // FUNC/MODULE: dicionario de globais
    Obj* cls = nullptr;            // INSTANCE: classe; CLASS: base
    Obj* attrs = nullptr;          // INSTANCE/CLASS/MODULE: dicionario
    Value self;                    // BOUND / NATIVE ligado
    Value fn;                      // BOUND
    NativeFn native = nullptr;
    bool tuple = false;            // LIST imutavel do Python (repr com parenteses)
};

// ------------------------------------------------------------------ lexer
enum class Tok : uint8_t { END, NAME, NUM, STR, FSTR, OP, NEWLINE, INDENT, DEDENT };
struct Token { Tok t; const char* p; uint32_t len; int line; double num; bool is_float; };

class Lexer {
public:
    bool run(const char* src, Lang lang, kvec<Token>& out, const char*& err, int& err_line) {
        const char* p = src;
        int line = 1, depth = 0;
        int indents[64] = {0};
        int ni = 1;
        bool at_line_start = true;
        while (true) {
            if (lang == Lang::PYTHON && at_line_start && depth == 0) {
                int col = 0;
                const char* q = p;
                while (*q == ' ' || *q == '\t') { col += *q == '\t' ? 8 : 1; ++q; }
                if (*q == '\n' || *q == '#' || *q == '\r') { // linha vazia/comentario
                    while (*q && *q != '\n') ++q;
                    if (!*q) { p = q; break; }
                    p = q + 1; ++line; continue;
                }
                if (!*q) { p = q; break; }
                if (col > indents[ni - 1]) { if (ni >= 63) { err = "indentacao profunda demais"; err_line = line; return false; } indents[ni++] = col; out.push({Tok::INDENT, q, 0, line, 0, false}); }
                while (col < indents[ni - 1]) { --ni; out.push({Tok::DEDENT, q, 0, line, 0, false}); }
                if (col != indents[ni - 1]) { err = "indentacao inconsistente"; err_line = line; return false; }
                p = q;
                at_line_start = false;
            }
            char c = *p;
            if (!c) break;
            if (c == '\n') {
                ++line; ++p;
                if (depth == 0) { if (!out.size || out.back().t != Tok::NEWLINE) out.push({Tok::NEWLINE, p, 0, line - 1, 0, false}); at_line_start = true; }
                continue;
            }
            if (c == ' ' || c == '\t' || c == '\r') { ++p; continue; }
            if (c == '\\' && p[1] == '\n') { p += 2; ++line; continue; }
            if (lang == Lang::PYTHON && c == '#') { while (*p && *p != '\n') ++p; continue; }
            if (lang == Lang::JS && c == '/' && p[1] == '/') { while (*p && *p != '\n') ++p; continue; }
            if (lang == Lang::JS && c == '/' && p[1] == '*') { p += 2; while (*p && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') ++line; ++p; } if (*p) p += 2; continue; }
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || static_cast<uint8_t>(c) >= 0x80) {
                // f-string Python
                if (lang == Lang::PYTHON && (c == 'f' || c == 'F') && (p[1] == '"' || p[1] == '\'')) {
                    const char* s = p + 1;
                    if (!string(s, out, line, Tok::FSTR, err)) { err_line = line; return false; }
                    p = s;
                    continue;
                }
                const char* s = p;
                while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '$' || static_cast<uint8_t>(*p) >= 0x80) ++p;
                out.push({Tok::NAME, s, static_cast<uint32_t>(p - s), line, 0, false});
                continue;
            }
            if ((c >= '0' && c <= '9') || (c == '.' && p[1] >= '0' && p[1] <= '9')) {
                const char* s = p;
                double v = 0;
                bool fl = false;
                if (c == '0' && (p[1] == 'x' || p[1] == 'X')) {
                    p += 2;
                    while (true) { char h = *p; int d = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10 : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : (h == '_' ? -2 : -1); if (d == -1) break; if (d >= 0) v = v * 16 + d; ++p; }
                } else {
                    while ((*p >= '0' && *p <= '9') || *p == '_') { if (*p != '_') v = v * 10 + (*p - '0'); ++p; }
                    if (*p == '.' && p[1] != '.') { fl = true; ++p; double scale = 0.1; while (*p >= '0' && *p <= '9') { v += (*p - '0') * scale; scale *= 0.1; ++p; } }
                    if (*p == 'e' || *p == 'E') { fl = true; ++p; int sg = 1; if (*p == '-') { sg = -1; ++p; } else if (*p == '+') ++p; int e = 0; while (*p >= '0' && *p <= '9') e = e * 10 + (*p++ - '0'); v *= kmath::pow(10.0, sg * e); }
                }
                out.push({Tok::NUM, s, static_cast<uint32_t>(p - s), line, v, fl});
                continue;
            }
            if (c == '"' || c == '\'' || (lang == Lang::JS && c == '`')) {
                if (!string(p, out, line, c == '`' ? Tok::FSTR : Tok::STR, err)) { err_line = line; return false; }
                continue;
            }
            static constexpr const char* OPS[] = {"**=", "//=", "===", "!==", ">>>", "...", "**", "//", "==", "!=", "<=", ">=", "&&", "||", "+=", "-=", "*=", "/=", "%=", "++", "--", "=>", "<<", ">>", "->", "??"};
            bool matched = false;
            for (const char* op : OPS) {
                size_t l = kstd::strlen(op);
                if (memcmp(p, op, l) == 0) { out.push({Tok::OP, p, static_cast<uint32_t>(l), line, 0, false}); p += l; matched = true; break; }
            }
            if (matched) continue;
            if (c == '(' || c == '[' || (c == '{' && lang == Lang::PYTHON)) ++depth;
            if (c == ')' || c == ']' || (c == '}' && lang == Lang::PYTHON)) { if (depth > 0) --depth; }
            if (memchr_c("+-*/%<>=!&|^~.,:;()[]{}?@", c)) { out.push({Tok::OP, p, 1, line, 0, false}); ++p; continue; }
            err = "caractere inesperado";
            err_line = line;
            return false;
        }
        if (lang == Lang::PYTHON) {
            if (!out.size || out.back().t != Tok::NEWLINE) out.push({Tok::NEWLINE, p, 0, line, 0, false});
            while (ni > 1) { --ni; out.push({Tok::DEDENT, p, 0, line, 0, false}); }
        }
        out.push({Tok::END, p, 0, line, 0, false});
        return true;
    }

private:
    static bool memchr_c(const char* s, char c) { for (; *s; ++s) if (*s == c) return true; return false; }
    bool string(const char*& p, kvec<Token>& out, int& line, Tok kind, const char*& err) {
        char q = *p;
        bool triple = (q == '"' || q == '\'') && p[1] == q && p[2] == q;
        const char* s = p + (triple ? 3 : 1);
        const char* e = s;
        while (*e) {
            if (*e == '\\' && e[1]) { if (e[1] == '\n') ++line; e += 2; continue; }
            if (*e == '\n') { if (!triple && q != '`') { err = "string sem fechamento"; return false; } ++line; }
            if (triple ? (e[0] == q && e[1] == q && e[2] == q) : *e == q) break;
            ++e;
        }
        if (!*e) { err = "string sem fechamento"; return false; }
        out.push({kind, s, static_cast<uint32_t>(e - s), line, 0, false});
        p = e + (triple ? 3 : 1);
        return true;
    }
};

// ------------------------------------------------------------------ AST
enum class N : uint8_t {
    NUM, STR, FSTR, NAME, NONE, UNDEF, TRUE_, FALSE_, LIST, DICT, INDEX, SLICE, ATTR, CALL, NEW, UNARY, BINARY, AND, OR,
    TERNARY, FUNC, LISTCOMP, ASSIGN, AUGASSIGN, INCDEC, EXPR, IF, WHILE, FOR_IN, FOR_C, CLASS, RETURN, BREAK, CONTINUE,
    BLOCK, IMPORT, FROM_IMPORT, PASS, TUPLE, DESTRUCT, KWARG, METHOD_GET, SPREAD
};

struct Node {
    N k;
    int line;
    const char* s;     // nome/texto/operador
    uint32_t slen;
    double num;
    bool is_float;
    kvec<Node*> kids;
};

// ------------------------------------------------------------------ bytecode
enum Op : uint8_t {
    O_CONST, O_NONE, O_UNDEF, O_TRUE, O_FALSE, O_POP, O_DUP, O_DUP2, O_ROT3,
    O_LOAD_LOCAL, O_STORE_LOCAL, O_LOAD_GLOBAL, O_STORE_GLOBAL, O_LOAD_CAPT,
    O_LOAD_ATTR, O_STORE_ATTR, O_LOAD_INDEX, O_STORE_INDEX, O_SLICE,
    O_BINOP, O_UNOP, O_JUMP, O_JUMP_IF_FALSE, O_JF_KEEP, O_JT_KEEP,
    O_CALL, O_CALL_METHOD, O_NEW, O_RETURN, O_BUILD_LIST, O_BUILD_DICT, O_LIST_APPEND,
    O_GET_ITER, O_FOR_ITER, O_MAKE_FUNC, O_MAKE_CLASS, O_IMPORT, O_BUILD_STR, O_UNPACK, O_DEFAULT, O_SUPER, O_BUILD_TUPLE, O_LIST_PUSH, O_LIST_EXTEND
};

enum BinOp : uint16_t { B_BAD, B_ADD, B_SUB, B_MUL, B_DIV, B_MOD, B_FLOORDIV, B_POW, B_EQ, B_NE, B_SEQ, B_SNE, B_LT, B_LE, B_GT, B_GE,
                        B_IN, B_NOTIN, B_AND, B_OR, B_XOR, B_SHL, B_SHR, B_USHR };
inline uint16_t binop_id(const char* s, uint32_t n) {
    static constexpr const char* NAMES[] = {"", "+", "-", "*", "/", "%", "//", "**", "==", "!=", "===", "!==", "<", "<=", ">", ">=", "in", "notin", "&", "|", "^", "<<", ">>", ">>>"};
    for (uint16_t i = 1; i < sizeof(NAMES) / sizeof(NAMES[0]); ++i) if (kstd::strlen(NAMES[i]) == n && !memcmp(NAMES[i], s, n)) return i;
    return B_BAD;
}

struct Code {
    kvec<uint8_t> bc;
    kvec<Value> consts;
    kvec<int> lines;          // linha por byte de bytecode
    kvec<Code*> children;
    int nlocals = 0, nparams = 0;
    bool has_this = false;    // funcoes JS recebem `this` oculto
    bool is_getter = false;
    kbuf name;
    kvec<const char*> local_names;  // ponteiros para o fonte (nomes)
    kvec<uint32_t> local_lens;
    kvec<int> capt_src;       // capturas: indice do local na funcao externa
};

class Vm;

// ------------------------------------------------------------------ parser
class Parser {
public:
    Lang lang = Lang::PYTHON;
    const char* err = nullptr;
    int err_line = 0;
    kvec<Node*>* pool = nullptr;

    Node* parse_module(kvec<Token>& toks) {
        t_ = &toks; i_ = 0;
        Node* blk = mk(N::BLOCK);
        skip_nl();
        while (!err && peek().t != Tok::END) { Node* s = statement(); if (s) blk->kids.push(s); skip_nl(); }
        return err ? nullptr : blk;
    }

private:
    kvec<Token>* t_ = nullptr;
    size_t i_ = 0;

    const Token& peek(size_t k = 0) const { size_t j = i_ + k; return (*t_)[j < t_->size ? j : t_->size - 1]; }
    Token next() { Token t = peek(); if (i_ < t_->size - 1) ++i_; return t; }
    bool is_op(const char* o, size_t k = 0) const { const Token& t = peek(k); return t.t == Tok::OP && t.len == kstd::strlen(o) && !memcmp(t.p, o, t.len); }
    bool is_kw(const char* w, size_t k = 0) const { const Token& t = peek(k); return t.t == Tok::NAME && t.len == kstd::strlen(w) && !memcmp(t.p, w, t.len); }
    bool accept_op(const char* o) { if (is_op(o)) { next(); return true; } return false; }
    bool accept_kw(const char* w) { if (is_kw(w)) { next(); return true; } return false; }
    void expect_op(const char* o) { if (!accept_op(o)) fail(o[0] == ')' ? "esperado ')'" : (o[0] == ':' ? "esperado ':'" : (o[0] == ']' ? "esperado ']'" : (o[0] == '}' ? "esperado '}'" : "simbolo esperado")))); }
    void fail(const char* m) { if (!err) { err = m; err_line = peek().line; if (i_ > 0) { const Token& pv = (*t_)[i_ - 1]; if (pv.line < err_line && pv.t != Tok::NEWLINE && pv.t != Tok::INDENT && pv.t != Tok::DEDENT) err_line = pv.line; } } }
    void skip_nl() { while (peek().t == Tok::NEWLINE || (lang == Lang::JS && is_op(";"))) next(); }
    void end_stmt() {
        if (lang == Lang::JS) { if (!accept_op(";")) { if (peek().t == Tok::NEWLINE) next(); else if (!is_op("}") && peek().t != Tok::END) fail("esperado ';'"); } }
        else { if (peek().t == Tok::NEWLINE) next(); else if (!is_op(";") && peek().t != Tok::END && peek().t != Tok::DEDENT) fail("fim de linha esperado"); else accept_op(";"); }
    }

    Node* mk(N k, const Token* t = nullptr) {
        Node* n = static_cast<Node*>(kmalloc(sizeof(Node)));
        if (!n) { fail("sem memoria"); static Node dummy{}; return &dummy; }
        new (n) Node();
        n->k = k;
        n->line = t ? t->line : peek().line;
        if (t) { n->s = t->p; n->slen = t->len; n->num = t->num; n->is_float = t->is_float; }
        pool->push(n);
        return n;
    }
    Node* mk2(N k, Node* a, Node* b, const Token* t = nullptr) { Node* n = mk(k, t); n->kids.push(a); n->kids.push(b); return n; }

    // ---------------- comandos ----------------
    Node* block() {
        if (lang == Lang::PYTHON) {
            expect_op(":");
            Node* b = mk(N::BLOCK);
            if (peek().t != Tok::NEWLINE) { Node* s = simple_statement(); if (s) b->kids.push(s); return b; }
            next();
            if (peek().t != Tok::INDENT) { fail("bloco indentado esperado"); return b; }
            next();
            while (!err && peek().t != Tok::DEDENT && peek().t != Tok::END) { Node* s = statement(); if (s) b->kids.push(s); while (peek().t == Tok::NEWLINE) next(); }
            if (peek().t == Tok::DEDENT) next();
            return b;
        }
        if (accept_op("{")) {
            Node* b = mk(N::BLOCK);
            skip_nl();
            while (!err && !is_op("}") && peek().t != Tok::END) { Node* s = statement(); if (s) b->kids.push(s); skip_nl(); }
            expect_op("}");
            return b;
        }
        Node* b = mk(N::BLOCK);
        skip_nl();
        Node* s = statement();
        if (s) b->kids.push(s);
        return b;
    }

    Node* statement() {
        if (err) return nullptr;
        const Token& t = peek();
        if (t.t == Tok::NAME) {
            if (is_kw("if")) return if_stmt();
            if (is_kw("while")) { Token k = next(); Node* n = mk(N::WHILE, &k); n->kids.push(cond_expr()); n->kids.push(block()); return n; }
            if (is_kw("for")) return for_stmt();
            if (is_kw("def") || (lang == Lang::JS && is_kw("function") && peek(1).t == Tok::NAME)) return func_def();
            if (is_kw("class")) return class_def();
            if (lang == Lang::JS && is_op("{", 0) == false && is_kw("return") == false && false) return nullptr;
        }
        if (lang == Lang::JS && is_op("{")) return block();
        return simple_statement();
    }

    Node* cond_expr() {
        if (lang == Lang::JS) { expect_op("("); Node* e = expr(); expect_op(")"); return e; }
        return expr();
    }

    Node* if_stmt() {
        Token k = next();
        Node* n = mk(N::IF, &k);
        n->kids.push(cond_expr());
        n->kids.push(block());
        if (lang == Lang::PYTHON) {
            while (peek().t == Tok::NEWLINE) next();
            if (is_kw("elif")) { Node* e = mk(N::BLOCK); e->kids.push(if_stmt()); n->kids.push(e); }
            else if (accept_kw("else")) n->kids.push(block());
        } else {
            size_t save = i_;
            skip_nl();
            if (accept_kw("else")) n->kids.push(block());
            else i_ = save;
        }
        return n;
    }

    Node* for_stmt() {
        Token k = next();
        if (lang == Lang::JS) {
            expect_op("(");
            // for (const x of arr) / for (let i = 0; ...)
            size_t save = i_;
            accept_kw("const") || accept_kw("let") || accept_kw("var");
            if (peek().t == Tok::NAME && (is_kw("of", 1) || is_kw("in", 1))) {
                Token v = next();
                bool of = is_kw("of");
                next();
                Node* it = expr();
                expect_op(")");
                Node* n = mk(N::FOR_IN, &k);
                Node* var = mk(N::NAME, &v);
                if (!of) { Node* keys = mk(N::CALL); Node* f = mk(N::NAME); f->s = "Object.keys"; f->slen = 11; keys->kids.push(f); keys->kids.push(it); it = keys; }
                n->kids.push(var); n->kids.push(it); n->kids.push(block());
                return n;
            }
            i_ = save;
            Node* n = mk(N::FOR_C, &k);
            n->kids.push(is_op(";") ? mk(N::PASS) : simple_statement_noend());
            expect_op(";");
            n->kids.push(is_op(";") ? mk(N::TRUE_) : expr());
            expect_op(";");
            n->kids.push(is_op(")") ? mk(N::PASS) : simple_statement_noend());
            expect_op(")");
            n->kids.push(block());
            return n;
        }
        Node* n = mk(N::FOR_IN, &k);
        Node* target = target_list();
        if (!accept_kw("in")) fail("esperado 'in'");
        n->kids.push(target);
        n->kids.push(expr_list());
        n->kids.push(block());
        return n;
    }

    Node* target_list() {
        Token first = next();
        if (first.t != Tok::NAME) { fail("nome esperado"); return mk(N::PASS); }
        Node* a = mk(N::NAME, &first);
        if (!is_op(",")) return a;
        Node* tup = mk(N::TUPLE);
        tup->kids.push(a);
        while (accept_op(",")) { Token t = next(); tup->kids.push(mk(N::NAME, &t)); }
        return tup;
    }

    Node* params(Node* fn) {
        expect_op("(");
        while (!err && !is_op(")")) {
            Token p = next();
            if (p.t != Tok::NAME) { fail("parametro esperado"); break; }
            fn->kids.push(mk(N::NAME, &p));
            if (accept_op("=")) fn->kids.back()->kids.push(expr()); // valor padrao
            if (!accept_op(",")) break;
        }
        expect_op(")");
        return fn;
    }

    Node* func_def(bool is_method = false, bool getter = false) {
        Token k = is_method ? peek() : next();
        Token name = next();
        Node* fn = mk(N::FUNC, &name);
        fn->is_float = getter;  // marca getter JS
        Node* plist = mk(N::BLOCK);
        params(plist);
        fn->kids.push(plist);
        if (lang == Lang::PYTHON && accept_op("->")) expr();
        fn->kids.push(block());
        (void)k;
        return fn;
    }

    Node* class_def() {
        Token k = next();
        Token name = next();
        Node* c = mk(N::CLASS, &name);
        Node* base = nullptr;
        if (lang == Lang::PYTHON && accept_op("(")) { if (!is_op(")")) base = expr(); expect_op(")"); }
        if (lang == Lang::JS && accept_kw("extends")) base = postfix();
        c->kids.push(base ? base : mk(N::NONE));
        Node* body = mk(N::BLOCK);
        if (lang == Lang::PYTHON) {
            Node* b = block();
            for (size_t i = 0; i < b->kids.size; ++i) if (b->kids[i]->k == N::FUNC) body->kids.push(b->kids[i]);
        } else {
            expect_op("{");
            skip_nl();
            while (!err && !is_op("}")) {
                bool getter = false;
                if (is_kw("get") && peek(1).t == Tok::NAME && !is_op("(", 1)) { next(); getter = true; }
                if (is_kw("static")) next();
                body->kids.push(func_def(true, getter));
                skip_nl();
            }
            expect_op("}");
        }
        c->kids.push(body);
        (void)k;
        return c;
    }

    Node* simple_statement() { Node* n = simple_statement_noend(); if (!err) end_stmt(); return n; }

    Node* simple_statement_noend() {
        const Token& t = peek();
        if (t.t == Tok::NAME) {
            if (accept_kw("pass")) return mk(N::PASS);
            if (is_kw("return")) {
                Token k = next();
                Node* n = mk(N::RETURN, &k);
                if (peek().t != Tok::NEWLINE && !is_op(";") && !is_op("}") && peek().t != Tok::END && peek().t != Tok::DEDENT) n->kids.push(expr_list());
                return n;
            }
            if (accept_kw("break")) return mk(N::BREAK);
            if (accept_kw("continue")) return mk(N::CONTINUE);
            if (lang == Lang::PYTHON && (is_kw("global") || is_kw("nonlocal"))) { next(); while (peek().t == Tok::NAME || is_op(",")) next(); return mk(N::PASS); }
            if (lang == Lang::PYTHON && is_kw("import")) {
                Token k = next();
                Token mod = next();
                Node* n = mk(N::IMPORT, &k);
                Node* m = mk(N::NAME, &mod);
                n->kids.push(m);
                if (accept_kw("as")) { Token al = next(); n->kids.push(mk(N::NAME, &al)); } else n->kids.push(m);
                return n;
            }
            if (lang == Lang::PYTHON && is_kw("from")) {
                Token k = next();
                Token mod = next();
                Node* n = mk(N::FROM_IMPORT, &k);
                n->kids.push(mk(N::NAME, &mod));
                if (!accept_kw("import")) fail("esperado 'import'");
                accept_op("(");
                while (peek().t == Tok::NAME) { Token nm = next(); n->kids.push(mk(N::NAME, &nm)); if (!accept_op(",")) break; }
                accept_op(")");
                return n;
            }
            if (lang == Lang::JS && (is_kw("const") || is_kw("let") || is_kw("var"))) {
                next();
                if (is_op("{") || is_op("[")) { // desestruturacao
                    bool obj = is_op("{");
                    next();
                    Node* d = mk(N::DESTRUCT);
                    d->is_float = obj;
                    while (peek().t == Tok::NAME) { Token nm = next(); d->kids.push(mk(N::NAME, &nm)); if (!accept_op(",")) break; }
                    expect_op(obj ? "}" : "]");
                    expect_op("=");
                    Node* v = expr();
                    d->kids.insert(0, v);
                    return d;
                }
                Node* first = nullptr;
                Node* blk = mk(N::BLOCK);
                do {
                    Token nm = next();
                    Node* target = mk(N::NAME, &nm);
                    Node* val = accept_op("=") ? expr() : mk(N::UNDEF);
                    Node* a = mk2(N::ASSIGN, target, val, &nm);
                    if (!first) first = a;
                    blk->kids.push(a);
                } while (accept_op(","));
                return blk->kids.size == 1 ? first : blk;
            }
        }
        Node* e = expr_list();
        if (is_op("=")) {
            Token k = next();
            Node* v = expr_list();
            while (is_op("=")) { next(); v = expr_list(); } // a = b = c (simplificado)
            return mk2(N::ASSIGN, e, v, &k);
        }
        static constexpr const char* AUG[] = {"+=", "-=", "*=", "/=", "%=", "//=", "**="};
        for (const char* o : AUG) {
            if (is_op(o)) {
                Token k = next();
                Node* v = expr();
                Node* n = mk2(N::AUGASSIGN, e, v, &k);
                n->slen = k.len - 1;
                return n;
            }
        }
        if (is_op("++") || is_op("--")) { Token k = next(); Node* n = mk(N::INCDEC, &k); n->kids.push(e); return n; }
        Node* n = mk(N::EXPR);
        n->kids.push(e);
        return n;
    }

    // ---------------- expressoes ----------------
    Node* expr_list() {
        Node* e = expr();
        if (lang == Lang::PYTHON && is_op(",")) {
            Node* tup = mk(N::TUPLE);
            tup->kids.push(e);
            while (accept_op(",")) { if (peek().t == Tok::NEWLINE || is_op("=") || is_op(")")) break; tup->kids.push(expr()); }
            return tup;
        }
        return e;
    }

    Node* expr() {
        if (lang == Lang::PYTHON && is_kw("lambda")) {
            Token k = next();
            Node* fn = mk(N::FUNC, &k);
            fn->s = "<lambda>"; fn->slen = 8;
            Node* plist = mk(N::BLOCK);
            while (peek().t == Tok::NAME) { Token p = next(); plist->kids.push(mk(N::NAME, &p)); if (!accept_op(",")) break; }
            expect_op(":");
            Node* body = mk(N::BLOCK);
            Node* r = mk(N::RETURN);
            r->kids.push(expr());
            body->kids.push(r);
            fn->kids.push(plist); fn->kids.push(body);
            return fn;
        }
        if (lang == Lang::JS) { Node* a = arrow(); if (a) return a; }
        Node* c = or_expr();
        if (lang == Lang::PYTHON && is_kw("if")) {
            Token k = next();
            Node* cond = or_expr();
            if (!accept_kw("else")) fail("esperado 'else'");
            Node* other = expr();
            Node* n = mk(N::TERNARY, &k);
            n->kids.push(cond); n->kids.push(c); n->kids.push(other);
            return n;
        }
        if (lang == Lang::JS && is_op("?")) {
            Token k = next();
            Node* a = expr();
            expect_op(":");
            Node* b = expr();
            Node* n = mk(N::TERNARY, &k);
            n->kids.push(c); n->kids.push(a); n->kids.push(b);
            return n;
        }
        return c;
    }

    // (a, b) => expr | x => {...}
    Node* arrow() {
        size_t save = i_;
        Node* plist = nullptr;
        if (peek().t == Tok::NAME && is_op("=>", 1)) {
            plist = mk(N::BLOCK);
            Token p = next();
            plist->kids.push(mk(N::NAME, &p));
        } else if (is_op("(")) {
            size_t j = 1;
            bool ok = true;
            while (!is_op(")", j)) { if (peek(j).t == Tok::NAME || is_op(",", j)) { ++j; continue; } ok = false; break; }
            if (!ok || !is_op("=>", j + 1)) return nullptr;
            next();
            plist = mk(N::BLOCK);
            while (peek().t == Tok::NAME) { Token p = next(); plist->kids.push(mk(N::NAME, &p)); if (!accept_op(",")) break; }
            expect_op(")");
        } else return nullptr;
        if (!accept_op("=>")) { i_ = save; return nullptr; }
        Node* fn = mk(N::FUNC);
        fn->s = "<arrow>"; fn->slen = 7;
        fn->kids.push(plist);
        if (is_op("{")) fn->kids.push(block());
        else { Node* body = mk(N::BLOCK); Node* r = mk(N::RETURN); r->kids.push(expr()); body->kids.push(r); fn->kids.push(body); }
        return fn;
    }

    Node* or_expr() {
        Node* a = and_expr();
        while (is_kw("or") || is_op("||") || is_op("??")) { Token k = next(); a = mk2(N::OR, a, and_expr(), &k); }
        return a;
    }
    Node* and_expr() {
        Node* a = not_expr();
        while (is_kw("and") || is_op("&&")) { Token k = next(); a = mk2(N::AND, a, not_expr(), &k); }
        return a;
    }
    Node* not_expr() {
        if (is_kw("not") || (lang == Lang::JS && is_op("!"))) { Token k = next(); Node* n = mk(N::UNARY, &k); n->s = "!"; n->slen = 1; n->kids.push(not_expr()); return n; }
        return comparison();
    }
    Node* comparison() {
        Node* a = bitor_expr();
        for (;;) {
            static constexpr const char* CMP[] = {"===", "!==", "==", "!=", "<=", ">=", "<", ">"};
            bool found = false;
            for (const char* o : CMP) if (is_op(o)) { Token k = next(); a = mk2(N::BINARY, a, bitor_expr(), &k); found = true; break; }
            if (found) continue;
            if (lang == Lang::PYTHON && is_kw("in")) { Token k = next(); a = mk2(N::BINARY, a, bitor_expr(), &k); continue; }
            if (lang == Lang::PYTHON && is_kw("not") && is_kw("in", 1)) { Token k = next(); next(); Node* n = mk2(N::BINARY, a, bitor_expr(), &k); n->s = "notin"; n->slen = 5; a = n; continue; }
            if (lang == Lang::PYTHON && is_kw("is")) { Token k = next(); bool neg = accept_kw("not"); Node* n = mk2(N::BINARY, a, bitor_expr(), &k); n->s = neg ? "!=" : "=="; n->slen = 2; a = n; continue; }
            break;
        }
        return a;
    }
    Node* bitor_expr() { Node* a = bitxor_expr(); while (is_op("|")) { Token k = next(); a = mk2(N::BINARY, a, bitxor_expr(), &k); } return a; }
    Node* bitxor_expr() { Node* a = bitand_expr(); while (is_op("^")) { Token k = next(); a = mk2(N::BINARY, a, bitand_expr(), &k); } return a; }
    Node* bitand_expr() { Node* a = shift_expr(); while (is_op("&")) { Token k = next(); a = mk2(N::BINARY, a, shift_expr(), &k); } return a; }
    Node* shift_expr() { Node* a = arith(); while (is_op("<<") || is_op(">>") || is_op(">>>")) { Token k = next(); a = mk2(N::BINARY, a, arith(), &k); } return a; }
    Node* arith() { Node* a = term(); while (is_op("+") || is_op("-")) { Token k = next(); a = mk2(N::BINARY, a, term(), &k); } return a; }
    Node* term() { Node* a = unary(); while (is_op("*") || is_op("/") || is_op("%") || is_op("//")) { Token k = next(); a = mk2(N::BINARY, a, unary(), &k); } return a; }
    Node* unary() {
        if (is_op("-") || is_op("+") || is_op("~")) { Token k = next(); Node* n = mk(N::UNARY, &k); n->kids.push(unary()); return n; }
        if (lang == Lang::JS && is_kw("typeof")) { Token k = next(); Node* n = mk(N::UNARY, &k); n->kids.push(unary()); return n; }
        if (lang == Lang::JS && (is_op("++") || is_op("--"))) { Token k = next(); Node* n = mk(N::INCDEC, &k); n->kids.push(unary()); return n; }
        return power();
    }
    Node* power() {
        Node* a = postfix();
        if (is_op("**")) { Token k = next(); return mk2(N::BINARY, a, unary(), &k); }
        return a;
    }
    Node* postfix() {
        Node* a = atom();
        for (;;) {
            if (is_op("(")) {
                Token k = next();
                Node* c = mk(N::CALL, &k);
                c->kids.push(a);
                while (!err && !is_op(")")) {
                    if (peek().t == Tok::NAME && is_op("=", 1) && lang == Lang::PYTHON) {
                        Token nm = next(); next();
                        Node* kw = mk(N::KWARG, &nm);
                        kw->kids.push(expr());
                        c->kids.push(kw);
                    } else c->kids.push(expr());
                    if (!accept_op(",")) break;
                }
                expect_op(")");
                a = c;
            } else if (is_op("[")) {
                Token k = next();
                Node* lo = is_op(":") ? mk(N::NONE) : expr();
                if (accept_op(":")) {
                    Node* hi = is_op("]") ? mk(N::NONE) : expr();
                    expect_op("]");
                    Node* s = mk(N::SLICE, &k);
                    s->kids.push(a); s->kids.push(lo); s->kids.push(hi);
                    a = s;
                } else { expect_op("]"); a = mk2(N::INDEX, a, lo, &k); }
            } else if (is_op(".")) {
                next();
                Token nm = next();
                if (nm.t != Tok::NAME) { fail("atributo esperado"); return a; }
                Node* n = mk(N::ATTR, &nm);
                n->kids.push(a);
                a = n;
            } else break;
        }
        return a;
    }
    Node* list_elem() {
        if (lang == Lang::JS && is_op("...")) { Token k = next(); Node* s = mk(N::SPREAD, &k); s->kids.push(expr()); return s; }
        return expr();
    }
    Node* atom() {
        Token t = next();
        switch (t.t) {
            case Tok::NUM: return mk(N::NUM, &t);
            case Tok::STR: {
                Node* n = mk(N::STR, &t);
                while (peek().t == Tok::STR && lang == Lang::PYTHON) { Token u = next(); Node* m = mk(N::STR, &u); n->kids.push(m); } // concatenacao implicita
                return n;
            }
            case Tok::FSTR: return mk(N::FSTR, &t);
            case Tok::NAME: {
                auto is = [&](const char* w) { return t.len == kstd::strlen(w) && !memcmp(t.p, w, t.len); };
                if (is("None") || is("null")) return mk(N::NONE, &t);
                if (is("undefined")) return mk(N::UNDEF, &t);
                if (is("True") || is("true")) return mk(N::TRUE_, &t);
                if (is("False") || is("false")) return mk(N::FALSE_, &t);
                if (lang == Lang::JS && is("new")) {
                    Node* callee = atom();
                    while (is_op(".")) { next(); Token nm = next(); Node* at = mk(N::ATTR, &nm); at->kids.push(callee); callee = at; }
                    Node* n = mk(N::NEW, &t);
                    n->kids.push(callee);
                    if (accept_op("(")) { while (!err && !is_op(")")) { n->kids.push(expr()); if (!accept_op(",")) break; } expect_op(")"); }
                    return n;
                }
                if (lang == Lang::JS && is("function")) {
                    Node* fn = mk(N::FUNC, &t);
                    if (peek().t == Tok::NAME) { Token nm = next(); fn->s = nm.p; fn->slen = nm.len; }
                    Node* plist = mk(N::BLOCK);
                    params(plist);
                    fn->kids.push(plist);
                    fn->kids.push(block());
                    return fn;
                }
                return mk(N::NAME, &t);
            }
            case Tok::OP:
                if (t.len == 1 && t.p[0] == '(') {
                    if (accept_op(")")) return mk(N::TUPLE, &t);
                    Node* e = expr();
                    if (lang == Lang::PYTHON && is_op(",")) {
                        Node* tup = mk(N::TUPLE, &t);
                        tup->kids.push(e);
                        while (accept_op(",")) { if (is_op(")")) break; tup->kids.push(expr()); }
                        e = tup;
                    }
                    expect_op(")");
                    return e;
                }
                if (t.len == 1 && t.p[0] == '[') {
                    Node* l = mk(N::LIST, &t);
                    skip_nl();
                    if (!is_op("]")) {
                        Node* first = list_elem();
                        if (lang == Lang::PYTHON && is_kw("for")) { // compreensao
                            Token k = next();
                            Node* comp = mk(N::LISTCOMP, &k);
                            Node* var = target_list();
                            if (!accept_kw("in")) fail("esperado 'in'");
                            Node* iter = or_expr();
                            Node* cond = accept_kw("if") ? or_expr() : mk(N::TRUE_);
                            expect_op("]");
                            comp->kids.push(first); comp->kids.push(var); comp->kids.push(iter); comp->kids.push(cond);
                            return comp;
                        }
                        l->kids.push(first);
                        while (accept_op(",")) { skip_nl(); if (is_op("]")) break; l->kids.push(list_elem()); }
                    }
                    skip_nl();
                    expect_op("]");
                    return l;
                }
                if (t.len == 1 && t.p[0] == '{') {
                    Node* d = mk(N::DICT, &t);
                    skip_nl();
                    while (!err && !is_op("}")) {
                        Node* key;
                        if (lang == Lang::JS && peek().t == Tok::NAME) {
                            Token nm = next();
                            key = mk(N::STR, &nm);
                            if (is_op("(")) { // metodo abreviado f() {}
                                Node* fn = mk(N::FUNC, &nm);
                                Node* plist = mk(N::BLOCK);
                                params(plist);
                                fn->kids.push(plist);
                                fn->kids.push(block());
                                d->kids.push(key); d->kids.push(fn);
                                skip_nl();
                                if (!accept_op(",")) break;
                                skip_nl();
                                continue;
                            }
                            if (!is_op(":")) { d->kids.push(key); d->kids.push(mk(N::NAME, &nm)); skip_nl(); if (!accept_op(",")) break; skip_nl(); continue; } // {a, b}
                        } else key = expr();
                        expect_op(":");
                        d->kids.push(key);
                        d->kids.push(expr());
                        skip_nl();
                        if (!accept_op(",")) break;
                        skip_nl();
                    }
                    skip_nl();
                    expect_op("}");
                    return d;
                }
                break;
            default: break;
        }
        fail("expressao esperada");
        return mk(N::NONE, &t);
    }
};

// ------------------------------------------------------------------ compilador
class Compiler {
public:
    Lang lang = Lang::PYTHON;
    const char* err = nullptr;
    int err_line = 0;
    Vm* vm = nullptr;
    kvec<Node*>* pool = nullptr;

    Code* compile_module(Node* root, const char* name);

private:
    struct Scope {
        Code* code;
        Scope* outer;
        bool is_func;
        int loop_depth;
        kvec<size_t> breaks[16];
        kvec<size_t> continues[16];
        size_t loop_start[16];
        bool is_for[16];
    };
    bool loop_is_for(int d) const { return sc_->is_for[d]; }
    Scope* sc_ = nullptr;
    int line_ = 0;

    void fail(const char* m, int line) { if (!err) { err = m; err_line = line; } }
    void emit(uint8_t b) { sc_->code->bc.push(b); sc_->code->lines.push(line_); }
    void emit16(uint32_t v) { emit(static_cast<uint8_t>(v)); emit(static_cast<uint8_t>(v >> 8)); }
    void emit_op(Op o, uint32_t a) { emit(o); emit16(a); }
    size_t emit_jump(Op o) { emit(o); emit16(0xFFFF); return sc_->code->bc.size - 2; }
    void patch(size_t at) { size_t target = sc_->code->bc.size; sc_->code->bc[at] = static_cast<uint8_t>(target); sc_->code->bc[at + 1] = static_cast<uint8_t>(target >> 8); }
    void jump_to(Op o, size_t target) { emit(o); emit16(static_cast<uint32_t>(target)); }

    uint32_t konst(Value v);
    uint32_t kname(const char* s, uint32_t n);

    int find_local(Scope* s, const char* p, uint32_t n) {
        Code* c = s->code;
        for (size_t i = 0; i < c->local_names.size; ++i)
            if (c->local_lens[i] == n && !memcmp(c->local_names[i], p, n)) return static_cast<int>(i);
        return -1;
    }
    int add_local(const char* p, uint32_t n) {
        int i = find_local(sc_, p, n);
        if (i >= 0) return i;
        sc_->code->local_names.push(p);
        sc_->code->local_lens.push(n);
        return sc_->code->nlocals++;
    }
    // captura de variavel local da funcao externa (por valor, no momento da criacao)
    int find_capture(const char* p, uint32_t n) {
        if (!sc_->outer || !sc_->is_func) return -1;
        Scope* o = sc_->outer;
        if (!o->is_func) return -1;
        int li = find_local(o, p, n);
        if (li < 0) return -1;
        Code* c = sc_->code;
        for (size_t i = 0; i < c->capt_src.size; ++i) if (c->capt_src[i] == li) return static_cast<int>(i);
        c->capt_src.push(li);
        return static_cast<int>(c->capt_src.size - 1);
    }

    void collect_assigned(Node* n) {
        if (!n) return;
        switch (n->k) {
            case N::FUNC: case N::CLASS: if (sc_->is_func && n->k == N::FUNC && n->slen && n->s[0] != '<' && n != cur_func_) add_local(n->s, n->slen); if (n->k == N::CLASS && sc_->is_func) add_local(n->s, n->slen); return;
            case N::ASSIGN: case N::AUGASSIGN: collect_target(n->kids[0]); break;
            case N::FOR_IN: collect_target(n->kids[0]); break;
            case N::DESTRUCT: for (size_t i = 1; i < n->kids.size; ++i) collect_target(n->kids[i]); break;
            case N::IMPORT: if (sc_->is_func) collect_target(n->kids[1]); break;
            case N::FROM_IMPORT: if (sc_->is_func) for (size_t i = 1; i < n->kids.size; ++i) collect_target(n->kids[i]); break;
            case N::LISTCOMP: return;
            default: break;
        }
        for (size_t i = 0; i < n->kids.size; ++i) if (n->kids[i] && n->kids[i]->k != N::FUNC) collect_assigned(n->kids[i]); else if (n->kids[i]) collect_assigned(n->kids[i]);
    }
    void collect_target(Node* t) {
        if (!t) return;
        if (t->k == N::NAME) add_local(t->s, t->slen);
        else if (t->k == N::TUPLE) for (size_t i = 0; i < t->kids.size; ++i) collect_target(t->kids[i]);
    }
    Node* cur_func_ = nullptr;

    void load_name(Node* n);
    void store_name(const char* s, uint32_t len, int line);
    void store_target(Node* t);
    void expr(Node* n);
    void stmt(Node* n);
    void block(Node* n) { for (size_t i = 0; i < n->kids.size; ++i) stmt(n->kids[i]); }
    Code* function(Node* fn, bool method, bool is_ctor_js);
    void fstring(Node* n);
    void call(Node* n);
};

// ------------------------------------------------------------------ VM
class Vm {
public:
    Lang lang = Lang::PYTHON;
    kbuf out{};
    kbuf err_msg{};
    uint64_t executed = 0, budget = 200000000ULL;
    OmniFS* fs = nullptr;
    int project_dir = -1;
    uint32_t modules_loaded = 0;

    // ---------- alocacao (arena: liberada em release) ----------
    Obj* alloc(VT t) {
        void* m = kmalloc(sizeof(Obj));
        if (!m) return nullptr;
        Obj* o = new (m) Obj();
        o->t = t;
        objs_.push(o);
        return o;
    }
    Value str(const char* s, size_t n) { Obj* o = alloc(VT::STR); Value v; v.t = VT::STR; v.o = o; if (o) o->s.append(s, n); return v; }
    Value str(const char* s) { return str(s, kstd::strlen(s)); }
    Value list() { Value v; v.t = VT::LIST; v.o = alloc(VT::LIST); return v; }
    Value dict() { Value v; v.t = VT::DICT; v.o = alloc(VT::DICT); return v; }
    Value native(NativeFn f, const char* name, Value self = Value()) { Value v; v.t = VT::NATIVE; v.o = alloc(VT::NATIVE); v.o->native = f; v.o->s.append(name); v.o->self = self; return v; }

    void release() {
        for (size_t i = 0; i < objs_.size; ++i) { objs_[i]->s.release(); objs_[i]->items.release(); kfree(objs_[i]); }
        objs_.release();
        for (size_t i = 0; i < codes_.size; ++i) free_code(codes_[i]);
        codes_.release();
        for (size_t i = 0; i < nodes_.size; ++i) { nodes_[i]->kids.release(); kfree(nodes_[i]); }
        nodes_.release();
        for (size_t i = 0; i < toks_.size; ++i) toks_[i]->release(), kfree(toks_[i]);
        toks_.release();
        for (size_t i = 0; i < srcs_.size; ++i) kfree(srcs_[i]);
        srcs_.release();
        out.release();
        err_msg.release();
        stack_.release();
        frames_.release();
        mod_cache_.release();
    }

    // ---------- dicionarios ----------
    static bool key_eq(const Value& a, const Value& b) {
        if (a.t == VT::STR && b.t == VT::STR) return a.o->s.size == b.o->s.size && !memcmp(a.o->s.c_str(), b.o->s.c_str(), a.o->s.size);
        if ((a.t == VT::INT || a.t == VT::BOOL) && (b.t == VT::INT || b.t == VT::BOOL)) return a.i == b.i;
        if (a.t == VT::FLOAT || b.t == VT::FLOAT) return num(a) == num(b) && is_num(a) && is_num(b);
        if (a.t != b.t) return false;
        if (a.t == VT::NONE || a.t == VT::UNDEF) return true;
        return a.o == b.o;
    }
    static Value* dict_find(Obj* d, const Value& k) {
        if (!d) return nullptr;
        for (size_t i = 0; i + 1 < d->items.size; i += 2) if (key_eq(d->items[i], k)) return &d->items[i + 1];
        return nullptr;
    }
    Value* dict_find_s(Obj* d, const char* s) { Value k; Obj tmp; tmp.t = VT::STR; tmp.s.append(s); k.t = VT::STR; k.o = &tmp; Value* r = dict_find(d, k); tmp.s.release(); return r; }
    void dict_set(Obj* d, const Value& k, const Value& v) { Value* p = dict_find(d, k); if (p) *p = v; else { d->items.push(k); d->items.push(v); } }
    void dict_set_s(Obj* d, const char* s, const Value& v) { dict_set(d, str(s), v); }

    // ---------- conversoes ----------
    static bool is_num(const Value& v) { return v.t == VT::INT || v.t == VT::FLOAT || v.t == VT::BOOL; }
    static double num(const Value& v) { return v.t == VT::FLOAT ? v.f : static_cast<double>(v.i); }
    bool truthy(const Value& v) const {
        switch (v.t) {
            case VT::NONE: case VT::UNDEF: return false;
            case VT::BOOL: case VT::INT: return v.i != 0;
            case VT::FLOAT: return v.f != 0;
            case VT::STR: return v.o->s.size != 0;
            case VT::LIST: return lang == Lang::JS || v.o->items.size != 0;
            case VT::DICT: return lang == Lang::JS || v.o->items.size != 0;
            default: return true;
        }
    }

    static void fmt_float(double d, kbuf& o, bool py) { dtoa::format(d, o, py); }

    void to_str(const Value& v, kbuf& o, bool repr = false, int depth = 0) {
        bool py = lang == Lang::PYTHON;
        if (depth > 8) { o.append("..."); return; }
        switch (v.t) {
            case VT::NONE: o.append(py ? "None" : "null"); break;
            case VT::UNDEF: o.append("undefined"); break;
            case VT::BOOL: o.append(v.i ? (py ? "True" : "true") : (py ? "False" : "false")); break;
            case VT::INT: o.append_i64(v.i); break;
            case VT::FLOAT: fmt_float(v.f, o, py); break;
            case VT::STR:
                if (repr) { o.push(py ? '\'' : '\''); o.append(v.o->s.c_str(), v.o->s.size); o.push('\''); }
                else o.append(v.o->s.c_str(), v.o->s.size);
                break;
            case VT::LIST:
                if (!py && !repr) { for (size_t i = 0; i < v.o->items.size; ++i) { if (i) o.push(','); to_str(v.o->items[i], o, false, depth + 1); } break; }
                if (v.o->tuple && py) {
                    o.push('(');
                    for (size_t i = 0; i < v.o->items.size; ++i) { if (i) o.append(", "); to_str(v.o->items[i], o, true, depth + 1); }
                    if (v.o->items.size == 1) o.push(',');
                    o.push(')');
                    break;
                }
                if (!v.o->items.size) { o.append("[]"); break; }
                o.append(py ? "[" : "[ ");
                for (size_t i = 0; i < v.o->items.size; ++i) { if (i) o.append(", "); to_str(v.o->items[i], o, true, depth + 1); }
                o.append(py ? "]" : " ]");
                break;
            case VT::DICT:
                o.append("{");
                if (!py && v.o->items.size) o.push(' ');
                for (size_t i = 0; i + 1 < v.o->items.size; i += 2) {
                    if (i) o.append(", ");
                    if (py) to_str(v.o->items[i], o, true, depth + 1); else to_str(v.o->items[i], o, false, depth + 1);
                    o.append(": ");
                    to_str(v.o->items[i + 1], o, true, depth + 1);
                }
                if (!py && v.o->items.size) o.push(' ');
                o.append("}");
                break;
            case VT::INSTANCE: {
                Value m;
                if (find_method(v.o->cls, py ? "__str__" : "toString", m) && m.t == VT::FUNC) {
                    Value r;
                    Value self = v;
                    if (call_value(m, &self, 1, r, true) && r.t == VT::STR) { o.append(r.o->s.c_str(), r.o->s.size); break; }
                }
                o.append("<"); o.append(v.o->cls ? v.o->cls->s.c_str() : "objeto"); o.append(" object>");
                break;
            }
            case VT::FUNC: case VT::NATIVE: case VT::BOUND: o.append("<function>"); break;
            case VT::CLASS: o.append("<class '"); o.append(v.o->s.c_str()); o.append("'>"); break;
            case VT::MODULE: o.append("<module '"); o.append(v.o->s.c_str()); o.append("'>"); break;
            case VT::RANGE: o.append("range("); o.append_i64(v.o->items[0].i); o.append(", "); o.append_i64(v.o->items[1].i); if (v.o->items[2].i != 1) { o.append(", "); o.append_i64(v.o->items[2].i); } o.append(")"); break;
            case VT::ITER: o.append("<iterator>"); break;
            case VT::SUPER: o.append("<super>"); break;
        }
    }

    bool find_method(Obj* cls, const char* name, Value& out_v) {
        for (int guard = 0; cls && guard < 32; ++guard, cls = cls->cls) {
            Value* m = dict_find_s(cls->attrs, name);
            if (m) { out_v = *m; return true; }
        }
        return false;
    }

    bool error(const char* m) {
        if (!err_msg.size) {
            err_msg.append(m);
            if (cur_line_) { err_msg.append(" (linha "); err_msg.append_i64(cur_line_); err_msg.append(")"); }
        }
        return false;
    }

    // ---------- execucao ----------
    bool run_source(const char* src, size_t len, const char* name, Obj* globals, int dir_for_imports);
    bool call_value(const Value& f, Value* args, int argc, Value& ret, bool method_self_included = false);
    bool import_module(const char* name, uint32_t len, Value& out_mod);

    Obj* builtins = nullptr;
    void install_builtins();
    Value make_bound(const Value& fn, const Value& self) { Value b; b.t = VT::BOUND; b.o = alloc(VT::BOUND); b.o->fn = fn; b.o->self = self; return b; }

    kvec<Code*> codes_{};
    kvec<Node*> nodes_{};
    kvec<kvec<Token>*> toks_{};
    kvec<char*> srcs_{};

    bool get_attr(const Value& obj, const char* name, Value& out_v);
    bool set_attr(const Value& obj, const char* name, const Value& v);
    bool binop(const char* op, uint32_t n, const Value& a, const Value& b, Value& r);
    bool get_index(const Value& c, const Value& i, Value& r);
    bool set_index(const Value& c, const Value& i, const Value& v);

    int cur_line_ = 0;

private:
    struct Frame { Code* code; size_t ip; size_t base; Obj* globals; Obj* fn; };
    kvec<Value> stack_{};
    kvec<Frame> frames_{};
    kvec<Obj*> objs_{};
    kvec<Value> mod_cache_{}; // pares (nome, modulo)

    void free_code(Code* c) {
        c->bc.release(); c->consts.release(); c->lines.release(); c->children.release(); c->name.release();
        c->local_names.release(); c->local_lens.release(); c->capt_src.release();
        kfree(c);
    }
    bool execute(Code* code, Obj* globals, Value* args, int argc, Obj* fn, Value& ret);
    friend class Compiler;
};

// ------------------------------------------------------------------ implementacao do compilador
inline uint32_t Compiler::konst(Value v) {
    Code* c = sc_->code;
    for (size_t i = 0; i < c->consts.size; ++i) {
        const Value& k = c->consts[i];
        if (k.t == v.t && ((v.t == VT::INT && k.i == v.i) || (v.t == VT::FLOAT && k.f == v.f) || (v.t == VT::STR && Vm::key_eq(k, v)))) return static_cast<uint32_t>(i);
    }
    c->consts.push(v);
    return static_cast<uint32_t>(c->consts.size - 1);
}
inline uint32_t Compiler::kname(const char* s, uint32_t n) { return konst(vm->str(s, n)); }

inline Code* Compiler::compile_module(Node* root, const char* name) {
    Code* c = static_cast<Code*>(kmalloc(sizeof(Code)));
    new (c) Code();
    vm->codes_.push(c);
    c->name.append(name);
    Scope s{};
    s.code = c; s.is_func = false;
    sc_ = &s;
    block(root);
    emit(O_NONE);
    emit(O_RETURN);
    sc_ = nullptr;
    return err ? nullptr : c;
}

inline void Compiler::load_name(Node* n) {
    line_ = n->line;
    if (n->slen == 5 && !memcmp(n->s, "super", 5) && sc_->is_func) { emit(O_SUPER); return; }
    int li = sc_->is_func ? find_local(sc_, n->s, n->slen) : -1;
    if (li >= 0) { emit_op(O_LOAD_LOCAL, static_cast<uint32_t>(li)); return; }
    int ci = find_capture(n->s, n->slen);
    if (ci >= 0) { emit_op(O_LOAD_CAPT, static_cast<uint32_t>(ci)); return; }
    emit_op(O_LOAD_GLOBAL, kname(n->s, n->slen));
}

inline void Compiler::store_name(const char* s, uint32_t len, int line) {
    line_ = line;
    if (sc_->is_func) { int li = add_local(s, len); emit_op(O_STORE_LOCAL, static_cast<uint32_t>(li)); return; }
    emit_op(O_STORE_GLOBAL, kname(s, len));
}

inline void Compiler::store_target(Node* t) {
    switch (t->k) {
        case N::NAME: store_name(t->s, t->slen, t->line); break;
        case N::ATTR: expr(t->kids[0]); emit_op(O_STORE_ATTR, kname(t->s, t->slen)); break; // pilha: valor, objeto
        case N::INDEX: expr(t->kids[0]); expr(t->kids[1]); emit(O_STORE_INDEX); break;
        case N::TUPLE:
            emit_op(O_UNPACK, static_cast<uint32_t>(t->kids.size));
            for (size_t i = 0; i < t->kids.size; ++i) store_target(t->kids[i]);
            break;
        default: fail("alvo de atribuicao invalido", t->line);
    }
}

inline void Compiler::fstring(Node* n) {
    // divide "texto {expr} texto" (Python) ou "texto ${expr}" (JS)
    const char* p = n->s;
    const char* e = n->s + n->slen;
    uint32_t parts = 0;
    kbuf lit;
    auto flush = [&]() {
        if (!lit.size) return;
        emit_op(O_CONST, konst(vm->str(lit.c_str(), lit.size)));
        ++parts;
        lit.clear();
    };
    while (p < e) {
        bool open = lang == Lang::PYTHON ? (*p == '{' && p + 1 < e && p[1] != '{') : (*p == '$' && p + 1 < e && p[1] == '{');
        if (lang == Lang::PYTHON && *p == '{' && p + 1 < e && p[1] == '{') { lit.push('{'); p += 2; continue; }
        if (lang == Lang::PYTHON && *p == '}' && p + 1 < e && p[1] == '}') { lit.push('}'); p += 2; continue; }
        if (*p == '\\' && p + 1 < e) {
            char c = p[1];
            lit.push(c == 'n' ? '\n' : c == 't' ? '\t' : c);
            p += 2;
            continue;
        }
        if (!open) { lit.push(*p++); continue; }
        flush();
        p += lang == Lang::PYTHON ? 1 : 2;
        const char* s = p;
        int depth = 0;
        while (p < e && !(*p == '}' && depth == 0)) { if (*p == '{') ++depth; if (*p == '}') --depth; ++p; }
        const char* fmt = nullptr;
        size_t elen = static_cast<size_t>(p - s);
        for (size_t k = 0; k < elen; ++k) if (s[k] == ':' && lang == Lang::PYTHON) { fmt = s + k; elen = k; break; }
        // subcompila a expressao interna
        char* sub = static_cast<char*>(kmalloc(elen + 2));
        memcpy(sub, s, elen);
        sub[elen] = '\n';
        sub[elen + 1] = 0;
        vm->srcs_.push(sub);
        kvec<Token>* toks = static_cast<kvec<Token>*>(kmalloc(sizeof(kvec<Token>)));
        new (toks) kvec<Token>();
        vm->toks_.push(toks);
        Lexer lx;
        const char* lerr = nullptr;
        int lline = 0;
        Lang sub_lang = lang;
        if (!lx.run(sub, Lang::JS, *toks, lerr, lline)) { fail("expressao invalida em f-string", n->line); return; }
        Parser ps;
        ps.lang = sub_lang;
        ps.pool = pool;
        // reaproveita o parser: modulo com uma expressao
        Node* m = ps.parse_module(*toks);
        if (!m || !m->kids.size || m->kids[0]->k != N::EXPR) { fail("expressao invalida em f-string", n->line); return; }
        Node* inner = m->kids[0]->kids[0];
        if (fmt && fmt[1] == '.' ) { // {x:.2f} -> round(x, 2)
            int prec = fmt[2] - '0';
            Node* call = static_cast<Node*>(kmalloc(sizeof(Node)));
            new (call) Node();
            pool->push(call);
            call->k = N::CALL; call->line = n->line;
            Node* fnm = static_cast<Node*>(kmalloc(sizeof(Node)));
            new (fnm) Node();
            pool->push(fnm);
            fnm->k = N::NAME; fnm->s = "__fmt_fixed"; fnm->slen = 11; fnm->line = n->line;
            Node* pn = static_cast<Node*>(kmalloc(sizeof(Node)));
            new (pn) Node();
            pool->push(pn);
            pn->k = N::NUM; pn->num = prec; pn->line = n->line;
            call->kids.push(fnm); call->kids.push(inner); call->kids.push(pn);
            inner = call;
        }
        expr(inner);
        ++parts;
        if (p < e) ++p;
    }
    flush();
    lit.release();
    if (parts == 0) emit_op(O_CONST, konst(vm->str("")));
    else emit_op(O_BUILD_STR, parts);
}

inline void Compiler::call(Node* n) {
    Node* callee = n->kids[0];
    uint32_t argc = static_cast<uint32_t>(n->kids.size - 1);
    bool has_kw = false;
    for (size_t i = 1; i < n->kids.size; ++i) if (n->kids[i]->k == N::KWARG) has_kw = true;
    auto push_args = [&]() {
        uint32_t pos = 0;
        for (size_t i = 1; i < n->kids.size; ++i) if (n->kids[i]->k != N::KWARG) { expr(n->kids[i]); ++pos; }
        if (has_kw) { // kwargs viram um dicionario final marcado
            uint32_t nk = 0;
            for (size_t i = 1; i < n->kids.size; ++i) if (n->kids[i]->k == N::KWARG) { emit_op(O_CONST, kname(n->kids[i]->s, n->kids[i]->slen)); expr(n->kids[i]->kids[0]); ++nk; }
            emit_op(O_CONST, konst(vm->str("__kwargs__")));
            emit(O_TRUE);
            emit_op(O_BUILD_DICT, nk + 1);
            ++pos;
        }
        return pos;
    };
    if (callee->k == N::ATTR) {
        expr(callee->kids[0]);
        uint32_t na = push_args();
        line_ = n->line;
        emit(O_CALL_METHOD);
        emit16(kname(callee->s, callee->slen));
        emit(static_cast<uint8_t>(na));
        return;
    }
    expr(callee);
    uint32_t na = push_args();
    (void)argc;
    line_ = n->line;
    emit_op(O_CALL, na);
}

inline Code* Compiler::function(Node* fn, bool method, bool js_method) {
    Code* c = static_cast<Code*>(kmalloc(sizeof(Code)));
    new (c) Code();
    vm->codes_.push(c);
    c->name.append(fn->s ? fn->s : "<anon>", fn->s ? fn->slen : 6);
    c->is_getter = fn->is_float && lang == Lang::JS;
    Scope s{};
    s.code = c; s.outer = sc_; s.is_func = true;
    Scope* saved = sc_;
    sc_ = &s;
    Node* plist = fn->kids[0];
    bool arrow = fn->slen == 7 && fn->s && !memcmp(fn->s, "<arrow>", 7);
    if (lang == Lang::JS && !arrow) { c->has_this = true; add_local("this", 4); }
    for (size_t i = 0; i < plist->kids.size; ++i) add_local(plist->kids[i]->s, plist->kids[i]->slen);
    c->nparams = c->nlocals;
    Node* saved_cf = cur_func_;
    cur_func_ = fn;
    collect_assigned(fn->kids[1]);
    cur_func_ = saved_cf;
    // valores padrao de parametros: O_DEFAULT pula quando o argumento foi passado
    for (size_t i = 0; i < plist->kids.size; ++i) {
        Node* pn = plist->kids[i];
        if (!pn->kids.size) continue;
        int li = find_local(sc_, pn->s, pn->slen);
        emit(O_DEFAULT); emit16(static_cast<uint32_t>(li));
        size_t j = sc_->code->bc.size; emit16(0xFFFF);
        expr(pn->kids[0]);
        emit_op(O_STORE_LOCAL, static_cast<uint32_t>(li));
        patch(j);
    }
    (void)method; (void)js_method;
    block(fn->kids[1]);
    emit(lang == Lang::JS ? O_UNDEF : O_NONE);
    emit(O_RETURN);
    sc_ = saved;
    return c;
}

inline void Compiler::expr(Node* n) {
    if (err || !n) return;
    line_ = n->line;
    switch (n->k) {
        case N::NUM: emit_op(O_CONST, konst(n->is_float ? V_float(n->num) : V_int(static_cast<int64_t>(n->num)))); break;
        case N::STR: {
            kbuf s;
            auto unescape = [&](Node* m) {
                for (uint32_t i = 0; i < m->slen; ++i) {
                    char c = m->s[i];
                    if (c == '\\' && i + 1 < m->slen) {
                        char d = m->s[++i];
                        switch (d) { case 'n': s.push('\n'); break; case 't': s.push('\t'); break; case 'r': s.push('\r'); break; case '0': s.push('\0'); break; case '\n': break; default: s.push(d); break; }
                    } else s.push(c);
                }
            };
            unescape(n);
            for (size_t i = 0; i < n->kids.size; ++i) unescape(n->kids[i]);
            emit_op(O_CONST, konst(vm->str(s.c_str(), s.size)));
            s.release();
            break;
        }
        case N::FSTR: fstring(n); break;
        case N::NAME: load_name(n); break;
        case N::NONE: emit(O_NONE); break;
        case N::UNDEF: emit(O_UNDEF); break;
        case N::TRUE_: emit(O_TRUE); break;
        case N::FALSE_: emit(O_FALSE); break;
        case N::LIST: {
            bool spread = false;
            for (size_t i = 0; i < n->kids.size; ++i) if (n->kids[i]->k == N::SPREAD) spread = true;
            if (!spread) { for (size_t i = 0; i < n->kids.size; ++i) expr(n->kids[i]); emit_op(O_BUILD_LIST, static_cast<uint32_t>(n->kids.size)); break; }
            emit_op(O_BUILD_LIST, 0);
            for (size_t i = 0; i < n->kids.size; ++i) {
                if (n->kids[i]->k == N::SPREAD) { expr(n->kids[i]->kids[0]); emit(O_LIST_EXTEND); }
                else { expr(n->kids[i]); emit(O_LIST_PUSH); }
            }
            break;
        }
        case N::TUPLE: for (size_t i = 0; i < n->kids.size; ++i) expr(n->kids[i]); emit_op(n->k == N::TUPLE && lang == Lang::PYTHON ? O_BUILD_TUPLE : O_BUILD_LIST, static_cast<uint32_t>(n->kids.size)); break;
        case N::DICT: for (size_t i = 0; i < n->kids.size; ++i) expr(n->kids[i]); emit_op(O_BUILD_DICT, static_cast<uint32_t>(n->kids.size / 2)); break;
        case N::INDEX: expr(n->kids[0]); expr(n->kids[1]); emit(O_LOAD_INDEX); break;
        case N::SLICE: expr(n->kids[0]); expr(n->kids[1]); expr(n->kids[2]); emit(O_SLICE); break;
        case N::ATTR: expr(n->kids[0]); emit_op(O_LOAD_ATTR, kname(n->s, n->slen)); break;
        case N::CALL: call(n); break;
        case N::NEW: {
            expr(n->kids[0]);
            for (size_t i = 1; i < n->kids.size; ++i) expr(n->kids[i]);
            emit_op(O_NEW, static_cast<uint32_t>(n->kids.size - 1));
            break;
        }
        case N::UNARY: {
            expr(n->kids[0]);
            char c = n->s[0];
            emit_op(O_UNOP, n->slen == 6 ? 't' : static_cast<uint32_t>(c)); // typeof = 't'
            break;
        }
        case N::BINARY: {
            expr(n->kids[0]); expr(n->kids[1]);
            emit(O_BINOP);
            emit16(binop_id(n->s, n->slen));
            break;
        }
        case N::AND: case N::OR: {
            expr(n->kids[0]);
            size_t j = emit_jump(n->k == N::AND ? O_JF_KEEP : O_JT_KEEP);
            emit(O_POP);
            expr(n->kids[1]);
            patch(j);
            break;
        }
        case N::TERNARY: {
            expr(n->kids[0]);
            size_t jf = emit_jump(O_JUMP_IF_FALSE);
            expr(n->kids[1]);
            size_t je = emit_jump(O_JUMP);
            patch(jf);
            expr(n->kids[2]);
            patch(je);
            break;
        }
        case N::FUNC: {
            Code* c = function(n, false, false);
            sc_->code->children.push(c);
            for (size_t i = 0; i < c->capt_src.size; ++i) emit_op(O_LOAD_LOCAL, static_cast<uint32_t>(c->capt_src[i]));
            emit_op(O_MAKE_FUNC, static_cast<uint32_t>(sc_->code->children.size - 1));
            break;
        }
        case N::LISTCOMP: {
            // [expr for var in iter if cond] compilado como laco no escopo atual
            emit_op(O_BUILD_LIST, 0);
            expr(n->kids[2]);
            emit(O_GET_ITER);
            size_t top = sc_->code->bc.size;
            size_t jexit = emit_jump(O_FOR_ITER);
            if (sc_->is_func) collect_target(n->kids[1]);
            store_target(n->kids[1]);
            expr(n->kids[3]);
            size_t jskip = emit_jump(O_JUMP_IF_FALSE);
            expr(n->kids[0]);
            emit(O_LIST_APPEND); // lista esta abaixo do iterador
            patch(jskip);
            jump_to(O_JUMP, top);
            patch(jexit);
            break;
        }
        case N::INCDEC: { // valor de expressao: retorna o novo valor
            Node* t = n->kids[0];
            expr(t);
            emit_op(O_CONST, konst(V_int(1)));
            emit(O_BINOP);
            emit16(n->s[0] == '+' ? B_ADD : B_SUB);
            emit(O_DUP);
            store_target(t);
            break;
        }
        default: fail("expressao nao suportada", n->line);
    }
}

inline void Compiler::stmt(Node* n) {
    if (err || !n) return;
    line_ = n->line;
    switch (n->k) {
        case N::EXPR: expr(n->kids[0]); emit(O_POP); break;
        case N::PASS: break;
        case N::BLOCK: block(n); break;
        case N::ASSIGN:
            expr(n->kids[1]);
            store_target(n->kids[0]);
            break;
        case N::AUGASSIGN: case N::INCDEC: {
            Node* t = n->kids[0];
            expr(t);
            if (n->k == N::AUGASSIGN) expr(n->kids[1]); else emit_op(O_CONST, konst(V_int(1)));
            emit(O_BINOP);
            if (n->k == N::AUGASSIGN) emit16(binop_id(n->s, n->slen)); else emit16(n->s[0] == '+' ? B_ADD : B_SUB);
            store_target(t);
            break;
        }
        case N::DESTRUCT: {
            Node* src = n->kids[0];
            for (size_t i = 1; i < n->kids.size; ++i) {
                expr(src);
                if (n->is_float) emit_op(O_LOAD_ATTR, kname(n->kids[i]->s, n->kids[i]->slen));
                else { emit_op(O_CONST, konst(V_int(static_cast<int64_t>(i - 1)))); emit(O_LOAD_INDEX); }
                store_name(n->kids[i]->s, n->kids[i]->slen, n->line);
            }
            break;
        }
        case N::IF: {
            expr(n->kids[0]);
            size_t jf = emit_jump(O_JUMP_IF_FALSE);
            stmt(n->kids[1]);
            if (n->kids.size > 2) {
                size_t je = emit_jump(O_JUMP);
                patch(jf);
                stmt(n->kids[2]);
                patch(je);
            } else patch(jf);
            break;
        }
        case N::WHILE: case N::FOR_IN: case N::FOR_C: {
            if (sc_->loop_depth >= 15) { fail("lacos aninhados demais", n->line); return; }
            int d = ++sc_->loop_depth;
            sc_->breaks[d].clear();
            sc_->continues[d].clear();
            sc_->is_for[d] = n->k == N::FOR_IN;
            size_t top, jexit;
            if (n->k == N::WHILE) {
                top = sc_->code->bc.size;
                sc_->loop_start[d] = top;
                expr(n->kids[0]);
                jexit = emit_jump(O_JUMP_IF_FALSE);
                stmt(n->kids[1]);
                for (size_t i = 0; i < sc_->continues[d].size; ++i) { size_t at = sc_->continues[d][i]; sc_->code->bc[at] = static_cast<uint8_t>(top); sc_->code->bc[at + 1] = static_cast<uint8_t>(top >> 8); }
                jump_to(O_JUMP, top);
                patch(jexit);
            } else if (n->k == N::FOR_IN) {
                expr(n->kids[1]);
                emit(O_GET_ITER);
                top = sc_->code->bc.size;
                sc_->loop_start[d] = top;
                jexit = emit_jump(O_FOR_ITER);
                store_target(n->kids[0]);
                stmt(n->kids[2]);
                for (size_t i = 0; i < sc_->continues[d].size; ++i) { size_t at = sc_->continues[d][i]; sc_->code->bc[at] = static_cast<uint8_t>(top); sc_->code->bc[at + 1] = static_cast<uint8_t>(top >> 8); }
                jump_to(O_JUMP, top);
                patch(jexit);
            } else {
                stmt(n->kids[0]);
                top = sc_->code->bc.size;
                expr(n->kids[1]);
                jexit = emit_jump(O_JUMP_IF_FALSE);
                stmt(n->kids[3]);
                size_t cont = sc_->code->bc.size;
                for (size_t i = 0; i < sc_->continues[d].size; ++i) { size_t at = sc_->continues[d][i]; sc_->code->bc[at] = static_cast<uint8_t>(cont); sc_->code->bc[at + 1] = static_cast<uint8_t>(cont >> 8); }
                stmt(n->kids[2]);
                jump_to(O_JUMP, top);
                patch(jexit);
            }
            for (size_t i = 0; i < sc_->breaks[d].size; ++i) patch(sc_->breaks[d][i]);
            --sc_->loop_depth;
            break;
        }
        case N::BREAK:
            if (!sc_->loop_depth) { fail("break fora de laco", n->line); return; }
            if (loop_is_for(sc_->loop_depth)) emit(O_POP); // descarta o iterador
            sc_->breaks[sc_->loop_depth].push(emit_jump(O_JUMP));
            break;
        case N::CONTINUE:
            if (!sc_->loop_depth) { fail("continue fora de laco", n->line); return; }
            sc_->continues[sc_->loop_depth].push(emit_jump(O_JUMP));
            break;
        case N::RETURN:
            if (n->kids.size) expr(n->kids[0]); else emit(lang == Lang::JS ? O_UNDEF : O_NONE);
            // descarta iteradores de lacos for ativos
            emit(O_RETURN);
            break;
        case N::FUNC: {
            Code* c = function(n, false, false);
            sc_->code->children.push(c);
            for (size_t i = 0; i < c->capt_src.size; ++i) emit_op(O_LOAD_LOCAL, static_cast<uint32_t>(c->capt_src[i]));
            emit_op(O_MAKE_FUNC, static_cast<uint32_t>(sc_->code->children.size - 1));
            store_name(n->s, n->slen, n->line);
            break;
        }
        case N::CLASS: {
            expr(n->kids[0]); // base (ou None)
            Node* body = n->kids[1];
            for (size_t i = 0; i < body->kids.size; ++i) {
                Node* m = body->kids[i];
                emit_op(O_CONST, kname(m->s, m->slen));
                Code* c = function(m, true, lang == Lang::JS);
                sc_->code->children.push(c);
                emit_op(O_MAKE_FUNC, static_cast<uint32_t>(sc_->code->children.size - 1));
            }
            emit(O_MAKE_CLASS);
            emit16(kname(n->s, n->slen));
            emit(static_cast<uint8_t>(body->kids.size));
            store_name(n->s, n->slen, n->line);
            break;
        }
        case N::IMPORT:
            emit_op(O_IMPORT, kname(n->kids[0]->s, n->kids[0]->slen));
            store_name(n->kids[1]->s, n->kids[1]->slen, n->line);
            break;
        case N::FROM_IMPORT:
            for (size_t i = 1; i < n->kids.size; ++i) {
                emit_op(O_IMPORT, kname(n->kids[0]->s, n->kids[0]->slen));
                emit_op(O_LOAD_ATTR, kname(n->kids[i]->s, n->kids[i]->slen));
                store_name(n->kids[i]->s, n->kids[i]->slen, n->line);
            }
            break;
        default: fail("comando nao suportado", n->line);
    }
}
} // namespace forge

