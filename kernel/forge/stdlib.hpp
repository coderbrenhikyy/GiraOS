#pragma once
#include "vm.hpp"

// GiraForge — biblioteca padrao nativa dos interpretadores Python/JS.
namespace forge {

namespace lib {
using detail::kwarg;
using detail::positional;

inline Value list_from(Vm& vm, const Value& src, bool& ok) {
    ok = true;
    Value l = vm.list();
    switch (src.t) {
        case VT::LIST: for (size_t i = 0; i < src.o->items.size; ++i) l.o->items.push(src.o->items[i]); break;
        case VT::DICT: for (size_t i = 0; i < src.o->items.size; i += 2) l.o->items.push(src.o->items[i]); break;
        case VT::RANGE: { int64_t n = range_len(src.o); if (n > (1 << 24)) { ok = vm.error("MemoryError: range grande demais"); break; } for (int64_t i = 0; i < n; ++i) l.o->items.push(V_int(src.o->items[0].i + i * src.o->items[2].i)); break; }
        case VT::STR: {
            const char* s = src.o->s.c_str();
            const char* e = s + src.o->s.size;
            while (s < e) { const char* st = s; kstd::utf8_next(s); if (s == st) ++s; if (s > e) s = e; l.o->items.push(vm.str(st, static_cast<size_t>(s - st))); }
            break;
        }
        default: ok = vm.error("TypeError: objeto nao iteravel");
    }
    return l;
}

inline void fixed(double x, int prec, kbuf& o) {
    if (prec < 0) prec = 0;
    if (prec > 12) prec = 12;
    if (x < 0) { o.push('-'); x = -x; }
    double p = 1;
    for (int i = 0; i < prec; ++i) p *= 10;
    uint64_t v = static_cast<uint64_t>(x * p + 0.5);
    uint64_t ip = v / static_cast<uint64_t>(p);
    uint64_t fp = v % static_cast<uint64_t>(p);
    o.append_u64(ip);
    if (prec) {
        o.push('.');
        char d[16];
        for (int i = prec - 1; i >= 0; --i) { d[i] = static_cast<char>('0' + fp % 10); fp /= 10; }
        o.append(d, static_cast<size_t>(prec));
    }
}

inline void json_str(const kbuf& s, kbuf& o) {
    o.push('"');
    for (size_t i = 0; i < s.size; ++i) {
        char c = s.data[i];
        if (c == '"' || c == '\\') { o.push('\\'); o.push(c); }
        else if (c == '\n') o.append("\\n");
        else if (c == '\t') o.append("\\t");
        else if (static_cast<uint8_t>(c) < 0x20) { o.append("\\u00"); const char* hx = "0123456789abcdef"; o.push(hx[(c >> 4) & 15]); o.push(hx[c & 15]); }
        else o.push(c);
    }
    o.push('"');
}

inline void json_dump(Vm& vm, const Value& v, kbuf& o, int depth = 0) {
    if (depth > 32) { o.append("null"); return; }
    switch (v.t) {
        case VT::STR: json_str(v.o->s, o); break;
        case VT::LIST: o.push('['); for (size_t i = 0; i < v.o->items.size; ++i) { if (i) o.push(','); json_dump(vm, v.o->items[i], o, depth + 1); } o.push(']'); break;
        case VT::DICT: case VT::INSTANCE: {
            Obj* d = v.t == VT::DICT ? v.o : v.o->attrs;
            o.push('{');
            bool first = true;
            for (size_t i = 0; i + 1 < d->items.size; i += 2) {
                if (d->items[i + 1].t == VT::UNDEF || d->items[i + 1].t == VT::FUNC) continue;
                if (!first) o.push(',');
                first = false;
                kbuf k; vm.to_str(d->items[i], k); json_str(k, o); k.release();
                o.push(':');
                json_dump(vm, d->items[i + 1], o, depth + 1);
            }
            o.push('}');
            break;
        }
        case VT::BOOL: o.append(v.i ? "true" : "false"); break;
        case VT::INT: o.append_i64(v.i); break;
        case VT::FLOAT: Vm::fmt_float(v.f, o, false); break;
        default: o.append("null"); break;
    }
}

// Parser JSON (RFC 8259) para valores da VM — reaproveitado pelos manifestos.
struct JsonParser {
    Vm& vm;
    const char* p;
    const char* e;
    const char* err = nullptr;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool lit(const char* w) { size_t n = kstd::strlen(w); if (static_cast<size_t>(e - p) >= n && !memcmp(p, w, n)) { p += n; return true; } return false; }
    bool string(kbuf& o) {
        if (p >= e || *p != '"') { err = "string esperada"; return false; }
        ++p;
        while (p < e && *p != '"') {
            if (*p == '\\') {
                if (++p >= e) break;
                char c = *p++;
                switch (c) {
                    case 'n': o.push('\n'); break; case 't': o.push('\t'); break; case 'r': o.push('\r'); break;
                    case 'b': o.push('\b'); break; case 'f': o.push('\f'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        for (int i = 0; i < 4 && p < e; ++i, ++p) { char h = *p; cp = cp * 16 + static_cast<uint32_t>((h >= '0' && h <= '9') ? h - '0' : (h | 32) - 'a' + 10); }
                        if (cp >= 0xD800 && cp < 0xDC00 && p + 6 <= e && p[0] == '\\' && p[1] == 'u') {
                            uint32_t lo = 0; p += 2;
                            for (int i = 0; i < 4; ++i, ++p) { char h = *p; lo = lo * 16 + static_cast<uint32_t>((h >= '0' && h <= '9') ? h - '0' : (h | 32) - 'a' + 10); }
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        char u[5]; size_t n = kstd::utf8_encode(cp, u); o.append(u, n);
                        break;
                    }
                    default: o.push(c);
                }
            } else o.push(*p++);
        }
        if (p >= e) { err = "string JSON sem fechamento"; return false; }
        ++p;
        return true;
    }
    bool value(Value& out, int depth = 0) {
        if (depth > 64) { err = "JSON profundo demais"; return false; }
        ws();
        if (p >= e) { err = "fim inesperado do JSON"; return false; }
        char c = *p;
        if (c == '{') {
            ++p;
            out = vm.dict();
            ws();
            if (p < e && *p == '}') { ++p; return true; }
            while (true) {
                ws();
                kbuf k;
                if (!string(k)) { k.release(); return false; }
                ws();
                if (p >= e || *p != ':') { k.release(); err = "':' esperado"; return false; }
                ++p;
                Value v;
                if (!value(v, depth + 1)) { k.release(); return false; }
                vm.dict_set(out.o, vm.str(k.c_str(), k.size), v);
                k.release();
                ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == '}') { ++p; return true; }
                err = "',' ou '}' esperado";
                return false;
            }
        }
        if (c == '[') {
            ++p;
            out = vm.list();
            ws();
            if (p < e && *p == ']') { ++p; return true; }
            while (true) {
                Value v;
                if (!value(v, depth + 1)) return false;
                out.o->items.push(v);
                ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == ']') { ++p; return true; }
                err = "',' ou ']' esperado";
                return false;
            }
        }
        if (c == '"') { kbuf s; if (!string(s)) { s.release(); return false; } out = vm.str(s.c_str(), s.size); s.release(); return true; }
        if (lit("true")) { out = V_bool(true); return true; }
        if (lit("false")) { out = V_bool(false); return true; }
        if (lit("null")) { out = V_none(); return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            bool neg = c == '-';
            if (neg) ++p;
            int64_t iv = 0; double dv = 0; bool fl = false;
            while (p < e && *p >= '0' && *p <= '9') { iv = iv * 10 + (*p - '0'); dv = dv * 10 + (*p - '0'); ++p; }
            if (p < e && *p == '.') { fl = true; ++p; double s = 0.1; while (p < e && *p >= '0' && *p <= '9') { dv += (*p - '0') * s; s *= 0.1; ++p; } }
            if (p < e && (*p == 'e' || *p == 'E')) { fl = true; ++p; int sg = 1; if (p < e && (*p == '+' || *p == '-')) { sg = *p == '-' ? -1 : 1; ++p; } int ex = 0; while (p < e && *p >= '0' && *p <= '9') ex = ex * 10 + (*p++ - '0'); dv *= kmath::pow(10.0, sg * ex); }
            out = fl ? V_float(neg ? -dv : dv) : V_int(neg ? -iv : iv);
            return true;
        }
        err = "valor JSON invalido";
        return false;
    }
};

inline bool parse_json(Vm& vm, const char* s, size_t n, Value& out, const char** err = nullptr) {
    JsonParser jp{vm, s, s + n};
    bool ok = jp.value(out);
    if (ok) { jp.ws(); if (jp.p != jp.e) { ok = false; jp.err = "dados extras apos o JSON"; } }
    if (!ok && err) *err = jp.err;
    return ok;
}

// ----- ordenacao (merge sort estavel com comparador que pode falhar)
struct SortCtx { Vm* vm; Value key; Value cmp; bool reverse; bool ok; };
inline bool sort_less(SortCtx& c, const Value& a, const Value& b) {
    if (!c.ok) return false;
    if (c.cmp.t == VT::FUNC || c.cmp.t == VT::NATIVE || c.cmp.t == VT::BOUND) {
        Value args[2] = {a, b}, r;
        if (!c.vm->call_value(c.cmp, args, 2, r)) { c.ok = false; return false; }
        return Vm::num(r) < 0;
    }
    Value ka = a, kb = b;
    if (c.key.t == VT::FUNC || c.key.t == VT::NATIVE || c.key.t == VT::BOUND) {
        Value x = a;
        if (!c.vm->call_value(c.key, &x, 1, ka)) { c.ok = false; return false; }
        x = b;
        if (!c.vm->call_value(c.key, &x, 1, kb)) { c.ok = false; return false; }
    }
    bool okc;
    int r;
    if (c.vm->lang == Lang::JS && !(c.key.t == VT::FUNC)) { // JS sort padrao compara como string
        kbuf sa, sb; c.vm->to_str(ka, sa); c.vm->to_str(kb, sb);
        Value va = c.vm->str(sa.c_str(), sa.size), vb = c.vm->str(sb.c_str(), sb.size);
        sa.release(); sb.release();
        r = compare(va, vb, okc);
    } else r = compare(ka, kb, okc);
    if (!okc) { c.ok = c.vm->error("TypeError: elementos nao comparaveis"); return false; }
    return c.reverse ? r > 0 : r < 0;
}
inline bool sort_values(Vm& vm, kvec<Value>& v, Value key, Value cmp, bool reverse) {
    SortCtx c{&vm, key, cmp, reverse, true};
    size_t n = v.size;
    kvec<Value> tmp;
    if (!tmp.resize(n)) return vm.error("sem memoria");
    for (size_t w = 1; w < n && c.ok; w *= 2) {
        for (size_t lo = 0; lo < n && c.ok; lo += 2 * w) {
            size_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
            size_t i = lo, j = mid, k = lo;
            while (i < mid && j < hi) tmp[k++] = sort_less(c, v[j], v[i]) ? v[j++] : v[i++];
            while (i < mid) tmp[k++] = v[i++];
            while (j < hi) tmp[k++] = v[j++];
        }
        for (size_t i = 0; i < n; ++i) v[i] = tmp[i];
    }
    tmp.release();
    return c.ok;
}

inline int64_t to_int(Vm& vm, const Value& v, bool& ok) {
    ok = true;
    if (v.t == VT::INT || v.t == VT::BOOL) return v.i;
    if (v.t == VT::FLOAT) return static_cast<int64_t>(v.f);
    if (v.t == VT::STR) {
        int64_t r;
        const char* s = v.o->s.c_str();
        while (*s == ' ') ++s;
        if (kstd::parse_i64(s, r)) return r;
        if (vm.lang == Lang::JS) { int64_t acc = 0; bool neg = *s == '-'; if (neg || *s == '+') ++s; bool any = false; while (*s >= '0' && *s <= '9') { acc = acc * 10 + (*s++ - '0'); any = true; } if (any) return neg ? -acc : acc; }
    }
    ok = vm.error("ValueError: literal invalido para int()");
    return 0;
}
inline double to_float(Vm& vm, const Value& v, bool& ok) {
    ok = true;
    if (Vm::is_num(v)) return Vm::num(v);
    if (v.t == VT::STR) {
        const char* s = v.o->s.c_str();
        while (*s == ' ') ++s;
        bool neg = *s == '-';
        if (neg || *s == '+') ++s;
        double d = 0; bool any = false;
        while (*s >= '0' && *s <= '9') { d = d * 10 + (*s++ - '0'); any = true; }
        if (*s == '.') { ++s; double sc = 0.1; while (*s >= '0' && *s <= '9') { d += (*s++ - '0') * sc; sc *= 0.1; any = true; } }
        if (any) return neg ? -d : d;
    }
    if (vm.lang == Lang::JS) return __builtin_nan("");
    ok = vm.error("ValueError: valor invalido para float()");
    return 0;
}

// ----- funcoes globais
#define FN(name) inline bool name(Vm& vm, Value self, Value* a, int argc, Value& r)
#define UNUSED_SELF (void)self; (void)vm

FN(f_print) {
    UNUSED_SELF;
    int n = positional(vm, a, argc);
    const Value* sep = kwarg(vm, a, argc, "sep");
    const Value* end = kwarg(vm, a, argc, "end");
    for (int i = 0; i < n; ++i) {
        if (i) { if (sep && sep->t == VT::STR) vm.out.append(sep->o->s.c_str()); else vm.out.push(' '); }
        bool repr = vm.lang == Lang::JS && a[i].t != VT::STR;
        vm.to_str(a[i], vm.out, repr);
    }
    if (end && end->t == VT::STR) vm.out.append(end->o->s.c_str()); else vm.out.push('\n');
    r = vm.lang == Lang::JS ? V_undef() : V_none();
    return true;
}
FN(f_len) {
    UNUSED_SELF;
    if (argc < 1) return vm.error("len() exige 1 argumento");
    switch (a[0].t) {
        case VT::STR: r = V_int(static_cast<int64_t>(kstd::utf8_len(a[0].o->s.c_str()))); return true;
        case VT::LIST: r = V_int(static_cast<int64_t>(a[0].o->items.size)); return true;
        case VT::DICT: r = V_int(static_cast<int64_t>(a[0].o->items.size / 2)); return true;
        case VT::RANGE: r = V_int(range_len(a[0].o)); return true;
        default: return vm.error("TypeError: objeto sem len()");
    }
}
FN(f_range) {
    UNUSED_SELF;
    int64_t s = 0, e = 0, st = 1;
    for (int i = 0; i < argc; ++i) if (a[i].t != VT::INT && a[i].t != VT::BOOL) return vm.error("TypeError: range() exige inteiros");
    if (argc == 1) e = a[0].i;
    else if (argc >= 2) { s = a[0].i; e = a[1].i; if (argc >= 3) st = a[2].i; }
    else return vm.error("range() exige argumentos");
    if (st == 0) return vm.error("ValueError: passo zero em range()");
    Obj* o = vm.alloc(VT::RANGE);
    o->items.push(V_int(s)); o->items.push(V_int(e)); o->items.push(V_int(st));
    r.t = VT::RANGE; r.o = o;
    return true;
}
FN(f_str) { UNUSED_SELF; kbuf t; if (argc) vm.to_str(a[0], t); r = vm.str(t.c_str(), t.size); t.release(); return true; }
FN(f_int) {
    UNUSED_SELF;
    if (!argc) { r = V_int(0); return true; }
    if (argc >= 2 && a[0].t == VT::STR && a[1].t == VT::INT) {
        int64_t base = a[1].i, acc = 0;
        for (size_t i = 0; i < a[0].o->s.size; ++i) { char c = a[0].o->s.data[i] | 32; int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'z') ? c - 'a' + 10 : 99; if (d >= base) return vm.error("ValueError: digito invalido"); acc = acc * base + d; }
        r = V_int(acc);
        return true;
    }
    bool ok; int64_t v = to_int(vm, a[0], ok); r = V_int(v); return ok;
}
FN(f_float) { UNUSED_SELF; bool ok = true; double v = argc ? to_float(vm, a[0], ok) : 0; r = V_float(v); return ok; }
FN(f_number) {
    UNUSED_SELF;
    bool ok = true;
    double v = argc ? to_float(vm, a[0], ok) : 0;
    if (v == static_cast<double>(static_cast<int64_t>(v)) && v < 9e15 && v > -9e15) r = V_int(static_cast<int64_t>(v)); else r = V_float(v);
    return ok;
}
FN(f_bool) { UNUSED_SELF; r = V_bool(argc && vm.truthy(a[0])); return true; }
FN(f_list) { UNUSED_SELF; if (!argc) { r = vm.list(); return true; } bool ok; r = list_from(vm, a[0], ok); return ok; }
FN(f_dict) {
    UNUSED_SELF;
    r = vm.dict();
    if (argc && a[0].t == VT::DICT && !detail::is_kwargs(vm, a[0])) for (size_t i = 0; i < a[0].o->items.size; ++i) r.o->items.push(a[0].o->items[i]);
    if (argc && detail::is_kwargs(vm, a[argc - 1])) { Obj* k = a[argc - 1].o; for (size_t i = 0; i + 1 < k->items.size; i += 2) if (!(k->items[i].t == VT::STR && kstd::streq(k->items[i].o->s.c_str(), "__kwargs__"))) vm.dict_set(r.o, k->items[i], k->items[i + 1]); }
    return true;
}
FN(f_sorted) {
    UNUSED_SELF;
    if (positional(vm, a, argc) < 1) return vm.error("sorted() exige 1 argumento");
    bool ok;
    r = list_from(vm, a[0], ok);
    if (!ok) return false;
    const Value* key = kwarg(vm, a, argc, "key");
    const Value* rev = kwarg(vm, a, argc, "reverse");
    return sort_values(vm, r.o->items, key ? *key : Value(), Value(), rev && vm.truthy(*rev));
}
FN(f_sum) {
    UNUSED_SELF;
    if (argc < 1) return vm.error("sum() exige 1 argumento");
    bool ok;
    Value l = list_from(vm, a[0], ok);
    if (!ok) return false;
    Value acc = argc >= 2 ? a[1] : V_int(0);
    for (size_t i = 0; i < l.o->items.size; ++i) if (!vm.binop(nullptr, B_ADD, acc, l.o->items[i], acc)) return false;
    r = acc;
    return true;
}
inline bool minmax(Vm& vm, Value* a, int argc, Value& r, bool want_max) {
    int n = positional(vm, a, argc);
    if (n < 1) return vm.error("min()/max() exige argumentos");
    Value l;
    bool ok = true;
    if (n == 1 && vm.lang == Lang::PYTHON) { l = list_from(vm, a[0], ok); if (!ok) return false; }
    else { l = vm.list(); for (int i = 0; i < n; ++i) l.o->items.push(a[i]); }
    if (!l.o->items.size) { if (vm.lang == Lang::JS) { r = V_float(want_max ? -__builtin_inf() : __builtin_inf()); return true; } return vm.error("ValueError: sequencia vazia"); }
    const Value* key = kwarg(vm, a, argc, "key");
    Value best = l.o->items[0], bestk = best;
    if (key && !vm.call_value(*key, &best, 1, bestk)) return false;
    for (size_t i = 1; i < l.o->items.size; ++i) {
        Value v = l.o->items[i], k = v;
        if (key && !vm.call_value(*key, &v, 1, k)) return false;
        int c = compare(k, bestk, ok);
        if (!ok) return vm.error("TypeError: elementos nao comparaveis");
        if (want_max ? c > 0 : c < 0) { best = v; bestk = k; }
    }
    r = best;
    return true;
}
FN(f_min) { UNUSED_SELF; return minmax(vm, a, argc, r, false); }
FN(f_max) { UNUSED_SELF; return minmax(vm, a, argc, r, true); }
FN(f_abs) {
    UNUSED_SELF;
    if (argc < 1 || !Vm::is_num(a[0])) return vm.error("abs() exige numero");
    r = a[0].t == VT::FLOAT ? V_float(a[0].f < 0 ? -a[0].f : a[0].f) : V_int(a[0].i < 0 ? detail::wrap_sub(0, a[0].i) : a[0].i);
    return true;
}
FN(f_round) {
    UNUSED_SELF;
    if (argc < 1 || !Vm::is_num(a[0])) return vm.error("round() exige numero");
    double x = Vm::num(a[0]);
    if (argc >= 2 && a[1].t == VT::INT) {
        double p = 1; for (int64_t i = 0; i < a[1].i && i < 15; ++i) p *= 10;
        double y = kmath::floor(x * p + 0.5) / p;
        r = a[0].t == VT::FLOAT ? V_float(y) : a[0];
        return true;
    }
    double f = kmath::floor(x);
    double diff = x - f;
    int64_t v = static_cast<int64_t>(f);
    if (diff > 0.5 || (diff == 0.5 && (v & 1))) ++v; // meio-par (banker's), como o Python
    r = V_int(v);
    return true;
}
FN(f_enumerate) {
    UNUSED_SELF;
    if (argc < 1) return vm.error("enumerate() exige argumento");
    bool ok;
    Value l = list_from(vm, a[0], ok);
    if (!ok) return false;
    int64_t start = argc >= 2 && a[1].t == VT::INT ? a[1].i : 0;
    r = vm.list();
    for (size_t i = 0; i < l.o->items.size; ++i) { Value p = vm.list(); p.o->tuple = true; p.o->items.push(V_int(start + static_cast<int64_t>(i))); p.o->items.push(l.o->items[i]); r.o->items.push(p); }
    return true;
}
FN(f_zip) {
    UNUSED_SELF;
    r = vm.list();
    if (argc < 1) return true;
    Value ls[MAX_ARGS];
    size_t n = ~size_t(0);
    bool ok;
    for (int i = 0; i < argc; ++i) { ls[i] = list_from(vm, a[i], ok); if (!ok) return false; if (ls[i].o->items.size < n) n = ls[i].o->items.size; }
    for (size_t k = 0; k < n; ++k) { Value t = vm.list(); t.o->tuple = true; for (int i = 0; i < argc; ++i) t.o->items.push(ls[i].o->items[k]); r.o->items.push(t); }
    return true;
}
FN(f_reversed) { UNUSED_SELF; if (argc < 1) return vm.error("reversed() exige argumento"); bool ok; Value l = list_from(vm, a[0], ok); if (!ok) return false; r = vm.list(); for (size_t i = l.o->items.size; i > 0; --i) r.o->items.push(l.o->items[i - 1]); return true; }
FN(f_any) { UNUSED_SELF; bool ok; Value l = argc ? list_from(vm, a[0], ok) : vm.list(); r = V_bool(false); for (size_t i = 0; i < l.o->items.size; ++i) if (vm.truthy(l.o->items[i])) { r = V_bool(true); break; } return true; }
FN(f_all) { UNUSED_SELF; bool ok; Value l = argc ? list_from(vm, a[0], ok) : vm.list(); r = V_bool(true); for (size_t i = 0; i < l.o->items.size; ++i) if (!vm.truthy(l.o->items[i])) { r = V_bool(false); break; } return true; }
FN(f_map) {
    UNUSED_SELF;
    if (argc < 2) return vm.error("map() exige funcao e iteravel");
    bool ok; Value l = list_from(vm, a[1], ok); if (!ok) return false;
    r = vm.list();
    for (size_t i = 0; i < l.o->items.size; ++i) { Value x = l.o->items[i], y; if (!vm.call_value(a[0], &x, 1, y)) return false; r.o->items.push(y); }
    return true;
}
FN(f_filter) {
    UNUSED_SELF;
    if (argc < 2) return vm.error("filter() exige funcao e iteravel");
    bool ok; Value l = list_from(vm, a[1], ok); if (!ok) return false;
    r = vm.list();
    for (size_t i = 0; i < l.o->items.size; ++i) {
        Value x = l.o->items[i], y;
        if (a[0].t == VT::NONE) y = x; else if (!vm.call_value(a[0], &x, 1, y)) return false;
        if (vm.truthy(y)) r.o->items.push(x);
    }
    return true;
}
FN(f_isinstance) {
    UNUSED_SELF;
    if (argc < 2) return vm.error("isinstance() exige 2 argumentos");
    bool res = false;
    if (a[1].t == VT::CLASS && a[0].t == VT::INSTANCE) { for (Obj* c = a[0].o->cls; c && !res; c = c->cls) res = c == a[1].o; }
    else if (a[1].t == VT::NATIVE) {
        const char* n = a[1].o->s.c_str();
        res = (kstd::streq(n, "int") && a[0].t == VT::INT) || (kstd::streq(n, "float") && a[0].t == VT::FLOAT) || (kstd::streq(n, "str") && a[0].t == VT::STR) ||
              (kstd::streq(n, "list") && a[0].t == VT::LIST) || (kstd::streq(n, "dict") && a[0].t == VT::DICT) || (kstd::streq(n, "bool") && a[0].t == VT::BOOL);
    }
    r = V_bool(res);
    return true;
}
FN(f_type) {
    UNUSED_SELF;
    const char* n = "object";
    if (argc) switch (a[0].t) {
        case VT::INT: n = "int"; break; case VT::FLOAT: n = "float"; break; case VT::STR: n = "str"; break; case VT::LIST: n = "list"; break;
        case VT::DICT: n = "dict"; break; case VT::BOOL: n = "bool"; break; case VT::NONE: n = "NoneType"; break; case VT::FUNC: n = "function"; break;
        case VT::INSTANCE: n = a[0].o->cls ? a[0].o->cls->s.c_str() : "object"; break; case VT::RANGE: n = "range"; break; default: break;
    }
    kbuf t; t.append("<class '"); t.append(n); t.append("'>");
    r = vm.str(t.c_str(), t.size); t.release();
    return true;
}
FN(f_fmt_fixed) {
    UNUSED_SELF;
    if (argc < 2 || !Vm::is_num(a[0])) { kbuf t; if (argc) vm.to_str(a[0], t); r = vm.str(t.c_str(), t.size); t.release(); return true; }
    kbuf t; fixed(Vm::num(a[0]), static_cast<int>(a[1].i), t); r = vm.str(t.c_str(), t.size); t.release();
    return true;
}
FN(f_input) { UNUSED_SELF; if (argc && a[0].t == VT::STR) vm.out.append(a[0].o->s.c_str()); r = vm.str(""); return true; }
FN(f_require) {
    UNUSED_SELF;
    if (argc < 1 || a[0].t != VT::STR) return vm.error("require() exige caminho");
    return vm.import_module(a[0].o->s.c_str(), static_cast<uint32_t>(a[0].o->s.size), r);
}
FN(f_parse_int) {
    UNUSED_SELF;
    if (argc < 1) { r = V_float(__builtin_nan("")); return true; }
    if (Vm::is_num(a[0])) { r = V_int(static_cast<int64_t>(Vm::num(a[0]))); return true; }
    kbuf t; vm.to_str(a[0], t);
    const char* s = t.c_str();
    while (*s == ' ') ++s;
    bool neg = *s == '-'; if (neg || *s == '+') ++s;
    int64_t base = argc >= 2 && a[1].t == VT::INT ? a[1].i : 10;
    if (base == 16 && s[0] == '0' && (s[1] | 32) == 'x') s += 2;
    int64_t acc = 0; bool any = false;
    for (;; ++s) { char c = static_cast<char>(*s | 32); int d = (*s >= '0' && *s <= '9') ? *s - '0' : (c >= 'a' && c <= 'z') ? c - 'a' + 10 : 99; if (d >= base) break; acc = acc * base + d; any = true; }
    t.release();
    r = any ? V_int(neg ? -acc : acc) : V_float(__builtin_nan(""));
    return true;
}
FN(f_parse_float) { UNUSED_SELF; bool ok; r = V_float(argc ? to_float(vm, a[0], ok) : __builtin_nan("")); return true; }
FN(f_isnan) { UNUSED_SELF; bool ok = true; double d = argc ? to_float(vm, a[0], ok) : 0; r = V_bool(d != d); return true; }
FN(f_keys) { UNUSED_SELF; r = vm.list(); if (argc && (a[0].t == VT::DICT || a[0].t == VT::INSTANCE)) { Obj* d = a[0].t == VT::DICT ? a[0].o : a[0].o->attrs; for (size_t i = 0; i < d->items.size; i += 2) r.o->items.push(d->items[i]); } else if (argc && a[0].t == VT::LIST) for (size_t i = 0; i < a[0].o->items.size; ++i) r.o->items.push(V_int(static_cast<int64_t>(i))); return true; }
FN(f_values) { UNUSED_SELF; r = vm.list(); if (argc && (a[0].t == VT::DICT || a[0].t == VT::INSTANCE)) { Obj* d = a[0].t == VT::DICT ? a[0].o : a[0].o->attrs; for (size_t i = 1; i < d->items.size; i += 2) r.o->items.push(d->items[i]); } return true; }
FN(f_entries) { UNUSED_SELF; r = vm.list(); if (argc && a[0].t == VT::DICT) for (size_t i = 0; i + 1 < a[0].o->items.size; i += 2) { Value p = vm.list(); p.o->tuple = vm.lang == Lang::PYTHON; p.o->items.push(a[0].o->items[i]); p.o->items.push(a[0].o->items[i + 1]); r.o->items.push(p); } return true; }
FN(f_assign) { UNUSED_SELF; if (argc < 1 || a[0].t != VT::DICT) return vm.error("Object.assign exige objeto"); for (int k = 1; k < argc; ++k) if (a[k].t == VT::DICT) for (size_t i = 0; i + 1 < a[k].o->items.size; i += 2) vm.dict_set(a[0].o, a[k].o->items[i], a[k].o->items[i + 1]); r = a[0]; return true; }
FN(f_is_array) { UNUSED_SELF; r = V_bool(argc && a[0].t == VT::LIST); return true; }
FN(f_array_from) { UNUSED_SELF; bool ok = true; r = argc ? list_from(vm, a[0], ok) : vm.list(); if (ok && argc >= 2) for (size_t i = 0; i < r.o->items.size; ++i) { Value x[2] = {r.o->items[i], V_int(static_cast<int64_t>(i))}, y; if (!vm.call_value(a[1], x, 2, y)) return false; r.o->items[i] = y; } return ok; }
FN(f_json_stringify) { UNUSED_SELF; kbuf t; if (argc) json_dump(vm, a[0], t); r = vm.str(t.c_str(), t.size); t.release(); return true; }
FN(f_json_parse) {
    UNUSED_SELF;
    if (argc < 1 || a[0].t != VT::STR) return vm.error("JSON.parse exige string");
    const char* e = nullptr;
    if (!parse_json(vm, a[0].o->s.c_str(), a[0].o->s.size, r, &e)) { kbuf m; m.append("SyntaxError: JSON: "); m.append(e ? e : "invalido"); vm.error(m.c_str()); m.release(); return false; }
    return true;
}
FN(f_process_exit) { UNUSED_SELF; (void)a; (void)argc; r = V_undef(); return vm.error("process.exit"); }

// Math
inline bool math1(Vm& vm, Value* a, int argc, Value& r, int which) {
    double x = 0;
    bool ok = true;
    if (argc) x = to_float(vm, a[0], ok);
    double y;
    switch (which) {
        case 0: y = kmath::floor(x); break;
        case 1: y = -kmath::floor(-x); break;
        case 2: y = kmath::floor(x + 0.5); break;
        case 3: y = x < 0 ? -x : x; break;
        case 4: y = kmath::sqrt(x); break;
        case 5: y = x < 0 ? -kmath::floor(-x) : kmath::floor(x); break;
        case 6: y = x > 0 ? 1 : (x < 0 ? -1 : 0); break;
        case 7: y = kmath::sin(x); break;
        case 8: y = kmath::cos(x); break;
        case 9: y = kmath::log(x); break;
        case 10: y = kmath::exp(x); break;
        default: y = x;
    }
    bool int_result = vm.lang == Lang::JS ? (y == static_cast<double>(static_cast<int64_t>(y)) && y < 9e15 && y > -9e15)
                                          : (which <= 1 || which == 5); // Python: floor/ceil/trunc devolvem int
    if (int_result && y < 9e15 && y > -9e15) r = V_int(static_cast<int64_t>(y));
    else r = V_float(y);
    return ok;
}
FN(m_floor) { UNUSED_SELF; return math1(vm, a, argc, r, 0); }
FN(m_ceil) { UNUSED_SELF; return math1(vm, a, argc, r, 1); }
FN(m_round) { UNUSED_SELF; return math1(vm, a, argc, r, 2); }
FN(m_abs) { UNUSED_SELF; return math1(vm, a, argc, r, 3); }
FN(m_sqrt) { UNUSED_SELF; return math1(vm, a, argc, r, 4); }
FN(m_trunc) { UNUSED_SELF; return math1(vm, a, argc, r, 5); }
FN(m_sign) { UNUSED_SELF; return math1(vm, a, argc, r, 6); }
FN(m_sin) { UNUSED_SELF; return math1(vm, a, argc, r, 7); }
FN(m_cos) { UNUSED_SELF; return math1(vm, a, argc, r, 8); }
FN(m_log) { UNUSED_SELF; return math1(vm, a, argc, r, 9); }
FN(m_exp) { UNUSED_SELF; return math1(vm, a, argc, r, 10); }
FN(m_pow) { UNUSED_SELF; if (argc < 2) return vm.error("pow exige 2 argumentos"); return vm.binop(nullptr, B_POW, a[0], a[1], r); }
FN(m_random) {
    UNUSED_SELF; (void)a; (void)argc; (void)vm;
    static uint64_t s = 0x9E3779B97F4A7C15ULL;
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    r = V_float(static_cast<double>(s >> 11) / 9007199254740992.0);
    return true;
}

// ----- metodos de str
inline bool str_method(Vm& vm, const Value& self, const char* m, Value* a, int argc, Value& r, bool& handled) {
    handled = true;
    const char* s = self.o->s.c_str();
    size_t n = self.o->s.size;
    auto is = [&](const char* x) { return kstd::streq(m, x); };
    auto arg_str = [&](int i) -> const kbuf* { return (i < argc && a[i].t == VT::STR) ? &a[i].o->s : nullptr; };
    if (is("upper") || is("toUpperCase") || is("lower") || is("toLowerCase")) {
        bool up = m[0] == 'u' || m[2] == 'U';
        r = vm.str(s, n);
        for (size_t i = 0; i < n; ++i) { char& c = r.o->s.data[i]; if (up && c >= 'a' && c <= 'z') c = static_cast<char>(c - 32); if (!up && c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32); }
        return true;
    }
    if (is("strip") || is("trim") || is("lstrip") || is("trimStart") || is("rstrip") || is("trimEnd")) {
        bool l = !(is("rstrip") || is("trimEnd")), rt = !(is("lstrip") || is("trimStart"));
        size_t b = 0, e = n;
        auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
        if (l) while (b < e && ws(s[b])) ++b;
        if (rt) while (e > b && ws(s[e - 1])) --e;
        r = vm.str(s + b, e - b);
        return true;
    }
    if (is("split")) {
        r = vm.list();
        const kbuf* sep = arg_str(0);
        if (!sep || !sep->size) {
            if (vm.lang == Lang::JS && sep) { bool ok; r = list_from(vm, self, ok); return ok; }
            size_t i = 0;
            while (i < n) { while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) ++i; size_t st = i; while (i < n && !(s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) ++i; if (i > st) r.o->items.push(vm.str(s + st, i - st)); }
            return true;
        }
        size_t st = 0;
        for (size_t i = 0; i + sep->size <= n;) {
            if (!memcmp(s + i, sep->data, sep->size)) { r.o->items.push(vm.str(s + st, i - st)); i += sep->size; st = i; }
            else ++i;
        }
        r.o->items.push(vm.str(s + st, n - st));
        return true;
    }
    if (is("splitlines")) { r = vm.list(); size_t st = 0; for (size_t i = 0; i < n; ++i) if (s[i] == '\n') { r.o->items.push(vm.str(s + st, i - st)); st = i + 1; } if (st < n) r.o->items.push(vm.str(s + st, n - st)); return true; }
    if (is("join") && vm.lang == Lang::PYTHON) {
        if (argc < 1) return vm.error("join() exige iteravel");
        bool ok; Value l = list_from(vm, a[0], ok); if (!ok) return false;
        kbuf t;
        for (size_t i = 0; i < l.o->items.size; ++i) {
            if (l.o->items[i].t != VT::STR) { t.release(); return vm.error("TypeError: join() exige strings"); }
            if (i) t.append(s, n);
            t.append(l.o->items[i].o->s.c_str(), l.o->items[i].o->s.size);
        }
        r = vm.str(t.c_str(), t.size); t.release();
        return true;
    }
    if (is("replace") || is("replaceAll")) {
        const kbuf* from = arg_str(0); const kbuf* to = arg_str(1);
        if (!from || !to) return vm.error("replace() exige strings");
        bool all = vm.lang == Lang::PYTHON || is("replaceAll");
        kbuf t;
        bool done = false;
        for (size_t i = 0; i < n;) {
            if (!done && from->size && i + from->size <= n && !memcmp(s + i, from->data, from->size)) { t.append(to->c_str(), to->size); i += from->size; if (!all) done = true; }
            else t.push(s[i++]);
        }
        r = vm.str(t.c_str(), t.size); t.release();
        return true;
    }
    if (is("startswith") || is("startsWith") || is("endswith") || is("endsWith")) {
        const kbuf* p = arg_str(0);
        if (!p) return vm.error("argumento string esperado");
        bool st = m[0] == 's';
        r = V_bool(p->size <= n && !memcmp(st ? s : s + n - p->size, p->data, p->size));
        return true;
    }
    if (is("find") || is("indexOf") || is("includes") || is("count") || is("index")) {
        const kbuf* p = arg_str(0);
        if (!p) return vm.error("argumento string esperado");
        int64_t pos = -1, cnt = 0;
        for (size_t i = 0; i + p->size <= n; ++i) if (!memcmp(s + i, p->data, p->size)) { if (pos < 0) pos = static_cast<int64_t>(i); ++cnt; if (p->size) i += p->size - 1; }
        if (is("includes")) r = V_bool(pos >= 0);
        else if (is("count")) r = V_int(cnt);
        else if (is("index") && pos < 0) return vm.error("ValueError: substring nao encontrada");
        else r = V_int(pos);
        return true;
    }
    if (is("format")) {
        kbuf t;
        int k = 0;
        for (size_t i = 0; i < n; ++i) {
            if (s[i] == '{' && i + 1 < n && s[i + 1] == '}') { if (k < argc) vm.to_str(a[k++], t); ++i; }
            else if (s[i] == '{' && i + 1 < n && s[i + 1] == '{') { t.push('{'); ++i; }
            else if (s[i] == '}' && i + 1 < n && s[i + 1] == '}') { t.push('}'); ++i; }
            else if (s[i] == '{') { size_t j = i + 1; int idx = 0; while (j < n && s[j] >= '0' && s[j] <= '9') idx = idx * 10 + (s[j++] - '0'); if (j < n && s[j] == '}' && idx < argc) { vm.to_str(a[idx], t); i = j; } else t.push(s[i]); }
            else t.push(s[i]);
        }
        r = vm.str(t.c_str(), t.size); t.release();
        return true;
    }
    if (is("isdigit") || is("isalpha") || is("isalnum") || is("isspace") || is("isupper") || is("islower")) {
        bool ok = n > 0;
        for (size_t i = 0; i < n && ok; ++i) {
            char c = s[i];
            bool d = c >= '0' && c <= '9', al = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (is("isdigit")) ok = d; else if (is("isalpha")) ok = al; else if (is("isalnum")) ok = d || al; else if (is("isspace")) ok = c == ' ' || c == '\t' || c == '\n';
            else if (is("isupper")) ok = !(c >= 'a' && c <= 'z'); else ok = !(c >= 'A' && c <= 'Z');
        }
        r = V_bool(ok);
        return true;
    }
    if (is("charAt") || is("charCodeAt") || is("at")) {
        int64_t i = argc && a[0].t == VT::INT ? a[0].i : 0;
        if (is("at") && i < 0) i += static_cast<int64_t>(n);
        if (i < 0 || i >= static_cast<int64_t>(n)) { r = is("charAt") ? vm.str("") : V_float(__builtin_nan("")); if (is("at")) r = V_undef(); return true; }
        r = is("charCodeAt") ? V_int(static_cast<uint8_t>(s[i])) : vm.str(s + i, 1);
        return true;
    }
    if (is("substring") || is("slice") || is("substr")) {
        int64_t N = static_cast<int64_t>(n);
        int64_t b = argc && a[0].t == VT::INT ? a[0].i : 0, e = argc > 1 && a[1].t == VT::INT ? a[1].i : N;
        if (is("substr")) e = b + e;
        if (is("slice")) { if (b < 0) b += N; if (e < 0) e += N; }
        b = b < 0 ? 0 : (b > N ? N : b); e = e < 0 ? 0 : (e > N ? N : e);
        if (is("substring") && b > e) { int64_t t = b; b = e; e = t; }
        r = e > b ? vm.str(s + b, static_cast<size_t>(e - b)) : vm.str("");
        return true;
    }
    if (is("padStart") || is("padEnd") || is("zfill") || is("rjust") || is("ljust") || is("center")) {
        int64_t w = argc && a[0].t == VT::INT ? a[0].i : 0;
        const kbuf* f = arg_str(1);
        char pad = is("zfill") ? '0' : (f && f->size ? f->data[0] : ' ');
        int64_t len = static_cast<int64_t>(kstd::utf8_len(s));
        int64_t extra = w > len ? w - len : 0;
        if (extra > 4096) extra = 4096;
        bool left = is("padStart") || is("zfill") || is("rjust");
        kbuf t;
        int64_t lpad = left ? extra : (is("center") ? extra / 2 : 0);
        for (int64_t i = 0; i < lpad; ++i) t.push(pad);
        t.append(s, n);
        for (int64_t i = lpad; i < extra; ++i) t.push(pad);
        r = vm.str(t.c_str(), t.size); t.release();
        return true;
    }
    if (is("repeat")) { int64_t k = argc && a[0].t == VT::INT ? a[0].i : 0; return vm.binop(nullptr, B_MUL, self, V_int(k), r); }
    if (is("title") || is("capitalize")) {
        r = vm.str(s, n);
        bool start = true;
        for (size_t i = 0; i < n; ++i) {
            char& c = r.o->s.data[i];
            bool al = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (start && c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            else if (!start && c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            start = is("title") ? !al : false;
        }
        return true;
    }
    if (is("toString") || is("valueOf")) { r = self; return true; }
    if (is("encode")) { r = self; return true; }
    handled = false;
    return false;
}

// ----- metodos de list
inline bool call1(Vm& vm, const Value& f, Value* x, int n, Value& out) { return vm.call_value(f, x, n, out); }
inline bool list_method(Vm& vm, const Value& self, const char* m, Value* a, int argc, Value& r, bool& handled) {
    handled = true;
    kvec<Value>& it = self.o->items;
    auto is = [&](const char* x) { return kstd::streq(m, x); };
    bool js = vm.lang == Lang::JS;
    r = js ? V_undef() : V_none();
    if (is("append") || is("push")) { for (int i = 0; i < argc; ++i) it.push(a[i]); if (js) r = V_int(static_cast<int64_t>(it.size)); return true; }
    if (is("pop")) {
        if (!it.size) { if (js) return true; return vm.error("IndexError: pop de lista vazia"); }
        int64_t i = argc && a[0].t == VT::INT ? a[0].i : static_cast<int64_t>(it.size) - 1;
        if (i < 0) i += static_cast<int64_t>(it.size);
        if (i < 0 || i >= static_cast<int64_t>(it.size)) return vm.error("IndexError: indice de pop fora do intervalo");
        r = it[static_cast<size_t>(i)];
        it.erase(static_cast<size_t>(i));
        return true;
    }
    if (is("shift")) { if (it.size) { r = it[0]; it.erase(0); } return true; }
    if (is("unshift")) { for (int i = argc - 1; i >= 0; --i) it.insert(0, a[i]); r = V_int(static_cast<int64_t>(it.size)); return true; }
    if (is("extend")) { if (argc) { bool ok; Value l = list_from(vm, a[0], ok); if (!ok) return false; for (size_t i = 0; i < l.o->items.size; ++i) it.push(l.o->items[i]); } return true; }
    if (is("insert")) { if (argc < 2 || a[0].t != VT::INT) return vm.error("insert(i, x)"); int64_t i = a[0].i; int64_t n = static_cast<int64_t>(it.size); if (i < 0) i += n; i = i < 0 ? 0 : (i > n ? n : i); it.insert(static_cast<size_t>(i), a[1]); return true; }
    if (is("remove")) { for (size_t i = 0; argc && i < it.size; ++i) if (values_equal(vm, it[i], a[0])) { it.erase(i); return true; } return vm.error("ValueError: elemento nao esta na lista"); }
    if (is("index") || is("indexOf") || is("includes") || is("count")) {
        int64_t pos = -1, cnt = 0;
        for (size_t i = 0; argc && i < it.size; ++i) if (values_equal(vm, it[i], a[0])) { if (pos < 0) pos = static_cast<int64_t>(i); ++cnt; }
        if (is("includes")) r = V_bool(pos >= 0);
        else if (is("count")) r = V_int(cnt);
        else if (is("index") && pos < 0) return vm.error("ValueError: elemento nao esta na lista");
        else r = V_int(pos);
        return true;
    }
    if (is("reverse")) { for (size_t i = 0, j = it.size; i + 1 < j; ++i, --j) { Value t = it[i]; it[i] = it[j - 1]; it[j - 1] = t; } if (js) r = self; return true; }
    if (is("sort")) {
        const Value* key = kwarg(vm, a, argc, "key");
        const Value* rev = kwarg(vm, a, argc, "reverse");
        Value cmp = js && argc ? a[0] : Value();
        if (!sort_values(vm, it, key ? *key : Value(), cmp, rev && vm.truthy(*rev))) return false;
        if (js) r = self;
        return true;
    }
    if (is("copy") || (is("slice") && !argc)) { r = vm.list(); for (size_t i = 0; i < it.size; ++i) r.o->items.push(it[i]); return true; }
    if (is("slice")) {
        int64_t N = static_cast<int64_t>(it.size);
        int64_t b = a[0].t == VT::INT ? a[0].i : 0, e = argc > 1 && a[1].t == VT::INT ? a[1].i : N;
        if (b < 0) b += N;
        if (e < 0) e += N;
        b = b < 0 ? 0 : (b > N ? N : b); e = e < 0 ? 0 : (e > N ? N : e);
        r = vm.list();
        for (int64_t i = b; i < e; ++i) r.o->items.push(it[static_cast<size_t>(i)]);
        return true;
    }
    if (is("concat")) { r = vm.list(); for (size_t i = 0; i < it.size; ++i) r.o->items.push(it[i]); for (int k = 0; k < argc; ++k) { if (a[k].t == VT::LIST) for (size_t i = 0; i < a[k].o->items.size; ++i) r.o->items.push(a[k].o->items[i]); else r.o->items.push(a[k]); } return true; }
    if (is("clear")) { it.clear(); return true; }
    if (is("join")) {
        const char* sep = argc && a[0].t == VT::STR ? a[0].o->s.c_str() : ",";
        kbuf t;
        for (size_t i = 0; i < it.size; ++i) { if (i) t.append(sep); if (it[i].t != VT::NONE && it[i].t != VT::UNDEF) vm.to_str(it[i], t); }
        r = vm.str(t.c_str(), t.size); t.release();
        return true;
    }
    if (is("toString")) { kbuf t; vm.to_str(self, t); r = vm.str(t.c_str(), t.size); t.release(); return true; }
    if (is("map") || is("filter") || is("forEach") || is("find") || is("findIndex") || is("some") || is("every")) {
        if (argc < 1) return vm.error("callback esperado");
        Value out = vm.list();
        bool mp = is("map"), fl = is("filter"), fe = is("forEach"), fd = is("find"), fi = is("findIndex"), so = is("some"), ev = is("every");
        if (so) r = V_bool(false);
        if (ev) r = V_bool(true);
        if (fi) r = V_int(-1);
        for (size_t i = 0; i < it.size; ++i) {
            Value x[3] = {it[i], V_int(static_cast<int64_t>(i)), self}, y;
            if (!call1(vm, a[0], x, 3, y)) return false;
            bool t = vm.truthy(y);
            if (mp) out.o->items.push(y);
            else if (fl && t) out.o->items.push(it[i]);
            else if (fd && t) { r = it[i]; return true; }
            else if (fi && t) { r = V_int(static_cast<int64_t>(i)); return true; }
            else if (so && t) { r = V_bool(true); return true; }
            else if (ev && !t) { r = V_bool(false); return true; }
        }
        if (mp || fl) r = out;
        (void)fe;
        return true;
    }
    if (is("reduce")) {
        if (argc < 1) return vm.error("reduce exige callback");
        size_t i = 0;
        Value acc;
        if (argc >= 2) acc = a[1];
        else { if (!it.size) return vm.error("TypeError: reduce de array vazio sem valor inicial"); acc = it[0]; i = 1; }
        for (; i < it.size; ++i) { Value x[4] = {acc, it[i], V_int(static_cast<int64_t>(i)), self}; if (!call1(vm, a[0], x, 4, acc)) return false; }
        r = acc;
        return true;
    }
    handled = false;
    return false;
}

inline bool dict_method(Vm& vm, const Value& self, const char* m, Value* a, int argc, Value& r, bool& handled) {
    handled = true;
    Obj* d = self.o;
    auto is = [&](const char* x) { return kstd::streq(m, x); };
    if (is("keys")) return f_keys(vm, Value(), const_cast<Value*>(&self), 1, r);
    if (is("values")) return f_values(vm, Value(), const_cast<Value*>(&self), 1, r);
    if (is("items")) return f_entries(vm, Value(), const_cast<Value*>(&self), 1, r);
    if (is("get")) { Value* v = argc ? vm.dict_find(d, a[0]) : nullptr; r = v ? *v : (argc > 1 ? a[1] : V_none()); return true; }
    if (is("setdefault")) { Value* v = argc ? vm.dict_find(d, a[0]) : nullptr; if (v) { r = *v; return true; } r = argc > 1 ? a[1] : V_none(); if (argc) vm.dict_set(d, a[0], r); return true; }
    if (is("pop")) {
        for (size_t i = 0; argc && i + 1 < d->items.size; i += 2) if (Vm::key_eq(d->items[i], a[0])) { r = d->items[i + 1]; d->items.erase(i); d->items.erase(i); return true; }
        if (argc > 1) { r = a[1]; return true; }
        return vm.error("KeyError: chave inexistente");
    }
    if (is("update")) { if (argc && a[0].t == VT::DICT) for (size_t i = 0; i + 1 < a[0].o->items.size; i += 2) vm.dict_set(d, a[0].o->items[i], a[0].o->items[i + 1]); r = V_none(); return true; }
    if (is("copy")) { r = vm.dict(); for (size_t i = 0; i < d->items.size; ++i) r.o->items.push(d->items[i]); return true; }
    if (is("clear")) { d->items.clear(); r = V_none(); return true; }
    if (is("hasOwnProperty")) { r = V_bool(argc && vm.dict_find(d, a[0])); return true; }
    handled = false;
    return false;
}

#undef FN
#undef UNUSED_SELF
} // namespace lib

inline Value lib_list_from(Vm& vm, const Value& src, bool& ok) { return lib::list_from(vm, src, ok); }

inline bool builtin_method(Vm& vm, const Value& self, const char* name, Value* a, int argc, Value& r, bool& handled) {
    handled = false;
    switch (self.t) {
        case VT::STR: return lib::str_method(vm, self, name, a, argc, r, handled);
        case VT::LIST: return lib::list_method(vm, self, name, a, argc, r, handled);
        case VT::DICT: return lib::dict_method(vm, self, name, a, argc, r, handled);
        case VT::INT: case VT::FLOAT:
            if (kstd::streq(name, "toFixed")) { handled = true; kbuf t; lib::fixed(Vm::num(self), argc && a[0].t == VT::INT ? static_cast<int>(a[0].i) : 0, t); r = vm.str(t.c_str(), t.size); t.release(); return true; }
            if (kstd::streq(name, "toString")) { handled = true; kbuf t; vm.to_str(self, t); r = vm.str(t.c_str(), t.size); t.release(); return true; }
            return false;
        default: return false;
    }
}

inline void Vm::install_builtins() {
    builtins = alloc(VT::DICT);
    auto def = [&](Obj* d, const char* n, NativeFn f) { dict_set_s(d, n, native(f, n)); };
    if (lang == Lang::PYTHON) {
        def(builtins, "print", lib::f_print); def(builtins, "len", lib::f_len); def(builtins, "range", lib::f_range);
        def(builtins, "str", lib::f_str); def(builtins, "int", lib::f_int); def(builtins, "float", lib::f_float);
        def(builtins, "bool", lib::f_bool); def(builtins, "list", lib::f_list); def(builtins, "tuple", lib::f_list); def(builtins, "dict", lib::f_dict);
        def(builtins, "sorted", lib::f_sorted); def(builtins, "sum", lib::f_sum); def(builtins, "min", lib::f_min); def(builtins, "max", lib::f_max);
        def(builtins, "abs", lib::f_abs); def(builtins, "round", lib::f_round); def(builtins, "enumerate", lib::f_enumerate); def(builtins, "zip", lib::f_zip);
        def(builtins, "reversed", lib::f_reversed); def(builtins, "any", lib::f_any); def(builtins, "all", lib::f_all); def(builtins, "map", lib::f_map);
        def(builtins, "filter", lib::f_filter); def(builtins, "isinstance", lib::f_isinstance); def(builtins, "type", lib::f_type);
        def(builtins, "input", lib::f_input); def(builtins, "__fmt_fixed", lib::f_fmt_fixed);
        Value math = dict();
        def(math.o, "sqrt", lib::m_sqrt); def(math.o, "floor", lib::m_floor); def(math.o, "ceil", lib::m_ceil); def(math.o, "sin", lib::m_sin);
        def(math.o, "cos", lib::m_cos); def(math.o, "log", lib::m_log); def(math.o, "exp", lib::m_exp); def(math.o, "pow", lib::m_pow);
        dict_set_s(math.o, "pi", V_float(3.141592653589793)); dict_set_s(math.o, "e", V_float(2.718281828459045));
        Value mm; mm.t = VT::MODULE; mm.o = alloc(VT::MODULE); mm.o->attrs = math.o; mm.o->s.append("math");
        mod_cache_.push(str("math")); mod_cache_.push(mm);
    } else {
        Value console = dict();
        def(console.o, "log", lib::f_print); def(console.o, "info", lib::f_print); def(console.o, "warn", lib::f_print); def(console.o, "error", lib::f_print);
        dict_set_s(builtins, "console", console);
        Value math = dict();
        def(math.o, "floor", lib::m_floor); def(math.o, "ceil", lib::m_ceil); def(math.o, "round", lib::m_round); def(math.o, "abs", lib::m_abs);
        def(math.o, "sqrt", lib::m_sqrt); def(math.o, "trunc", lib::m_trunc); def(math.o, "sign", lib::m_sign); def(math.o, "pow", lib::m_pow);
        def(math.o, "max", lib::f_max); def(math.o, "min", lib::f_min); def(math.o, "random", lib::m_random); def(math.o, "sin", lib::m_sin);
        def(math.o, "cos", lib::m_cos); def(math.o, "log", lib::m_log); def(math.o, "exp", lib::m_exp);
        dict_set_s(math.o, "PI", V_float(3.141592653589793)); dict_set_s(math.o, "E", V_float(2.718281828459045));
        dict_set_s(builtins, "Math", math);
        Value json = dict();
        def(json.o, "stringify", lib::f_json_stringify); def(json.o, "parse", lib::f_json_parse);
        dict_set_s(builtins, "JSON", json);
        Value object = dict();
        def(object.o, "keys", lib::f_keys); def(object.o, "values", lib::f_values); def(object.o, "entries", lib::f_entries); def(object.o, "assign", lib::f_assign);
        dict_set_s(builtins, "Object", object);
        def(builtins, "Object.keys", lib::f_keys);
        Value array = dict();
        def(array.o, "isArray", lib::f_is_array); def(array.o, "from", lib::f_array_from);
        dict_set_s(builtins, "Array", array);
        def(builtins, "parseInt", lib::f_parse_int); def(builtins, "parseFloat", lib::f_parse_float); def(builtins, "isNaN", lib::f_isnan);
        def(builtins, "String", lib::f_str); def(builtins, "Number", lib::f_number); def(builtins, "Boolean", lib::f_bool);
        def(builtins, "require", lib::f_require);
        Value process = dict();
        dict_set_s(process.o, "argv", list()); dict_set_s(process.o, "env", dict()); def(process.o, "exit", lib::f_process_exit);
        dict_set_s(process.o, "platform", str("giraos"));
        dict_set_s(builtins, "process", process);
        dict_set_s(builtins, "NaN", V_float(__builtin_nan("")));
        dict_set_s(builtins, "Infinity", V_float(__builtin_inf()));
    }
}
} // namespace forge

