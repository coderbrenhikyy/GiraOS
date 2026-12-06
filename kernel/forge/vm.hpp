#pragma once
#include "script.hpp"

// GiraForge — maquina virtual de bytecode e biblioteca padrao (Python/JS).
namespace forge {

namespace detail {
inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline int64_t wrap_add(int64_t a, int64_t b) { return static_cast<int64_t>(static_cast<uint64_t>(a) + static_cast<uint64_t>(b)); }
inline int64_t wrap_sub(int64_t a, int64_t b) { return static_cast<int64_t>(static_cast<uint64_t>(a) - static_cast<uint64_t>(b)); }
inline int64_t wrap_mul(int64_t a, int64_t b) { return static_cast<int64_t>(static_cast<uint64_t>(a) * static_cast<uint64_t>(b)); }
inline bool is_kwargs(Vm& vm, const Value& v) { return v.t == VT::DICT && vm.dict_find_s(v.o, "__kwargs__"); }
inline const Value* kwarg(Vm& vm, Value* a, int argc, const char* name) {
    if (argc <= 0 || !is_kwargs(vm, a[argc - 1])) return nullptr;
    return vm.dict_find_s(a[argc - 1].o, name);
}
inline int positional(Vm& vm, Value* a, int argc) { return (argc > 0 && is_kwargs(vm, a[argc - 1])) ? argc - 1 : argc; }
} // namespace detail

constexpr int MAX_ARGS = 16;
constexpr int MAX_DEPTH = 180;
constexpr size_t MAX_OBJECTS = 3000000;

// ------------------------------------------------------------------ comparacao/igualdade
inline bool values_equal(Vm& vm, const Value& a, const Value& b, int depth = 0) {
    if (a.t == VT::LIST && b.t == VT::LIST && vm.lang == Lang::PYTHON && depth < 16) {
        if (a.o->items.size != b.o->items.size) return false;
        for (size_t i = 0; i < a.o->items.size; ++i) if (!values_equal(vm, a.o->items[i], b.o->items[i], depth + 1)) return false;
        return true;
    }
    if ((a.t == VT::NONE || a.t == VT::UNDEF) && (b.t == VT::NONE || b.t == VT::UNDEF)) return vm.lang == Lang::JS || a.t == b.t;
    return Vm::key_eq(a, b);
}
// <0, 0, >0 ; ok=false se incomparavel
inline int compare(const Value& a, const Value& b, bool& ok) {
    ok = true;
    if (Vm::is_num(a) && Vm::is_num(b)) {
        if (a.t != VT::FLOAT && b.t != VT::FLOAT) return a.i < b.i ? -1 : (a.i > b.i ? 1 : 0);
        double x = Vm::num(a), y = Vm::num(b);
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    if (a.t == VT::STR && b.t == VT::STR) {
        size_t n = a.o->s.size < b.o->s.size ? a.o->s.size : b.o->s.size;
        int c = memcmp(a.o->s.c_str(), b.o->s.c_str(), n);
        if (c) return c;
        return a.o->s.size < b.o->s.size ? -1 : (a.o->s.size > b.o->s.size ? 1 : 0);
    }
    if (a.t == VT::LIST && b.t == VT::LIST) { // comparacao lexicografica (tuplas/listas)
        size_t n = a.o->items.size < b.o->items.size ? a.o->items.size : b.o->items.size;
        for (size_t i = 0; i < n; ++i) {
            bool eq_ok;
            int c = compare(a.o->items[i], b.o->items[i], eq_ok);
            if (!eq_ok) { ok = false; return 0; }
            if (c) return c;
        }
        return a.o->items.size < b.o->items.size ? -1 : (a.o->items.size > b.o->items.size ? 1 : 0);
    }
    ok = false;
    return 0;
}

inline int64_t range_len(Obj* r) {
    int64_t a = r->items[0].i, b = r->items[1].i, st = r->items[2].i;
    if (st > 0) return b > a ? (b - a + st - 1) / st : 0;
    return a > b ? (a - b - st - 1) / (-st) : 0;
}

// ------------------------------------------------------------------ operadores
inline bool Vm::binop(const char* /*unused*/, uint32_t id, const Value& a, const Value& b, Value& r) {
    bool py = lang == Lang::PYTHON;
    switch (id) {
        case B_ADD:
            if (a.t == VT::STR && b.t == VT::STR) { r = str(a.o->s.c_str(), a.o->s.size); r.o->s.append(b.o->s.c_str(), b.o->s.size); return true; }
            if (!py && (a.t == VT::STR || b.t == VT::STR)) { kbuf t; to_str(a, t); to_str(b, t); r = str(t.c_str(), t.size); t.release(); return true; }
            if (a.t == VT::LIST && b.t == VT::LIST) { r = list(); for (size_t i = 0; i < a.o->items.size; ++i) r.o->items.push(a.o->items[i]); for (size_t i = 0; i < b.o->items.size; ++i) r.o->items.push(b.o->items[i]); return true; }
            break;
        case B_MUL:
            if ((a.t == VT::STR && b.t == VT::INT) || (a.t == VT::INT && b.t == VT::STR)) {
                const Value& s = a.t == VT::STR ? a : b;
                int64_t n = a.t == VT::INT ? a.i : b.i;
                r = str("");
                for (int64_t i = 0; i < n && r.o->s.size < (16u << 20); ++i) r.o->s.append(s.o->s.c_str(), s.o->s.size);
                return true;
            }
            if (a.t == VT::LIST && b.t == VT::INT) { r = list(); for (int64_t k = 0; k < b.i && r.o->items.size < (1u << 22); ++k) for (size_t i = 0; i < a.o->items.size; ++i) r.o->items.push(a.o->items[i]); return true; }
            break;
        case B_EQ: case B_SEQ: r = V_bool(values_equal(*this, a, b)); return true;
        case B_NE: case B_SNE: r = V_bool(!values_equal(*this, a, b)); return true;
        case B_LT: case B_LE: case B_GT: case B_GE: {
            bool ok;
            int c = compare(a, b, ok);
            if (!ok) return error("comparacao entre tipos incompativeis");
            r = V_bool(id == B_LT ? c < 0 : id == B_LE ? c <= 0 : id == B_GT ? c > 0 : c >= 0);
            return true;
        }
        case B_IN: case B_NOTIN: {
            bool found = false;
            if (b.t == VT::LIST) { for (size_t i = 0; i < b.o->items.size && !found; ++i) found = values_equal(*this, a, b.o->items[i]); }
            else if (b.t == VT::DICT) found = dict_find(b.o, a) != nullptr;
            else if (b.t == VT::STR && a.t == VT::STR) {
                const char* h = b.o->s.c_str(); size_t hn = b.o->s.size, nn = a.o->s.size;
                for (size_t i = 0; i + nn <= hn && !found; ++i) found = !memcmp(h + i, a.o->s.c_str(), nn);
            } else if (b.t == VT::RANGE && a.t == VT::INT) {
                int64_t st = b.o->items[2].i, s0 = b.o->items[0].i, e = b.o->items[1].i;
                found = st > 0 ? (a.i >= s0 && a.i < e && (a.i - s0) % st == 0) : (a.i <= s0 && a.i > e && (s0 - a.i) % (-st) == 0);
            } else return error("operador 'in' com tipo invalido");
            r = V_bool(id == B_IN ? found : !found);
            return true;
        }
        default: break;
    }
    if (!is_num(a) || !is_num(b)) {
        if (!py && (id == B_SUB || id == B_MUL || id == B_DIV)) { r = V_float(0.0 / 1.0 * 0); r.f = __builtin_nan(""); return true; }
        return error("operandos invalidos para operador aritmetico");
    }
    bool fl = a.t == VT::FLOAT || b.t == VT::FLOAT;
    double x = num(a), y = num(b);
    int64_t i = a.i, j = b.i;
    switch (id) {
        case B_ADD: r = fl ? V_float(x + y) : V_int(detail::wrap_add(i, j)); return true;
        case B_SUB: r = fl ? V_float(x - y) : V_int(detail::wrap_sub(i, j)); return true;
        case B_MUL: r = fl ? V_float(x * y) : V_int(detail::wrap_mul(i, j)); return true;
        case B_DIV:
            if (y == 0) { if (py) return error("ZeroDivisionError: divisao por zero"); r = V_float(x == 0 ? __builtin_nan("") : (x > 0 ? __builtin_inf() : -__builtin_inf())); return true; }
            if (!py && !fl && i % j == 0) { r = V_int(i / j); return true; }
            r = V_float(x / y);
            return true;
        case B_FLOORDIV:
            if (y == 0) return error("ZeroDivisionError: divisao por zero");
            if (fl) { r = V_float(kmath::floor(x / y)); return true; }
            if (i == static_cast<int64_t>(0x8000000000000000ULL) && j == -1) { r = V_int(i); return true; }
            { int64_t q = i / j; if ((i % j != 0) && ((i < 0) != (j < 0))) --q; r = V_int(q); }
            return true;
        case B_MOD:
            if (y == 0) { if (py) return error("ZeroDivisionError: modulo por zero"); r = V_float(__builtin_nan("")); return true; }
            if (fl) { double m = x - y * kmath::floor(x / y); if (!py) m = x - y * static_cast<double>(static_cast<int64_t>(x / y)); r = V_float(m); return true; }
            if (j == -1) { r = V_int(0); return true; }
            { int64_t m = i % j; if (py && m != 0 && ((m < 0) != (j < 0))) m += j; r = V_int(m); }
            return true;
        case B_POW: {
            if (!fl && j >= 0) { int64_t acc = 1, base = i; int64_t e = j; while (e) { if (e & 1) acc = detail::wrap_mul(acc, base); base = detail::wrap_mul(base, base); e >>= 1; } r = V_int(acc); return true; }
            r = V_float(kmath::pow(x, y));
            return true;
        }
        case B_AND: r = V_int(static_cast<int64_t>(x) & static_cast<int64_t>(y)); if (!fl) r.i = i & j; if (a.t == VT::BOOL && b.t == VT::BOOL) r.t = VT::BOOL; return true;
        case B_OR: r = V_int(fl ? (static_cast<int64_t>(x) | static_cast<int64_t>(y)) : (i | j)); if (a.t == VT::BOOL && b.t == VT::BOOL) r.t = VT::BOOL; return true;
        case B_XOR: r = V_int(fl ? (static_cast<int64_t>(x) ^ static_cast<int64_t>(y)) : (i ^ j)); return true;
        case B_SHL: r = V_int(static_cast<int64_t>(static_cast<uint64_t>(i) << (j & 63))); if (!py) r.i = static_cast<int32_t>(static_cast<uint32_t>(i) << (j & 31)); return true;
        case B_SHR: r = V_int(py ? (i >> (j & 63)) : (static_cast<int32_t>(i) >> (j & 31))); return true;
        case B_USHR: r = V_int(static_cast<int64_t>(static_cast<uint32_t>(i) >> (j & 31))); return true;
        default: return error("operador desconhecido");
    }
}

// ------------------------------------------------------------------ indexacao
inline bool Vm::get_index(const Value& c, const Value& k, Value& r) {
    if (c.t == VT::LIST || c.t == VT::STR || c.t == VT::RANGE) {
        if (k.t == VT::STR && lang == Lang::JS) return get_attr(c, k.o->s.c_str(), r);
        if (k.t != VT::INT && k.t != VT::BOOL && !(k.t == VT::FLOAT && k.f == static_cast<double>(static_cast<int64_t>(k.f)))) return error("indice deve ser inteiro");
        int64_t i = k.t == VT::FLOAT ? static_cast<int64_t>(k.f) : k.i;
        int64_t n = c.t == VT::LIST ? static_cast<int64_t>(c.o->items.size) : c.t == VT::STR ? static_cast<int64_t>(c.o->s.size) : range_len(c.o);
        if (i < 0 && lang == Lang::PYTHON) i += n;
        if (i < 0 || i >= n) { if (lang == Lang::JS) { r = V_undef(); return true; } return error("IndexError: indice fora do intervalo"); }
        if (c.t == VT::LIST) r = c.o->items[static_cast<size_t>(i)];
        else if (c.t == VT::STR) r = str(c.o->s.c_str() + i, 1);
        else r = V_int(c.o->items[0].i + i * c.o->items[2].i);
        return true;
    }
    if (c.t == VT::DICT) {
        Value* v = dict_find(c.o, k);
        if (!v) {
            if (lang == Lang::JS) { if (k.t == VT::STR) return get_attr(c, k.o->s.c_str(), r); r = V_undef(); return true; }
            kbuf m; m.append("KeyError: "); to_str(k, m, true); error(m.c_str()); m.release(); return false;
        }
        r = *v;
        return true;
    }
    if (c.t == VT::INSTANCE && k.t == VT::STR) return get_attr(c, k.o->s.c_str(), r);
    return error("objeto nao indexavel");
}

inline bool Vm::set_index(const Value& c, const Value& k, const Value& v) {
    if (c.t == VT::LIST) {
        if (k.t != VT::INT) return error("indice deve ser inteiro");
        int64_t i = k.i, n = static_cast<int64_t>(c.o->items.size);
        if (i < 0 && lang == Lang::PYTHON) i += n;
        if (lang == Lang::JS && i >= n && i < n + 1000000) { while (static_cast<int64_t>(c.o->items.size) < i) c.o->items.push(V_undef()); c.o->items.push(v); return true; }
        if (i < 0 || i >= n) return error("IndexError: atribuicao fora do intervalo");
        c.o->items[static_cast<size_t>(i)] = v;
        return true;
    }
    if (c.t == VT::DICT) { dict_set(c.o, k, v); return true; }
    if (c.t == VT::INSTANCE && k.t == VT::STR) return set_attr(c, k.o->s.c_str(), v);
    return error("objeto nao suporta atribuicao por indice");
}

// ------------------------------------------------------------------ atributos
inline bool Vm::get_attr(const Value& obj, const char* name, Value& r) {
    switch (obj.t) {
        case VT::INSTANCE: {
            if (Value* v = dict_find_s(obj.o->attrs, name)) { r = *v; return true; }
            Value m;
            if (find_method(obj.o->cls, name, m)) {
                if (m.t == VT::FUNC && m.o->code->is_getter) { Value self = obj; return call_value(m, &self, 1, r, true); }
                r = (m.t == VT::FUNC) ? make_bound(m, obj) : m;
                return true;
            }
            break;
        }
        case VT::CLASS: { Value m; if (find_method(obj.o, name, m)) { r = m; return true; } if (kstd::streq(name, "__name__") || kstd::streq(name, "name")) { r = str(obj.o->s.c_str()); return true; } break; }
        case VT::MODULE: if (Value* v = dict_find_s(obj.o->attrs, name)) { r = *v; return true; } break;
        case VT::DICT:
            if (Value* v = dict_find_s(obj.o, name)) { r = *v; return true; }
            if (lang == Lang::JS) { r = V_undef(); if (kstd::streq(name, "length")) return true; return true; }
            break;
        case VT::LIST: if (kstd::streq(name, "length")) { r = V_int(static_cast<int64_t>(obj.o->items.size)); return true; } break;
        case VT::STR: if (kstd::streq(name, "length")) { r = V_int(static_cast<int64_t>(kstd::utf8_len(obj.o->s.c_str()))); return true; } break;
        default: break;
    }
    // metodo nativo ligado (ex.: f = lista.append)
    if (obj.t == VT::LIST || obj.t == VT::STR || obj.t == VT::DICT) {
        Value bound = native(nullptr, name, obj);
        r = bound;
        return true;
    }
    if (lang == Lang::JS && (obj.t == VT::INSTANCE || obj.t == VT::CLASS)) { r = V_undef(); return true; }
    kbuf m; m.append("AttributeError: atributo '"); m.append(name); m.append("' inexistente");
    error(m.c_str()); m.release();
    return false;
}

inline bool Vm::set_attr(const Value& obj, const char* name, const Value& v) {
    switch (obj.t) {
        case VT::INSTANCE: dict_set_s(obj.o->attrs, name, v); return true;
        case VT::CLASS: case VT::MODULE: dict_set_s(obj.o->attrs, name, v); return true;
        case VT::DICT: dict_set_s(obj.o, name, v); return true;
        default: return error("objeto nao aceita atributos");
    }
}

// ------------------------------------------------------------------ metodos nativos de str/list/dict
bool builtin_method(Vm& vm, const Value& self, const char* name, Value* a, int argc, Value& r, bool& handled);
Value lib_list_from(Vm& vm, const Value& src, bool& ok);

// ------------------------------------------------------------------ chamadas
inline bool Vm::call_value(const Value& f, Value* args, int argc, Value& ret, bool self_included) {
    if (frames_.size >= static_cast<size_t>(MAX_DEPTH)) return error("RecursionError: profundidade maxima excedida");
    switch (f.t) {
        case VT::FUNC: {
            Code* c = f.o->code;
            if (c->has_this && !self_included) {
                if (argc + 1 > MAX_ARGS) return error("argumentos demais");
                Value a[MAX_ARGS];
                a[0] = V_undef();
                for (int i = 0; i < argc; ++i) a[i + 1] = args[i];
                return execute(c, f.o->globals, a, argc + 1, f.o, ret);
            }
            return execute(c, f.o->globals, args, argc, f.o, ret);
        }
        case VT::BOUND: {
            if (argc + 1 > MAX_ARGS) return error("argumentos demais");
            Value a[MAX_ARGS];
            a[0] = f.o->self;
            for (int i = 0; i < argc; ++i) a[i + 1] = args[i];
            if (f.o->fn.t == VT::FUNC) return execute(f.o->fn.o->code, f.o->fn.o->globals, a, argc + 1, f.o->fn.o, ret);
            return call_value(f.o->fn, a, argc + 1, ret, true);
        }
        case VT::NATIVE: {
            if (!f.o->native) { bool h = false; bool ok = builtin_method(*this, f.o->self, f.o->s.c_str(), args, argc, ret, h); if (!h) return error("metodo inexistente"); return ok; }
            return f.o->native(*this, f.o->self, args, argc, ret);
        }
        case VT::SUPER: {
            if (lang == Lang::PYTHON && argc == 0) { ret = f; return true; } // super() -> proxy
            Value init;
            if (!f.o->cls || !find_method(f.o->cls, lang == Lang::PYTHON ? "__init__" : "constructor", init)) { ret = V_undef(); return true; }
            if (argc + 1 > MAX_ARGS) return error("argumentos demais");
            Value a[MAX_ARGS];
            a[0] = f.o->self;
            for (int i = 0; i < argc; ++i) a[i + 1] = args[i];
            Value ignored;
            if (!call_value(init, a, argc + 1, ignored, true)) return false;
            ret = lang == Lang::JS ? V_undef() : V_none();
            return true;
        }
        case VT::CLASS: {
            Obj* inst = alloc(VT::INSTANCE);
            if (!inst) return error("sem memoria");
            inst->cls = f.o;
            inst->attrs = alloc(VT::DICT);
            Value self; self.t = VT::INSTANCE; self.o = inst;
            Value init;
            if (find_method(f.o, lang == Lang::PYTHON ? "__init__" : "constructor", init)) {
                if (argc + 1 > MAX_ARGS) return error("argumentos demais");
                Value a[MAX_ARGS];
                a[0] = self;
                for (int i = 0; i < argc; ++i) a[i + 1] = args[i];
                Value ignored;
                if (!call_value(init, a, argc + 1, ignored, true)) return false;
            }
            ret = self;
            return true;
        }
        default: return error("TypeError: objeto nao e chamavel");
    }
}

inline bool Vm::execute(Code* code, Obj* globals, Value* args, int argc, Obj* fn, Value& ret) {
    size_t base = stack_.size;
    if (!stack_.resize(base + static_cast<size_t>(code->nlocals))) return error("sem memoria (pilha)");
    int npos = detail::positional(*this, args, argc);
    for (int i = 0; i < code->nlocals; ++i) stack_[base + static_cast<size_t>(i)] = V_undef();
    for (int i = 0; i < npos && i < code->nparams; ++i) stack_[base + static_cast<size_t>(i)] = args[i];
    if (npos != argc) { // kwargs nomeados
        Obj* kw = args[argc - 1].o;
        for (size_t k = 0; k + 1 < kw->items.size; k += 2) {
            if (kw->items[k].t != VT::STR) continue;
            for (int p = 0; p < code->nparams; ++p)
                if (code->local_lens[static_cast<size_t>(p)] == kw->items[k].o->s.size && !memcmp(code->local_names[static_cast<size_t>(p)], kw->items[k].o->s.c_str(), code->local_lens[static_cast<size_t>(p)]))
                    stack_[base + static_cast<size_t>(p)] = kw->items[k + 1];
        }
    }
    frames_.push({code, 0, base, globals, fn});
    const uint8_t* bc = code->bc.data;
    size_t ip = 0;
    Value* K = code->consts.data;
    auto pop = [&]() -> Value { return stack_.data[--stack_.size]; };
    auto push = [&](const Value& v) -> bool { return stack_.push(v); };
    auto L = [&](size_t i) -> Value& { return stack_.data[base + i]; };
    bool ok = true;
    while (ok) {
        if (++executed > budget) { cur_line_ = code->lines[ip]; ok = error("limite de instrucoes excedido"); break; }
        if (objs_.size > MAX_OBJECTS) { ok = error("MemoryError: objetos demais"); break; }
        cur_line_ = code->lines[ip];
        uint8_t op = bc[ip++];
        switch (op) {
            case O_CONST: push(K[detail::rd16(bc + ip)]); ip += 2; break;
            case O_NONE: push(V_none()); break;
            case O_UNDEF: push(V_undef()); break;
            case O_TRUE: push(V_bool(true)); if (bc[ip - 1] == O_TRUE && false) {} break;
            case O_FALSE: push(V_bool(false)); break;
            case O_POP: --stack_.size; break;
            case O_DUP: push(stack_.data[stack_.size - 1]); break;
            case O_LOAD_LOCAL: push(L(detail::rd16(bc + ip))); ip += 2; break;
            case O_STORE_LOCAL: L(detail::rd16(bc + ip)) = pop(); ip += 2; break;
            case O_LOAD_CAPT: { uint16_t i = detail::rd16(bc + ip); ip += 2; push(fn && i < fn->items.size ? fn->items[i] : V_undef()); break; }
            case O_SUPER: {
                if (!fn || !fn->cls || !code->nlocals) { ok = error("super usado fora de metodo de classe"); break; }
                Obj* sp = alloc(VT::SUPER);
                if (!sp) { ok = error("sem memoria"); break; }
                sp->self = L(0);
                sp->cls = fn->cls->cls;
                Value v; v.t = VT::SUPER; v.o = sp;
                push(v);
                break;
            }
            case O_DEFAULT: {
                uint16_t li = detail::rd16(bc + ip), tgt = detail::rd16(bc + ip + 2);
                ip += 4;
                if (L(li).t != VT::UNDEF) ip = tgt;
                break;
            }
            case O_LOAD_GLOBAL: {
                const Value& nm = K[detail::rd16(bc + ip)]; ip += 2;
                Value* v = dict_find(globals, nm);
                if (!v) v = dict_find(builtins, nm);
                if (!v) { kbuf m; m.append(lang == Lang::PYTHON ? "NameError: nome '" : "ReferenceError: '"); m.append(nm.o->s.c_str()); m.append(lang == Lang::PYTHON ? "' nao definido" : "' nao esta definido"); ok = error(m.c_str()); m.release(); break; }
                push(*v);
                break;
            }
            case O_STORE_GLOBAL: { const Value& nm = K[detail::rd16(bc + ip)]; ip += 2; dict_set(globals, nm, pop()); break; }
            case O_LOAD_ATTR: {
                const Value& nm = K[detail::rd16(bc + ip)]; ip += 2;
                Value o = pop(), r;
                ok = get_attr(o, nm.o->s.c_str(), r);
                if (ok) push(r);
                break;
            }
            case O_STORE_ATTR: {
                const Value& nm = K[detail::rd16(bc + ip)]; ip += 2;
                Value o = pop(), v = pop();
                ok = set_attr(o, nm.o->s.c_str(), v);
                break;
            }
            case O_LOAD_INDEX: { Value k = pop(), c = pop(), r; ok = get_index(c, k, r); if (ok) push(r); break; }
            case O_STORE_INDEX: { Value k = pop(), c = pop(), v = pop(); ok = set_index(c, k, v); break; }
            case O_SLICE: {
                Value hi = pop(), lo = pop(), c = pop();
                int64_t n = c.t == VT::LIST ? static_cast<int64_t>(c.o->items.size) : c.t == VT::STR ? static_cast<int64_t>(c.o->s.size) : -1;
                if (n < 0) { ok = error("fatia de tipo invalido"); break; }
                int64_t a = lo.t == VT::INT ? lo.i : 0, b = hi.t == VT::INT ? hi.i : n;
                if (a < 0) a += n;
                if (b < 0) b += n;
                a = a < 0 ? 0 : (a > n ? n : a); b = b < 0 ? 0 : (b > n ? n : b);
                if (b < a) b = a;
                Value r;
                if (c.t == VT::STR) r = str(c.o->s.c_str() + a, static_cast<size_t>(b - a));
                else { r = list(); for (int64_t i = a; i < b; ++i) r.o->items.push(c.o->items[static_cast<size_t>(i)]); }
                push(r);
                break;
            }
            case O_BINOP: { uint16_t id = detail::rd16(bc + ip); ip += 2; Value b = pop(), a = pop(), r; ok = binop(nullptr, id, a, b, r); if (ok) push(r); break; }
            case O_UNOP: {
                uint16_t k = detail::rd16(bc + ip); ip += 2;
                Value a = pop();
                if (k == '!') push(V_bool(!truthy(a)));
                else if (k == 't') {
                    const char* t = "object";
                    switch (a.t) { case VT::UNDEF: t = "undefined"; break; case VT::BOOL: t = "boolean"; break; case VT::INT: case VT::FLOAT: t = "number"; break; case VT::STR: t = "string"; break; case VT::FUNC: case VT::NATIVE: case VT::BOUND: case VT::CLASS: t = "function"; break; default: break; }
                    push(str(t));
                } else if (k == '-') {
                    if (a.t == VT::INT || a.t == VT::BOOL) push(V_int(detail::wrap_sub(0, a.i)));
                    else if (a.t == VT::FLOAT) push(V_float(-a.f));
                    else ok = error("operando invalido para '-'");
                } else if (k == '+') { if (is_num(a)) push(a.t == VT::BOOL ? V_int(a.i) : a); else ok = error("operando invalido para '+'"); }
                else if (k == '~') { if (a.t == VT::INT || a.t == VT::BOOL) push(V_int(~a.i)); else ok = error("operando invalido para '~'"); }
                else ok = error("operador unario desconhecido");
                break;
            }
            case O_JUMP: ip = detail::rd16(bc + ip); break;
            case O_JUMP_IF_FALSE: { uint16_t t = detail::rd16(bc + ip); ip += 2; if (!truthy(pop())) ip = t; break; }
            case O_JF_KEEP: { uint16_t t = detail::rd16(bc + ip); ip += 2; if (!truthy(stack_.back())) ip = t; break; }
            case O_JT_KEEP: { uint16_t t = detail::rd16(bc + ip); ip += 2; if (truthy(stack_.back())) ip = t; break; }
            case O_CALL: {
                uint16_t n = detail::rd16(bc + ip); ip += 2;
                if (n > MAX_ARGS - 1) { ok = error("argumentos demais"); break; }
                Value a[MAX_ARGS];
                for (int i = n - 1; i >= 0; --i) a[i] = pop();
                Value f = pop(), r;
                frames_.back().ip = ip;
                ok = call_value(f, a, n, r);
                if (ok) push(r);
                break;
            }
            case O_CALL_METHOD: {
                const Value& nm = K[detail::rd16(bc + ip)];
                uint8_t n = bc[ip + 2];
                ip += 3;
                if (n > MAX_ARGS - 1) { ok = error("argumentos demais"); break; }
                Value a[MAX_ARGS];
                for (int i = n - 1; i >= 0; --i) a[i + 1] = pop();
                Value recv = pop(), r;
                const char* name = nm.o->s.c_str();
                frames_.back().ip = ip;
                if (recv.t == VT::INSTANCE) {
                    if (Value* v = dict_find(recv.o->attrs, nm)) { ok = call_value(*v, a + 1, n, r); if (ok) push(r); break; }
                    Value m;
                    if (find_method(recv.o->cls, name, m)) {
                        a[0] = recv;
                        if (m.t == VT::FUNC && m.o->code->is_getter) { Value g; ok = call_value(m, a, 1, g, true) && call_value(g, a + 1, n, r); }
                        else ok = call_value(m, a, n + 1, r, true);
                        if (ok) push(r);
                        break;
                    }
                    kbuf e; e.append("AttributeError: metodo '"); e.append(name); e.append("' inexistente"); ok = error(e.c_str()); e.release();
                    break;
                }
                if (recv.t == VT::SUPER) {
                    Value m;
                    if (!recv.o->cls || !find_method(recv.o->cls, name, m)) { kbuf e; e.append("super: metodo '"); e.append(name); e.append("' inexistente na classe base"); ok = error(e.c_str()); e.release(); break; }
                    a[0] = recv.o->self;
                    ok = call_value(m, a, n + 1, r, true);
                    if (ok) push(r);
                    break;
                }
                if (recv.t == VT::DICT || recv.t == VT::MODULE || recv.t == VT::CLASS) {
                    Value* v = recv.t == VT::DICT ? dict_find(recv.o, nm) : (recv.t == VT::MODULE ? dict_find(recv.o->attrs, nm) : nullptr);
                    Value cm;
                    if (!v && recv.t == VT::CLASS && find_method(recv.o, name, cm)) v = &cm;
                    if (v) {
                        if (v->t == VT::FUNC && v->o->code->has_this) { a[0] = recv; ok = call_value(*v, a, n + 1, r, true); }
                        else if (v->t == VT::NATIVE && v->o->native) ok = v->o->native(*this, recv, a + 1, n, r);
                        else ok = call_value(*v, a + 1, n, r);
                        if (ok) push(r);
                        break;
                    }
                }
                bool handled = false;
                ok = builtin_method(*this, recv, name, a + 1, n, r, handled);
                if (!handled) { kbuf e; e.append(lang == Lang::PYTHON ? "AttributeError: metodo '" : "TypeError: metodo '"); e.append(name); e.append("' inexistente"); ok = error(e.c_str()); e.release(); break; }
                if (ok) push(r);
                break;
            }
            case O_NEW: {
                uint16_t n = detail::rd16(bc + ip); ip += 2;
                if (n > MAX_ARGS - 1) { ok = error("argumentos demais"); break; }
                Value a[MAX_ARGS];
                for (int i = n - 1; i >= 0; --i) a[i] = pop();
                Value f = pop(), r;
                frames_.back().ip = ip;
                if (f.t != VT::CLASS && f.t != VT::NATIVE) { ok = error("TypeError: 'new' exige uma classe"); break; }
                ok = call_value(f, a, n, r);
                if (ok) push(r);
                break;
            }
            case O_RETURN: {
                ret = pop();
                stack_.size = base;
                frames_.size--;
                return true;
            }
            case O_BUILD_TUPLE:
            case O_BUILD_LIST: {
                uint16_t n = detail::rd16(bc + ip); ip += 2;
                Value l = list();
                if (!l.o) { ok = error("sem memoria"); break; }
                l.o->items.resize(n);
                for (int i = n - 1; i >= 0; --i) l.o->items[static_cast<size_t>(i)] = pop();
                l.o->tuple = op == O_BUILD_TUPLE;
                push(l);
                break;
            }
            case O_BUILD_DICT: {
                uint16_t n = detail::rd16(bc + ip); ip += 2;
                Value d = dict();
                if (!d.o) { ok = error("sem memoria"); break; }
                size_t start = stack_.size - 2u * n;
                for (size_t i = 0; i < n; ++i) dict_set(d.o, stack_[start + 2 * i], stack_[start + 2 * i + 1]);
                stack_.size = start;
                push(d);
                break;
            }
            case O_LIST_PUSH: { Value v = pop(); stack_.back().o->items.push(v); break; }
            case O_LIST_EXTEND: {
                Value v = pop();
                bool okl;
                Value l = lib_list_from(*this, v, okl);
                if (!okl) { ok = false; break; }
                for (size_t i = 0; i < l.o->items.size; ++i) stack_.back().o->items.push(l.o->items[i]);
                break;
            }
            case O_LIST_APPEND: { Value v = pop(); stack_.data[stack_.size - 2].o->items.push(v); break; }
            case O_GET_ITER: {
                Value src = pop();
                Obj* it = alloc(VT::ITER);
                if (!it) { ok = error("sem memoria"); break; }
                if (src.t == VT::DICT) { // itera um snapshot das chaves
                    Value keys = list();
                    for (size_t i = 0; i < src.o->items.size; i += 2) keys.o->items.push(src.o->items[i]);
                    src = keys;
                } else if (src.t != VT::LIST && src.t != VT::STR && src.t != VT::RANGE && src.t != VT::ITER) { ok = error("TypeError: objeto nao iteravel"); break; }
                it->self = src;
                it->fn = V_int(0);
                Value v; v.t = VT::ITER; v.o = it;
                push(v);
                break;
            }
            case O_FOR_ITER: {
                uint16_t t = detail::rd16(bc + ip); ip += 2;
                Obj* it = stack_.back().o;
                Value& src = it->self;
                int64_t idx = it->fn.i;
                bool have = false;
                Value v;
                if (src.t == VT::LIST) { if (idx < static_cast<int64_t>(src.o->items.size)) { v = src.o->items[static_cast<size_t>(idx)]; have = true; } }
                else if (src.t == VT::STR) {
                    if (idx < static_cast<int64_t>(src.o->s.size)) {
                        const char* s = src.o->s.c_str() + idx;
                        size_t cl = 1;
                        uint8_t c0 = static_cast<uint8_t>(*s);
                        if (c0 >= 0xF0) cl = 4; else if (c0 >= 0xE0) cl = 3; else if (c0 >= 0xC0) cl = 2;
                        v = str(s, cl);
                        it->fn.i += static_cast<int64_t>(cl) - 1;
                        have = true;
                    }
                } else if (src.t == VT::RANGE) { if (idx < range_len(src.o)) { v = V_int(src.o->items[0].i + idx * src.o->items[2].i); have = true; } }
                if (have) { it->fn.i++; push(v); }
                else { --stack_.size; ip = t; }
                break;
            }
            case O_MAKE_FUNC: {
                uint16_t ci = detail::rd16(bc + ip); ip += 2;
                Code* c = code->children[ci];
                Obj* f = alloc(VT::FUNC);
                if (!f) { ok = error("sem memoria"); break; }
                f->code = c;
                f->globals = globals;
                f->s.append(c->name.c_str(), c->name.size);
                size_t nc = c->capt_src.size;
                f->items.resize(nc);
                for (size_t i = nc; i > 0; --i) f->items[i - 1] = pop();
                Value v; v.t = VT::FUNC; v.o = f;
                push(v);
                break;
            }
            case O_MAKE_CLASS: {
                const Value& nm = K[detail::rd16(bc + ip)];
                uint8_t n = bc[ip + 2];
                ip += 3;
                Obj* cls = alloc(VT::CLASS);
                if (!cls) { ok = error("sem memoria"); break; }
                cls->attrs = alloc(VT::DICT);
                cls->s.append(nm.o->s.c_str());
                size_t start = stack_.size - 2u * n;
                for (size_t i = 0; i < n; ++i) { dict_set(cls->attrs, stack_[start + 2 * i], stack_[start + 2 * i + 1]); if (stack_[start + 2 * i + 1].t == VT::FUNC) stack_[start + 2 * i + 1].o->cls = cls; }
                stack_.size = start;
                Value base_v = pop();
                if (base_v.t == VT::CLASS) cls->cls = base_v.o;
                Value v; v.t = VT::CLASS; v.o = cls;
                push(v);
                break;
            }
            case O_IMPORT: {
                const Value& nm = K[detail::rd16(bc + ip)]; ip += 2;
                frames_.back().ip = ip;
                Value m;
                ok = import_module(nm.o->s.c_str(), static_cast<uint32_t>(nm.o->s.size), m);
                if (ok) push(m);
                break;
            }
            case O_BUILD_STR: {
                uint16_t n = detail::rd16(bc + ip); ip += 2;
                kbuf t;
                size_t start = stack_.size - n;
                for (size_t i = 0; i < n; ++i) to_str(stack_[start + i], t);
                stack_.size = start;
                push(str(t.c_str(), t.size));
                t.release();
                break;
            }
            case O_UNPACK: {
                uint16_t n = detail::rd16(bc + ip); ip += 2;
                Value v = pop();
                if (v.t != VT::LIST || v.o->items.size != n) { ok = error("ValueError: desempacotamento com tamanho incorreto"); break; }
                for (size_t i = n; i > 0; --i) push(v.o->items[i - 1]);
                break;
            }
            default: ok = error("opcode invalido"); break;
        }
    }
    stack_.size = base;
    frames_.size--;
    return false;
}

// ------------------------------------------------------------------ execucao de fontes e modulos
inline bool Vm::run_source(const char* src, size_t len, const char* name, Obj* globals, int dir) {
    char* copy = static_cast<char*>(kmalloc(len + 2));
    if (!copy) return error("sem memoria");
    memcpy(copy, src, len);
    copy[len] = '\n';
    copy[len + 1] = 0;
    srcs_.push(copy);
    auto* toks = static_cast<kvec<Token>*>(kmalloc(sizeof(kvec<Token>)));
    if (!toks) return error("sem memoria");
    new (toks) kvec<Token>();
    toks_.push(toks);
    Lexer lx;
    const char* e = nullptr;
    int el = 0;
    auto report = [&](const char* kind, const char* msg, int line) {
        err_msg.append(name); err_msg.push(':'); err_msg.append_i64(line); err_msg.append(": "); err_msg.append(kind); err_msg.append(msg);
        return false;
    };
    if (!lx.run(copy, lang, *toks, e, el)) return report("SyntaxError: ", e, el);
    Parser ps;
    ps.lang = lang;
    ps.pool = &nodes_;
    Node* root = ps.parse_module(*toks);
    if (!root) return report("SyntaxError: ", ps.err, ps.err_line);
    Compiler cc;
    cc.lang = lang;
    cc.vm = this;
    cc.pool = &nodes_;
    Code* code = cc.compile_module(root, name);
    if (!code) return report("SyntaxError: ", cc.err, cc.err_line);
    int saved_dir = project_dir;
    project_dir = dir;
    Value r;
    bool ok = execute(code, globals, nullptr, 0, nullptr, r);
    project_dir = saved_dir;
    if (!ok && err_msg.size && !kstd::starts_with(err_msg.c_str(), name)) {
        kbuf m; m.append(name); m.append(": "); m.append(err_msg.c_str());
        err_msg.clear(); err_msg.append(m.c_str()); m.release();
    }
    return ok;
}

inline bool Vm::import_module(const char* name, uint32_t len, Value& out_mod) {
    for (size_t i = 0; i + 1 < mod_cache_.size; i += 2)
        if (mod_cache_[i].o->s.size == len && !memcmp(mod_cache_[i].o->s.c_str(), name, len)) { out_mod = mod_cache_[i + 1]; return true; }
    if (!fs || project_dir < 0) return error("ModuleNotFoundError: sem diretorio de projeto");
    // resolve: Python "pkg.mod" -> pkg/mod.py ; JS "./lib" / "./lib.js"
    char path[200];
    size_t n = 0;
    const char* p = name;
    if (lang == Lang::JS) { if (p[0] == '.' && p[1] == '/') p += 2; }
    for (uint32_t i = static_cast<uint32_t>(p - name); i < len && n < 180; ++i) path[n++] = (lang == Lang::PYTHON && name[i] == '.') ? '/' : name[i];
    path[n] = 0;
    if (lang == Lang::PYTHON) kstd::strcat_safe(path, ".py", sizeof(path));
    else if (!(n >= 3 && path[n - 3] == '.' && path[n - 2] == 'j' && path[n - 1] == 's')) kstd::strcat_safe(path, ".js", sizeof(path));
    int node = fs->resolve(path, project_dir);
    if (node < 0 || fs->node(node).is_dir) {
        kbuf m; m.append(lang == Lang::PYTHON ? "ModuleNotFoundError: modulo '" : "Error: Cannot find module '"); m.append(name, len); m.append("'");
        error(m.c_str()); m.release();
        return false;
    }
    if (++modules_loaded > 64) return error("modulos demais");
    Value g = dict();
    dict_set_s(g.o, "__name__", str(name, len));
    Value mod;
    Value exports;
    if (lang == Lang::PYTHON) {
        mod.t = VT::MODULE; mod.o = alloc(VT::MODULE); mod.o->attrs = g.o; mod.o->s.append(name, len);
    } else {
        Value module = dict();
        exports = dict();
        dict_set_s(module.o, "exports", exports);
        dict_set_s(g.o, "module", module);
        dict_set_s(g.o, "exports", exports);
        mod = exports;
    }
    mod_cache_.push(str(name, len));
    mod_cache_.push(mod);
    const OmniNode& nd = fs->node(node);
    int dirn = nd.parent_idx;
    if (!run_source(nd.content, nd.size_bytes, nd.name, g.o, dirn)) return false;
    if (lang == Lang::JS) {
        Value* module = dict_find_s(g.o, "module");
        Value* ex = module && module->t == VT::DICT ? dict_find_s(module->o, "exports") : nullptr;
        if (ex) mod = *ex;
        mod_cache_[mod_cache_.size - 1] = mod;
    }
    out_mod = mod;
    return true;
}
} // namespace forge

