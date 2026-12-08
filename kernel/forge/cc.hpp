#pragma once
#include "cc_lex.hpp"
#include "cc_rt.hpp"

// GiraForge CC — parser C/C++ (subconjunto), verificacao de tipos e geracao
// de uma representacao intermediaria de pilha (IR) comum aos dois backends.
namespace forge::cc {

// ------------------------------------------------------------------ tipos
constexpr int64_t BSS_FLAG = int64_t(1) << 40;
enum class TK : uint8_t { VOID, BOOL, CHAR, SHORT, INT, LONG, PTR, ARRAY, FUNC, STRUCT, OSTREAM };
struct Type;
struct Member { char name[48]; Type* ty; int offset; };
struct Type {
    TK k;
    bool uns;
    Type* base;       // PTR/ARRAY: elemento ; FUNC: retorno
    int64_t len;      // ARRAY (-1 = incompleto)
    int64_t size;
    int align;
    bool complete;
    bool variadic;
    bool is_union;
    char tag[48];
    kvec<Member> members;
    kvec<Type*> params;
};

// ------------------------------------------------------------------ simbolos
enum class SK : uint8_t { LOCAL, ARG, GLOBAL, FUNC, ENUMC, TYPEDEF };
struct Sym {
    char name[64];
    SK k;
    Type* ty;
    int64_t off;       // LOCAL: deslocamento negativo do fp ; ARG: indice ; GLOBAL: deslocamento em dados ; ENUMC: valor
    int idx;           // FUNC: indice da funcao
    int tu;            // unidade de traducao (para static)
    bool is_static;
    bool defined;
    bool is_extern;
    int depth;
};

// ------------------------------------------------------------------ AST
enum class E : uint8_t { NUM, STR, VAR, ADDR, DEREF, OFFSET, UNARY, BIN, CMP, LAND, LOR, COND, ASSIGN, OPASSIGN, INCDEC, CALL, CAST, COMMA, VA_PTR, VA_STRIDE, COPY, ZERO, STMTS };
enum BinK : uint8_t { BK_ADD, BK_SUB, BK_MUL, BK_SDIV, BK_UDIV, BK_SMOD, BK_UMOD, BK_AND, BK_OR, BK_XOR, BK_SHL, BK_SAR, BK_SHR };
enum CmpK : uint8_t { CK_EQ, CK_NE, CK_SLT, CK_SLE, CK_SGT, CK_SGE, CK_ULT, CK_ULE, CK_UGT, CK_UGE };

struct Ex {
    E k;
    Type* ty;
    int op;            // BIN: BinK ; CMP: CmpK ; UNARY: '-', '~', '!' ; INCDEC: +1/-1 com post em v
    Ex* a; Ex* b; Ex* c;
    int64_t v;
    Sym* sym;
    kvec<Ex*> args;
    int line;
};

enum class S : uint8_t { BLOCK, EXPR, IF, WHILE, DO, FOR, RET, BRK, CONT, SWITCH, CASE, DEFAULT, NOP, GOTO, LABEL };
struct St {
    S k;
    Ex* e; Ex* e2; Ex* e3;
    St* a; St* b;
    kvec<St*> kids;
    int64_t v;
    int label;
    char name[32];
    int line;
};

struct Func {
    Sym* sym;
    St* body;
    int64_t frame;
    int nparams;
    bool synthetic_sys;   // corpo gerado pelo backend (__sys_*)
    int sys_kind;
};

// ------------------------------------------------------------------ IR
enum Ir : uint8_t {
    I_IMM, I_LEA_LOCAL, I_LEA_ARG, I_LEA_DATA, I_LEA_FUNC, I_LOAD, I_STORE, I_PUSH, I_POP, I_BIN, I_CMP, I_NEG, I_NOT, I_LNOT,
    I_CAST, I_JMP, I_JZ, I_JNZ, I_LABEL, I_CALL, I_CALLACC, I_ADDSP, I_ENTER, I_RET, I_VAPTR, I_VASTRIDE, I_SYSCALL, I_COPY, I_ZERO
};
struct IrOp { uint8_t op; uint8_t sz; uint8_t sgn; uint8_t pad; int32_t aux; int64_t v; };
enum SysK : int { SYS_WRITE = 1, SYS_READ, SYS_OPEN, SYS_CLOSE, SYS_MMAP, SYS_EXIT };

struct Program {
    kvec<Func> funcs;
    kvec<kvec<IrOp>> code;     // IR por funcao
    kbuf data;                 // dados inicializados (inclui strings)
    int64_t bss = 0;           // bytes zerados apos os dados
    struct Reloc { int64_t at; bool to_func; int64_t target; };
    kvec<Reloc> relocs;        // ponteiros dentro de dados (endereco absoluto de 8 bytes)
    int main_idx = -1;
    void release() {
        for (size_t i = 0; i < code.size; ++i) code[i].release();
        code.release(); funcs.release(); data.release(); relocs.release();
    }
};

// ------------------------------------------------------------------ compilador
class Compiler {
public:
    Diag diag;
    Program prog;
    bool cpp = false;   // unidade C++: nomes de struct/enum viram tipos
    uint32_t lines_parsed = 0;

    Compiler() { init_types(); }

    void release() {
        for (size_t i = 0; i < types_.size; ++i) { types_[i]->members.release(); types_[i]->params.release(); kfree(types_[i]); }
        types_.release();
        for (size_t i = 0; i < syms_.size; ++i) kfree(syms_[i]);
        syms_.release();
        scope_.release();
        tags_.release();
        for (size_t i = 0; i < exs_.size; ++i) { exs_[i]->args.release(); kfree(exs_[i]); }
        exs_.release();
        for (size_t i = 0; i < sts_.size; ++i) { sts_[i]->kids.release(); kfree(sts_[i]); }
        sts_.release();
        strs_.release();
        for (size_t i = 0; i < stable_.size; ++i) kfree(stable_[i]);
        stable_.release();
        named_.release();
        prog.release();
    }

    // compila uma unidade de traducao (tokens pre-processados)
    bool unit(kvec<Tok>& toks, const char* name) {
        if (!toks.size || toks.back().t != T::END) { Tok end{}; end.t = T::END; end.line = toks.size ? toks.back().line : 0; toks.push(end); }
        t_ = &toks; i_ = 0; ++tu_;
        kstd::strcpy_safe(unit_name_, name, sizeof(unit_name_));
        while (!diag.failed() && peek().t != T::END) top_level();
        return !diag.failed();
    }

    // depois de todas as unidades: resolve funcoes e gera IR
    bool finish() {
        if (diag.failed()) return false;
        for (size_t i = 0; i < prog.funcs.size; ++i) {
            Func& f = prog.funcs[i];
            if (!f.body && !f.synthetic_sys) {
                // referencia indefinida apenas se usada
                if (f.sym->defined || !used_func(static_cast<int>(i))) continue;
                char m[160] = "referencia indefinida a '";
                kstd::strcat_safe(m, f.sym->name, sizeof(m));
                kstd::strcat_safe(m, "'", sizeof(m));
                fail_plain(m);
                return false;
            }
        }
        for (size_t i = 0; i < prog.funcs.size; ++i) if (kstd::streq(prog.funcs[i].sym->name, "main") && prog.funcs[i].body) prog.main_idx = static_cast<int>(i);
        if (prog.main_idx < 0) { fail_plain("funcao 'main' nao encontrada"); return false; }
        prog.code.resize(prog.funcs.size);
        for (size_t i = 0; i < prog.funcs.size; ++i) {
            new (&prog.code[i]) kvec<IrOp>();
            if (!gen_function(static_cast<int>(i))) return false;
        }
        return !diag.failed();
    }

    Type* ty_char = nullptr; Type* ty_uchar = nullptr; Type* ty_short = nullptr; Type* ty_ushort = nullptr; Type* ty_int = nullptr; Type* ty_uint = nullptr;
    Type* ty_long = nullptr; Type* ty_ulong = nullptr; Type* ty_void = nullptr; Type* ty_bool = nullptr; Type* ty_ostream = nullptr;

private:
    kvec<Tok>* t_ = nullptr;
    size_t i_ = 0;
    int tu_ = 0;
    char unit_name_[64] = {0};
    kvec<Type*> types_{};
    kvec<Sym*> syms_{};
    kvec<Sym*> scope_{};
    struct Tag { char name[48]; Type* ty; int depth; };
    kvec<Tag> tags_{};
    kvec<Ex*> exs_{};
    kvec<St*> sts_{};
    struct StrLit { int64_t off; const char* p; uint32_t len; };
    kvec<StrLit> strs_{};
    int depth_ = 0;
    int64_t frame_ = 0;       // bytes de locais da funcao atual
    Type* cur_ret_ = nullptr;
    int cur_func_ = -1;
    int labels_ = 0;

    // ------------- erros
    void fail(const char* m) { if (!diag.failed()) { kstd::strcpy_safe(diag.msg, m, sizeof(diag.msg)); diag.line = peek().line; kstd::strcpy_safe(diag.file, unit_name_, sizeof(diag.file)); } }
    void fail_tok(const char* m, const Tok& t) {
        if (diag.failed()) return;
#ifdef FORGE_DEBUG
        for (size_t k = i_ > 12 ? i_ - 12 : 0; k < i_ + 3 && k < t_->size; ++k) { const Tok& q = (*t_)[k]; forge_dbg(q.p, q.t == T::STR ? 0 : q.len, q.line); }
#endif
        char b[256];
        kstd::strcpy_safe(b, m, sizeof(b));
        if (t.t == T::ID || t.t == T::OP) { kstd::strcat_safe(b, " '", sizeof(b)); size_t l = kstd::strlen(b); size_t n = t.len < 60 ? t.len : 60; if (l + n + 2 < sizeof(b)) { memcpy(b + l, t.p, n); b[l + n] = 0; } kstd::strcat_safe(b, "'", sizeof(b)); }
        kstd::strcpy_safe(diag.msg, b, sizeof(diag.msg));
        diag.line = t.line;
        kstd::strcpy_safe(diag.file, unit_name_, sizeof(diag.file));
    }
    void fail_plain(const char* m) { if (!diag.failed()) kstd::strcpy_safe(diag.msg, m, sizeof(diag.msg)); }

    // ------------- tokens
    const Tok& peek(size_t k = 0) const { size_t j = i_ + k; return (*t_)[j < t_->size ? j : t_->size - 1]; }
    Tok next() { Tok t = peek(); if (i_ < t_->size - 1) ++i_; return t; }
    static bool tis(const Tok& t, const char* s) { return (t.t == T::ID || t.t == T::OP) && t.len == kstd::strlen(s) && !memcmp(t.p, s, t.len); }
    bool is(const char* s, size_t k = 0) const { return tis(peek(k), s); }
    bool accept(const char* s) { if (is(s)) { next(); return true; } return false; }
    void expect(const char* s) { if (!accept(s)) { char m[64] = "esperado '"; kstd::strcat_safe(m, s, sizeof(m)); kstd::strcat_safe(m, "' antes de", sizeof(m)); fail_tok(m, peek()); } }
    void name_of(const Tok& t, char* out, size_t n) { size_t l = t.len < n - 1 ? t.len : n - 1; memcpy(out, t.p, l); out[l] = 0; }

    // ------------- tipos
    Type* new_type(TK k, int64_t size, int align, bool uns = false) {
        Type* t = static_cast<Type*>(kmalloc(sizeof(Type)));
        new (t) Type();
        t->k = k; t->size = size; t->align = align; t->uns = uns; t->complete = true; t->len = 0;
        types_.push(t);
        return t;
    }
    void init_types() {
        ty_void = new_type(TK::VOID, 1, 1); ty_bool = new_type(TK::BOOL, 1, 1, true);
        ty_char = new_type(TK::CHAR, 1, 1); ty_uchar = new_type(TK::CHAR, 1, 1, true);
        ty_short = new_type(TK::SHORT, 2, 2); ty_ushort = new_type(TK::SHORT, 2, 2, true);
        ty_int = new_type(TK::INT, 4, 4); ty_uint = new_type(TK::INT, 4, 4, true);
        ty_long = new_type(TK::LONG, 8, 8); ty_ulong = new_type(TK::LONG, 8, 8, true);
        ty_ostream = new_type(TK::OSTREAM, 8, 8);
    }
    Type* ptr_to(Type* b) { Type* t = new_type(TK::PTR, 8, 8, true); t->base = b; return t; }
    Type* array_of(Type* b, int64_t n) { Type* t = new_type(TK::ARRAY, n >= 0 ? b->size * n : 0, b->align); t->base = b; t->len = n; t->complete = n >= 0; return t; }
    static bool is_int(const Type* t) { return t->k == TK::BOOL || t->k == TK::CHAR || t->k == TK::SHORT || t->k == TK::INT || t->k == TK::LONG; }
    static bool is_ptr(const Type* t) { return t->k == TK::PTR || t->k == TK::ARRAY; }
    static bool is_scalar(const Type* t) { return is_int(t) || t->k == TK::PTR || t->k == TK::OSTREAM; }

    // ------------- escopos
    Sym* lookup(const char* n) {
        for (size_t i = scope_.size; i > 0; --i) {
            Sym* s = scope_[i - 1];
            if (s->is_static && s->depth == 0 && s->tu != tu_) continue;
            if (kstd::streq(s->name, n)) return s;
        }
        return nullptr;
    }
    Sym* lookup_tok(const Tok& t) { char n[64]; name_of(t, n, sizeof(n)); return lookup(n); }
    Sym* add_sym(const char* n, SK k, Type* ty) {
        Sym* s = static_cast<Sym*>(kmalloc(sizeof(Sym)));
        new (s) Sym();
        kstd::strcpy_safe(s->name, n, sizeof(s->name));
        s->k = k; s->ty = ty; s->tu = tu_; s->depth = depth_;
        syms_.push(s);
        scope_.push(s);
        return s;
    }
    Type* find_tag(const char* n) { for (size_t i = tags_.size; i > 0; --i) if (kstd::streq(tags_[i - 1].name, n)) return tags_[i - 1].ty; return nullptr; }
    void pop_scope(size_t mark, size_t tag_mark) { scope_.size = mark; tags_.size = tag_mark; }

    // ------------- nos
    Ex* ex(E k, Type* ty, int line = -1) {
        Ex* e = static_cast<Ex*>(kmalloc(sizeof(Ex)));
        new (e) Ex();
        e->k = k; e->ty = ty; e->line = line >= 0 ? line : peek().line;
        exs_.push(e);
        return e;
    }
    St* st(S k) {
        St* s = static_cast<St*>(kmalloc(sizeof(St)));
        new (s) St();
        s->k = k; s->line = peek().line;
        sts_.push(s);
        return s;
    }
    Ex* num(int64_t v, Type* ty = nullptr) { Ex* e = ex(E::NUM, ty ? ty : ty_int); e->v = v; return e; }

    // ================================================================ declaracoes
    bool is_type_start() {
        const Tok& t = peek();
        if (t.t != T::ID) return false;
        static constexpr const char* KW[] = {"void", "char", "short", "int", "long", "signed", "unsigned", "struct", "union", "enum", "const", "volatile",
                                             "static", "extern", "register", "inline", "typedef", "_Bool", "bool", "auto", "constexpr", "size_t_", "__inline", "restrict"};
        for (const char* k : KW) if (tis(t, k)) return true;
        if (tis(t, "std") && is("::", 1)) return false;
        Sym* s = lookup_tok(t);
        return s && s->k == SK::TYPEDEF;
    }

    struct DeclSpec { Type* ty; bool is_static, is_extern, is_typedef, is_auto; };

    DeclSpec decl_spec() {
        DeclSpec d{nullptr, false, false, false, false};
        int sign = 0;  // -1 signed, 1 unsigned
        int longs = 0, shorts = 0;
        bool saw_int = false, saw_char = false, saw_void = false, saw_bool = false;
        Type* named = nullptr;
        for (;;) {
            const Tok& t = peek();
            if (t.t != T::ID) break;
            if (tis(t, "const") || tis(t, "volatile") || tis(t, "register") || tis(t, "inline") || tis(t, "__inline") || tis(t, "restrict") || tis(t, "constexpr")) { next(); continue; }
            if (tis(t, "static")) { d.is_static = true; next(); continue; }
            if (tis(t, "extern")) { d.is_extern = true; next(); continue; }
            if (tis(t, "typedef")) { d.is_typedef = true; next(); continue; }
            if (tis(t, "auto")) { d.is_auto = true; next(); continue; }
            if (tis(t, "signed")) { sign = -1; next(); continue; }
            if (tis(t, "unsigned")) { sign = 1; next(); continue; }
            if (tis(t, "long")) { ++longs; next(); continue; }
            if (tis(t, "short")) { ++shorts; next(); continue; }
            if (tis(t, "int")) { saw_int = true; next(); continue; }
            if (tis(t, "char")) { saw_char = true; next(); continue; }
            if (tis(t, "void")) { saw_void = true; next(); continue; }
            if (tis(t, "_Bool") || tis(t, "bool")) { saw_bool = true; next(); continue; }
            if (tis(t, "float") || tis(t, "double")) { fail_tok("ponto flutuante nao e suportado pelo GiraForge CC:", t); return d; }
            if (tis(t, "struct") || tis(t, "union")) { named = struct_spec(); continue; }
            if (tis(t, "enum")) { named = enum_spec(); continue; }
            if (!named && !saw_int && !saw_char && !saw_void && !saw_bool && !longs && !shorts && !sign) {
                Sym* s = lookup_tok(t);
                if (s && s->k == SK::TYPEDEF) { named = s->ty; next(); continue; }
            }
            break;
        }
        if (named) d.ty = named;
        else if (saw_void) d.ty = ty_void;
        else if (saw_bool) d.ty = ty_bool;
        else if (saw_char) d.ty = sign > 0 ? ty_uchar : ty_char;
        else if (shorts) d.ty = sign > 0 ? ty_ushort : ty_short;
        else if (longs) d.ty = sign > 0 ? ty_ulong : ty_long;
        else if (saw_int || sign) d.ty = sign > 0 ? ty_uint : ty_int;
        else if (d.is_auto) d.ty = nullptr;
        else d.ty = ty_int;
        return d;
    }

    Type* struct_spec() {
        bool uni = is("union");
        next();
        char tag[48] = {0};
        if (peek().t == T::ID) name_of(next(), tag, sizeof(tag));
        Type* t = tag[0] ? find_tag(tag) : nullptr;
        if (!is("{")) {
            if (!t) { t = new_type(TK::STRUCT, 0, 1); t->complete = false; t->is_union = uni; kstd::strcpy_safe(t->tag, tag, sizeof(t->tag)); tags_.push({{0}, t, depth_}); kstd::strcpy_safe(tags_.back().name, tag, 48); }
            return t;
        }
        if (!t || t->complete) {
            t = new_type(TK::STRUCT, 0, 1);
            t->is_union = uni;
            kstd::strcpy_safe(t->tag, tag, sizeof(t->tag));
            if (tag[0]) { tags_.push({{0}, t, depth_}); kstd::strcpy_safe(tags_.back().name, tag, 48); }
            if (cpp && tag[0]) { Sym* ts = add_sym(tag, SK::TYPEDEF, t); ts->is_static = true; }
        }
        next();
        int64_t off = 0, maxsz = 0;
        int align = 1;
        while (!diag.failed() && !is("}")) {
            DeclSpec ds = decl_spec();
            if (!ds.ty) { fail("tipo esperado no membro"); return t; }
            do {
                char nm[64] = {0};
                Type* mt = declarator(ds.ty, nm, sizeof(nm));
                if (accept(":")) { int64_t bits; if (!const_expr(bits)) return t; fail("campos de bits nao sao suportados"); return t; }
                if (!mt->complete && !(mt->k == TK::ARRAY && is("}"))) { fail("membro de tipo incompleto"); return t; }
                int a = mt->align;
                if (!uni) off = (off + a - 1) / a * a;
                Member m{};
                kstd::strcpy_safe(m.name, nm, sizeof(m.name));
                m.ty = mt;
                m.offset = static_cast<int>(uni ? 0 : off);
                t->members.push(m);
                if (uni) { if (mt->size > maxsz) maxsz = mt->size; } else off += mt->size;
                if (a > align) align = a;
            } while (accept(","));
            expect(";");
        }
        expect("}");
        int64_t sz = uni ? maxsz : off;
        t->size = (sz + align - 1) / align * align;
        t->align = align;
        t->complete = true;
        return t;
    }

    Type* enum_spec() {
        next();
        char tag[48] = {0};
        if (peek().t == T::ID) name_of(next(), tag, sizeof(tag));
        if (cpp && tag[0]) { Sym* ts = add_sym(tag, SK::TYPEDEF, ty_int); ts->is_static = true; }
        if (!accept("{")) return ty_int;
        int64_t v = 0;
        while (!diag.failed() && !is("}")) {
            Tok n = next();
            if (n.t != T::ID) { fail_tok("nome de enumerador esperado", n); return ty_int; }
            if (accept("=")) { if (!const_expr(v)) return ty_int; }
            char nm[64]; name_of(n, nm, sizeof(nm));
            Sym* s = add_sym(nm, SK::ENUMC, ty_int);
            s->off = v++;
            if (!accept(",")) break;
        }
        expect("}");
        return ty_int;
    }

    // declarador: ponteiros, nome, sufixos [] e () ; suporta (*nome)(params)
    Type* declarator(Type* base, char* name, size_t nlen, kvec<Sym*>* params_out = nullptr) {
        while (accept("*")) { base = ptr_to(base); while (is("const") || is("volatile") || is("restrict")) next(); }
        if (is("&") || is("&&")) { fail("referencias C++ nao sao suportadas pelo GiraForge CC (use ponteiros)"); return base; }
        if (is("(") && (is("*", 1) || is("^", 1))) {
            // ponteiro para funcao/array: (*nome)(...)
            next();
            int stars = 0;
            while (accept("*")) ++stars;
            if (peek().t == T::ID) name_of(next(), name, nlen);
            expect(")");
            Type* inner = suffix(base, params_out);
            for (int i = 0; i < stars; ++i) inner = ptr_to(inner);
            return inner;
        }
        if (peek().t == T::ID && !is_type_start()) name_of(next(), name, nlen);
        return suffix(base, params_out);
    }

    Type* suffix(Type* base, kvec<Sym*>* params_out) {
        if (accept("[")) {
            int64_t n = -1;
            if (!is("]")) { if (!const_expr(n)) return base; if (n < 0) { fail("tamanho de array negativo"); return base; } }
            expect("]");
            Type* inner = suffix(base, nullptr);
            return array_of(inner, n);
        }
        if (accept("(")) {
            Type* f = new_type(TK::FUNC, 1, 1);
            f->base = base;
            if (is("void") && is(")", 1)) { next(); }
            while (!diag.failed() && !is(")")) {
                if (accept("...")) { f->variadic = true; break; }
                DeclSpec ds = decl_spec();
                if (!ds.ty) { fail("tipo de parametro esperado"); return f; }
                char pn[64] = {0};
                Type* pt = declarator(ds.ty, pn, sizeof(pn));
                if (pt->k == TK::ARRAY) pt = ptr_to(pt->base);
                if (pt->k == TK::FUNC) pt = ptr_to(pt);
                if (pt->k == TK::STRUCT) { fail("struct passada por valor nao e suportada (use ponteiro)"); return f; }
                f->params.push(pt);
                if (params_out) { Sym* s = static_cast<Sym*>(kmalloc(sizeof(Sym))); new (s) Sym(); kstd::strcpy_safe(s->name, pn, sizeof(s->name)); s->k = SK::ARG; s->ty = pt; s->off = static_cast<int64_t>(params_out->size); syms_.push(s); params_out->push(s); }
                if (!accept(",")) break;
            }
            expect(")");
            if (base->k == TK::STRUCT) { fail("retorno de struct por valor nao e suportado (use ponteiro)"); }
            return f;
        }
        return base;
    }

    Type* type_name() {
        DeclSpec ds = decl_spec();
        if (!ds.ty) { fail("tipo esperado"); return ty_int; }
        char nm[64];
        return declarator(ds.ty, nm, sizeof(nm));
    }

    bool const_expr(int64_t& v) {
        Ex* e = conditional();
        if (diag.failed()) return false;
        if (!fold(e, v)) { fail("expressao constante esperada"); return false; }
        return true;
    }
    bool fold(Ex* e, int64_t& v) {
        int64_t a, b;
        switch (e->k) {
            case E::NUM: v = e->v; return true;
            case E::CAST: if (!fold(e->a, a)) return false; v = trunc_to(a, e->ty); return true;
            case E::UNARY: if (!fold(e->a, a)) return false; v = e->op == '-' ? -a : e->op == '~' ? ~a : !a; return true;
            case E::BIN:
                if (!fold(e->a, a) || !fold(e->b, b)) return false;
                switch (e->op) {
                    case BK_ADD: v = static_cast<int64_t>(static_cast<uint64_t>(a) + static_cast<uint64_t>(b)); break;
                    case BK_SUB: v = static_cast<int64_t>(static_cast<uint64_t>(a) - static_cast<uint64_t>(b)); break;
                    case BK_MUL: v = static_cast<int64_t>(static_cast<uint64_t>(a) * static_cast<uint64_t>(b)); break;
                    case BK_SDIV: case BK_UDIV: if (!b) return false; v = e->op == BK_UDIV ? static_cast<int64_t>(static_cast<uint64_t>(a) / static_cast<uint64_t>(b)) : a / b; break;
                    case BK_SMOD: case BK_UMOD: if (!b) return false; v = e->op == BK_UMOD ? static_cast<int64_t>(static_cast<uint64_t>(a) % static_cast<uint64_t>(b)) : a % b; break;
                    case BK_AND: v = a & b; break; case BK_OR: v = a | b; break; case BK_XOR: v = a ^ b; break;
                    case BK_SHL: v = static_cast<int64_t>(static_cast<uint64_t>(a) << (b & 63)); break;
                    case BK_SAR: v = a >> (b & 63); break; case BK_SHR: v = static_cast<int64_t>(static_cast<uint64_t>(a) >> (b & 63)); break;
                    default: return false;
                }
                v = trunc_to(v, e->ty);
                return true;
            case E::CMP:
                if (!fold(e->a, a) || !fold(e->b, b)) return false;
                switch (e->op) {
                    case CK_EQ: v = a == b; break; case CK_NE: v = a != b; break; case CK_SLT: v = a < b; break; case CK_SLE: v = a <= b; break;
                    case CK_SGT: v = a > b; break; case CK_SGE: v = a >= b; break;
                    case CK_ULT: v = static_cast<uint64_t>(a) < static_cast<uint64_t>(b); break; case CK_ULE: v = static_cast<uint64_t>(a) <= static_cast<uint64_t>(b); break;
                    case CK_UGT: v = static_cast<uint64_t>(a) > static_cast<uint64_t>(b); break; default: v = static_cast<uint64_t>(a) >= static_cast<uint64_t>(b); break;
                }
                return true;
            case E::LAND: if (!fold(e->a, a) || !fold(e->b, b)) return false; v = a && b; return true;
            case E::LOR: if (!fold(e->a, a) || !fold(e->b, b)) return false; v = a || b; return true;
            case E::COND: { int64_t c; if (!fold(e->a, c) || !fold(e->b, a) || !fold(e->c, b)) return false; v = c ? a : b; return true; }
            default: return false;
        }
    }
    static int64_t trunc_to(int64_t v, const Type* t) {
        if (!t) return v;
        switch (t->size) {
            case 1: if (t->k == TK::BOOL) return v != 0; return t->uns ? static_cast<int64_t>(static_cast<uint8_t>(v)) : static_cast<int64_t>(static_cast<int8_t>(v));
            case 2: return t->uns ? static_cast<int64_t>(static_cast<uint16_t>(v)) : static_cast<int64_t>(static_cast<int16_t>(v));
            case 4: return t->uns ? static_cast<int64_t>(static_cast<uint32_t>(v)) : static_cast<int64_t>(static_cast<int32_t>(v));
            default: return v;
        }
    }

    // ------------- nivel superior
    void top_level() {
        if (accept(";")) return;
        if (is("using")) { while (!is(";") && peek().t != T::END) next(); accept(";"); return; }
        if (is("namespace")) { fail_tok("namespaces C++ nao sao suportados", peek()); return; }
        if (is("class") || is("template")) { fail_tok("classes/templates C++ nao sao suportados pelo GiraForge CC:", peek()); return; }
        if (is("extern") && peek(1).t == T::STR) { next(); next(); if (accept("{")) { while (!diag.failed() && !is("}") && peek().t != T::END) top_level(); expect("}"); } return; }
        DeclSpec ds = decl_spec();
        if (diag.failed()) return;
        if (!ds.ty) { fail("tipo esperado"); return; }
        if (accept(";")) return; // struct/enum isolado
        for (;;) {
            char nm[64] = {0};
            kvec<Sym*> params;
            Tok at = peek();
            Type* t = declarator(ds.ty, nm, sizeof(nm), &params);
            if (diag.failed()) { params.release(); return; }
            if (!nm[0]) { fail_tok("nome esperado na declaracao", at); params.release(); return; }
            if (ds.is_typedef) { Sym* s = add_sym(nm, SK::TYPEDEF, t); s->is_static = true; params.release(); }
            else if (t->k == TK::FUNC) {
                Sym* s = declare_func(nm, t, ds.is_static);
                if (is("{")) {
                    if (s->defined) { fail_tok("funcao redefinida:", at); params.release(); return; }
                    function_body(s, params);
                    params.release();
                    return;
                }
                params.release();
            } else {
                params.release();
                global_var(nm, t, ds);
            }
            if (diag.failed()) return;
            if (accept(",")) continue;
            expect(";");
            return;
        }
    }

    Sym* declare_func(const char* nm, Type* t, bool is_static) {
        Sym* s = lookup(nm);
        if (s && s->k == SK::FUNC) {
            if (t->params.size && s->ty->params.size != t->params.size && !s->ty->variadic) { fail("declaracao conflitante de funcao"); return s; }
            if (t->params.size) s->ty = t;
            return s;
        }
        s = add_sym(nm, SK::FUNC, t);
        s->is_static = is_static;
        s->depth = 0;
        if (depth_ > 0) { // funcoes declaradas dentro de blocos tem escopo de arquivo
            scope_.size--;
            size_t pos = 0;
            while (pos < scope_.size && scope_[pos]->depth == 0) ++pos;
            scope_.insert(pos, s);
        }
        Func f{};
        f.sym = s;
        s->idx = static_cast<int>(prog.funcs.size);
        static constexpr const char* SYS[] = {"__sys_write", "__sys_read", "__sys_open", "__sys_close", "__sys_mmap", "__sys_exit"};
        for (int k = 0; k < 6; ++k) if (kstd::streq(nm, SYS[k])) { f.synthetic_sys = true; f.sys_kind = k + 1; s->defined = true; }
        prog.funcs.push(f);
        return s;
    }

    bool used_func(int idx) {
        for (size_t i = 0; i < exs_.size; ++i) if ((exs_[i]->k == E::VAR) && exs_[i]->sym && exs_[i]->sym->k == SK::FUNC && exs_[i]->sym->idx == idx) return true;
        for (size_t i = 0; i < prog.relocs.size; ++i) if (prog.relocs[i].to_func && prog.relocs[i].target == idx) return true;
        return false;
    }

    // ------------- variaveis globais e inicializadores estaticos
    void global_var(const char* nm, Type* t, DeclSpec& ds) {
        Sym* prev = lookup(nm);
        if (prev && prev->k == SK::GLOBAL && prev->depth == 0 && (prev->is_extern || ds.is_extern)) {
            if (ds.is_extern) return;
            prev->is_extern = false;
            // definicao apos extern: reaproveita o simbolo
            if (prev->ty->k == TK::ARRAY && !prev->ty->complete) prev->ty = t;
            if (accept("=")) static_init(prev, prev->ty);
            return;
        }
        Sym* s = add_sym(nm, SK::GLOBAL, t);
        s->is_static = ds.is_static;
        s->is_extern = ds.is_extern;
        s->depth = 0;
        if (ds.is_extern) { s->off = -1; return; }
        if (accept("=")) static_init(s, t);
        else {
            if (!t->complete) { if (t->k == TK::ARRAY) t = s->ty = array_of(t->base, 1); else { fail("variavel de tipo incompleto"); return; } }
            s->off = alloc_bss(t);
        }
    }
    int64_t alloc_data(Type* t, const kbuf* init) {
        int a = t->align < 8 ? t->align : 8;
        while (prog.data.size % static_cast<size_t>(a)) prog.data.push(0);
        int64_t off = static_cast<int64_t>(prog.data.size);
        for (int64_t i = 0; i < t->size; ++i) prog.data.push(0);
        if (init) memcpy(prog.data.data + off, init->data, static_cast<size_t>(t->size));
        return off;
    }
    int64_t alloc_bss(Type* t) {
        int64_t a = t->align < 8 ? t->align : 8;
        if (t->size >= 16) a = 16;
        prog.bss = (prog.bss + a - 1) / a * a;
        int64_t off = BSS_FLAG + prog.bss;
        prog.bss += t->size;
        return off;
    }
    int64_t string_lit(const char* p, uint32_t len) {
        for (size_t i = 0; i < strs_.size; ++i) if (strs_[i].len == len && !memcmp(strs_[i].p, p, len)) return strs_[i].off;
        int64_t off = static_cast<int64_t>(prog.data.size);
        prog.data.append(p, len);
        prog.data.push(0);
        strs_.push({off, prog.data.data + off, len});
        // a referencia ao buffer de dados muda com realloc: guarda copia estavel
        char* stable = static_cast<char*>(kmalloc(len + 1));
        memcpy(stable, p, len); stable[len] = 0;
        stable_.push(stable);
        strs_.back().p = stable;
        return off;
    }
    kvec<char*> stable_{};

    // inicializador de dados estaticos: escreve diretamente em prog.data
    void static_init(Sym* s, Type* t) {
        // array sem tamanho: descobre pelo inicializador
        if (t->k == TK::ARRAY && t->len < 0) {
            if (peek().t == T::STR && t->base->size == 1) { t = s->ty = array_of(t->base, peek().len + 1); }
            else if (is("{")) {
                size_t save = i_;
                int64_t n = count_init_elems();
                i_ = save;
                t = s->ty = array_of(t->base, n);
            }
        }
        if (!t->complete) { fail("inicializador para tipo incompleto"); return; }
        s->off = alloc_data(t, nullptr);
        init_data(s->off, t);
    }
    int64_t count_init_elems() {
        expect("{");
        int64_t n = 0;
        int lvl = 0;
        bool any = false;
        while (peek().t != T::END) {
            if (is("{")) ++lvl;
            if (is("}")) { if (!lvl) break; --lvl; }
            if (is(",") && !lvl) { ++n; any = false; next(); continue; }
            any = true;
            next();
        }
        return n + (any ? 1 : 0);
    }
    void put_data(int64_t off, int64_t v, int64_t size) { for (int64_t i = 0; i < size; ++i) prog.data.data[off + i] = static_cast<char>(static_cast<uint64_t>(v) >> (8 * i)); }
    void init_data(int64_t off, Type* t) {
        if (diag.failed()) return;
        if (t->k == TK::ARRAY) {
            if (peek().t == T::STR && t->base->size == 1) {
                Tok sTok = next();
                // concatena strings adjacentes
                kbuf all; all.append(sTok.p, sTok.len);
                while (peek().t == T::STR) { Tok u = next(); all.append(u.p, u.len); }
                int64_t n = static_cast<int64_t>(all.size) < t->len ? static_cast<int64_t>(all.size) : t->len;
                memcpy(prog.data.data + off, all.data, static_cast<size_t>(n));
                all.release();
                return;
            }
            bool brace = accept("{");
            for (int64_t i = 0; !diag.failed() && (brace ? !is("}") : i < 1); ++i) {
                if (i >= t->len) { fail("excesso de elementos no inicializador"); return; }
                init_data(off + i * t->base->size, t->base);
                if (!accept(",")) break;
            }
            if (brace) expect("}");
            return;
        }
        if (t->k == TK::STRUCT) {
            bool brace = accept("{");
            for (size_t i = 0; !diag.failed() && i < t->members.size; ++i) {
                if (brace && is("}")) break;
                if (accept(".")) { // designador .campo =
                    char nm[48]; name_of(next(), nm, sizeof(nm)); expect("=");
                    for (size_t k = 0; k < t->members.size; ++k) if (kstd::streq(t->members[k].name, nm)) i = k;
                }
                init_data(off + t->members[i].offset, t->members[i].ty);
                if (!accept(",")) break;
                if (t->is_union) break;
            }
            if (brace) expect("}");
            return;
        }
        bool brace = accept("{");
        Ex* e = assign_expr();
        if (brace) { accept(","); expect("}"); }
        if (diag.failed()) return;
        int64_t v;
        // ponteiro para string / endereco de global / funcao
        if (e->k == E::CAST && is_ptr(e->ty)) e = e->a;
        if (e->k == E::STR) { put_data(off, 0, 8); prog.relocs.push({off, false, e->v}); return; }
        if (e->k == E::ADDR && e->a->k == E::VAR && e->a->sym->k == SK::GLOBAL) { prog.relocs.push({off, false, e->a->sym->off}); return; }
        if (e->k == E::VAR && e->sym->k == SK::FUNC) { prog.relocs.push({off, true, e->sym->idx}); return; }
        if (e->k == E::VAR && e->sym->k == SK::GLOBAL && e->ty->k == TK::ARRAY) { prog.relocs.push({off, false, e->sym->off}); return; }
        if (e->k == E::BIN && e->op == BK_ADD && e->a->k == E::STR) { int64_t k2; if (fold(e->b, k2)) { prog.relocs.push({off, false, e->a->v + k2}); return; } }
        if (!fold(e, v)) { fail("inicializador global precisa ser constante"); return; }
        put_data(off, trunc_to(v, t), t->size);
    }

    // ------------- funcoes
    void function_body(Sym* s, kvec<Sym*>& params) {
        Func& f = prog.funcs[static_cast<size_t>(s->idx)];
        s->defined = true;
        size_t mark = scope_.size, tmark = tags_.size;
        ++depth_;
        frame_ = 0;
        cur_ret_ = s->ty->base;
        cur_func_ = s->idx;
        for (size_t i = 0; i < params.size; ++i) { params[i]->depth = depth_; params[i]->tu = tu_; if (params[i]->name[0]) scope_.push(params[i]); }
        f.nparams = static_cast<int>(params.size);
        St* body = compound();
        --depth_;
        pop_scope(mark, tmark);
        prog.funcs[static_cast<size_t>(s->idx)].body = body;
        prog.funcs[static_cast<size_t>(s->idx)].frame = (frame_ + 15) & ~int64_t(15);
    }

    int64_t alloc_local(Type* t) {
        int64_t a = t->align < 8 ? t->align : 8;
        if (t->size >= 16 && a < 8) a = 8;
        frame_ += t->size;
        frame_ = (frame_ + a - 1) / a * a;
        if (frame_ > (64 << 20)) { fail("quadro de pilha grande demais"); }
        return -frame_;
    }

    // ================================================================ comandos
    St* compound() {
        expect("{");
        St* b = st(S::BLOCK);
        size_t mark = scope_.size, tmark = tags_.size;
        ++depth_;
        while (!diag.failed() && !is("}") && peek().t != T::END) {
            ++lines_parsed;
            if (is_type_start() && !(is("std") && is("::", 1))) local_decl(b);
            else { St* s = statement(); if (s) b->kids.push(s); }
        }
        expect("}");
        --depth_;
        pop_scope(mark, tmark);
        return b;
    }

    void local_decl(St* blk) {
        DeclSpec ds = decl_spec();
        if (diag.failed()) return;
        if (accept(";")) return;
        for (;;) {
            char nm[64] = {0};
            Tok at = peek();
            Type* t = ds.ty ? declarator(ds.ty, nm, sizeof(nm)) : nullptr;
            if (!ds.ty) { if (peek().t == T::ID) name_of(next(), nm, sizeof(nm)); }
            if (diag.failed()) return;
            if (!nm[0]) { fail_tok("nome esperado", at); return; }
            if (ds.is_typedef) { add_sym(nm, SK::TYPEDEF, t); }
            else if (t && t->k == TK::FUNC) { declare_func(nm, t, ds.is_static); }
            else if (ds.is_static || ds.is_extern) {
                // static local: armazenado em dados globais com nome unico
                Sym* s = add_sym(nm, SK::GLOBAL, t);
                s->is_extern = ds.is_extern;
                if (ds.is_extern) { Sym* g = nullptr; for (size_t i = 0; i < scope_.size; ++i) if (scope_[i]->depth == 0 && kstd::streq(scope_[i]->name, nm) && scope_[i] != s) g = scope_[i]; if (g) { s->off = g->off; s->ty = g->ty; } }
                else if (accept("=")) static_init(s, t);
                else s->off = alloc_bss(t);
            } else {
                if (!t) { // auto x = expr;
                    expect("=");
                    Ex* init = assign_expr();
                    if (diag.failed()) return;
                    t = decay(init)->ty;
                    Sym* s = add_sym(nm, SK::LOCAL, t);
                    s->off = alloc_local(t);
                    St* e = st(S::EXPR);
                    e->e = make_assign(var_ref(s), init);
                    blk->kids.push(e);
                } else {
                    bool has_init = is("=");
                    if (t->k == TK::ARRAY && t->len < 0 && has_init) {
                        if (peek(1).t == T::STR) t = array_of(t->base, peek(1).len + 1);
                        else { size_t save = i_; next(); int64_t n = count_init_elems(); i_ = save; t = array_of(t->base, n); }
                    }
                    if (!t->complete) { fail_tok("variavel local de tipo incompleto:", at); return; }
                    if (t->k == TK::VOID) { fail_tok("variavel do tipo void:", at); return; }
                    Sym* s = add_sym(nm, SK::LOCAL, t);
                    s->off = alloc_local(t);
                    if (accept("=")) local_init(blk, s);
                }
            }
            if (diag.failed()) return;
            if (accept(",")) continue;
            expect(";");
            return;
        }
    }

    Ex* var_ref(Sym* s) { Ex* e = ex(E::VAR, s->ty); e->sym = s; return e; }

    void local_init(St* blk, Sym* s) {
        Type* t = s->ty;
        if ((t->k == TK::ARRAY || t->k == TK::STRUCT) && (is("{") || peek().t == T::STR)) {
            // zera o objeto e grava cada elemento
            St* z = st(S::EXPR);
            Ex* ze = ex(E::ZERO, ty_void);
            ze->a = addr_of(var_ref(s));
            ze->v = t->size;
            z->e = ze;
            blk->kids.push(z);
            init_elems(blk, addr_of(var_ref(s)), t);
            return;
        }
        Ex* init = assign_expr();
        if (diag.failed()) return;
        St* e = st(S::EXPR);
        e->e = make_assign(var_ref(s), init);
        blk->kids.push(e);
    }
    // base: expressao ponteiro para o inicio do objeto
    void init_elems(St* blk, Ex* base, Type* t) {
        if (diag.failed()) return;
        if (t->k == TK::ARRAY && peek().t == T::STR && t->base->size == 1) {
            Tok s = next();
            int64_t off = string_lit(s.p, s.len);
            int64_t n = static_cast<int64_t>(s.len) + 1 < t->len ? static_cast<int64_t>(s.len) + 1 : t->len;
            St* c = st(S::EXPR);
            Ex* ce = ex(E::COPY, ty_void);
            ce->a = base;
            Ex* src = ex(E::STR, ptr_to(ty_char)); src->v = off;
            ce->b = src;
            ce->v = n;
            c->e = ce;
            blk->kids.push(c);
            return;
        }
        if (t->k == TK::ARRAY) {
            bool brace = accept("{");
            for (int64_t i = 0; !diag.failed() && (brace ? !is("}") : i < 1); ++i) {
                if (i >= t->len) { fail("excesso de elementos no inicializador"); return; }
                Ex* elem = ex(E::OFFSET, ptr_to(t->base));
                elem->a = base; elem->v = i * t->base->size;
                init_elems(blk, elem, t->base);
                if (!accept(",")) break;
            }
            if (brace) expect("}");
            return;
        }
        if (t->k == TK::STRUCT) {
            bool brace = accept("{");
            for (size_t i = 0; !diag.failed() && i < t->members.size; ++i) {
                if (brace && is("}")) break;
                if (accept(".")) { char nm[48]; name_of(next(), nm, sizeof(nm)); expect("="); for (size_t k = 0; k < t->members.size; ++k) if (kstd::streq(t->members[k].name, nm)) i = k; }
                Ex* m = ex(E::OFFSET, ptr_to(t->members[i].ty));
                m->a = base; m->v = t->members[i].offset;
                init_elems(blk, m, t->members[i].ty);
                if (!accept(",")) break;
            }
            if (brace) expect("}");
            return;
        }
        bool brace = accept("{");
        Ex* v = assign_expr();
        if (brace) { accept(","); expect("}"); }
        if (diag.failed()) return;
        Ex* lv = ex(E::DEREF, t);
        lv->a = base;
        St* s = st(S::EXPR);
        s->e = make_assign(lv, v);
        blk->kids.push(s);
    }

    St* statement() {
        if (diag.failed()) return nullptr;
        Tok t = peek();
        if (is("{")) return compound();
        if (accept(";")) return st(S::NOP);
        if (accept("if")) {
            St* s = st(S::IF);
            expect("(");
            s->e = cond_expr(expr());
            expect(")");
            s->a = sub_statement();
            if (accept("else")) s->b = sub_statement();
            return s;
        }
        if (accept("while")) {
            St* s = st(S::WHILE);
            expect("(");
            s->e = cond_expr(expr());
            expect(")");
            s->a = sub_statement();
            return s;
        }
        if (accept("do")) {
            St* s = st(S::DO);
            s->a = sub_statement();
            if (!accept("while")) { fail("esperado 'while' apos 'do'"); return s; }
            expect("(");
            s->e = cond_expr(expr());
            expect(")");
            expect(";");
            return s;
        }
        if (accept("for")) {
            St* s = st(S::FOR);
            expect("(");
            size_t mark = scope_.size, tmark = tags_.size;
            ++depth_;
            St* init = st(S::BLOCK);
            if (is_type_start()) local_decl(init);
            else { if (!is(";")) { St* e = st(S::EXPR); e->e = expr(); init->kids.push(e); } expect(";"); }
            s->b = init;
            if (!is(";")) s->e = cond_expr(expr());
            expect(";");
            if (!is(")")) s->e3 = expr();
            expect(")");
            s->a = sub_statement();
            --depth_;
            pop_scope(mark, tmark);
            return s;
        }
        if (accept("return")) {
            St* s = st(S::RET);
            if (!is(";")) {
                s->e = expr();
                if (!diag.failed() && cur_ret_->k == TK::VOID && s->e->ty->k != TK::VOID) { fail("retorno com valor em funcao void"); }
            } else if (cur_ret_->k != TK::VOID && !kstd::streq(prog.funcs[static_cast<size_t>(cur_func_)].sym->name, "main")) { /* aceito como em C: valor indefinido -> 0 */ }
            expect(";");
            return s;
        }
        if (accept("break")) { expect(";"); return st(S::BRK); }
        if (accept("continue")) { expect(";"); return st(S::CONT); }
        if (accept("switch")) {
            St* s = st(S::SWITCH);
            expect("(");
            s->e = decay(expr());
            expect(")");
            s->v = alloc_local(ty_long);
            s->a = sub_statement();
            return s;
        }
        if (accept("case")) {
            St* s = st(S::CASE);
            if (!const_expr(s->v)) return s;
            expect(":");
            return s;
        }
        if (accept("default")) { expect(":"); return st(S::DEFAULT); }
        if (accept("goto")) {
            St* s = st(S::GOTO);
            name_of(next(), s->name, sizeof(s->name));
            expect(";");
            return s;
        }
        if (t.t == T::ID && is(":", 1) && !is("::", 1)) {
            St* s = st(S::LABEL);
            name_of(next(), s->name, sizeof(s->name));
            next();
            return s;
        }
        St* s = st(S::EXPR);
        s->e = expr();
        expect(";");
        return s;
    }
    St* sub_statement() {
        if (is_type_start()) { St* b = st(S::BLOCK); size_t m = scope_.size, tm = tags_.size; local_decl(b); pop_scope(m, tm); return b; }
        return statement();
    }

    // ================================================================ expressoes
    Ex* decay(Ex* e) {
        if (!e || diag.failed()) return e ? e : num(0);
        if (e->ty->k == TK::ARRAY) { Ex* a = ex(E::ADDR, ptr_to(e->ty->base)); a->a = e; return a; }
        if (e->ty->k == TK::FUNC) { Ex* a = ex(E::ADDR, ptr_to(e->ty)); a->a = e; return a; }
        return e;
    }
    Ex* cond_expr(Ex* e) {
        e = decay(e);
        if (diag.failed()) return e;
        if (!is_scalar(e->ty)) fail("condicao precisa ser escalar");
        return e;
    }
    bool is_lvalue(Ex* e) { return e->k == E::VAR || e->k == E::DEREF; }
    Ex* addr_of(Ex* e) {
        if (e->k == E::DEREF) return e->a;
        Ex* a = ex(E::ADDR, ptr_to(e->ty));
        a->a = e;
        return a;
    }
    Type* arith_type(Type* a, Type* b) {
        if (a->k == TK::LONG || b->k == TK::LONG) return (a->k == TK::LONG && a->uns) || (b->k == TK::LONG && b->uns) ? ty_ulong : ty_long;
        if ((a->k == TK::INT && a->uns) || (b->k == TK::INT && b->uns)) return ty_uint;
        return ty_int;
    }
    Type* promote(Type* a) { if (a->k == TK::LONG || (a->k == TK::INT)) return a; return ty_int; }

    Ex* cast(Ex* e, Type* t) {
        if (e->ty == t) return e;
        Ex* c = ex(E::CAST, t);
        c->a = e;
        return c;
    }

    Ex* make_bin(int op, Ex* a, Ex* b) {
        a = decay(a); b = decay(b);
        if (diag.failed()) return a;
        // aritmetica de ponteiros
        if (op == BK_ADD || op == BK_SUB) {
            if (a->ty->k == TK::PTR && is_int(b->ty)) {
                Ex* e = ex(E::BIN, a->ty); e->op = op; e->a = a;
                int64_t sz = a->ty->base->k == TK::VOID ? 1 : a->ty->base->size;
                e->b = sz == 1 ? cast(b, ty_long) : make_bin(BK_MUL, cast(b, ty_long), num(sz, ty_long));
                return e;
            }
            if (op == BK_ADD && is_int(a->ty) && b->ty->k == TK::PTR) return make_bin(BK_ADD, b, a);
            if (op == BK_SUB && a->ty->k == TK::PTR && b->ty->k == TK::PTR) {
                Ex* d = ex(E::BIN, ty_long); d->op = BK_SUB; d->a = cast(a, ty_long); d->b = cast(b, ty_long);
                int64_t sz = a->ty->base->k == TK::VOID ? 1 : a->ty->base->size;
                if (sz == 1) return d;
                Ex* q = ex(E::BIN, ty_long); q->op = BK_SDIV; q->a = d; q->b = num(sz, ty_long);
                return q;
            }
        }
        if (!is_int(a->ty) || !is_int(b->ty)) { fail("operandos invalidos para operador binario"); return a; }
        Type* rt;
        if (op == BK_SHL || op == BK_SAR) { rt = promote(a->ty); if (op == BK_SAR && rt->uns) op = BK_SHR; }
        else {
            rt = arith_type(a->ty, b->ty);
            if (rt->uns) { if (op == BK_SDIV) op = BK_UDIV; if (op == BK_SMOD) op = BK_UMOD; }
        }
        Ex* e = ex(E::BIN, rt);
        e->op = op;
        e->a = cast(a, rt);
        e->b = (op == BK_SHL || op == BK_SAR || op == BK_SHR) ? b : cast(b, rt);
        return e;
    }
    Ex* make_cmp(int op, Ex* a, Ex* b) {
        a = decay(a); b = decay(b);
        if (diag.failed()) return a;
        bool uns = false;
        if (is_ptr(a->ty) || is_ptr(b->ty)) uns = true;
        else if (is_int(a->ty) && is_int(b->ty)) uns = arith_type(a->ty, b->ty)->uns;
        else { fail("comparacao invalida"); return a; }
        Ex* e = ex(E::CMP, ty_int);
        static constexpr int USW[] = {CK_EQ, CK_NE, CK_ULT, CK_ULE, CK_UGT, CK_UGE};
        e->op = uns && op >= CK_SLT ? USW[op] : op;
        Type* ct = uns ? ty_ulong : ty_long;
        if (is_int(a->ty) && is_int(b->ty)) { Type* at = arith_type(a->ty, b->ty); ct = at; }
        e->a = cast(a, ct);
        e->b = cast(b, ct);
        return e;
    }

    Ex* make_assign(Ex* lhs, Ex* rhs) {
        if (diag.failed()) return lhs;
        if (!is_lvalue(lhs)) { fail("lado esquerdo da atribuicao nao e lvalue"); return lhs; }
        if (lhs->ty->k == TK::ARRAY) { fail("atribuicao a array"); return lhs; }
        if (lhs->ty->k == TK::STRUCT) {
            if (rhs->ty != lhs->ty) { fail("atribuicao de struct de tipos diferentes"); return lhs; }
            Ex* c = ex(E::COPY, lhs->ty);
            c->a = addr_of(lhs); c->b = addr_of(rhs); c->v = lhs->ty->size;
            return c;
        }
        rhs = decay(rhs);
        if (!is_scalar(rhs->ty) && !diag.failed()) { fail("valor nao escalar na atribuicao"); return lhs; }
        Ex* e = ex(E::ASSIGN, lhs->ty);
        e->a = lhs;
        e->b = cast(rhs, lhs->ty);
        return e;
    }

    Ex* expr() {
        Ex* e = assign_expr();
        while (!diag.failed() && accept(",")) { Ex* c = ex(E::COMMA, nullptr); c->a = e; c->b = assign_expr(); c->ty = c->b->ty; e = c; }
        return e;
    }

    Ex* assign_expr() {
        Ex* l = conditional();
        if (diag.failed()) return l;
        if (accept("=")) return make_assign(l, assign_expr());
        struct AO { const char* op; int bk; };
        static constexpr AO AOS[] = {{"+=", BK_ADD}, {"-=", BK_SUB}, {"*=", BK_MUL}, {"/=", BK_SDIV}, {"%=", BK_SMOD}, {"&=", BK_AND}, {"|=", BK_OR}, {"^=", BK_XOR}, {"<<=", BK_SHL}, {">>=", BK_SAR}};
        for (const AO& a : AOS) {
            if (accept(a.op)) {
                if (!is_lvalue(l)) { fail("lado esquerdo de atribuicao composta nao e lvalue"); return l; }
                Ex* r = assign_expr();
                if (diag.failed()) return l;
                // a op= b  =>  OPASSIGN(addr(a), BIN(op, *tmp, b)) avaliando a uma vez
                Ex* e = ex(E::OPASSIGN, l->ty);
                e->a = addr_of(l);
                Ex* placeholder = ex(E::DEREF, l->ty); // marcador: valor antigo (empilhado pelo gerador)
                placeholder->v = 1;
                placeholder->a = nullptr;
                Ex* b = make_bin(a.bk, placeholder, r);
                e->b = cast(b, l->ty);
                return e;
            }
        }
        return l;
    }

    Ex* conditional() {
        Ex* c = log_or();
        if (diag.failed() || !accept("?")) return c;
        Ex* a = decay(expr());
        expect(":");
        Ex* b = decay(conditional());
        if (diag.failed()) return c;
        Ex* e = ex(E::COND, nullptr);
        e->a = cond_expr(c);
        if (is_int(a->ty) && is_int(b->ty)) { Type* t = arith_type(a->ty, b->ty); e->ty = t; a = cast(a, t); b = cast(b, t); }
        else if (a->ty->k == TK::PTR) e->ty = a->ty;
        else if (b->ty->k == TK::PTR) e->ty = b->ty;
        else e->ty = a->ty;
        e->b = a; e->c = b;
        return e;
    }
    Ex* log_or() { Ex* a = log_and(); while (!diag.failed() && accept("||")) { Ex* e = ex(E::LOR, ty_int); e->a = cond_expr(a); e->b = cond_expr(log_and()); a = e; } return a; }
    Ex* log_and() { Ex* a = bit_or(); while (!diag.failed() && accept("&&")) { Ex* e = ex(E::LAND, ty_int); e->a = cond_expr(a); e->b = cond_expr(bit_or()); a = e; } return a; }
    Ex* bit_or() { Ex* a = bit_xor(); while (!diag.failed() && is("|") ) { next(); a = make_bin(BK_OR, a, bit_xor()); } return a; }
    Ex* bit_xor() { Ex* a = bit_and(); while (!diag.failed() && accept("^")) a = make_bin(BK_XOR, a, bit_and()); return a; }
    Ex* bit_and() { Ex* a = equality(); while (!diag.failed() && is("&")) { next(); a = make_bin(BK_AND, a, equality()); } return a; }
    Ex* equality() {
        Ex* a = relational();
        for (;;) {
            if (accept("==")) a = make_cmp(CK_EQ, a, relational());
            else if (accept("!=")) a = make_cmp(CK_NE, a, relational());
            else return a;
        }
    }
    Ex* relational() {
        Ex* a = shift();
        for (;;) {
            if (accept("<")) a = make_cmp(CK_SLT, a, shift());
            else if (accept("<=")) a = make_cmp(CK_SLE, a, shift());
            else if (accept(">")) a = make_cmp(CK_SGT, a, shift());
            else if (accept(">=")) a = make_cmp(CK_SGE, a, shift());
            else return a;
        }
    }
    Ex* shift() {
        Ex* a = additive();
        for (;;) {
            if (is("<<") && !diag.failed() && a->ty->k == TK::OSTREAM) { next(); a = cout_put(a, additive()); continue; }
            if (accept("<<")) a = make_bin(BK_SHL, a, additive());
            else if (accept(">>")) a = make_bin(BK_SAR, a, additive());
            else return a;
        }
    }
    Ex* cout_put(Ex* os, Ex* v) {
        if (diag.failed()) return os;
        const char* fn;
        if (v->k == E::NUM && v->ty == ty_ostream) { fn = "__cout_char"; v = num(v->v ? v->v : '\n', ty_long); } // std::endl
        else {
            v = decay(v);
            if (v->ty->k == TK::PTR && v->ty->base->k == TK::CHAR) fn = "__cout_str";
            else if (v->ty->k == TK::CHAR && !v->ty->uns) fn = "__cout_char";
            else if (v->ty->k == TK::BOOL) fn = "__cout_bool";
            else if (is_int(v->ty) || v->ty->k == TK::PTR) fn = "__cout_long";
            else { fail("tipo nao suportado em std::cout"); return os; }
        }
        Sym* f = lookup(fn);
        if (!f) { fail("runtime de iostream ausente"); return os; }
        Ex* c = ex(E::CALL, ty_ostream);
        c->a = var_ref(f);
        c->args.push(cast(os, ty_long));
        c->args.push(cast(v, f->ty->params.size > 1 ? f->ty->params[1] : ty_long));
        return c;
    }
    Ex* additive() {
        Ex* a = multiplicative();
        for (;;) {
            if (accept("+")) a = make_bin(BK_ADD, a, multiplicative());
            else if (accept("-")) a = make_bin(BK_SUB, a, multiplicative());
            else return a;
        }
    }
    Ex* multiplicative() {
        Ex* a = cast_expr();
        for (;;) {
            if (accept("*")) a = make_bin(BK_MUL, a, cast_expr());
            else if (accept("/")) a = make_bin(BK_SDIV, a, cast_expr());
            else if (accept("%")) a = make_bin(BK_SMOD, a, cast_expr());
            else return a;
        }
    }
    bool paren_type() { return is("(") && (++i_, ([&] { bool r = is_type_start(); --i_; return r; })()); }

    Ex* cast_expr() {
        if (paren_type()) {
            next();
            Type* t = type_name();
            expect(")");
            if (is("{")) { fail("literais compostos nao sao suportados"); return num(0); }
            Ex* v = decay(cast_expr());
            if (diag.failed()) return v;
            if (t->k == TK::VOID) { Ex* c = ex(E::CAST, ty_void); c->a = v; return c; }
            if (!is_scalar(t) || !is_scalar(v->ty)) { fail("conversao invalida"); return v; }
            return cast(v, t);
        }
        return unary();
    }

    Ex* unary() {
        if (diag.failed()) return num(0);
        if (accept("-")) { Ex* a = decay(cast_expr()); if (!is_int(a->ty)) { fail("operando invalido para '-'"); return a; } Ex* e = ex(E::UNARY, promote(a->ty)); e->op = '-'; e->a = cast(a, e->ty); return e; }
        if (accept("+")) { Ex* a = decay(cast_expr()); return cast(a, is_int(a->ty) ? promote(a->ty) : a->ty); }
        if (accept("~")) { Ex* a = decay(cast_expr()); if (!is_int(a->ty)) { fail("operando invalido para '~'"); return a; } Ex* e = ex(E::UNARY, promote(a->ty)); e->op = '~'; e->a = cast(a, e->ty); return e; }
        if (accept("!")) { Ex* a = cond_expr(cast_expr()); Ex* e = ex(E::UNARY, ty_int); e->op = '!'; e->a = a; return e; }
        if (accept("&")) {
            Ex* a = cast_expr();
            if (diag.failed()) return a;
            if (a->ty->k == TK::FUNC) return decay(a);
            if (!is_lvalue(a)) { fail("'&' exige lvalue"); return a; }
            return addr_of(a);
        }
        if (accept("*")) {
            Ex* a = decay(cast_expr());
            if (diag.failed()) return a;
            if (a->ty->k != TK::PTR) { fail("'*' exige ponteiro"); return a; }
            if (a->ty->base->k == TK::FUNC) return a;
            if (a->ty->base->k == TK::VOID) { fail("desreferencia de void*"); return a; }
            Ex* e = ex(E::DEREF, a->ty->base);
            e->a = a;
            return e;
        }
        if (is("++") || is("--")) {
            bool inc = is("++");
            next();
            Ex* a = unary();
            return incdec(a, inc, false);
        }
        if (accept("sizeof")) {
            if (paren_type()) { next(); Type* t = type_name(); expect(")"); return num(t->size, ty_ulong); }
            Ex* a = unary();
            return num(a->ty->size, ty_ulong);
        }
        if (accept("_Alignof") || accept("alignof")) { expect("("); Type* t = type_name(); expect(")"); return num(t->align, ty_ulong); }
        return postfix(primary());
    }

    Ex* incdec(Ex* a, bool inc, bool post) {
        if (diag.failed()) return a;
        if (!is_lvalue(a) || !is_scalar(a->ty) || a->ty->k == TK::OSTREAM) { fail("'++'/'--' exige lvalue escalar"); return a; }
        Ex* e = ex(E::INCDEC, a->ty);
        e->a = addr_of(a);
        int64_t step = a->ty->k == TK::PTR ? (a->ty->base->k == TK::VOID ? 1 : a->ty->base->size) : 1;
        e->v = inc ? step : -step;
        e->op = post;
        return e;
    }

    Ex* postfix(Ex* e) {
        for (;;) {
            if (diag.failed()) return e;
            if (accept("[")) {
                Ex* idx = expr();
                expect("]");
                Ex* p = make_bin(BK_ADD, e, idx);
                if (diag.failed()) return e;
                if (p->ty->k != TK::PTR) { fail("indexacao de nao-ponteiro"); return e; }
                Ex* d = ex(E::DEREF, p->ty->base);
                d->a = p;
                e = d;
            } else if (accept("(")) {
                e = call(e);
            } else if (is(".") || is("->")) {
                bool arrow = is("->");
                next();
                Tok nm = next();
                if (nm.t != T::ID) { fail_tok("nome de membro esperado", nm); return e; }
                Ex* base;
                Type* st_t;
                if (arrow) { base = decay(e); if (base->ty->k != TK::PTR || base->ty->base->k != TK::STRUCT) { fail("'->' exige ponteiro para struct"); return e; } st_t = base->ty->base; }
                else { if (e->ty->k != TK::STRUCT) { fail("'.' exige struct"); return e; } base = addr_of(e); st_t = e->ty; }
                if (!st_t->complete) { fail("struct incompleta"); return e; }
                Member* m = nullptr;
                char n[64]; name_of(nm, n, sizeof(n));
                for (size_t i = 0; i < st_t->members.size; ++i) if (kstd::streq(st_t->members[i].name, n)) m = &st_t->members[i];
                if (!m) { fail_tok("membro inexistente:", nm); return e; }
                Ex* o = ex(E::OFFSET, ptr_to(m->ty));
                o->a = base; o->v = m->offset;
                Ex* d = ex(E::DEREF, m->ty);
                d->a = o;
                e = d;
            } else if (is("++") || is("--")) {
                bool inc = is("++");
                next();
                e = incdec(e, inc, true);
            } else return e;
        }
    }

    Ex* call(Ex* fn) {
        Ex* c = ex(E::CALL, ty_int);
        Type* ft = nullptr;
        if (fn->ty->k == TK::FUNC) ft = fn->ty;
        else if (fn->ty->k == TK::PTR && fn->ty->base->k == TK::FUNC) ft = fn->ty->base;
        else { fail("chamada de algo que nao e funcao"); return fn; }
        while (!diag.failed() && !is(")")) {
            Ex* a = decay(assign_expr());
            if (diag.failed()) return c;
            if (a->ty->k == TK::STRUCT) { fail("struct por valor nao e suportada em argumentos"); return c; }
            size_t k = c->args.size;
            if (k < ft->params.size) a = cast(a, ft->params[k]);
            else if (is_int(a->ty) && a->ty->size < 8) a = cast(a, a->ty->uns ? ty_ulong : ty_long); // promocao de varargs
            c->args.push(a);
            if (!accept(",")) break;
        }
        expect(")");
        if (ft->params.size && c->args.size < ft->params.size) { fail("argumentos de menos na chamada"); return c; }
        if (!ft->variadic && ft->params.size && c->args.size > ft->params.size) { fail("argumentos demais na chamada"); return c; }
        c->a = fn;
        c->ty = ft->base;
        return c;
    }

    Ex* primary() {
        Tok t = next();
        if (t.t == T::NUM) {
            Type* ty = ty_int;
            if (t.is_long || t.num > 0x7FFFFFFFULL) ty = t.is_unsigned ? ty_ulong : ty_long;
            else if (t.is_unsigned) ty = ty_uint;
            if (!t.is_long && t.num > 0x7FFFFFFFULL && t.num <= 0xFFFFFFFFULL && (t.p[0] == '0')) ty = ty_uint; // hex que cabe em unsigned
            return num(static_cast<int64_t>(t.num), ty);
        }
        if (t.t == T::CHR) return num(static_cast<int64_t>(t.num), ty_int);
        if (t.t == T::STR) {
            kbuf all;
            all.append(t.p, t.len);
            while (peek().t == T::STR) { Tok u = next(); all.append(u.p, u.len); }
            Ex* e = ex(E::STR, array_of(ty_char, static_cast<int64_t>(all.size) + 1));
            e->v = string_lit(all.c_str(), static_cast<uint32_t>(all.size));
            all.release();
            return e;
        }
        if (tis(t, "(")) { Ex* e = expr(); expect(")"); return e; }
        if (t.t == T::ID) {
            if (tis(t, "std") && accept("::")) t = next();
            if (tis(t, "cout")) return num(1, ty_ostream);
            if (tis(t, "cerr")) return num(2, ty_ostream);
            if (tis(t, "endl")) return endl_marker();
            if (tis(t, "true")) return num(1, ty_bool);
            if (tis(t, "false")) return num(0, ty_bool);
            if (tis(t, "nullptr") || tis(t, "NULL")) return cast(num(0, ty_long), ptr_to(ty_void));
            if (tis(t, "__va_ptr")) {
                expect("(");
                Ex* e = ex(E::VA_PTR, ptr_to(ty_char));
                e->a = cast(decay(assign_expr()), ty_long);
                expect(")");
                return e;
            }
            if (tis(t, "__va_stride")) { expect("("); expect(")"); return ex(E::VA_STRIDE, ty_long); }
            if (tis(t, "__LINE__")) return num(t.line);
            if (tis(t, "string") || tis(t, "vector") || tis(t, "map")) { fail_tok("biblioteca padrao C++ (STL) nao e suportada:", t); return num(0); }
            Sym* s = lookup_tok(t);
            if (!s) {
                // chamada a funcao nao declarada (C89): declara como int f()
                if (is("(")) {
                    char n[64]; name_of(t, n, sizeof(n));
                    Type* ft = new_type(TK::FUNC, 1, 1);
                    ft->base = ty_int;
                    ft->variadic = true;
                    return var_ref(declare_func(n, ft, false));
                }
                fail_tok("identificador nao declarado:", t);
                return num(0);
            }
            if (s->k == SK::ENUMC) return num(s->off);
            if (s->k == SK::TYPEDEF) { fail_tok("uso invalido de tipo:", t); return num(0); }
            return var_ref(s);
        }
        fail_tok("expressao esperada, encontrado", t);
        return num(0);
    }
    Ex* endl_marker() { Ex* e = ex(E::NUM, ty_ostream); e->v = '\n'; return e; }

    // ================================================================ geracao de IR
    kvec<IrOp>* out_ = nullptr;
    struct LoopCtx { int brk; int cont; };
    LoopCtx loops_[64];
    int nloops_ = 0;
    struct SwitchCtx { St* sw; kvec<St*> cases; int end; };
    struct LabelName { char name[32]; int id; };
    kvec<LabelName> named_{};
    int ret_label_ = 0;

    void emit(uint8_t op, int64_t v = 0, uint8_t sz = 0, uint8_t sgn = 0, int32_t aux = 0) { IrOp o{op, sz, sgn, 0, aux, v}; out_->push(o); }
    int new_label() { return ++labels_; }
    int named_label(const char* n) {
        for (size_t i = 0; i < named_.size; ++i) if (kstd::streq(named_[i].name, n)) return named_[i].id;
        LabelName l{}; kstd::strcpy_safe(l.name, n, sizeof(l.name)); l.id = new_label(); named_.push(l); return l.id;
    }
    static uint8_t load_size(const Type* t) { return static_cast<uint8_t>(t->k == TK::PTR || t->k == TK::OSTREAM ? 8 : t->size); }

    void emit_load(Type* t) {
        if (t->k == TK::ARRAY || t->k == TK::FUNC || t->k == TK::STRUCT) return; // endereco ja e o valor
        emit(I_LOAD, 0, load_size(t), !t->uns);
    }
    void emit_cast(Type* from, Type* to) {
        if (!to || to->k == TK::VOID) return;
        if (to->k == TK::BOOL) { if (from->k != TK::BOOL) { emit(I_PUSH); emit(I_IMM, 0); emit(I_CMP, CK_NE); } return; }
        uint8_t ts = load_size(to);
        uint8_t fs2 = from ? load_size(from) : 8;
        if (from && (from->k == TK::ARRAY || from->k == TK::FUNC)) fs2 = 8;
        if (ts >= 8) return;
        if (ts >= fs2 && from && from->uns == to->uns) return; // ampliacao com mesmo sinal ja e exata
        emit(I_CAST, 0, ts, !to->uns);
    }

    void gen_addr(Ex* e) {
        switch (e->k) {
            case E::VAR: {
                Sym* s = e->sym;
                if (s->k == SK::LOCAL) emit(I_LEA_LOCAL, s->off);
                else if (s->k == SK::ARG) emit(I_LEA_ARG, s->off);
                else if (s->k == SK::GLOBAL) { if (s->off < 0) { fail_plain("variavel extern sem definicao"); char m[128] = "variavel extern sem definicao: "; kstd::strcat_safe(m, s->name, sizeof(m)); kstd::strcpy_safe(diag.msg, m, sizeof(diag.msg)); return; } emit(I_LEA_DATA, s->off); }
                else if (s->k == SK::FUNC) emit(I_LEA_FUNC, s->idx);
                return;
            }
            case E::DEREF: gen(e->a); return;
            case E::STR: emit(I_LEA_DATA, e->v); return;
            default: fail_plain("expressao sem endereco"); return;
        }
    }

    void gen(Ex* e) {
        if (diag.failed()) return;
        switch (e->k) {
            case E::NUM: emit(I_IMM, e->v); return;
            case E::STR: emit(I_LEA_DATA, e->v); return;
            case E::VAR:
                if (e->sym->k == SK::FUNC) { emit(I_LEA_FUNC, e->sym->idx); return; }
                gen_addr(e);
                emit_load(e->ty);
                return;
            case E::ADDR: gen_addr(e->a); return;
            case E::DEREF:
                if (e->v == 1 && !e->a) return; // valor antigo de op= (ja esta no acumulador)
                gen(e->a);
                emit_load(e->ty);
                return;
            case E::OFFSET: gen(e->a); if (e->v) { emit(I_PUSH); emit(I_IMM, e->v); emit(I_BIN, BK_ADD); } return;
            case E::CAST: gen(e->a); emit_cast(e->a->ty, e->ty); return;
            case E::UNARY:
                gen(e->a);
                if (e->op == '-') emit(I_NEG); else if (e->op == '~') emit(I_NOT); else emit(I_LNOT);
                emit_cast(ty_long, e->ty);
                return;
            case E::BIN:
                gen(e->a); emit(I_PUSH); gen(e->b); emit(I_BIN, e->op);
                emit_cast(ty_long, e->ty);
                return;
            case E::CMP: gen(e->a); emit(I_PUSH); gen(e->b); emit(I_CMP, e->op); return;
            case E::LAND: case E::LOR: {
                int done = new_label();
                gen(e->a);
                emit(I_PUSH); emit(I_IMM, 0); emit(I_CMP, CK_NE);
                emit(e->k == E::LAND ? I_JZ : I_JNZ, done);
                gen(e->b);
                emit(I_PUSH); emit(I_IMM, 0); emit(I_CMP, CK_NE);
                emit(I_LABEL, done);
                return;
            }
            case E::COND: {
                int els = new_label(), end = new_label();
                gen(e->a); emit(I_JZ, els);
                gen(e->b); emit(I_JMP, end);
                emit(I_LABEL, els); gen(e->c);
                emit(I_LABEL, end);
                return;
            }
            case E::COMMA: gen(e->a); gen(e->b); return;
            case E::ASSIGN:
                gen_addr(e->a); emit(I_PUSH); gen(e->b);
                emit(I_STORE, 0, load_size(e->a->ty));
                return;
            case E::OPASSIGN:
                // addr -> push ; load antigo ; avalia b (que usa o antigo no acumulador) ; store
                gen(e->a); emit(I_PUSH);
                emit_load(e->ty);
                gen(e->b);
                emit(I_STORE, 0, load_size(e->ty));
                return;
            case E::INCDEC:
                gen(e->a); emit(I_PUSH);
                emit_load(e->ty);
                emit(I_PUSH); emit(I_IMM, e->v); emit(I_BIN, BK_ADD);
                emit_cast(ty_long, e->ty);
                emit(I_STORE, 0, load_size(e->ty));
                if (e->op) { emit(I_PUSH); emit(I_IMM, e->v); emit(I_BIN, BK_SUB); emit_cast(ty_long, e->ty); }
                return;
            case E::CALL: {
                for (size_t i = e->args.size; i > 0; --i) { gen(e->args[i - 1]); emit(I_PUSH); }
                Ex* f = e->a;
                if (f->k == E::VAR && f->sym->k == SK::FUNC) emit(I_CALL, f->sym->idx);
                else { gen(decay(f)); emit(I_CALLACC); }
                if (e->args.size) emit(I_ADDSP, static_cast<int64_t>(e->args.size));
                if (e->ty->k != TK::VOID) emit_cast(ty_long, e->ty);
                return;
            }
            case E::VA_PTR: gen(e->a); emit(I_VAPTR); return;
            case E::VA_STRIDE: emit(I_VASTRIDE); return;
            case E::COPY: gen(e->a); emit(I_PUSH); gen(e->b); emit(I_COPY, e->v); return;
            case E::ZERO: gen(e->a); emit(I_ZERO, e->v); return;
            default: fail_plain("expressao nao suportada no gerador"); return;
        }
    }

    void collect_cases(St* s, SwitchCtx& sw) {
        if (!s) return;
        if (s->k == S::CASE || s->k == S::DEFAULT) { s->label = new_label(); sw.cases.push(s); }
        if (s->k == S::SWITCH) return; // switch aninhado tem seus proprios cases
        collect_cases(s->a, sw);
        collect_cases(s->b, sw);
        for (size_t i = 0; i < s->kids.size; ++i) collect_cases(s->kids[i], sw);
    }

    void gen_st(St* s) {
        if (!s || diag.failed()) return;
        switch (s->k) {
            case S::NOP: return;
            case S::BLOCK: for (size_t i = 0; i < s->kids.size; ++i) gen_st(s->kids[i]); return;
            case S::EXPR: gen(s->e); return;
            case S::IF: {
                int els = new_label(), end = new_label();
                gen(s->e); emit(I_JZ, els);
                gen_st(s->a);
                if (s->b) emit(I_JMP, end);
                emit(I_LABEL, els);
                if (s->b) { gen_st(s->b); emit(I_LABEL, end); }
                return;
            }
            case S::WHILE: case S::DO: case S::FOR: {
                if (nloops_ >= 63) { fail_plain("lacos aninhados demais"); return; }
                int top = new_label(), cont = new_label(), brk = new_label();
                if (s->k == S::FOR) gen_st(s->b);
                loops_[nloops_++] = {brk, cont};
                emit(I_LABEL, top);
                if (s->k != S::DO && s->e) { gen(s->e); emit(I_JZ, brk); }
                gen_st(s->a);
                emit(I_LABEL, cont);
                if (s->k == S::FOR && s->e3) gen(s->e3);
                if (s->k == S::DO) { gen(s->e); emit(I_JNZ, top); }
                else emit(I_JMP, top);
                emit(I_LABEL, brk);
                --nloops_;
                return;
            }
            case S::SWITCH: {
                SwitchCtx sw{s, {}, new_label()};
                collect_cases(s->a, sw);
                emit(I_LEA_LOCAL, s->v); emit(I_PUSH); gen(s->e); emit(I_STORE, 0, 8);
                int deflt = -1;
                for (size_t i = 0; i < sw.cases.size; ++i) {
                    St* c = sw.cases[i];
                    if (c->k == S::DEFAULT) { deflt = c->label; continue; }
                    emit(I_LEA_LOCAL, s->v); emit(I_LOAD, 0, 8, 1); emit(I_PUSH); emit(I_IMM, c->v); emit(I_CMP, CK_EQ);
                    emit(I_JNZ, c->label);
                }
                emit(I_JMP, deflt >= 0 ? deflt : sw.end);
                if (nloops_ >= 63) { fail_plain("aninhamento demais"); return; }
                { int outer_cont = nloops_ > 0 ? loops_[nloops_ - 1].cont : -1; loops_[nloops_] = {sw.end, outer_cont}; ++nloops_; }
                gen_st(s->a);
                --nloops_;
                emit(I_LABEL, sw.end);
                sw.cases.release();
                return;
            }
            case S::CASE: case S::DEFAULT: emit(I_LABEL, s->label); return;
            case S::BRK: if (!nloops_) { fail_plain("break fora de laco/switch"); return; } emit(I_JMP, loops_[nloops_ - 1].brk); return;
            case S::CONT: {
                int c = -1;
                for (int i = nloops_ - 1; i >= 0; --i) if (loops_[i].cont >= 0) { c = loops_[i].cont; break; }
                if (c < 0) { fail_plain("continue fora de laco"); return; }
                emit(I_JMP, c);
                return;
            }
            case S::RET:
                if (s->e) { gen(decay(s->e)); emit_cast(s->e->ty->k == TK::ARRAY ? ty_long : s->e->ty, cur_ret_); }
                else emit(I_IMM, 0);
                emit(I_JMP, ret_label_);
                return;
            case S::GOTO: emit(I_JMP, named_label(s->name)); return;
            case S::LABEL: emit(I_LABEL, named_label(s->name)); return;
        }
    }

    bool gen_function(int idx) {
        Func& f = prog.funcs[static_cast<size_t>(idx)];
        out_ = &prog.code[static_cast<size_t>(idx)];
        if (f.synthetic_sys) { emit(I_ENTER, 0); emit(I_SYSCALL, f.sys_kind); emit(I_RET); return true; }
        if (!f.body) return true;
        cur_ret_ = f.sym->ty->base;
        cur_func_ = idx;
        named_.clear();
        nloops_ = 0;
        ret_label_ = new_label();
        emit(I_ENTER, f.frame);
        gen_st(f.body);
        emit(I_IMM, 0);   // queda do fim da funcao: retorna 0 (main)
        emit(I_LABEL, ret_label_);
        emit(I_RET);
        named_.release();
        return !diag.failed();
    }
};
} // namespace forge::cc

