#pragma once
#include "../archive.hpp"
#include "../vfs.hpp"
#include "../audio/decoder.hpp" // placement new freestanding

// GiraCompat — Android: leitor DEX (cabecalho com Adler-32, strings MUTF-8, tipos,
// prototipos, campos, metodos, class_defs/class_data) e interpretador Dalvik
// (registradores, wide, objetos, arrays, campos, desvios, switch, invoke-*).
// Pontes para a biblioteca Java/Android essencial: System.out (PrintStream),
// StringBuilder, String, Integer, Math, Object, android.util.Log e Toast.
// APK: descompactado pelo leitor ZIP nativo (classes*.dex + AndroidManifest).
namespace dex {

struct Method { uint32_t idx; uint32_t access; uint32_t code_off; };

class DexFile {
public:
    bool parse(const uint8_t* d, size_t n, const char*& err) {
        d_ = d; n_ = n;
        if (n < 0x70 || memcmp(d, "dex\n", 4)) { err = "assinatura DEX ausente"; return false; }
        if (archive::adler32(d + 12, n - 12) != rd32(8)) { err = "checksum Adler-32 do DEX invalido"; return false; }
        if (rd32(32) != n) { err = "file_size do DEX divergente"; return false; }
        strings_n_ = rd32(56); strings_off_ = rd32(60);
        types_n_ = rd32(64); types_off_ = rd32(68);
        protos_n_ = rd32(72); protos_off_ = rd32(76);
        fields_n_ = rd32(80); fields_off_ = rd32(84);
        methods_n_ = rd32(88); methods_off_ = rd32(92);
        classes_n_ = rd32(96); classes_off_ = rd32(100);
        auto in = [&](uint32_t off, uint64_t len) { return static_cast<uint64_t>(off) + len <= n; };
        if (!in(strings_off_, 4ULL * strings_n_) || !in(types_off_, 4ULL * types_n_) || !in(protos_off_, 12ULL * protos_n_) ||
            !in(fields_off_, 8ULL * fields_n_) || !in(methods_off_, 8ULL * methods_n_) || !in(classes_off_, 32ULL * classes_n_)) { err = "tabelas DEX fora do arquivo"; return false; }
        // metodos com codigo
        for (uint32_t c = 0; c < classes_n_; ++c) {
            uint32_t cd = rd32(classes_off_ + c * 32 + 24);
            if (!cd || cd >= n) continue;
            size_t p = cd;
            uint32_t sf = uleb(p), inf = uleb(p), dm = uleb(p), vm = uleb(p);
            uint64_t nf = static_cast<uint64_t>(sf) + inf;
            for (uint64_t i = 0; i < nf && p < n; ++i) { uleb(p); uleb(p); }
            uint32_t midx = 0;
            uint64_t nm = static_cast<uint64_t>(dm) + vm;
            for (uint64_t i = 0; i < nm && p < n; ++i) {
                if (i == dm) midx = 0;
                midx += uleb(p);
                uint32_t acc = uleb(p), code = uleb(p);
                if (code && code < n) code_methods_.push({midx, acc, code});
            }
        }
        return true;
    }

    uint32_t rd32(size_t o) const { return o + 4 <= n_ ? archive::le32(d_ + o) : 0; }
    uint16_t rd16(size_t o) const { return o + 2 <= n_ ? archive::le16(d_ + o) : 0; }
    uint32_t uleb(size_t& p) const {
        uint32_t r = 0;
        for (int sh = 0; sh < 35 && p < n_; sh += 7) { uint8_t b = d_[p++]; r |= static_cast<uint32_t>(b & 0x7F) << sh; if (!(b & 0x80)) break; }
        return r;
    }

    // String MUTF-8 (para ASCII/BMP basico coincide com UTF-8); exige terminador NUL dentro do buffer.
    const char* str(uint32_t idx) const {
        if (idx >= strings_n_) return "";
        size_t p = rd32(strings_off_ + idx * 4);
        if (p >= n_) return "";
        uleb(p);
        if (p >= n_) return "";
        for (size_t q = p; q < n_; ++q) if (d_[q] == 0) return reinterpret_cast<const char*>(d_ + p);
        return "";
    }
    const char* type(uint32_t idx) const { return idx < types_n_ ? str(rd32(types_off_ + idx * 4)) : ""; }
    const char* method_class(uint32_t m) const { return type(rd16(methods_off_ + m * 8)); }
    const char* method_name(uint32_t m) const { return str(rd32(methods_off_ + m * 8 + 4)); }
    uint32_t method_proto(uint32_t m) const { return rd16(methods_off_ + m * 8 + 2); }
    const char* proto_shorty(uint32_t p) const { return str(rd32(protos_off_ + p * 12)); }
    const char* proto_return(uint32_t p) const { return type(rd32(protos_off_ + p * 12 + 4)); }
    uint32_t proto_params(uint32_t p) const { return rd32(protos_off_ + p * 12 + 8); }
    const char* param_type(uint32_t p, uint32_t i) const { uint32_t off = proto_params(p); return off ? type(rd16(off + 4 + i * 2)) : ""; }
    uint32_t param_count(uint32_t p) const { uint32_t off = proto_params(p); return off ? rd32(off) : 0; }
    const char* field_class(uint32_t f) const { return type(rd16(fields_off_ + f * 8)); }
    const char* field_name(uint32_t f) const { return str(rd32(fields_off_ + f * 8 + 4)); }

    const Method* find_code(uint32_t midx) const {
        for (size_t i = 0; i < code_methods_.size; ++i) if (code_methods_[i].idx == midx) return &code_methods_[i];
        // mesmo nome/classe/prototipo em outro indice (referencias duplicadas)
        for (size_t i = 0; i < code_methods_.size; ++i) {
            uint32_t o = code_methods_[i].idx;
            if (kstd::streq(method_class(o), method_class(midx)) && kstd::streq(method_name(o), method_name(midx)) && method_proto(o) == method_proto(midx)) return &code_methods_[i];
        }
        return nullptr;
    }
    const Method* find_by_name(const char* cls, const char* name, const char* shorty) const {
        for (size_t i = 0; i < code_methods_.size; ++i) {
            uint32_t o = code_methods_[i].idx;
            if ((!cls || kstd::streq(method_class(o), cls)) && kstd::streq(method_name(o), name) && (!shorty || kstd::streq(proto_shorty(method_proto(o)), shorty))) return &code_methods_[i];
        }
        return nullptr;
    }
    const char* class_super(uint32_t c) const { return type(rd32(classes_off_ + c * 32 + 8)); }
    const char* class_name(uint32_t c) const { return type(rd32(classes_off_ + c * 32)); }

    const uint8_t* data() const { return d_; }
    size_t size() const { return n_; }
    uint32_t classes() const { return classes_n_; }
    uint32_t method_count() const { return methods_n_; }
    uint32_t string_count() const { return strings_n_; }
    size_t code_method_count() const { return code_methods_.size; }
    void release() { code_methods_.release(); }

private:
    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    uint32_t strings_n_ = 0, strings_off_ = 0, types_n_ = 0, types_off_ = 0, protos_n_ = 0, protos_off_ = 0;
    uint32_t fields_n_ = 0, fields_off_ = 0, methods_n_ = 0, methods_off_ = 0, classes_n_ = 0, classes_off_ = 0;
    kvec<Method> code_methods_{};
};

// ---------------------------------------------------------------- objetos
enum class ObjKind : uint8_t { STRING, BUILDER, PRINTSTREAM, ARRAY, INSTANCE };
struct Obj {
    ObjKind kind;
    char cls[48];
    kbuf text;               // String / StringBuilder
    kvec<int64_t> elems;     // arrays (int/long/referencias)
    kvec<uint64_t> fields;   // pares (indice do campo, valor) para instancias
};

class Vm {
public:
    const DexFile* dex = nullptr;
    kbuf out{};
    kbuf events{};
    uint64_t executed = 0, budget = 50000000;
    uint32_t bridged = 0, unsupported = 0, max_depth = 0;
    const char* error = nullptr;
    char error_buf[128] = {0};

    void release() {
        for (size_t i = 0; i < objs_.size; ++i) if (objs_[i]) { objs_[i]->text.release(); objs_[i]->elems.release(); objs_[i]->fields.release(); kfree(objs_[i]); }
        objs_.release(); statics_.release(); out.release(); events.release();
    }

    uint32_t new_obj(ObjKind k, const char* cls) {
        void* mem = kmalloc(sizeof(Obj));
        if (!mem) return 0;
        Obj* o = new (mem) Obj();
        o->kind = k;
        kstd::strcpy_safe(o->cls, cls, sizeof(o->cls));
        objs_.push(o);
        return static_cast<uint32_t>(objs_.size); // handle 0 = null
    }
    Obj* obj(uint64_t h) { return h && h <= objs_.size ? objs_[static_cast<size_t>(h - 1)] : nullptr; }
    uint32_t new_string(const char* s, size_t n) { uint32_t h = new_obj(ObjKind::STRING, "Ljava/lang/String;"); if (h) obj(h)->text.append(s, n); return h; }
    uint32_t new_string(const char* s) { return new_string(s, kstd::strlen(s)); }

    // Executa um metodo; args ja convertidos para registradores de entrada.
    bool invoke(const Method& m, const uint64_t* args, uint32_t nargs, uint64_t& ret, int depth = 0) {
        if (depth > 200) { fail("recursao Dalvik profunda demais"); return false; }
        if (static_cast<uint32_t>(depth) > max_depth) max_depth = static_cast<uint32_t>(depth);
        size_t c = m.code_off;
        uint16_t regs = dex->rd16(c), ins = dex->rd16(c + 2);
        uint32_t insns_n = dex->rd32(c + 12);
        size_t code = c + 16;
        if (code + insns_n * 2ULL > dex->size() || ins > regs || nargs > ins) { fail("code_item invalido"); return false; }
        uint64_t* r = static_cast<uint64_t*>(kmalloc(sizeof(uint64_t) * (static_cast<size_t>(regs) + 2)));
        if (!r) { fail("sem memoria"); return false; }
        for (uint32_t i = 0; i < nargs; ++i) r[regs - ins + i] = args[i];
        uint64_t result = 0;
        size_t pc = 0;
        bool ok = true;
        auto U = [&](size_t i) -> uint32_t { return dex->rd16(code + (pc + i) * 2); };
        auto rget = [&](uint32_t reg) -> uint64_t {
            if (reg >= regs) { fail("registrador Dalvik fora dos limites"); ok = false; return 0; }
            return r[reg];
        };
        auto rset = [&](uint32_t reg, uint64_t v) {
            if (reg >= regs) { fail("registrador Dalvik fora dos limites"); ok = false; return; }
            r[reg] = v;
        };
        while (ok) {
            if (++executed > budget) { fail("limite de instrucoes Dalvik"); ok = false; break; }
            if (pc >= insns_n) { fail("PC fora do metodo"); ok = false; break; }
            uint32_t w = U(0);
            uint32_t op = w & 0xFF, AA = w >> 8, A = (w >> 8) & 15, B = w >> 12;
            auto i32 = [&](uint64_t v) { return static_cast<int32_t>(static_cast<uint32_t>(v)); };
            auto wide = [&](uint32_t reg) -> int64_t {
                if (reg + 1 >= regs) { fail("registrador wide Dalvik fora dos limites"); ok = false; return 0; }
                return static_cast<int64_t>((r[reg] & 0xFFFFFFFFULL) | (r[reg + 1] << 32));
            };
            auto set_wide = [&](uint32_t reg, int64_t v) {
                if (reg + 1 >= regs) { fail("registrador wide Dalvik fora dos limites"); ok = false; return; }
                r[reg] = static_cast<uint64_t>(v) & 0xFFFFFFFFULL;
                r[reg + 1] = static_cast<uint64_t>(v) >> 32;
            };
            auto set32 = [&](uint32_t reg, int32_t v) { rset(reg, static_cast<uint32_t>(v)); };
            switch (op) {
                case 0x00:
                    if (w == 0x0100 || w == 0x0200 || w == 0x0300) { fail("pseudo-instrucao executada"); ok = false; }
                    pc += 1; break;
                case 0x01: case 0x04: case 0x07: rset(A, rget(B)); if (op == 0x04) rset(A + 1, rget(B + 1)); pc += 1; break;
                case 0x02: case 0x05: case 0x08: { uint32_t s = U(1); rset(AA, rget(s)); if (op == 0x05) rset(AA + 1, rget(s + 1)); pc += 2; break; }
                case 0x03: case 0x06: case 0x09: { uint32_t d0 = U(1), s0 = U(2); rset(d0, rget(s0)); if (op == 0x06) rset(d0 + 1, rget(s0 + 1)); pc += 3; break; }
                case 0x0A: case 0x0C: rset(AA, result & (op == 0x0A ? 0xFFFFFFFFULL : ~0ULL)); pc += 1; break;
                case 0x0B: set_wide(AA, static_cast<int64_t>(result)); pc += 1; break;
                case 0x0D: rset(AA, 0); pc += 1; break;
                case 0x0E: ret = 0; kfree(r); return true;
                case 0x0F: case 0x11: { uint64_t rv = rget(AA); if (!ok) break; ret = rv; kfree(r); return true; }
                case 0x10: { int64_t rv = wide(AA); if (!ok) break; ret = static_cast<uint64_t>(rv); kfree(r); return true; }
                case 0x12: set32(A, static_cast<int32_t>(static_cast<int64_t>(B << 28) >> 28)); pc += 1; break;
                case 0x13: set32(AA, static_cast<int16_t>(U(1))); pc += 2; break;
                case 0x14: set32(AA, static_cast<int32_t>(U(1) | (U(2) << 16))); pc += 3; break;
                case 0x15: set32(AA, static_cast<int32_t>(U(1) << 16)); pc += 2; break;
                case 0x16: set_wide(AA, static_cast<int16_t>(U(1))); pc += 2; break;
                case 0x17: set_wide(AA, static_cast<int32_t>(U(1) | (U(2) << 16))); pc += 3; break;
                case 0x18: set_wide(AA, static_cast<int64_t>(static_cast<uint64_t>(U(1)) | (static_cast<uint64_t>(U(2)) << 16) | (static_cast<uint64_t>(U(3)) << 32) | (static_cast<uint64_t>(U(4)) << 48))); pc += 5; break;
                case 0x19: set_wide(AA, static_cast<int64_t>(static_cast<uint64_t>(U(1)) << 48)); pc += 2; break;
                case 0x1A: rset(AA, new_string(dex->str(U(1)))); pc += 2; break;
                case 0x1B: rset(AA, new_string(dex->str(U(1) | (U(2) << 16)))); pc += 3; break;
                case 0x1C: rset(AA, 0); pc += 2; break;
                case 0x1D: case 0x1E: pc += 1; break;
                case 0x1F: pc += 2; break;
                case 0x20: set32(A, 0); pc += 2; break;
                case 0x21: { Obj* o = obj(rget(B)); if (!ok) break; set32(A, o ? static_cast<int32_t>(o->elems.size) : 0); pc += 1; break; }
                case 0x22: {
                    const char* t = dex->type(U(1));
                    ObjKind k = kstd::streq(t, "Ljava/lang/StringBuilder;") ? ObjKind::BUILDER : ObjKind::INSTANCE;
                    rset(AA, new_obj(k, t));
                    pc += 2;
                    break;
                }
                case 0x23: {
                    int32_t len = i32(rget(B));
                    if (!ok) break;
                    if (len < 0 || len > (1 << 20)) { fail("tamanho de array invalido"); ok = false; break; }
                    uint32_t h = new_obj(ObjKind::ARRAY, dex->type(U(1)));
                    Obj* o = obj(h);
                    if (!o || !o->elems.resize(static_cast<size_t>(len))) { fail("sem memoria para array"); ok = false; break; }
                    rset(A, h);
                    pc += 2;
                    break;
                }
                case 0x24: { // filled-new-array (ate 5 registradores)
                    uint32_t cnt = B, regs2 = U(2);
                    if (cnt > 5) { fail("filled-new-array > 5 registradores"); ok = false; break; }
                    uint32_t h = new_obj(ObjKind::ARRAY, dex->type(U(1)));
                    Obj* o = obj(h);
                    if (!o) { fail("sem memoria para array"); ok = false; break; }
                    uint32_t list[5] = {regs2 & 15, (regs2 >> 4) & 15, (regs2 >> 8) & 15, (regs2 >> 12) & 15, A};
                    for (uint32_t k = 0; k < cnt && ok; ++k) o->elems.push(i32(rget(list[k])));
                    result = h;
                    pc += 3;
                    break;
                }
                case 0x26: { // fill-array-data (validacao estrita de deslocamento, largura e tamanho)
                    int32_t off = static_cast<int32_t>(U(1) | (U(2) << 16));
                    int64_t t_rel = static_cast<int64_t>(pc) + static_cast<int64_t>(off);
                    if (t_rel < 0 || static_cast<uint64_t>(t_rel) * 2ULL + 8ULL > dex->size() - code) {
                        fail("fill-array-data fora do arquivo"); ok = false; break;
                    }
                    size_t t = code + static_cast<size_t>(t_rel) * 2;
                    Obj* o = obj(rget(AA));
                    if (!ok) break;
                    uint16_t width = dex->rd16(t + 2);
                    uint32_t size = dex->rd32(t + 4);
                    if ((width != 1 && width != 2 && width != 4 && width != 8) || size > (1u << 20)) {
                        fail("fill-array-data invalido"); ok = false; break;
                    }
                    uint64_t total_bytes = static_cast<uint64_t>(size) * width;
                    if (t + 8 > dex->size() || total_bytes > dex->size() - (t + 8)) {
                        fail("fill-array-data truncado"); ok = false; break;
                    }
                    if (o) {
                        if (!o->elems.resize(kstd::max_u64(o->elems.size, size))) { fail("sem memoria para array"); ok = false; break; }
                        for (uint32_t k = 0; k < size; ++k) {
                            int64_t v = 0;
                            const uint8_t* p = dex->data() + t + 8 + static_cast<size_t>(k) * width;
                            if (width == 1) v = static_cast<int8_t>(p[0]); else if (width == 2) v = static_cast<int16_t>(archive::le16(p)); else if (width == 4) v = static_cast<int32_t>(archive::le32(p)); else v = static_cast<int64_t>(archive::le64(p));
                            o->elems[k] = v;
                        }
                    }
                    pc += 3;
                    break;
                }
                case 0x27: fail("excecao Java lancada (throw)"); ok = false; break;
                case 0x28: pc += static_cast<size_t>(static_cast<int64_t>(static_cast<int8_t>(AA))); break;
                case 0x29: pc += static_cast<size_t>(static_cast<int64_t>(static_cast<int16_t>(U(1)))); break;
                case 0x2A: pc += static_cast<size_t>(static_cast<int64_t>(static_cast<int32_t>(U(1) | (U(2) << 16)))); break;
                case 0x2B: case 0x2C: {
                    int32_t off = static_cast<int32_t>(U(1) | (U(2) << 16));
                    int64_t t_rel = static_cast<int64_t>(pc) + static_cast<int64_t>(off);
                    if (t_rel < 0 || static_cast<uint64_t>(t_rel) * 2ULL + 4ULL > dex->size() - code) { fail("switch fora do arquivo"); ok = false; break; }
                    size_t t = code + static_cast<size_t>(t_rel) * 2;
                    uint16_t size = dex->rd16(t + 2);
                    int32_t key = i32(rget(AA));
                    if (!ok) break;
                    size_t target = pc + 3;
                    if (op == 0x2B) {
                        int32_t first = static_cast<int32_t>(dex->rd32(t + 4));
                        if (key >= first && static_cast<uint64_t>(static_cast<int64_t>(key) - first) < size)
                            target = pc + static_cast<size_t>(static_cast<int32_t>(dex->rd32(t + 8 + static_cast<size_t>(static_cast<int64_t>(key) - first) * 4)));
                    } else {
                        for (uint16_t k = 0; k < size; ++k)
                            if (static_cast<int32_t>(dex->rd32(t + 4 + k * 4)) == key) { target = pc + static_cast<size_t>(static_cast<int32_t>(dex->rd32(t + 4 + size * 4 + k * 4))); break; }
                    }
                    pc = target;
                    break;
                }
                case 0x31: { uint32_t b = U(1) & 0xFF, cc = U(1) >> 8; int64_t x = wide(b), y = wide(cc); if (!ok) break; set32(AA, x < y ? -1 : (x > y ? 1 : 0)); pc += 2; break; }
                case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37: {
                    int32_t x = i32(rget(A)), y = i32(rget(B));
                    if (!ok) break;
                    bool t = op == 0x32 ? x == y : op == 0x33 ? x != y : op == 0x34 ? x < y : op == 0x35 ? x >= y : op == 0x36 ? x > y : x <= y;
                    pc += t ? static_cast<size_t>(static_cast<int64_t>(static_cast<int16_t>(U(1)))) : 2;
                    break;
                }
                case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: {
                    uint64_t rv = rget(AA);
                    if (!ok) break;
                    int64_t x = (op <= 0x39) ? static_cast<int64_t>(rv) : i32(rv);
                    bool t = op == 0x38 ? x == 0 : op == 0x39 ? x != 0 : op == 0x3A ? x < 0 : op == 0x3B ? x >= 0 : op == 0x3C ? x > 0 : x <= 0;
                    pc += t ? static_cast<size_t>(static_cast<int64_t>(static_cast<int16_t>(U(1)))) : 2;
                    break;
                }
                case 0x44: case 0x45: case 0x46: case 0x47: case 0x48: case 0x49: case 0x4A:
                case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F: case 0x50: case 0x51: {
                    uint32_t arr = U(1) & 0xFF, idx = U(1) >> 8;
                    Obj* o = obj(rget(arr));
                    int32_t i = i32(rget(idx));
                    if (!ok) break;
                    if (!o || i < 0 || static_cast<size_t>(i) >= o->elems.size) { fail("ArrayIndexOutOfBounds"); ok = false; break; }
                    bool put = op >= 0x4B;
                    bool wide_op = op == 0x45 || op == 0x4C;
                    if (put) {
                        int64_t v = wide_op ? wide(AA) : (op == 0x4D ? static_cast<int64_t>(rget(AA)) : i32(rget(AA)));
                        if (!ok) break;
                        o->elems[static_cast<size_t>(i)] = v;
                    } else if (wide_op) set_wide(AA, o->elems[static_cast<size_t>(i)]);
                    else rset(AA, op == 0x46 ? static_cast<uint64_t>(o->elems[static_cast<size_t>(i)]) : static_cast<uint32_t>(o->elems[static_cast<size_t>(i)]));
                    pc += 2;
                    break;
                }
                case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: case 0x58:
                case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
                    Obj* o = obj(rget(B));
                    if (!ok) break;
                    uint32_t f = U(1);
                    if (!o) { fail("NullPointerException (campo)"); ok = false; break; }
                    bool put = op >= 0x59;
                    bool w2 = op == 0x53 || op == 0x5A;
                    size_t k = 0;
                    for (; k + 1 < o->fields.size; k += 2) if (o->fields[k] == f) break;
                    if (k + 1 >= o->fields.size) {
                        if (!o->fields.push(f) || !o->fields.push(0)) { fail("sem memoria"); ok = false; break; }
                        k = o->fields.size - 2;
                    }
                    if (put) {
                        uint64_t v = w2 ? static_cast<uint64_t>(wide(A)) : rget(A);
                        if (!ok) break;
                        o->fields[k + 1] = v;
                    } else if (w2) set_wide(A, static_cast<int64_t>(o->fields[k + 1]));
                    else rset(A, o->fields[k + 1]);
                    pc += 2;
                    break;
                }
                case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66:
                case 0x67: case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: {
                    uint32_t f = U(1);
                    bool put = op >= 0x67;
                    if (!put && kstd::streq(dex->field_class(f), "Ljava/lang/System;") && (kstd::streq(dex->field_name(f), "out") || kstd::streq(dex->field_name(f), "err"))) {
                        if (!stdout_) stdout_ = new_obj(ObjKind::PRINTSTREAM, "Ljava/io/PrintStream;");
                        rset(AA, stdout_);
                        pc += 2;
                        break;
                    }
                    size_t k = 0;
                    for (; k + 1 < statics_.size; k += 2) if (statics_[k] == f) break;
                    if (k + 1 >= statics_.size) {
                        if (!statics_.push(f) || !statics_.push(0)) { fail("sem memoria"); ok = false; break; }
                        k = statics_.size - 2;
                    }
                    bool w2 = op == 0x61 || op == 0x68;
                    if (put) {
                        uint64_t v = w2 ? static_cast<uint64_t>(wide(AA)) : rget(AA);
                        if (!ok) break;
                        statics_[k + 1] = v;
                    } else if (w2) set_wide(AA, static_cast<int64_t>(statics_[k + 1]));
                    else rset(AA, statics_[k + 1]);
                    pc += 2;
                    break;
                }
                case 0x6E: case 0x6F: case 0x70: case 0x71: case 0x72:
                case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: {
                    bool range = op >= 0x74;
                    uint32_t midx = U(1);
                    uint32_t argc = range ? AA : B;
                    if (!range && argc > 5) { fail("invoke com mais de 5 argumentos"); ok = false; break; }
                    uint32_t regs_list[256]{};
                    if (range) for (uint32_t k = 0; k < argc; ++k) regs_list[k] = U(2) + k;
                    else { uint32_t g = U(2); uint32_t l[5] = {g & 15, (g >> 4) & 15, (g >> 8) & 15, (g >> 12) & 15, A}; for (uint32_t k = 0; k < argc; ++k) regs_list[k] = l[k]; }
                    uint64_t args[256]{};
                    for (uint32_t k = 0; k < argc && ok; ++k) args[k] = rget(regs_list[k]);
                    if (!ok) break;
                    const Method* target = dex->find_code(midx);
                    if (target) {
                        if (!invoke(*target, args, argc, result, depth + 1)) { ok = false; break; }
                    } else if (!bridge(midx, args, argc, result)) { ok = false; break; }
                    pc += 3;
                    break;
                }
                case 0x7B: { int32_t v = i32(rget(B)); if (!ok) break; set32(A, static_cast<int32_t>(-static_cast<uint32_t>(v))); pc += 1; break; }
                case 0x7C: { int32_t v = i32(rget(B)); if (!ok) break; set32(A, ~v); pc += 1; break; }
                case 0x7D: { int64_t v = wide(B); if (!ok) break; set_wide(A, static_cast<int64_t>(-static_cast<uint64_t>(v))); pc += 1; break; }
                case 0x7E: { int64_t v = wide(B); if (!ok) break; set_wide(A, ~v); pc += 1; break; }
                case 0x81: { int32_t v = i32(rget(B)); if (!ok) break; set_wide(A, v); pc += 1; break; }
                case 0x84: { int64_t v = wide(B); if (!ok) break; set32(A, static_cast<int32_t>(v)); pc += 1; break; }
                case 0x8D: { uint64_t v = rget(B); if (!ok) break; set32(A, static_cast<int8_t>(v)); pc += 1; break; }
                case 0x8E: { uint64_t v = rget(B); if (!ok) break; set32(A, static_cast<int32_t>(static_cast<uint16_t>(v))); pc += 1; break; }
                case 0x8F: { uint64_t v = rget(B); if (!ok) break; set32(A, static_cast<int16_t>(v)); pc += 1; break; }
                default:
                    if (op >= 0x90 && op <= 0xAF) { // binop vAA, vBB, vCC
                        uint32_t b = U(1) & 0xFF, cc = U(1) >> 8;
                        if (op <= 0x9A) { int32_t x = i32(rget(b)), y = i32(rget(cc)), v; if (!ok || !binop32(op - 0x90, x, y, v)) { ok = false; break; } set32(AA, v); }
                        else if (op <= 0xA5) { int64_t x = wide(b), y = wide(cc), v; if (!ok || !binop64(op - 0x9B, x, y, v)) { ok = false; break; } set_wide(AA, v); }
                        else { fail("ponto flutuante Dalvik nao suportado"); ok = false; break; }
                        pc += 2;
                        break;
                    }
                    if (op >= 0xB0 && op <= 0xCF) { // binop/2addr
                        if (op <= 0xBA) { int32_t x = i32(rget(A)), y = i32(rget(B)), v; if (!ok || !binop32(op - 0xB0, x, y, v)) { ok = false; break; } set32(A, v); }
                        else if (op <= 0xC5) { int64_t x = wide(A), y = wide(B), v; if (!ok || !binop64(op - 0xBB, x, y, v)) { ok = false; break; } set_wide(A, v); }
                        else { fail("ponto flutuante Dalvik nao suportado"); ok = false; break; }
                        pc += 1;
                        break;
                    }
                    if (op >= 0xD0 && op <= 0xD7) { // binop/lit16
                        static constexpr int MAP16[8] = {0, 11, 2, 3, 4, 5, 6, 7};
                        int32_t v, bv = i32(rget(B));
                        if (!ok) break;
                        int32_t lit = static_cast<int16_t>(U(1));
                        int code_op = MAP16[op - 0xD0];
                        if (code_op == 11) { v = static_cast<int32_t>(static_cast<uint32_t>(lit) - static_cast<uint32_t>(bv)); }
                        else if (!binop32(code_op, bv, lit, v)) { ok = false; break; }
                        set32(A, v);
                        pc += 2;
                        break;
                    }
                    if (op >= 0xD8 && op <= 0xE2) { // binop/lit8
                        static constexpr int MAP8[11] = {0, 11, 2, 3, 4, 5, 6, 7, 8, 9, 10};
                        uint32_t b = U(1) & 0xFF;
                        int32_t bv = i32(rget(b));
                        if (!ok) break;
                        int32_t lit = static_cast<int8_t>(U(1) >> 8);
                        int code_op = MAP8[op - 0xD8];
                        int32_t v;
                        if (code_op == 11) v = static_cast<int32_t>(static_cast<uint32_t>(lit) - static_cast<uint32_t>(bv));
                        else if (!binop32(code_op, bv, lit, v)) { ok = false; break; }
                        set32(AA, v);
                        pc += 2;
                        break;
                    }
                    kstd::strcpy_safe(error_buf, "opcode Dalvik nao suportado 0x", sizeof(error_buf));
                    { char hx[8] = {"0123456789ABCDEF"[op >> 4], "0123456789ABCDEF"[op & 15], 0}; kstd::strcat_safe(error_buf, hx, sizeof(error_buf)); }
                    fail(error_buf);
                    ok = false;
                    break;
            }
        }
        kfree(r);
        return false;
    }

private:
    void fail(const char* e) { if (!error) error = e; }

    bool binop32(int k, int32_t a, int32_t b, int32_t& r) {
        switch (k) {
            case 0: r = static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b)); return true;
            case 1: r = static_cast<int32_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b)); return true;
            case 2: r = static_cast<int32_t>(static_cast<uint32_t>(a) * static_cast<uint32_t>(b)); return true;
            case 3: case 4:
                if (b == 0) { fail("ArithmeticException: divisao por zero"); return false; }
                if (a == static_cast<int32_t>(0x80000000) && b == -1) { r = k == 3 ? a : 0; return true; }
                r = k == 3 ? a / b : a % b; return true;
            case 5: r = a & b; return true;
            case 6: r = a | b; return true;
            case 7: r = a ^ b; return true;
            case 8: r = static_cast<int32_t>(static_cast<uint32_t>(a) << (b & 31)); return true;
            case 9: r = a >> (b & 31); return true;
            case 10: r = static_cast<int32_t>(static_cast<uint32_t>(a) >> (b & 31)); return true;
        }
        return false;
    }
    bool binop64(int k, int64_t a, int64_t b, int64_t& r) {
        switch (k) {
            case 0: r = static_cast<int64_t>(static_cast<uint64_t>(a) + static_cast<uint64_t>(b)); return true;
            case 1: r = static_cast<int64_t>(static_cast<uint64_t>(a) - static_cast<uint64_t>(b)); return true;
            case 2: r = static_cast<int64_t>(static_cast<uint64_t>(a) * static_cast<uint64_t>(b)); return true;
            case 3: case 4:
                if (b == 0) { fail("ArithmeticException: divisao por zero"); return false; }
                if (static_cast<uint64_t>(a) == 0x8000000000000000ULL && b == -1) { r = k == 3 ? a : 0; return true; }
                r = k == 3 ? a / b : a % b; return true;
            case 5: r = a & b; return true;
            case 6: r = a | b; return true;
            case 7: r = a ^ b; return true;
            case 8: r = static_cast<int64_t>(static_cast<uint64_t>(a) << (b & 63)); return true;
            case 9: r = a >> (b & 63); return true;
            case 10: r = static_cast<int64_t>(static_cast<uint64_t>(a) >> (b & 63)); return true;
        }
        return false;
    }

    void append_value(kbuf& dst, const char* t, const uint64_t* a) {
        if (kstd::streq(t, "I") || kstd::streq(t, "S") || kstd::streq(t, "B")) dst.append_i64(static_cast<int32_t>(a[0]));
        else if (kstd::streq(t, "J")) dst.append_i64(static_cast<int64_t>((a[0] & 0xFFFFFFFFULL) | (a[1] << 32)));
        else if (kstd::streq(t, "Z")) dst.append(a[0] ? "true" : "false");
        else if (kstd::streq(t, "C")) { char e[4]; int n = kstd::utf8_encode(static_cast<uint32_t>(a[0] & 0xFFFF), e); dst.append(e, static_cast<size_t>(n)); }
        else { Obj* o = obj(a[0]); if (!o) dst.append("null"); else if (o->kind == ObjKind::STRING || o->kind == ObjKind::BUILDER) dst.append(o->text.c_str(), o->text.size); else { dst.append(o->cls); dst.append("@obj"); } }
    }

    bool bridge(uint32_t midx, const uint64_t* a, uint32_t argc, uint64_t& res) {
        const char* cls = dex->method_class(midx);
        const char* name = dex->method_name(midx);
        uint32_t proto = dex->method_proto(midx);
        const char* p0 = dex->param_type(proto, 0);
        ++bridged;
        res = 0;
        if (kstd::streq(name, "<init>") && (kstd::streq(cls, "Ljava/lang/Object;") || kstd::starts_with(cls, "Landroid/app/") || kstd::streq(cls, "Ljava/lang/StringBuilder;"))) {
            if (kstd::streq(cls, "Ljava/lang/StringBuilder;") && argc >= 2) { Obj* sb = obj(a[0]); Obj* s = obj(a[1]); if (sb && s) sb->text.append(s->text.c_str(), s->text.size); }
            return true;
        }
        if (kstd::streq(cls, "Ljava/io/PrintStream;") && (kstd::streq(name, "println") || kstd::streq(name, "print"))) {
            if (argc >= 2 && (!kstd::streq(p0, "J") || argc >= 3)) append_value(out, p0, a + 1);
            if (kstd::streq(name, "println")) out.push('\n');
            return true;
        }
        if (kstd::streq(cls, "Ljava/lang/StringBuilder;")) {
            if (argc < 1) { fail("NullPointerException (StringBuilder)"); return false; }
            Obj* sb = obj(a[0]);
            if (!sb) { fail("NullPointerException (StringBuilder)"); return false; }
            if (kstd::streq(name, "append")) { if (argc >= 2 && (!kstd::streq(p0, "J") || argc >= 3)) append_value(sb->text, p0, a + 1); res = a[0]; return true; }
            if (kstd::streq(name, "toString")) { res = new_string(sb->text.c_str(), sb->text.size); return true; }
            if (kstd::streq(name, "length")) { res = static_cast<uint32_t>(kstd::utf8_len(sb->text.c_str())); return true; }
        }
        if (kstd::streq(cls, "Ljava/lang/String;")) {
            Obj* s = argc ? obj(a[0]) : nullptr;
            if (kstd::streq(name, "valueOf")) { if (argc >= 1 && (!kstd::streq(p0, "J") || argc >= 2)) { kbuf t; append_value(t, p0, a); res = new_string(t.c_str(), t.size); t.release(); } return true; }
            if (!s) { fail("NullPointerException (String)"); return false; }
            if (kstd::streq(name, "length")) { res = static_cast<uint32_t>(kstd::utf8_len(s->text.c_str())); return true; }
            if (kstd::streq(name, "charAt") && argc >= 2) { int32_t i = static_cast<int32_t>(a[1]); res = (i >= 0 && static_cast<size_t>(i) < s->text.size) ? static_cast<uint8_t>(s->text.data[i]) : 0; return true; }
            if (kstd::streq(name, "concat") && argc >= 2) { Obj* t = obj(a[1]); kbuf c; c.append(s->text.c_str(), s->text.size); if (t) c.append(t->text.c_str(), t->text.size); res = new_string(c.c_str(), c.size); c.release(); return true; }
            if (kstd::streq(name, "equals") && argc >= 2) { Obj* t = obj(a[1]); res = t && kstd::streq(s->text.c_str(), t->text.c_str()) ? 1 : 0; return true; }
            if (kstd::streq(name, "toUpperCase")) { uint32_t h = new_string(s->text.c_str(), s->text.size); Obj* o = obj(h); if (o) { for (size_t i = 0; i < o->text.size; ++i) if (o->text.data[i] >= 'a' && o->text.data[i] <= 'z') o->text.data[i] = static_cast<char>(o->text.data[i] - 32); } res = h; return true; }
        }
        if (kstd::streq(cls, "Ljava/lang/Integer;") && argc >= 1) {
            if (kstd::streq(name, "parseInt") || kstd::streq(name, "valueOf")) {
                if (kstd::streq(p0, "I")) { res = a[0]; return true; }
                Obj* s = obj(a[0]); int64_t v = 0; if (s) kstd::parse_i64(s->text.c_str(), v); res = static_cast<uint32_t>(static_cast<int32_t>(v)); return true;
            }
            if (kstd::streq(name, "toString")) { char t[24]; kstd::i64_to_str(static_cast<int32_t>(a[0]), t); res = new_string(t); return true; }
            if (kstd::streq(name, "intValue")) { res = a[0]; return true; }
        }
        if (kstd::streq(cls, "Ljava/lang/Math;") && argc >= 1) {
            int32_t x = static_cast<int32_t>(a[0]), y = argc > 1 ? static_cast<int32_t>(a[1]) : 0;
            if (kstd::streq(name, "max")) { res = static_cast<uint32_t>(x > y ? x : y); return true; }
            if (kstd::streq(name, "min")) { res = static_cast<uint32_t>(x < y ? x : y); return true; }
            if (kstd::streq(name, "abs")) { res = x == static_cast<int32_t>(0x80000000) ? 0x80000000u : static_cast<uint32_t>(x < 0 ? -x : x); return true; }
        }
        if (kstd::streq(cls, "Landroid/util/Log;") && argc >= 2) {
            char lvl = name[0] >= 'a' && name[0] <= 'z' ? static_cast<char>(name[0] - 32) : name[0];
            out.append("[Log."); out.push(lvl); out.append("] ");
            append_value(out, "L", a); out.append(": "); append_value(out, "L", a + 1); out.push('\n');
            res = 1;
            return true;
        }
        if (kstd::streq(cls, "Landroid/widget/Toast;")) {
            if (kstd::streq(name, "makeText") && argc >= 2) { uint32_t h = new_obj(ObjKind::INSTANCE, cls); Obj* t = obj(h); if (t) append_value(t->text, "L", a + 1); res = h; return true; }
            if (kstd::streq(name, "show") && argc >= 1) { Obj* t = obj(a[0]); events.append("[Toast] "); if (t) events.append(t->text.c_str(), t->text.size); events.push('\n'); return true; }
        }
        if (kstd::starts_with(cls, "Landroid/app/")) return true; // setContentView, super.onCreate ...
        --bridged;
        ++unsupported;
        out.append("[GiraCompat] metodo sem ponte: ");
        out.append(cls); out.append("->"); out.append(name); out.push('\n');
        return true;
    }

    kvec<Obj*> objs_{};
    kvec<uint64_t> statics_{};
    uint32_t stdout_ = 0;
};

struct DexRun {
    bool ok = false;
    const char* error = nullptr;
    char entry[96] = {0};
    char package[96] = {0};
    uint32_t classes = 0, methods = 0, dex_files = 0;
    uint64_t instructions = 0;
    uint32_t bridged = 0, unsupported = 0;
    kbuf output{};
    kbuf events{};
    void release() { output.release(); events.release(); }
};

inline DexRun run_dex(const uint8_t* d, size_t n) {
    DexRun R;
    DexFile f;
    const char* err = nullptr;
    if (!f.parse(d, n, err)) { R.error = err; return R; }
    R.classes = f.classes();
    R.methods = f.method_count();
    R.dex_files = 1;
    Vm vm;
    vm.dex = &f;
    const Method* m = f.find_by_name(nullptr, "main", "VL");
    uint64_t args[2] = {0, 0};
    uint32_t argc = 1;
    if (m) {
        kstd::strcpy_safe(R.entry, f.method_class(m->idx), sizeof(R.entry));
        kstd::strcat_safe(R.entry, "->main", sizeof(R.entry));
    } else {
        // Activity: instancia a classe e chama onCreate(Bundle)
        for (uint32_t c = 0; c < f.classes() && !m; ++c) {
            if (!kstd::starts_with(f.class_super(c), "Landroid/app/")) continue;
            m = f.find_by_name(f.class_name(c), "onCreate", "VL");
            if (m) {
                args[0] = vm.new_obj(ObjKind::INSTANCE, f.class_name(c));
                argc = 2;
                kstd::strcpy_safe(R.entry, f.class_name(c), sizeof(R.entry));
                kstd::strcat_safe(R.entry, "->onCreate", sizeof(R.entry));
            }
        }
    }
    if (!m) { R.error = "nenhum ponto de entrada (main ou Activity.onCreate)"; f.release(); return R; }
    uint64_t ret = 0;
    R.ok = vm.invoke(*m, args, argc, ret);
    R.error = vm.error;
    R.instructions = vm.executed;
    R.bridged = vm.bridged;
    R.unsupported = vm.unsupported;
    R.output.append(vm.out.c_str(), vm.out.size);
    R.events.append(vm.events.c_str(), vm.events.size);
    vm.release();
    f.release();
    return R;
}

// AndroidManifest.xml binario: procura o nome do pacote no pool de strings UTF-16.
inline void manifest_package(const uint8_t* d, size_t n, char* out, size_t cap) {
    out[0] = 0;
    if (n < 36 || archive::le16(d) != 0x0003) return;
    size_t p = 8;
    if (archive::le16(d + p) != 0x0001) return;
    uint32_t count = archive::le32(d + p + 8), str_start = archive::le32(d + p + 20);
    bool utf8 = archive::le32(d + p + 16) & 0x100;
    bool saw_package = false;
    for (uint32_t i = 0; i < count && p + 28 + i * 4 + 4 <= n; ++i) {
        size_t so = p + str_start + archive::le32(d + p + 28 + i * 4);
        if (so + 2 > n) break;
        char s[96];
        size_t k = 0;
        if (utf8) { size_t len = d[so + 1]; for (size_t j = 0; j < len && so + 2 + j < n && k + 1 < sizeof(s); ++j) s[k++] = static_cast<char>(d[so + 2 + j]); }
        else { uint16_t len = archive::le16(d + so); for (uint16_t j = 0; j < len && so + 2 + j * 2 + 1 < n && k + 4 < sizeof(s); ++j) k += static_cast<size_t>(kstd::utf8_encode(archive::le16(d + so + 2 + j * 2), s + k)); }
        s[k] = 0;
        if (saw_package && kstd::strlen(s) > 2) { bool dot = false; for (char* c = s; *c; ++c) if (*c == '.') dot = true; if (dot) { kstd::strcpy_safe(out, s, cap); return; } }
        if (kstd::streq(s, "package")) saw_package = true;
    }
}

inline DexRun run_apk(const uint8_t* d, size_t n) {
    DexRun R;
    archive::Listing L;
    if (!archive::list_zip(d, n, L)) { R.error = L.error; L.release(); return R; }
    kbuf dexbuf, man;
    for (size_t i = 0; i < L.entries.size; ++i) {
        const archive::Entry& e = L.entries[i];
        const char* err = nullptr;
        if (kstd::streq(e.name, "AndroidManifest.xml")) archive::extract_entry(d, n, archive::Kind::ZIP, e, man, &err);
        if (kstd::streq(e.name, "classes.dex") && !dexbuf.size) {
            if (!archive::extract_entry(d, n, archive::Kind::ZIP, e, dexbuf, &err)) { R.error = err; break; }
        }
    }
    L.release();
    if (!dexbuf.size) { if (!R.error) R.error = "APK sem classes.dex"; dexbuf.release(); man.release(); return R; }
    char pkg[96];
    manifest_package(reinterpret_cast<const uint8_t*>(man.data), man.size, pkg, sizeof(pkg));
    R.release();
    R = run_dex(reinterpret_cast<const uint8_t*>(dexbuf.data), dexbuf.size);
    kstd::strcpy_safe(R.package, pkg, sizeof(R.package));
    dexbuf.release();
    man.release();
    return R;
}
} // namespace dex

