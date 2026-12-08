#pragma once
#include "../vfs.hpp"

// GiraForge — interpretador de scripts shell POSIX (subconjunto): variaveis,
// expansao $VAR/${VAR}, aspas, comentarios, redirecionamento > e >>, `&&`,
// `;`, `if [ ... ]; then ... fi` simples e comandos de arquivo sobre o OmniFS.
namespace forge {

struct ShellResult { bool ok = true; int exit_code = 0; uint32_t commands = 0; };

class ShellRunner {
public:
    using SubRunner = int (*)(void* ctx, const char* interp, const char* path, int cwd, kbuf& out);
    OmniFS* fs = nullptr;
    kbuf* out = nullptr;
    int cwd = 0;
    SubRunner sub = nullptr;
    void* sub_ctx = nullptr;

    ShellResult run(const char* src, size_t n) {
        ShellResult r;
        kbuf line;
        for (size_t i = 0; i <= n; ++i) {
            char c = i < n ? src[i] : '\n';
            if (c == '\n') {
                if (!exec_line(line.c_str(), r)) { line.release(); release_vars(); r.ok = r.exit_code == 0; return r; }
                line.clear();
            } else if (c == '\\' && i + 1 < n && src[i + 1] == '\n') ++i;
            else line.push(c);
        }
        line.release();
        release_vars();
        return r;
    }

private:
    struct Var { char name[32]; kbuf value; };
    kvec<Var> vars_{};
    bool skipping_ = false;  // dentro de ramo falso de if
    int if_depth_ = 0;

    void release_vars() { for (size_t i = 0; i < vars_.size; ++i) vars_[i].value.release(); vars_.release(); }
    const char* get_var(const char* n, size_t len) {
        for (size_t i = 0; i < vars_.size; ++i) if (kstd::strlen(vars_[i].name) == len && !memcmp(vars_[i].name, n, len)) return vars_[i].value.c_str();
        if (len == 3 && !memcmp(n, "PWD", 3)) { static char p[256]; fs->build_path(cwd, p, sizeof(p)); return p; }
        if (len == 4 && !memcmp(n, "HOME", 4)) return "/";
        return "";
    }
    void set_var(const char* n, size_t len, const char* v) {
        if (len >= 32) len = 31;
        for (size_t i = 0; i < vars_.size; ++i) if (kstd::strlen(vars_[i].name) == len && !memcmp(vars_[i].name, n, len)) { vars_[i].value.clear(); vars_[i].value.append(v); return; }
        Var nv{};
        memcpy(nv.name, n, len);
        nv.name[len] = 0;
        nv.value.append(v);
        vars_.push(nv);
    }

    // divide em palavras com expansao de variaveis e aspas
    void words(const char* s, kvec<kbuf>& w, kvec<uint8_t>& quoted) {
        size_t i = 0, n = kstd::strlen(s);
        while (i < n) {
            while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
            if (i >= n || s[i] == '#') break;
            kbuf cur;
            bool q = false;
            if (s[i] == '>' ) { cur.push('>'); ++i; if (i < n && s[i] == '>') { cur.push('>'); ++i; } w.push(cur); quoted.push(0); continue; }
            while (i < n && s[i] != ' ' && s[i] != '\t') {
                char c = s[i];
                if (c == '>') break;
                if (c == '\'') { q = true; ++i; while (i < n && s[i] != '\'') cur.push(s[i++]); ++i; continue; }
                if (c == '"') {
                    q = true; ++i;
                    while (i < n && s[i] != '"') {
                        if (s[i] == '\\' && i + 1 < n) { cur.push(s[i + 1]); i += 2; continue; }
                        if (s[i] == '$') { i = expand(s, n, i, cur); continue; }
                        cur.push(s[i++]);
                    }
                    ++i;
                    continue;
                }
                if (c == '$') { i = expand(s, n, i, cur); continue; }
                if (c == '\\' && i + 1 < n) { cur.push(s[i + 1]); i += 2; continue; }
                cur.push(c);
                ++i;
            }
            w.push(cur);
            quoted.push(q);
        }
    }
    size_t expand(const char* s, size_t n, size_t i, kbuf& cur) {
        ++i;
        if (i < n && s[i] == '{') {
            size_t b = ++i;
            while (i < n && s[i] != '}') ++i;
            cur.append(get_var(s + b, i - b));
            return i + 1;
        }
        if (i < n && s[i] == '?') { cur.append_i64(last_status_); return i + 1; }
        size_t b = i;
        while (i < n && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_')) ++i;
        if (i == b) { cur.push('$'); return i; }
        cur.append(get_var(s + b, i - b));
        return i;
    }
    int last_status_ = 0;

    void say(const char* m) { out->append(m); }

    int resolve_or_report(const char* p) { int idx = fs->resolve(p, cwd); if (idx < 0) { say("sh: "); say(p); say(": arquivo ou diretorio inexistente\n"); } return idx; }

    bool test_expr(kvec<kbuf>& w, size_t b, size_t e) {
        // [ -f x ] [ -d x ] [ a = b ] [ a != b ] [ -z s ] [ -n s ] [ n -lt m ]...
        size_t n = e - b;
        if (n == 2 && kstd::streq(w[b].c_str(), "-f")) { int i = fs->resolve(w[b + 1].c_str(), cwd); return i >= 0 && !fs->node(i).is_dir; }
        if (n == 2 && kstd::streq(w[b].c_str(), "-d")) { int i = fs->resolve(w[b + 1].c_str(), cwd); return i >= 0 && fs->node(i).is_dir; }
        if (n == 2 && kstd::streq(w[b].c_str(), "-e")) return fs->resolve(w[b + 1].c_str(), cwd) >= 0;
        if (n == 2 && kstd::streq(w[b].c_str(), "-z")) return w[b + 1].size == 0;
        if (n == 2 && kstd::streq(w[b].c_str(), "-n")) return w[b + 1].size != 0;
        if (n == 3) {
            const char* op = w[b + 1].c_str();
            if (kstd::streq(op, "=") || kstd::streq(op, "==")) return kstd::streq(w[b].c_str(), w[b + 2].c_str());
            if (kstd::streq(op, "!=")) return !kstd::streq(w[b].c_str(), w[b + 2].c_str());
            int64_t x = 0, y = 0;
            kstd::parse_i64(w[b].c_str(), x); kstd::parse_i64(w[b + 2].c_str(), y);
            if (kstd::streq(op, "-eq")) return x == y;
            if (kstd::streq(op, "-ne")) return x != y;
            if (kstd::streq(op, "-lt")) return x < y;
            if (kstd::streq(op, "-le")) return x <= y;
            if (kstd::streq(op, "-gt")) return x > y;
            if (kstd::streq(op, "-ge")) return x >= y;
        }
        if (n == 1) return w[b].size != 0;
        return false;
    }

    // executa uma linha (com ; e &&); retorna false para `exit`
    bool exec_line(const char* line, ShellResult& r) {
        // separa por ';' e '&&' fora de aspas
        size_t n = kstd::strlen(line);
        size_t st = 0;
        bool in_s = false, in_d = false;
        bool only_if_ok = false;
        for (size_t i = 0; i <= n; ++i) {
            char c = i < n ? line[i] : ';';
            if (c == '\'' && !in_d) in_s = !in_s;
            else if (c == '"' && !in_s) in_d = !in_d;
            bool sep_semicolon = c == ';' && !in_s && !in_d;
            bool sep_and = c == '&' && i + 1 < n && line[i + 1] == '&' && !in_s && !in_d;
            if (sep_semicolon || sep_and) {
                char seg[1024];
                size_t len = i - st < sizeof(seg) - 1 ? i - st : sizeof(seg) - 1;
                memcpy(seg, line + st, len);
                seg[len] = 0;
                if (!(only_if_ok && last_status_ != 0)) { if (!exec_cmd(seg, r)) return false; }
                only_if_ok = sep_and;
                if (sep_and) ++i;
                st = i + 1;
            }
        }
        return true;
    }

    bool exec_cmd(const char* cmd, ShellResult& r) {
        kvec<kbuf> w;
        kvec<uint8_t> q;
        words(cmd, w, q);
        bool cont = true;
        if (w.size) cont = dispatch(w, q, r);
        for (size_t i = 0; i < w.size; ++i) w[i].release();
        w.release();
        q.release();
        return cont;
    }

    bool dispatch(kvec<kbuf>& w, kvec<uint8_t>& q, ShellResult& r) {
        const char* c0 = w[0].c_str();
        // controle de fluxo (if/then/else/fi em linhas distintas ou com ';')
        if (kstd::streq(c0, "if")) {
            ++if_depth_;
            if (skipping_) { ++skip_nest_; return true; }
            size_t b = 1, e = w.size;
            if (b < e && (kstd::streq(w[b].c_str(), "[") || kstd::streq(w[b].c_str(), "test"))) { ++b; if (e > b && kstd::streq(w[e - 1].c_str(), "]")) --e; }
            bool t = test_expr(w, b, e);
            skipping_ = !t;
            branch_taken_ = t;
            return true;
        }
        if (kstd::streq(c0, "then")) {
            if (w.size > 1 && !skipping_) { kvec<kbuf> rest; kvec<uint8_t> rq; for (size_t i = 1; i < w.size; ++i) { kbuf b; b.append(w[i].c_str()); rest.push(b); rq.push(q[i]); } bool c = dispatch(rest, rq, r); for (size_t i = 0; i < rest.size; ++i) rest[i].release(); rest.release(); rq.release(); return c; }
            return true;
        }
        if (kstd::streq(c0, "else")) { if (!skip_nest_) skipping_ = branch_taken_; return true; }
        if (kstd::streq(c0, "fi")) { if (skip_nest_) { --skip_nest_; } else skipping_ = false; if (if_depth_) --if_depth_; return true; }
        if (skipping_) return true;
        ++r.commands;
        // atribuicao VAR=valor
        const char* eq = nullptr;
        for (const char* p = c0; *p; ++p) { if (*p == '=') { eq = p; break; } if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')) break; }
        if (eq && eq != c0 && w.size == 1) { set_var(c0, static_cast<size_t>(eq - c0), eq + 1); last_status_ = 0; return true; }
        if (kstd::streq(c0, "export") && w.size >= 2) {
            const char* a = w[1].c_str();
            const char* e2 = nullptr;
            for (const char* p = a; *p; ++p) if (*p == '=') { e2 = p; break; }
            if (e2) set_var(a, static_cast<size_t>(e2 - a), e2 + 1);
            return true;
        }
        // redirecionamento
        int redir = -1;
        bool append = false;
        size_t argc = w.size;
        for (size_t i = 1; i < w.size; ++i) if (!q[i] && (kstd::streq(w[i].c_str(), ">") || kstd::streq(w[i].c_str(), ">>"))) {
            append = w[i].size == 2;
            if (i + 1 >= w.size) { say("sh: redirecionamento sem destino\n"); last_status_ = 2; return true; }
            char leaf[64];
            int parent = fs->resolve_parent(w[i + 1].c_str(), cwd, leaf, sizeof(leaf));
            if (parent < 0) { say("sh: diretorio inexistente para "); say(w[i + 1].c_str()); say("\n"); last_status_ = 1; return true; }
            redir = fs->find_child(parent, leaf);
            if (redir < 0) redir = fs->create(parent, leaf, false, "");
            if (redir < 0) { say("sh: nao foi possivel criar "); say(w[i + 1].c_str()); say("\n"); last_status_ = 1; return true; }
            argc = i;
            break;
        }
        kbuf local;
        kbuf* saved = out;
        if (redir >= 0) out = &local;
        int st = builtin(w, argc, r);
        out = saved;
        if (redir >= 0) { fs->write_bin(redir, local.c_str(), local.size, append); }
        local.release();
        last_status_ = st;
        if (st == 1000) { r.exit_code = exit_code_; return false; }
        return true;
    }
    int skip_nest_ = 0;
    bool branch_taken_ = false;
    int exit_code_ = 0;

    int builtin(kvec<kbuf>& w, size_t argc, ShellResult& r) {
        const char* c = w[0].c_str();
        auto arg = [&](size_t i) { return w[i].c_str(); };
        if (kstd::streq(c, "echo")) {
            size_t i = 1;
            bool nl = true;
            if (i < argc && kstd::streq(arg(i), "-n")) { nl = false; ++i; }
            for (bool first = true; i < argc; ++i, first = false) { if (!first) say(" "); say(arg(i)); }
            if (nl) say("\n");
            return 0;
        }
        if (kstd::streq(c, "true") || kstd::streq(c, ":")) return 0;
        if (kstd::streq(c, "false")) return 1;
        if (kstd::streq(c, "pwd")) { char p[256]; fs->build_path(cwd, p, sizeof(p)); say(p); say("\n"); return 0; }
        if (kstd::streq(c, "cd")) { int d = argc > 1 ? resolve_or_report(arg(1)) : 0; if (d < 0) return 1; if (!fs->node(d).is_dir) { say("sh: cd: nao e diretorio\n"); return 1; } cwd = d; return 0; }
        if (kstd::streq(c, "mkdir")) {
            size_t i = 1;
            if (i < argc && kstd::streq(arg(i), "-p")) ++i;
            for (; i < argc; ++i) { int d = fs->mkdirs(cwd, arg(i)); if (d < 0) { say("mkdir: falhou: "); say(arg(i)); say("\n"); return 1; } }
            return 0;
        }
        if (kstd::streq(c, "touch")) {
            for (size_t i = 1; i < argc; ++i) { if (fs->resolve(arg(i), cwd) >= 0) continue; char leaf[64]; int p = fs->resolve_parent(arg(i), cwd, leaf, sizeof(leaf)); if (p < 0 || fs->create(p, leaf, false, "") < 0) return 1; }
            return 0;
        }
        if (kstd::streq(c, "cat")) {
            for (size_t i = 1; i < argc; ++i) { int f = resolve_or_report(arg(i)); if (f < 0) return 1; if (fs->node(f).is_dir) { say("cat: e diretorio\n"); return 1; } out->append(fs->node(f).content, fs->node(f).size_bytes); }
            return 0;
        }
        if (kstd::streq(c, "ls")) {
            int d = argc > 1 ? resolve_or_report(arg(argc - 1)) : cwd;
            if (d < 0) return 1;
            if (!fs->node(d).is_dir) { say(fs->node(d).name); say("\n"); return 0; }
            kvec<int> kids;
            fs->children_of(d, kids);
            for (size_t i = 0; i < kids.size; ++i) { say(fs->node(kids[i]).name); if (fs->node(kids[i]).is_dir) say("/"); say("\n"); }
            kids.release();
            return 0;
        }
        if (kstd::streq(c, "rm")) {
            size_t i = 1;
            bool rec = false;
            while (i < argc && arg(i)[0] == '-') { for (const char* f = arg(i); *f; ++f) if (*f == 'r' || *f == 'R') rec = true; ++i; }
            for (; i < argc; ++i) { int f = resolve_or_report(arg(i)); if (f < 0) return 1; FsError e = rec ? fs->remove_tree(f) : fs->remove(f); if (e != FsError::OK) { say("rm: falhou\n"); return 1; } }
            return 0;
        }
        if (kstd::streq(c, "cp") || kstd::streq(c, "mv")) {
            if (argc < 3) { say(c); say(": operandos insuficientes\n"); return 1; }
            int s = resolve_or_report(arg(1));
            if (s < 0 || fs->node(s).is_dir) return 1;
            int dd = fs->resolve(arg(2), cwd);
            int parent; char leaf[64];
            if (dd >= 0 && fs->node(dd).is_dir) { parent = dd; kstd::strcpy_safe(leaf, fs->node(s).name, sizeof(leaf)); }
            else { parent = fs->resolve_parent(arg(2), cwd, leaf, sizeof(leaf)); if (parent < 0) return 1; }
            int t = fs->find_child(parent, leaf);
            if (t < 0) t = fs->create(parent, leaf, false, "");
            if (t < 0) return 1;
            fs->write_bin(t, fs->node(s).content, fs->node(s).size_bytes, false);
            if (c[0] == 'm') fs->remove(s);
            return 0;
        }
        if (kstd::streq(c, "exit")) { int64_t v = 0; if (argc > 1) kstd::parse_i64(arg(1), v); exit_code_ = static_cast<int>(v); return 1000; }
        if (kstd::streq(c, "sh") || kstd::streq(c, "bash") || kstd::streq(c, "python") || kstd::streq(c, "python3") || kstd::streq(c, "node") || (c[0] == '.' && c[1] == '/')) {
            const char* script = c[0] == '.' ? c : (argc > 1 ? arg(1) : nullptr);
            if (!script) { say(c); say(": script esperado\n"); return 2; }
            if (!sub) { say("sh: sem interpretador para "); say(script); say("\n"); return 127; }
            ++r.commands;
            return sub(sub_ctx, c[0] == '.' ? "auto" : c, script, cwd, *out);
        }
        say("sh: comando nao encontrado: ");
        say(c);
        say("\n");
        return 127;
    }
};
} // namespace forge

