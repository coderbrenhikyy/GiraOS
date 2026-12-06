#pragma once
#include "forge/stdlib.hpp"
#include "forge/shell.hpp"
#include "forge/cc_back.hpp"
#include "compat/compat.hpp"

// GiraForge — leitor, interpretador e compilador nativo de repositorios.
// Analisa o projeto (manifestos CMakeLists.txt, Makefile, build.sh,
// requirements.txt, package.json), resolve dependencias internas, executa
// Python/JavaScript/shell nas VMs de bytecode e compila C/C++ para codigo de
// maquina x86_64 + AArch64, empacotando o resultado em apps `.gapp`.
namespace forge {

enum class Kind : uint8_t { NONE, PYTHON, JS, SHELL, C };

inline const char* kind_name(Kind k) {
    switch (k) {
        case Kind::PYTHON: return "Python";
        case Kind::JS: return "JavaScript (Node)";
        case Kind::SHELL: return "Shell script";
        case Kind::C: return "C/C++ nativo";
        default: return "desconhecido";
    }
}

struct Dep { char name[64]; char spec[48]; bool internal; };

struct Project {
    Kind kind = Kind::NONE;
    int dir = -1;
    char name[64] = {0};
    char version[32] = {0};
    char manifest[32] = {0};
    char entry[96] = {0};
    int entry_node = -1;
    kvec<int> sources{};        // arquivos do programa (ordem de compilacao/carga)
    kvec<Dep> deps{};
    kbuf scripts{};             // package.json "scripts": linhas nome=comando
    kbuf log{};
    void release() { sources.release(); deps.release(); scripts.release(); log.release(); }
};

struct RunResult {
    bool ok = false;
    int exit_code = 0;
    uint64_t instructions = 0;
    kbuf out{};
    kbuf err{};
    char engine[48] = {0};
    void release() { out.release(); err.release(); }
};

namespace detail_f {
inline bool ends_with(const char* s, const char* e) {
    size_t a = kstd::strlen(s), b = kstd::strlen(e);
    if (a < b) return false;
    for (size_t i = 0; i < b; ++i) { char c = s[a - b + i]; if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32); if (c != e[i]) return false; }
    return true;
}
inline bool is_c_source(const char* n) { return ends_with(n, ".c") || ends_with(n, ".cpp") || ends_with(n, ".cc") || ends_with(n, ".cxx"); }
inline void add_dep(Project& p, const char* name, size_t nlen, const char* spec, size_t slen, bool internal) {
    for (size_t i = 0; i < p.deps.size; ++i) if (kstd::strlen(p.deps[i].name) == nlen && !memcmp(p.deps[i].name, name, nlen)) return;
    Dep d{};
    size_t n = nlen < 63 ? nlen : 63;
    memcpy(d.name, name, n);
    size_t s = slen < 47 ? slen : 47;
    memcpy(d.spec, spec, s);
    d.internal = internal;
    p.deps.push(d);
}
inline bool has_source(Project& p, int node) { for (size_t i = 0; i < p.sources.size; ++i) if (p.sources[i] == node) return true; return false; }
inline bool word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '/' || c == '-' || c == '+'; }
} // namespace detail_f

// ------------------------------------------------------------------ manifestos
class Analyzer {
public:
    OmniFS& fs;
    explicit Analyzer(OmniFS& f) : fs(f) {}

    bool analyze(int dir, Project& p) {
        p.dir = dir;
        kstd::strcpy_safe(p.name, fs.node(dir).name, sizeof(p.name));
        if (!p.name[0]) kstd::strcpy_safe(p.name, "projeto", sizeof(p.name));
        int n;
        if ((n = fs.find_child(dir, "package.json")) >= 0) { if (!package_json(n, p)) return false; }
        else if ((n = fs.find_child(dir, "CMakeLists.txt")) >= 0) { if (!cmake(n, p)) return false; }
        else if ((n = fs.find_child(dir, "Makefile")) >= 0 || (n = fs.find_child(dir, "makefile")) >= 0) { if (!makefile(n, p)) return false; }
        else if ((n = fs.find_child(dir, "requirements.txt")) >= 0 || (n = fs.find_child(dir, "pyproject.toml")) >= 0 || (n = fs.find_child(dir, "setup.py")) >= 0) { if (!python(n, p)) return false; }
        else if ((n = fs.find_child(dir, "build.sh")) >= 0) { shell(n, p); }
        else if (!guess(p)) return false;
        resolve_internal(p);
        return p.kind != Kind::NONE;
    }

private:
    void logf(Project& p, const char* a, const char* b = "", const char* c = "") { p.log.append(a); p.log.append(b); p.log.append(c); p.log.push('\n'); }

    // --- package.json (JSON real, parser RFC 8259)
    bool package_json(int node, Project& p) {
        kstd::strcpy_safe(p.manifest, "package.json", sizeof(p.manifest));
        Vm vm;
        vm.lang = Lang::JS;
        Value root;
        const char* err = nullptr;
        const OmniNode& nd = fs.node(node);
        if (!lib::parse_json(vm, nd.content, nd.size_bytes, root, &err) || root.t != VT::DICT) { logf(p, "package.json invalido: ", err ? err : "raiz nao e objeto"); vm.release(); return false; }
        auto sget = [&](const char* k, char* out, size_t n) { Value* v = vm.dict_find_s(root.o, k); if (v && v->t == VT::STR) kstd::strcpy_safe(out, v->o->s.c_str(), n); };
        sget("name", p.name, sizeof(p.name));
        sget("version", p.version, sizeof(p.version));
        kstd::strcpy_safe(p.entry, "index.js", sizeof(p.entry));
        sget("main", p.entry, sizeof(p.entry));
        if (Value* sc = vm.dict_find_s(root.o, "scripts"); sc && sc->t == VT::DICT)
            for (size_t i = 0; i + 1 < sc->o->items.size; i += 2) if (sc->o->items[i].t == VT::STR && sc->o->items[i + 1].t == VT::STR) {
                p.scripts.append(sc->o->items[i].o->s.c_str()); p.scripts.push('='); p.scripts.append(sc->o->items[i + 1].o->s.c_str()); p.scripts.push('\n');
            }
        static constexpr const char* DK[] = {"dependencies", "devDependencies", "peerDependencies"};
        for (const char* k : DK) {
            Value* d = vm.dict_find_s(root.o, k);
            if (!d || d->t != VT::DICT) continue;
            for (size_t i = 0; i + 1 < d->o->items.size; i += 2) {
                const kbuf& nm = d->o->items[i].o->s;
                const char* spec = d->o->items[i + 1].t == VT::STR ? d->o->items[i + 1].o->s.c_str() : "*";
                bool local = kstd::starts_with(spec, "file:") || kstd::starts_with(spec, "./");
                detail_f::add_dep(p, nm.c_str(), nm.size, spec, kstd::strlen(spec), local);
            }
        }
        vm.release();
        p.kind = Kind::JS;
        p.entry_node = fs.resolve(p.entry, p.dir);
        if (p.entry_node < 0) { logf(p, "arquivo principal nao encontrado: ", p.entry); return false; }
        p.sources.push(p.entry_node);
        logf(p, "manifesto package.json: ", p.name, p.version[0] ? " " : "");
        return true;
    }

    // --- requirements.txt / pyproject / setup.py
    bool python(int node, Project& p) {
        kstd::strcpy_safe(p.manifest, fs.node(node).name, sizeof(p.manifest));
        const OmniNode& nd = fs.node(node);
        if (kstd::streq(nd.name, "requirements.txt")) {
            const char* s = nd.content;
            const char* e = s + nd.size_bytes;
            while (s < e) {
                const char* l = s;
                while (s < e && *s != '\n') ++s;
                const char* le = s;
                if (s < e) ++s;
                while (l < le && (*l == ' ' || *l == '\t')) ++l;
                if (l >= le || *l == '#' || *l == '-') continue;
                const char* ne = l;
                while (ne < le && ((*ne >= 'a' && *ne <= 'z') || (*ne >= 'A' && *ne <= 'Z') || (*ne >= '0' && *ne <= '9') || *ne == '_' || *ne == '-' || *ne == '.')) ++ne;
                const char* se = le;
                while (se > ne && (se[-1] == '\r' || se[-1] == ' ')) --se;
                detail_f::add_dep(p, l, static_cast<size_t>(ne - l), ne, static_cast<size_t>(se - ne), false);
            }
        }
        static constexpr const char* ENTRIES[] = {"main.py", "__main__.py", "app.py", "run.py", "cli.py"};
        for (const char* en : ENTRIES) { int n = fs.find_child(p.dir, en); if (n >= 0) { kstd::strcpy_safe(p.entry, en, sizeof(p.entry)); p.entry_node = n; break; } }
        if (p.entry_node < 0) { // primeiro .py com bloco __main__
            kvec<int> kids; fs.children_of(p.dir, kids);
            for (size_t i = 0; i < kids.size && p.entry_node < 0; ++i) { const OmniNode& k = fs.node(kids[i]); if (!k.is_dir && detail_f::ends_with(k.name, ".py") && contains(k, "__main__")) { p.entry_node = kids[i]; kstd::strcpy_safe(p.entry, k.name, sizeof(p.entry)); } }
            kids.release();
        }
        if (p.entry_node < 0) { logf(p, "nenhum ponto de entrada Python (main.py/__main__)"); return false; }
        p.sources.push(p.entry_node);
        p.kind = Kind::PYTHON;
        logf(p, "manifesto Python: ", p.manifest);
        return true;
    }

    static bool contains(const OmniNode& n, const char* w) {
        size_t l = kstd::strlen(w);
        for (size_t i = 0; i + l <= n.size_bytes; ++i) if (!memcmp(n.content + i, w, l)) return true;
        return false;
    }

    void shell(int node, Project& p) {
        kstd::strcpy_safe(p.manifest, "build.sh", sizeof(p.manifest));
        kstd::strcpy_safe(p.entry, "build.sh", sizeof(p.entry));
        p.entry_node = node;
        p.sources.push(node);
        p.kind = Kind::SHELL;
        logf(p, "script de build: build.sh");
    }

    // --- CMakeLists.txt: project(), set(VAR ...), add_executable(nome fontes...)
    bool cmake(int node, Project& p) {
        kstd::strcpy_safe(p.manifest, "CMakeLists.txt", sizeof(p.manifest));
        const OmniNode& nd = fs.node(node);
        const char* s = nd.content;
        const char* e = s + nd.size_bytes;
        struct Var { char name[32]; kbuf val; };
        kvec<Var> vars;
        bool got_exe = false;
        while (s < e) {
            while (s < e && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) ++s;
            if (s < e && *s == '#') { while (s < e && *s != '\n') ++s; continue; }
            const char* cmd = s;
            while (s < e && (((*s | 32) >= 'a' && (*s | 32) <= 'z') || *s == '_')) ++s;
            size_t clen = static_cast<size_t>(s - cmd);
            while (s < e && (*s == ' ' || *s == '\t')) ++s;
            if (s >= e || *s != '(') { while (s < e && *s != '\n') ++s; continue; }
            ++s;
            // argumentos com expansao ${VAR}
            kvec<kbuf> args;
            kbuf cur;
            int depth = 0;
            while (s < e && !(*s == ')' && depth == 0)) {
                char c = *s;
                if (c == '(') ++depth;
                if (c == ')') --depth;
                if (c == '"') { ++s; while (s < e && *s != '"') cur.push(*s++); ++s; continue; }
                if (c == '#') { while (s < e && *s != '\n') ++s; continue; }
                if (c == '$' && s + 1 < e && s[1] == '{') {
                    const char* vb = s + 2;
                    const char* ve = vb;
                    while (ve < e && *ve != '}') ++ve;
                    for (size_t i = 0; i < vars.size; ++i)
                        if (kstd::strlen(vars[i].name) == static_cast<size_t>(ve - vb) && !memcmp(vars[i].name, vb, static_cast<size_t>(ve - vb))) {
                            // lista: separa por ';'
                            const char* v = vars[i].val.c_str();
                            for (; *v; ++v) { if (*v == ';') { if (cur.size) { args.push(cur); cur = kbuf(); } } else cur.push(*v); }
                        }
                    if (kstd::starts_with(vb, "PROJECT_NAME}")) cur.append(p.name);
                    if (kstd::starts_with(vb, "CMAKE_CURRENT_SOURCE_DIR}") || kstd::starts_with(vb, "CMAKE_SOURCE_DIR}") || kstd::starts_with(vb, "PROJECT_SOURCE_DIR}")) cur.push('.');
                    s = ve + 1;
                    continue;
                }
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { if (cur.size) { args.push(cur); cur = kbuf(); } ++s; continue; }
                cur.push(c);
                ++s;
            }
            if (cur.size) args.push(cur); else cur.release();
            if (s < e) ++s;
            auto cmd_is = [&](const char* w) { return clen == kstd::strlen(w) && [&] { for (size_t q = 0; q < clen; ++q) { char a = cmd[q], bb = w[q]; if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32); if (a != bb) return false; } return true; }(); };
            if (cmd_is("project") && args.size) { kstd::strcpy_safe(p.name, args[0].c_str(), sizeof(p.name)); for (size_t i = 1; i + 1 < args.size; ++i) if (kstd::streq(args[i].c_str(), "VERSION")) kstd::strcpy_safe(p.version, args[i + 1].c_str(), sizeof(p.version)); }
            else if (cmd_is("set") && args.size) {
                Var v{};
                kstd::strcpy_safe(v.name, args[0].c_str(), sizeof(v.name));
                for (size_t i = 1; i < args.size; ++i) { if (i > 1) v.val.push(';'); v.val.append(args[i].c_str()); }
                vars.push(v);
            } else if ((cmd_is("add_executable") || cmd_is("add_library")) && args.size) {
                bool exe = cmd_is("add_executable");
                if (exe && !got_exe) { kstd::strcpy_safe(p.entry, args[0].c_str(), sizeof(p.entry)); got_exe = true; }
                for (size_t i = 1; i < args.size; ++i) {
                    const char* a = args[i].c_str();
                    if (kstd::streq(a, "STATIC") || kstd::streq(a, "SHARED") || kstd::streq(a, "WIN32") || kstd::streq(a, "MACOSX_BUNDLE")) continue;
                    if (a[0] == '.' && a[1] == '/') a += 2;
                    if (!detail_f::is_c_source(a)) continue;
                    int n2 = fs.resolve(a, p.dir);
                    if (n2 < 0) { logf(p, "fonte do CMake nao encontrado: ", a); for (size_t k = 0; k < args.size; ++k) args[k].release(); args.release(); release_vars(vars); return false; }
                    if (!detail_f::has_source(p, n2)) p.sources.push(n2);
                }
            } else if (cmd_is("target_link_libraries") || cmd_is("find_package")) {
                for (size_t i = 1; i < args.size; ++i) if (!kstd::streq(args[i].c_str(), "PRIVATE") && !kstd::streq(args[i].c_str(), "PUBLIC") && !kstd::streq(args[i].c_str(), "REQUIRED"))
                    detail_f::add_dep(p, args[i].c_str(), args[i].size, "biblioteca", 10, false);
            }
            for (size_t k = 0; k < args.size; ++k) args[k].release();
            args.release();
        }
        release_vars(vars);
        if (!p.sources.size) { logf(p, "CMakeLists.txt sem add_executable com fontes"); return false; }
        if (!p.entry[0]) kstd::strcpy_safe(p.entry, p.name, sizeof(p.entry));
        p.kind = Kind::C;
        logf(p, "manifesto CMake: alvo ", p.entry);
        return true;
    }
    template <typename V> static void release_vars(kvec<V>& v) { for (size_t i = 0; i < v.size; ++i) v[i].val.release(); v.release(); }

    // --- Makefile: variaveis, primeira regra, fontes .c/.o
    bool makefile(int node, Project& p) {
        kstd::strcpy_safe(p.manifest, fs.node(node).name, sizeof(p.manifest));
        const OmniNode& nd = fs.node(node);
        const char* s = nd.content;
        const char* e = s + nd.size_bytes;
        struct Var { char name[32]; kbuf val; };
        kvec<Var> vars;
        bool first_rule = true;
        auto expand = [&](const char* b, const char* en, kbuf& out) {
            while (b < en) {
                if (*b == '$' && b + 1 < en && (b[1] == '(' || b[1] == '{')) {
                    char close = b[1] == '(' ? ')' : '}';
                    const char* vb = b + 2;
                    const char* ve = vb;
                    while (ve < en && *ve != close) ++ve;
                    for (size_t i = 0; i < vars.size; ++i) if (kstd::strlen(vars[i].name) == static_cast<size_t>(ve - vb) && !memcmp(vars[i].name, vb, static_cast<size_t>(ve - vb))) out.append(vars[i].val.c_str());
                    b = ve + 1;
                    continue;
                }
                out.push(*b++);
            }
        };
        auto take_sources = [&](const char* text) {
            const char* t = text;
            while (*t) {
                while (*t == ' ' || *t == '\t') ++t;
                const char* wb = t;
                while (*t && *t != ' ' && *t != '\t') ++t;
                char w[96];
                size_t wl = static_cast<size_t>(t - wb) < 95 ? static_cast<size_t>(t - wb) : 95;
                memcpy(w, wb, wl);
                w[wl] = 0;
                if (detail_f::ends_with(w, ".o") && wl > 2) { w[wl - 1] = 'c'; if (fs.resolve(w, p.dir) < 0) { w[wl - 1] = 0; kstd::strcat_safe(w, "cpp", sizeof(w)); } }
                if (!detail_f::is_c_source(w)) continue;
                int n2 = fs.resolve(w, p.dir);
                if (n2 >= 0 && !detail_f::has_source(p, n2)) p.sources.push(n2);
            }
        };
        while (s < e) {
            const char* l = s;
            while (s < e && *s != '\n') ++s;
            const char* le = s;
            if (s < e) ++s;
            if (l >= le || *l == '#' || *l == '\t') continue;
            const char* eq = nullptr;
            const char* colon = nullptr;
            for (const char* q = l; q < le; ++q) { if (*q == '=' && !eq && !colon) eq = q; if (*q == ':' && !colon && !eq && !(q + 1 < le && q[1] == '=')) colon = q; }
            if (eq) {
                const char* ne = eq;
                if (ne > l && (ne[-1] == ':' || ne[-1] == '+' || ne[-1] == '?')) --ne;
                while (ne > l && ne[-1] == ' ') --ne;
                Var v{};
                size_t nl = static_cast<size_t>(ne - l) < 31 ? static_cast<size_t>(ne - l) : 31;
                memcpy(v.name, l, nl);
                const char* vb = eq + 1;
                while (vb < le && *vb == ' ') ++vb;
                expand(vb, le, v.val);
                take_sources(v.val.c_str());
                vars.push(v);
            } else if (colon) {
                kbuf tgt, deps;
                expand(l, colon, tgt);
                expand(colon + 1, le, deps);
                const char* tn = tgt.c_str();
                while (*tn == ' ') ++tn;
                if (*tn != '.' && first_rule) {
                    size_t k = 0;
                    while (tn[k] && tn[k] != ' ') ++k;
                    char nm[96]; size_t kk = k < 95 ? k : 95; memcpy(nm, tn, kk); nm[kk] = 0;
                    kstd::strcpy_safe(p.entry, nm, sizeof(p.entry));
                    first_rule = false;
                }
                take_sources(deps.c_str());
                tgt.release(); deps.release();
            }
        }
        release_vars(vars);
        if (!p.sources.size) { kvec<int> kids; fs.children_of(p.dir, kids); for (size_t i = 0; i < kids.size; ++i) if (detail_f::is_c_source(fs.node(kids[i]).name)) p.sources.push(kids[i]); kids.release(); }
        if (!p.sources.size) { logf(p, "Makefile sem fontes C/C++ identificaveis"); return false; }
        if (!p.entry[0] || kstd::streq(p.entry, "all")) kstd::strcpy_safe(p.entry, p.name, sizeof(p.entry));
        p.kind = Kind::C;
        logf(p, "manifesto Makefile: alvo ", p.entry);
        return true;
    }

    bool guess(Project& p) {
        static constexpr const char* PY[] = {"main.py", "__main__.py", "app.py"};
        static constexpr const char* JS[] = {"index.js", "main.js", "app.js"};
        for (const char* n : PY) { int k = fs.find_child(p.dir, n); if (k >= 0) { kstd::strcpy_safe(p.manifest, "(inferido)", sizeof(p.manifest)); kstd::strcpy_safe(p.entry, n, sizeof(p.entry)); p.entry_node = k; p.sources.push(k); p.kind = Kind::PYTHON; return true; } }
        for (const char* n : JS) { int k = fs.find_child(p.dir, n); if (k >= 0) { kstd::strcpy_safe(p.manifest, "(inferido)", sizeof(p.manifest)); kstd::strcpy_safe(p.entry, n, sizeof(p.entry)); p.entry_node = k; p.sources.push(k); p.kind = Kind::JS; return true; } }
        kvec<int> kids;
        fs.children_of(p.dir, kids);
        for (size_t i = 0; i < kids.size; ++i) if (detail_f::is_c_source(fs.node(kids[i]).name)) p.sources.push(kids[i]);
        if (p.sources.size) { kstd::strcpy_safe(p.manifest, "(inferido)", sizeof(p.manifest)); kstd::strcpy_safe(p.entry, p.name, sizeof(p.entry)); p.kind = Kind::C; kids.release(); return true; }
        for (size_t i = 0; i < kids.size; ++i) if (detail_f::ends_with(fs.node(kids[i]).name, ".sh")) { kstd::strcpy_safe(p.manifest, "(inferido)", sizeof(p.manifest)); p.entry_node = kids[i]; kstd::strcpy_safe(p.entry, fs.node(kids[i]).name, sizeof(p.entry)); p.sources.push(kids[i]); p.kind = Kind::SHELL; kids.release(); return true; }
        kids.release();
        logf(p, "nenhum manifesto ou ponto de entrada reconhecido");
        return false;
    }

    // dependencias internas: imports Python, require JS, #include "..." C
    void resolve_internal(Project& p) {
        for (size_t i = 0; i < p.sources.size && i < 512; ++i) {
            const OmniNode& n = fs.node(p.sources[i]);
            int dir = n.parent_idx;
            const char* s = n.content;
            const char* e = s + n.size_bytes;
            while (s < e) {
                const char* l = s;
                while (s < e && *s != '\n') ++s;
                const char* le = s;
                if (s < e) ++s;
                while (l < le && (*l == ' ' || *l == '\t')) ++l;
                char mod[96] = {0};
                if (p.kind == Kind::PYTHON && (starts(l, le, "import ") || starts(l, le, "from "))) {
                    const char* m = l + (l[0] == 'i' ? 7 : 5);
                    while (m < le && *m == ' ') ++m;
                    size_t k = 0;
                    while (m < le && k < 80 && (detail_f::word_char(*m)) && *m != '/') mod[k++] = *m == '.' ? '/' : *m, ++m;
                    mod[k] = 0;
                    kstd::strcat_safe(mod, ".py", sizeof(mod));
                } else if (p.kind == Kind::JS) {
                    for (const char* q = l; q + 9 < le; ++q) if (!memcmp(q, "require(", 8) && (q[8] == '\'' || q[8] == '"')) {
                        const char* m = q + 9;
                        size_t k = 0;
                        while (m < le && *m != q[8] && k < 80) mod[k++] = *m++;
                        mod[k] = 0;
                        break;
                    }
                    if (mod[0] && !(mod[0] == '.' && mod[1] == '/')) { detail_f::add_dep(p, mod, kstd::strlen(mod), "npm (externa)", 13, false); mod[0] = 0; }
                    else if (mod[0]) { memmove(mod, mod + 2, kstd::strlen(mod) - 1); if (!detail_f::ends_with(mod, ".js")) kstd::strcat_safe(mod, ".js", sizeof(mod)); }
                } else if (p.kind == Kind::C && starts(l, le, "#include")) {
                    const char* q = l + 8;
                    while (q < le && *q == ' ') ++q;
                    if (q < le && *q == '"') { ++q; size_t k = 0; while (q < le && *q != '"' && k < 80) mod[k++] = *q++; mod[k] = 0; }
                }
                if (!mod[0]) continue;
                int dn = fs.resolve(mod, dir);
                if (dn < 0) dn = fs.resolve(mod, p.dir);
                if (dn >= 0 && !fs.node(dn).is_dir) {
                    detail_f::add_dep(p, mod, kstd::strlen(mod), "interno", 7, true);
                    if (p.kind != Kind::C && !detail_f::has_source(p, dn)) p.sources.push(dn);
                    if (p.kind == Kind::C) {
                        // header local: inclui o .c correspondente se existir e ainda nao listado (projetos sem manifesto)
                        if (kstd::streq(p.manifest, "(inferido)")) { char c2[96]; kstd::strcpy_safe(c2, mod, sizeof(c2)); size_t L = kstd::strlen(c2); if (L > 2 && c2[L - 1] == 'h' && c2[L - 2] == '.') { c2[L - 1] = 'c'; int cn = fs.resolve(c2, dir); if (cn >= 0 && !detail_f::has_source(p, cn)) p.sources.push(cn); } }
                    }
                } else if (p.kind == Kind::PYTHON) {
                    mod[kstd::strlen(mod) - 3] = 0;
                    for (char* c = mod; *c; ++c) if (*c == '/') *c = '.';
                    static constexpr const char* STD[] = {"math", "sys", "os", "time", "random", "json", "re", "collections", "typing", "itertools", "functools", "dataclasses"};
                    bool std = false;
                    for (const char* sname : STD) if (kstd::streq(mod, sname)) std = true;
                    if (!std) detail_f::add_dep(p, mod, kstd::strlen(mod), "pip (externa)", 13, false);
                }
            }
        }
    }
    static bool starts(const char* l, const char* le, const char* w) { size_t n = kstd::strlen(w); return static_cast<size_t>(le - l) >= n && !memcmp(l, w, n); }
};

// ------------------------------------------------------------------ execucao
inline RunResult run_script_node(OmniFS& fs, int node, Lang lang, uint64_t budget = 200000000ULL) {
    RunResult R;
    kstd::strcpy_safe(R.engine, lang == Lang::PYTHON ? "GiraForge VM (Python)" : "GiraForge VM (JavaScript)", sizeof(R.engine));
    Vm vm;
    vm.lang = lang;
    vm.fs = &fs;
    vm.budget = budget;
    vm.install_builtins();
    Value g = vm.dict();
    vm.dict_set_s(g.o, "__name__", vm.str("__main__"));
    if (lang == Lang::JS) { Value module = vm.dict(); Value ex = vm.dict(); vm.dict_set_s(module.o, "exports", ex); vm.dict_set_s(g.o, "module", module); vm.dict_set_s(g.o, "exports", ex); }
    const OmniNode& n = fs.node(node);
    R.ok = vm.run_source(n.content, n.size_bytes, n.name, g.o, n.parent_idx);
    R.out.append(vm.out.c_str(), vm.out.size);
    if (!R.ok) {
        if (kstd::streq(vm.err_msg.c_str() + (vm.err_msg.size > 12 ? vm.err_msg.size - 12 : 0), "process.exit") || kstd::starts_with(vm.err_msg.c_str() + kstd::strlen(n.name) + 2, "process.exit")) { R.ok = true; }
        else { R.err.append(vm.err_msg.c_str(), vm.err_msg.size); R.exit_code = 1; }
    }
    R.instructions = vm.executed;
    vm.release();
    return R;
}

struct SubCtx { OmniFS* fs; uint64_t instr; };
inline int shell_sub(void* ctx, const char* interp, const char* path, int cwd, kbuf& out) {
    SubCtx* c = static_cast<SubCtx*>(ctx);
    int n = c->fs->resolve(path, cwd);
    if (n < 0) { out.append("sh: script nao encontrado: "); out.append(path); out.push('\n'); return 127; }
    const char* nm = c->fs->node(n).name;
    bool py = kstd::starts_with(interp, "python") || (kstd::streq(interp, "auto") && detail_f::ends_with(nm, ".py"));
    bool js = kstd::streq(interp, "node") || (kstd::streq(interp, "auto") && detail_f::ends_with(nm, ".js"));
    if (py || js) {
        RunResult r = run_script_node(*c->fs, n, py ? Lang::PYTHON : Lang::JS);
        out.append(r.out.c_str(), r.out.size);
        out.append(r.err.c_str(), r.err.size);
        if (r.err.size) out.push('\n');
        c->instr += r.instructions;
        int code = r.exit_code;
        r.release();
        return code;
    }
    ShellRunner sh;
    sh.fs = c->fs; sh.out = &out; sh.cwd = c->fs->node(n).parent_idx; sh.sub = shell_sub; sh.sub_ctx = ctx;
    ShellResult r = sh.run(c->fs->node(n).content, c->fs->node(n).size_bytes);
    return r.exit_code;
}

inline RunResult run_shell_node(OmniFS& fs, int node) {
    RunResult R;
    kstd::strcpy_safe(R.engine, "GiraForge sh", sizeof(R.engine));
    SubCtx ctx{&fs, 0};
    ShellRunner sh;
    sh.fs = &fs; sh.out = &R.out; sh.cwd = fs.node(node).parent_idx; sh.sub = shell_sub; sh.sub_ctx = &ctx;
    ShellResult r = sh.run(fs.node(node).content, fs.node(node).size_bytes);
    R.ok = r.exit_code == 0;
    R.exit_code = r.exit_code;
    R.instructions = r.commands + ctx.instr;
    return R;
}

// ------------------------------------------------------------------ .gapp
// Formato: "GAPP" u32 versao, secoes [tag u32][tam u32][dados]:
//   MANI  manifesto texto (nome, tipo, entrada, versao)
//   EX64  ELF x86_64 nativo         EA64  ELF AArch64 nativo
//   FILE  [u16 tam_caminho][caminho][conteudo] (apps de script)
inline void gapp_section_put(kbuf& o, const char tag[4], const void* d, size_t n) {
    o.append(tag, 4);
    uint32_t sz = static_cast<uint32_t>(n);
    char b[4] = {static_cast<char>(sz), static_cast<char>(sz >> 8), static_cast<char>(sz >> 16), static_cast<char>(sz >> 24)};
    o.append(b, 4);
    o.append(d, n);
}

struct BuildResult {
    bool ok = false;
    char error[300] = {0};
    char app_path[160] = {0};
    int app_node = -1;
    uint64_t x64_bytes = 0, a64_bytes = 0, code_bytes = 0;
    uint32_t functions = 0, units = 0;
    kbuf log{};
    void release() { log.release(); }
};

inline void relative_path(OmniFS& fs, int base, int node, char* out, size_t n) {
    char a[256], b[256];
    fs.build_path(base, a, sizeof(a));
    fs.build_path(node, b, sizeof(b));
    size_t la = kstd::strlen(a);
    const char* r = b;
    if (!memcmp(a, b, la) && b[la] == '/') r = b + la + 1;
    else if (la == 1) r = b + 1;
    kstd::strcpy_safe(out, r, n);
}

inline BuildResult build_app(OmniFS& fs, Project& p, int apps_dir, kbuf* x64_out = nullptr, kbuf* a64_out = nullptr) {
    BuildResult B;
    kbuf app;
    app.append("GAPP", 4);
    app.append("\x01\x00\x00\x00", 4);
    kbuf mani;
    mani.append("nome="); mani.append(p.name); mani.push('\n');
    mani.append("tipo="); mani.append(kind_name(p.kind)); mani.push('\n');
    mani.append("versao="); mani.append(p.version[0] ? p.version : "0.0.0"); mani.push('\n');
    mani.append("manifesto="); mani.append(p.manifest); mani.push('\n');
    char ep[128];
    if (p.entry_node >= 0) relative_path(fs, p.dir, p.entry_node, ep, sizeof(ep)); else kstd::strcpy_safe(ep, p.entry, sizeof(ep));
    mani.append("entrada="); mani.append(ep); mani.push('\n');
    if (p.kind == Kind::C) {
        cc::CompileResult C = cc::compile_project(fs, p.dir, p.sources, true, true);
        if (!C.ok) { kstd::strcpy_safe(B.error, C.error, sizeof(B.error)); C.release(); app.release(); mani.release(); return B; }
        B.functions = C.functions;
        B.units = C.units;
        B.x64_bytes = C.x64.bytes.size;
        B.a64_bytes = C.a64.bytes.size;
        B.code_bytes = C.x64.code_size;
        mani.append("arquiteturas=x86_64,arm64\n");
        gapp_section_put(app, "MANI", mani.c_str(), mani.size);
        gapp_section_put(app, "EX64", C.x64.bytes.c_str(), C.x64.bytes.size);
        gapp_section_put(app, "EA64", C.a64.bytes.c_str(), C.a64.bytes.size);
        if (x64_out) x64_out->append(C.x64.bytes.c_str(), C.x64.bytes.size);
        if (a64_out) a64_out->append(C.a64.bytes.c_str(), C.a64.bytes.size);
        B.log.append("compilado: ");
        B.log.append_u64(C.units - 1); B.log.append(" unidade(s) + runtime, ");
        B.log.append_u64(C.functions); B.log.append(" funcoes, x86_64 ");
        B.log.append_u64(C.x64.bytes.size); B.log.append(" B, arm64 ");
        B.log.append_u64(C.a64.bytes.size); B.log.append(" B\n");
        C.release();
    } else {
        gapp_section_put(app, "MANI", mani.c_str(), mani.size);
        // empacota todos os arquivos de texto do projeto (recursivo, limitado)
        kvec<int> stack;
        stack.push(p.dir);
        uint32_t files = 0;
        while (stack.size && files < 512) {
            int d = stack.back();
            stack.size--;
            kvec<int> kids;
            fs.children_of(d, kids);
            for (size_t i = 0; i < kids.size; ++i) {
                const OmniNode& k = fs.node(kids[i]);
                if (k.is_dir) { stack.push(kids[i]); continue; }
                char rel[200];
                relative_path(fs, p.dir, kids[i], rel, sizeof(rel));
                kbuf sec;
                uint16_t l = static_cast<uint16_t>(kstd::strlen(rel));
                char lb[2] = {static_cast<char>(l), static_cast<char>(l >> 8)};
                sec.append(lb, 2);
                sec.append(rel, l);
                sec.append(k.content, k.size_bytes);
                gapp_section_put(app, "FILE", sec.c_str(), sec.size);
                sec.release();
                ++files;
            }
            kids.release();
        }
        stack.release();
        B.units = files;
        B.log.append("empacotado: "); B.log.append_u64(files); B.log.append(" arquivo(s) de "); B.log.append(kind_name(p.kind)); B.log.push('\n');
    }
    mani.release();
    char leaf[64];
    kstd::strcpy_safe(leaf, p.name, sizeof(leaf) - 6);
    for (char* c = leaf; *c; ++c) if (*c == '/' || *c == ' ') *c = '_';
    kstd::strcat_safe(leaf, ".gapp", sizeof(leaf));
    int node = fs.find_child(apps_dir, leaf);
    if (node < 0) node = fs.create_bin(apps_dir, leaf, false, app.c_str(), app.size);
    else if (fs.write_bin(node, app.c_str(), app.size, false) != FsError::OK) node = -1;
    app.release();
    if (node < 0) { kstd::strcpy_safe(B.error, "nao foi possivel gravar o .gapp (espaco/nome)", sizeof(B.error)); return B; }
    B.app_node = node;
    fs.build_path(node, B.app_path, sizeof(B.app_path));
    B.ok = true;
    return B;
}

// executa um projeto analisado diretamente (sem empacotar)
inline RunResult run_project(OmniFS& fs, Project& p) {
    if (p.kind == Kind::PYTHON) return run_script_node(fs, p.entry_node, Lang::PYTHON);
    if (p.kind == Kind::JS) return run_script_node(fs, p.entry_node, Lang::JS);
    if (p.kind == Kind::SHELL) return run_shell_node(fs, p.entry_node);
    RunResult R;
    kstd::strcpy_safe(R.engine, "GiraForge CC + GiraCompat", sizeof(R.engine));
    cc::CompileResult C = cc::compile_project(fs, p.dir, p.sources, compat::host_arch() == compat::Arch::X86_64, compat::host_arch() == compat::Arch::ARM64);
    if (!C.ok) { R.err.append(C.error); R.exit_code = 1; C.release(); return R; }
    kbuf& img = compat::host_arch() == compat::Arch::ARM64 ? C.a64.bytes : C.x64.bytes;
    compat::Result X = compat::run_bytes("app.elf", reinterpret_cast<const uint8_t*>(img.c_str()), img.size, fs, p.dir);
    R.ok = X.ok;
    R.exit_code = static_cast<int>(X.exit_code);
    R.instructions = X.instructions;
    R.out.append(X.output.c_str(), X.output.size);
    if (X.error[0]) R.err.append(X.error);
    X.release();
    C.release();
    return R;
}

// executa um .gapp (nativo via GiraCompat; script desempacotado em /tmp)
inline RunResult run_gapp(OmniFS& fs, const uint8_t* d, size_t n) {
    RunResult R;
    size_t len = 0;
    if (compat::gapp_section(d, n, "EX64", len) || compat::gapp_section(d, n, "EA64", len)) {
        kstd::strcpy_safe(R.engine, "GiraCompat (.gapp nativo)", sizeof(R.engine));
        compat::Result X = compat::run_bytes("app.gapp", d, n, fs, 0);
        R.ok = X.ok;
        R.exit_code = static_cast<int>(X.exit_code);
        R.instructions = X.instructions;
        R.out.append(X.output.c_str(), X.output.size);
        if (X.error[0]) R.err.append(X.error);
        X.release();
        return R;
    }
    const uint8_t* m = compat::gapp_section(d, n, "MANI", len);
    if (!m) { R.err.append(".gapp invalido: sem manifesto"); return R; }
    char name[64] = "app", entry[128] = {0}, kind[48] = {0};
    for (size_t i = 0; i < len;) {
        size_t j = i;
        while (j < len && m[j] != '\n') ++j;
        const char* l = reinterpret_cast<const char*>(m + i);
        size_t ll = j - i;
        auto val = [&](const char* k, char* out, size_t on) { size_t kl = kstd::strlen(k); if (ll > kl && !memcmp(l, k, kl)) { size_t c = ll - kl < on - 1 ? ll - kl : on - 1; memcpy(out, l + kl, c); out[c] = 0; } };
        val("nome=", name, sizeof(name));
        val("entrada=", entry, sizeof(entry));
        val("tipo=", kind, sizeof(kind));
        i = j + 1;
    }
    int tmp = fs.mkdirs(0, "tmp/gapp");
    if (tmp < 0) { R.err.append("sem /tmp"); return R; }
    int old = fs.find_child(tmp, name);
    if (old >= 0) fs.remove_tree(old);
    int root = fs.create(tmp, name, true);
    if (root < 0) { R.err.append("falha ao criar diretorio do app"); return R; }
    size_t p = 8;
    while (p + 8 <= n) {
        uint32_t sz = static_cast<uint32_t>(d[p + 4]) | (static_cast<uint32_t>(d[p + 5]) << 8) | (static_cast<uint32_t>(d[p + 6]) << 16) | (static_cast<uint32_t>(d[p + 7]) << 24);
        if (p + 8 + sz > n) break;
        if (!memcmp(d + p, "FILE", 4) && sz >= 2) {
            const uint8_t* s = d + p + 8;
            uint16_t pl = static_cast<uint16_t>(s[0] | (s[1] << 8));
            if (2u + pl <= sz && pl < 200) {
                char path[208];
                memcpy(path, s + 2, pl);
                path[pl] = 0;
                char leaf[64];
                int parent = root;
                // cria subdiretorios
                char* slash = nullptr;
                for (char* c = path; *c; ++c) if (*c == '/') slash = c;
                if (slash) { *slash = 0; parent = fs.mkdirs(root, path); kstd::strcpy_safe(leaf, slash + 1, sizeof(leaf)); }
                else kstd::strcpy_safe(leaf, path, sizeof(leaf));
                if (parent >= 0) fs.create_bin(parent, leaf, false, s + 2 + pl, sz - 2 - pl);
            }
        }
        p += 8 + sz;
    }
    int en = fs.resolve(entry, root);
    if (en < 0) { R.err.append("entrada do app nao encontrada: "); R.err.append(entry); return R; }
    const char* en_name = fs.node(en).name;
    if (detail_f::ends_with(en_name, ".py")) return run_script_node(fs, en, Lang::PYTHON);
    if (detail_f::ends_with(en_name, ".js")) return run_script_node(fs, en, Lang::JS);
    return run_shell_node(fs, en);
}
} // namespace forge

