#pragma once
#include "compositor.hpp"
#include "shell.hpp"
#include "apps.hpp"

// GiraStudio — IDE nativa do GiraOS Elite. Um unico motor de edicao com seis
// perfis de fluxo de trabalho (Android Studio, Visual Studio, Xcode, IntelliJ
// IDEA, PyCharm e Cursor): arvore do projeto, abas, editor com numeros de
// linha, indentacao inteligente, selecao, area de transferencia, desfazer,
// buscar/substituir, realce de sintaxe (C, C++, Python, Java, Kotlin, Swift,
// JavaScript, Markdown, JSON, shell), assistente local de analise estatica
// (indice de simbolos, autocompletar, ir para definicao, renomear, verificacao
// de sintaxe real pelos front-ends do GiraForge), painel de saida/problemas,
// terminal integrado (GiraShell) e o botao "Compilar e Executar".
namespace ide {

enum class Profile : uint8_t { ANDROID_STUDIO, VISUAL_STUDIO, XCODE, INTELLIJ, PYCHARM, CURSOR, COUNT };

struct ProfileInfo {
    const char* name;
    const char* tree_title;
    const char* output_title;
    const char* run_label;
    Color accent;
    bool assistant_default;
    const char* run_native_hint; // tipo de binario que o perfil executa via GiraCompat
};

inline const ProfileInfo& profile_info(Profile p) {
    static const ProfileInfo P[] = {
        {"Móvel", "Project", "Logcat", "Run 'app'", {61, 220, 132, 255}, false, "APK/DEX (Dalvik)"},
        {"Desktop", "Gerenciador de Soluções", "Saída", "Iniciar depuração", {164, 120, 255, 255}, false, "PE32+ .exe (Win32)"},
        {"Sistemas", "Navegador", "Console", "Build and Run", {40, 150, 255, 255}, false, "Mach-O (Darwin)"},
        {"JVM", "Project", "Run", "Run", {255, 110, 80, 255}, false, "DEX / ELF"},
        {"PyCharm", "Project", "Run", "Run 'main'", {33, 215, 137, 255}, false, "Python"},
        {"Cursor", "Explorer", "Output", "Run", {200, 200, 210, 255}, true, "qualquer"},
    };
    return P[static_cast<int>(p) % 6];
}

enum class Lang : uint8_t { PLAIN, C, CPP, PYTHON, JAVA, KOTLIN, SWIFT, JS, MARKDOWN, JSON, SHELL };

inline Lang lang_of(const char* name) {
    using forge::detail_f::ends_with;
    if (ends_with(name, ".c") || ends_with(name, ".h")) return Lang::C;
    if (ends_with(name, ".cpp") || ends_with(name, ".hpp") || ends_with(name, ".cc") || ends_with(name, ".cxx") || ends_with(name, ".hh")) return Lang::CPP;
    if (ends_with(name, ".py")) return Lang::PYTHON;
    if (ends_with(name, ".java")) return Lang::JAVA;
    if (ends_with(name, ".kt") || ends_with(name, ".kts")) return Lang::KOTLIN;
    if (ends_with(name, ".swift")) return Lang::SWIFT;
    if (ends_with(name, ".js") || ends_with(name, ".mjs") || ends_with(name, ".ts")) return Lang::JS;
    if (ends_with(name, ".md") || ends_with(name, ".markdown")) return Lang::MARKDOWN;
    if (ends_with(name, ".json")) return Lang::JSON;
    if (ends_with(name, ".sh") || kstd::streq(name, "Makefile") || kstd::streq(name, "CMakeLists.txt")) return Lang::SHELL;
    return Lang::PLAIN;
}
inline const char* lang_name(Lang l) {
    static const char* N[] = {"Texto", "C", "C++", "Python", "Java", "Kotlin", "Swift", "JavaScript", "Markdown", "JSON", "Shell"};
    return N[static_cast<int>(l)];
}

// ------------------------------------------------------------------ realce de sintaxe
enum class Tk : uint8_t { TEXT, KEYWORD, TYPE, STRING, NUMBER, COMMENT, PREPROC, FUNC, HEADING, KEY, PUNCT };

struct Highlighter {
    static bool in_list(const char* w, size_t n, const char* const* list) {
        for (; *list; ++list) if (kstd::strlen(*list) == n && !memcmp(*list, w, n)) return true;
        return false;
    }
    static const char* const* keywords(Lang l) {
        static const char* const C_KW[] = {"if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return", "goto", "sizeof", "typedef", "struct", "union", "enum", "static", "extern", "const", "volatile", "inline", "register", "class", "public", "private", "protected", "namespace", "using", "template", "typename", "new", "delete", "this", "virtual", "override", "true", "false", "nullptr", "NULL", "auto", "constexpr", "operator", nullptr};
        static const char* const PY_KW[] = {"def", "class", "if", "elif", "else", "for", "while", "in", "not", "and", "or", "is", "return", "import", "from", "as", "pass", "break", "continue", "lambda", "None", "True", "False", "try", "except", "finally", "raise", "with", "yield", "global", "nonlocal", "assert", "del", "async", "await", nullptr};
        static const char* const JAVA_KW[] = {"class", "interface", "extends", "implements", "public", "private", "protected", "static", "final", "void", "new", "return", "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "package", "import", "this", "super", "null", "true", "false", "try", "catch", "finally", "throw", "throws", "abstract", "enum", nullptr};
        static const char* const KT_KW[] = {"fun", "val", "var", "class", "object", "interface", "if", "else", "when", "for", "while", "return", "package", "import", "override", "open", "private", "public", "internal", "data", "null", "true", "false", "this", "super", "is", "in", "as", "companion", "init", "lateinit", nullptr};
        static const char* const SW_KW[] = {"func", "let", "var", "class", "struct", "enum", "protocol", "extension", "if", "else", "guard", "for", "in", "while", "return", "import", "self", "nil", "true", "false", "init", "switch", "case", "default", "private", "public", "static", "override", "some", nullptr};
        static const char* const JS_KW[] = {"function", "const", "let", "var", "class", "extends", "new", "return", "if", "else", "for", "while", "do", "of", "in", "switch", "case", "default", "break", "continue", "this", "super", "null", "undefined", "true", "false", "typeof", "instanceof", "import", "export", "from", "async", "await", "try", "catch", "throw", "get", "set", "static", nullptr};
        static const char* const SH_KW[] = {"if", "then", "else", "fi", "for", "do", "done", "while", "case", "esac", "echo", "export", "function", "in", "return", "set", "add_executable", "project", "cmake_minimum_required", "target_link_libraries", nullptr};
        switch (l) {
            case Lang::C: case Lang::CPP: return C_KW;
            case Lang::PYTHON: return PY_KW;
            case Lang::JAVA: return JAVA_KW;
            case Lang::KOTLIN: return KT_KW;
            case Lang::SWIFT: return SW_KW;
            case Lang::JS: return JS_KW;
            case Lang::SHELL: return SH_KW;
            default: { static const char* const NONE[] = {nullptr}; return NONE; }
        }
    }
    static const char* const* types(Lang l) {
        static const char* const C_T[] = {"int", "char", "void", "long", "short", "unsigned", "signed", "float", "double", "bool", "size_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t", "FILE", "std", "string", "vector", nullptr};
        static const char* const J_T[] = {"int", "long", "boolean", "char", "byte", "double", "float", "short", "String", "Object", "Integer", "List", "Map", "Int", "Long", "Boolean", "Unit", "Any", "Double", "Float", nullptr};
        static const char* const S_T[] = {"Int", "String", "Double", "Bool", "Float", "Void", "Character", "Array", "Dictionary", "Optional", nullptr};
        static const char* const P_T[] = {"int", "str", "float", "list", "dict", "set", "tuple", "bool", "len", "range", "print", "self", "object", "sorted", "sum", "min", "max", "open", "isinstance", "super", nullptr};
        static const char* const JS_T[] = {"console", "Math", "JSON", "Object", "Array", "String", "Number", "Promise", "require", "module", "exports", "process", nullptr};
        switch (l) {
            case Lang::C: case Lang::CPP: return C_T;
            case Lang::JAVA: case Lang::KOTLIN: return J_T;
            case Lang::SWIFT: return S_T;
            case Lang::PYTHON: return P_T;
            case Lang::JS: return JS_T;
            default: { static const char* const NONE[] = {nullptr}; return NONE; }
        }
    }

    // estado entre linhas: 0 normal, 1 comentario de bloco, 2 string ''' , 3 string """ , 4 cerca de codigo md
    // callback: emit(inicio, fim, Tk)
    template <typename F>
    static int line(Lang l, const char* s, size_t n, int state, F&& emit) {
        size_t i = 0;
        if (l == Lang::MARKDOWN) {
            size_t t = 0;
            while (t < n && s[t] == ' ') ++t;
            if (n - t >= 3 && s[t] == '`' && s[t + 1] == '`' && s[t + 2] == '`') { emit(0, n, Tk::PREPROC); return state == 4 ? 0 : 4; }
            if (state == 4) { emit(0, n, Tk::STRING); return 4; }
            if (t < n && s[t] == '#') { emit(0, n, Tk::HEADING); return 0; }
            if (t + 1 < n && (s[t] == '-' || s[t] == '*' || s[t] == '+') && s[t + 1] == ' ') { emit(t, t + 1, Tk::KEYWORD); i = t + 1; }
            else if (t < n && s[t] == '>') { emit(0, n, Tk::COMMENT); return 0; }
            size_t start = i;
            while (i < n) {
                if (s[i] == '`') { if (i > start) emit(start, i, Tk::TEXT); size_t j = i + 1; while (j < n && s[j] != '`') ++j; emit(i, j < n ? j + 1 : n, Tk::STRING); i = j < n ? j + 1 : n; start = i; continue; }
                if (i + 1 < n && s[i] == '*' && s[i + 1] == '*') { if (i > start) emit(start, i, Tk::TEXT); size_t j = i + 2; while (j + 1 < n && !(s[j] == '*' && s[j + 1] == '*')) ++j; size_t e = j + 1 < n ? j + 2 : n; emit(i, e, Tk::TYPE); i = e; start = i; continue; }
                if (s[i] == '[') { if (i > start) emit(start, i, Tk::TEXT); size_t j = i; while (j < n && s[j] != ')') ++j; emit(i, j < n ? j + 1 : n, Tk::FUNC); i = j < n ? j + 1 : n; start = i; continue; }
                ++i;
            }
            if (i > start) emit(start, i, Tk::TEXT);
            return 0;
        }
        const char* const* kw = keywords(l);
        const char* const* ty = types(l);
        bool c_like = l == Lang::C || l == Lang::CPP || l == Lang::JAVA || l == Lang::KOTLIN || l == Lang::SWIFT || l == Lang::JS || l == Lang::JSON;
        bool hash_comment = l == Lang::PYTHON || l == Lang::SHELL;
        // continua estados multi-linha
        if (state == 1) {
            size_t j = 0;
            while (j + 1 < n && !(s[j] == '*' && s[j + 1] == '/')) ++j;
            if (j + 1 >= n) { emit(0, n, Tk::COMMENT); return 1; }
            emit(0, j + 2, Tk::COMMENT);
            i = j + 2;
            state = 0;
        } else if (state == 2 || state == 3) {
            char q = state == 2 ? '\'' : '"';
            size_t j = 0;
            while (j + 2 < n && !(s[j] == q && s[j + 1] == q && s[j + 2] == q)) ++j;
            if (j + 2 >= n) { emit(0, n, Tk::STRING); return state; }
            emit(0, j + 3, Tk::STRING);
            i = j + 3;
            state = 0;
        }
        size_t first = 0;
        while (first < n && (s[first] == ' ' || s[first] == '\t')) ++first;
        if ((l == Lang::C || l == Lang::CPP) && first < n && s[first] == '#' && i == 0) {
            // diretiva: realca ate o fim (strings incluidas)
            size_t j = first + 1;
            while (j < n && ((s[j] >= 'a' && s[j] <= 'z'))) ++j;
            emit(0, j, Tk::PREPROC);
            bool include = j - first == 8 && !memcmp(s + first, "#include", 8);
            if (include) { if (j < n) emit(j, n, Tk::STRING); return 0; }
            i = j; // #define/#if...: o resto e codigo
        }
        while (i < n) {
            char c = s[i];
            if (c_like && c == '/' && i + 1 < n && s[i + 1] == '/') { emit(i, n, Tk::COMMENT); return 0; }
            if (c_like && c == '/' && i + 1 < n && s[i + 1] == '*') {
                size_t j = i + 2;
                while (j + 1 < n && !(s[j] == '*' && s[j + 1] == '/')) ++j;
                if (j + 1 >= n) { emit(i, n, Tk::COMMENT); return 1; }
                emit(i, j + 2, Tk::COMMENT);
                i = j + 2;
                continue;
            }
            if (hash_comment && c == '#' && !(l == Lang::SHELL && i > 0 && s[i - 1] == '$')) { emit(i, n, Tk::COMMENT); return 0; }
            if (l == Lang::PYTHON && (c == '\'' || c == '"') && i + 2 < n && s[i + 1] == c && s[i + 2] == c) {
                size_t j = i + 3;
                while (j + 2 < n && !(s[j] == c && s[j + 1] == c && s[j + 2] == c)) ++j;
                if (j + 2 >= n) { emit(i, n, Tk::STRING); return c == '\'' ? 2 : 3; }
                emit(i, j + 3, Tk::STRING);
                i = j + 3;
                continue;
            }
            if (c == '"' || c == '\'' || (c == '`' && l == Lang::JS)) {
                size_t j = i + 1;
                while (j < n && s[j] != c) { if (s[j] == '\\') ++j; ++j; }
                size_t e = j < n ? j + 1 : n;
                // JSON: string seguida de ':' e chave
                bool key = false;
                if (l == Lang::JSON) { size_t k = e; while (k < n && s[k] == ' ') ++k; key = k < n && s[k] == ':'; }
                emit(i, e, key ? Tk::KEY : Tk::STRING);
                i = e;
                continue;
            }
            if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '9')) {
                size_t j = i;
                while (j < n && ((s[j] >= '0' && s[j] <= '9') || (s[j] >= 'a' && s[j] <= 'f') || (s[j] >= 'A' && s[j] <= 'F') || s[j] == 'x' || s[j] == 'X' || s[j] == '.' || s[j] == '_' || s[j] == 'L' || s[j] == 'u' || s[j] == 'U')) ++j;
                emit(i, j, Tk::NUMBER);
                i = j;
                continue;
            }
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '@' || c == '$') {
                size_t j = i + 1;
                while (j < n && ((s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z') || (s[j] >= '0' && s[j] <= '9') || s[j] == '_')) ++j;
                Tk k = Tk::TEXT;
                if (c == '@') k = Tk::PREPROC;
                else if (l == Lang::JSON) k = (in_list(s + i, j - i, kw) || (j - i == 4 && (!memcmp(s + i, "true", 4) || !memcmp(s + i, "null", 4))) || (j - i == 5 && !memcmp(s + i, "false", 5))) ? Tk::KEYWORD : Tk::TEXT;
                else if (in_list(s + i, j - i, kw)) k = Tk::KEYWORD;
                else if (in_list(s + i, j - i, ty)) k = Tk::TYPE;
                else if (c >= 'A' && c <= 'Z' && (l == Lang::JAVA || l == Lang::KOTLIN || l == Lang::SWIFT || l == Lang::CPP)) k = Tk::TYPE;
                else { size_t q = j; while (q < n && s[q] == ' ') ++q; if (q < n && s[q] == '(') k = Tk::FUNC; }
                emit(i, j, k);
                i = j;
                continue;
            }
            size_t j = i + 1;
            emit(i, j, Tk::PUNCT);
            i = j;
        }
        return 0;
    }
};

// ------------------------------------------------------------------ simbolos (assistente local)
struct Symbol { char name[48]; char kind[12]; int node; int line; };

inline bool contains(const char* h, const char* n) { for (; *h; ++h) { size_t i = 0; while (n[i] && h[i] == n[i]) ++i; if (!n[i]) return true; } return false; }
inline bool ident_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

inline void index_file(OmniFS& fs, int node, kvec<Symbol>& out) {
    const OmniNode& nd = fs.node(node);
    Lang l = lang_of(nd.name);
    if (l == Lang::PLAIN || l == Lang::MARKDOWN || l == Lang::JSON) return;
    const char* s = nd.content;
    const char* e = s + nd.size_bytes;
    int line = 0;
    while (s < e) {
        const char* b = s;
        while (s < e && *s != '\n') ++s;
        const char* le = s;
        if (s < e) ++s;
        ++line;
        const char* t = b;
        while (t < le && (*t == ' ' || *t == '\t')) ++t;
        auto take = [&](const char* p, const char* kind) {
            while (p < le && *p == ' ') ++p;
            const char* q = p;
            while (q < le && ident_char(*q)) ++q;
            if (q == p || q - p > 46) return;
            Symbol sym{};
            memcpy(sym.name, p, static_cast<size_t>(q - p));
            kstd::strcpy_safe(sym.kind, kind, sizeof(sym.kind));
            sym.node = node;
            sym.line = line;
            out.push(sym);
        };
        auto starts = [&](const char* w) { size_t n = kstd::strlen(w); return static_cast<size_t>(le - t) > n && !memcmp(t, w, n); };
        switch (l) {
            case Lang::PYTHON:
                if (starts("def ")) take(t + 4, "funcao");
                else if (starts("class ")) take(t + 6, "classe");
                else if (t == b && ident_char(*t)) { const char* q = t; while (q < le && ident_char(*q)) ++q; const char* r = q; while (r < le && *r == ' ') ++r; if (r < le && *r == '=' && (r + 1 >= le || r[1] != '=')) take(t, "variavel"); }
                break;
            case Lang::JS:
                if (starts("function ")) take(t + 9, "funcao");
                else if (starts("class ")) take(t + 6, "classe");
                else if (starts("const ") || starts("let ") || starts("var ")) { const char* p = t; while (*p != ' ') ++p; if (p + 1 < le && p[1] != '{' && p[1] != '[') take(p, "variavel"); }
                else if (t != b && ident_char(*t)) { const char* q = t; while (q < le && ident_char(*q)) ++q; if (q < le && *q == '(' && le[-1] == '{' && !(q - t == 2 && !memcmp(t, "if", 2)) && !(q - t == 3 && !memcmp(t, "for", 3)) && !(q - t == 5 && !memcmp(t, "while", 5))) take(t, "metodo"); }
                break;
            case Lang::KOTLIN: case Lang::SWIFT:
                if (starts("fun ")) take(t + 4, "funcao");
                else if (starts("func ")) take(t + 5, "funcao");
                else {
                    static const char* const TK2[] = {"data class ", "class ", "struct ", "object ", "interface ", "enum ", "protocol "};
                    for (const char* kw2 : TK2) if (starts(kw2)) { take(t + kstd::strlen(kw2), "tipo"); break; }
                }
                break;
            case Lang::C: case Lang::CPP: case Lang::JAVA: {
                if (starts("#define ")) { take(t + 8, "macro"); break; }
                if (starts("struct ") || starts("class ") || starts("enum ") || starts("interface ") || starts("public class ")) {
                    const char* p = t;
                    if (starts("public class ")) p += 13; else { while (*p != ' ') ++p; }
                    const char* q = p; while (q < le && *q == ' ') ++q; const char* r = q; while (r < le && ident_char(*r)) ++r;
                    if (r < le && (*r == ' ' || *r == '{') ) take(p, "tipo");
                    break;
                }
                if (le > t && le[-1] == ';') break; // prototipo/declaracao
                // tipo nome( ... ) {   — definicao de funcao/metodo
                const char* par = t;
                while (par < le && *par != '(') ++par;
                if (par >= le || par == t) break;
                const char* ne = par;
                while (ne > t && ne[-1] == ' ') --ne;
                const char* nb = ne;
                while (nb > t && ident_char(nb[-1])) --nb;
                if (nb == ne || nb == t) break; // precisa de tipo antes do nome
                size_t nl = static_cast<size_t>(ne - nb);
                if ((nl == 2 && !memcmp(nb, "if", 2)) || (nl == 3 && !memcmp(nb, "for", 3)) || (nl == 5 && !memcmp(nb, "while", 5)) || (nl == 6 && (!memcmp(nb, "switch", 6) || !memcmp(nb, "return", 6))) || (nl == 6 && !memcmp(nb, "sizeof", 6))) break;
                take(nb, l == Lang::JAVA && t != b ? "metodo" : "funcao");
                break;
            }
            default: break;
        }
    }
}

// ------------------------------------------------------------------ abas
struct Tab {
    int node = -1;
    kbuf text{};
    size_t cursor = 0;
    int64_t anchor = -1;      // inicio da selecao (-1: sem selecao)
    int32_t top = 0;          // primeira linha visivel
    int32_t left = 0;         // primeira coluna visivel
    bool dirty = false;
    Lang lang = Lang::PLAIN;
    kvec<uint32_t> lines{};   // offsets de inicio de linha
    kvec<uint8_t> states{};   // estado do realce no inicio de cada linha
    bool layout_dirty = true;
    struct Undo { kbuf text{}; size_t cursor = 0; };
    Undo undo[24]{};
    int undo_count = 0;
    int undo_kind = 0;        // agrupa digitacao continua
    Undo redo[24]{};
    int redo_count = 0;
    void release() {
        text.release(); lines.release(); states.release();
        for (int i = 0; i < undo_count; ++i) undo[i].text.release();
        for (int i = 0; i < redo_count; ++i) redo[i].text.release();
        undo_count = 0;
        redo_count = 0;
    }
};

enum class Focus : uint8_t { EDITOR, TREE, TERMINAL, FIND, REPLACE, RENAME, ASK, GOTO };
enum class Bottom : uint8_t { OUTPUT, PROBLEMS, TERMINAL };
enum class H : uint8_t { NONE, PROFILE, SAVE, RUN, CHECK, ASSIST, TREE_ROW, TAB, TAB_CLOSE, EDITOR, BOTTOM_TAB, BOTTOM, PROBLEM, ASSIST_ITEM, COMPLETE_ITEM, NEWFILE };

struct Problem { char file[64]; int node; int line; char msg[160]; bool error; };

class Studio {
public:
    static constexpr int MAX_TABS = 12;

    void init(const ShellContext& ctx) {
        ctx_ = ctx;
        fs_ = ctx.fs;
        term_con_.clear();
        term_.init(ctx, &term_con_);
        out_con_.clear();
        out_con_.line("GiraStudio pronto. F5 compila e executa · Ctrl+S salva · Ctrl+G ir p/ linha · Ctrl+Y refaz", Tone::ACCENT);
        workspace_ = fs_->resolve("/disco/repos", OmniFS::ROOT);
        if (workspace_ < 0) workspace_ = fs_->resolve("/usuarios/admin", OmniFS::ROOT);
        if (workspace_ < 0) workspace_ = OmniFS::ROOT;
        set_profile(Profile::VISUAL_STUDIO);
    }

    // ------------------------------------------------------------ API publica
    void set_profile(Profile p) { profile_ = p; assistant_ = profile_info(p).assistant_default || assistant_; }
    Profile profile() const { return profile_; }
    void cycle_profile() { set_profile(static_cast<Profile>((static_cast<int>(profile_) + 1) % static_cast<int>(Profile::COUNT))); }
    // [INTEGRACAO v2.2 / P-01] Devolve true quando ao menos uma aba ficou
    // aberta. Antes era void e falhava em SILENCIO quando o diretorio nao
    // existia, nao era um projeto analisavel ou nao tinha arquivo legivel:
    // o chamador assumia active_tab() != nullptr e o UBSan abortava o
    // simulador (host_sim.cpp:1169, "member access within null pointer of
    // type 'const struct Tab'"). O teste (e qualquer chamador) deve verificar
    // o retorno — ou active_tab() — antes de dereferenciar a aba.
    bool open_workspace(int dir) {
        if (!fs_ || !fs_->is_valid(dir)) return false;
        if (!fs_->node(dir).is_dir) { bool ok = open_file(dir); workspace_ = fs_->node(dir).parent_idx; return ok; }
        workspace_ = dir;
        expanded_.clear();
        expanded_.push(dir);
        term_.set_cwd(dir);
        reindex();
        char l[160] = "Workspace: ";
        char p[128];
        fs_->build_path(dir, p, sizeof(p));
        kstd::strcat_safe(l, p, sizeof(l));
        out_con_.line(l, Tone::ACCENT);
        // abre o ponto de entrada do projeto, se houver
        bool opened = false;
        forge::Project pr;
        forge::Analyzer an(*fs_);
        if (an.analyze(dir, pr)) {
            if (pr.entry_node >= 0) opened = open_file(pr.entry_node);
            else if (pr.sources.size) opened = open_file(pr.sources[0]);
            char m[160] = "Projeto detectado: ";
            kstd::strcat_safe(m, forge::kind_name(pr.kind), sizeof(m));
            kstd::strcat_safe(m, " via ", sizeof(m));
            kstd::strcat_safe(m, pr.manifest, sizeof(m));
            out_con_.line(m, Tone::OK);
        }
        pr.release();
        // Diretorio sem projeto analisavel: abre o primeiro arquivo legivel
        // em vez de deixar o usuario (e o teste) sem nenhuma aba.
        if (!opened) opened = open_first_file(dir);
        if (!opened) out_con_.line("Workspace vazio: nenhum arquivo para abrir", Tone::WARN);
        return opened;
    }
    // Fallback do open_workspace: primeiro arquivo de codigo do diretorio
    // (ou o primeiro arquivo qualquer). false quando nao ha nenhum arquivo.
    bool open_first_file(int dir) {
        if (!fs_ || !fs_->is_valid(dir)) return false;
        kvec<int> kids;
        fs_->children_of(dir, kids);
        int fallback = -1;
        for (size_t i = 0; i < kids.size; ++i) {
            const OmniNode& k = fs_->node(kids[i]);
            if (k.is_dir) continue;
            if (fallback < 0) fallback = kids[i];
            if (lang_of(k.name) != Lang::PLAIN) { fallback = kids[i]; break; }
        }
        kids.release();
        return fallback >= 0 && open_file(fallback);
    }
    int workspace() const { return workspace_; }
    bool open_file(int node) {
        if (!fs_->is_valid(node) || fs_->node(node).is_dir) return false;
        for (int i = 0; i < ntabs_; ++i) if (tabs_[i].node == node) { active_ = i; return true; }
        if (ntabs_ >= MAX_TABS) close_tab(0);
        Tab& t = tabs_[ntabs_];
        t = Tab();
        t.node = node;
        const OmniNode& n = fs_->node(node);
        t.text.append(n.content, n.size_bytes);
        t.lang = lang_of(n.name);
        t.layout_dirty = true;
        active_ = ntabs_++;
        focus_ = Focus::EDITOR;
        return true;
    }
    int tab_count() const { return ntabs_; }
    const Tab* active_tab() const { return active_ >= 0 && active_ < ntabs_ ? &tabs_[active_] : nullptr; }
    Console& output() { return out_con_; }
    const kvec<Problem>& problems() const { return problems_; }
    const kvec<Symbol>& symbols() const { return symbols_; }
    bool last_run_ok() const { return last_run_ok_; }

    // ------------------------------------------------------------ entrada
    bool handle_key(const InputEvent& ev) {
        if (ev.type != InputEvent::Type::KEY) return false;
        bool ctrl = (ev.mods & Mod::CTRL) != 0;
        bool shift = (ev.mods & Mod::SHIFT) != 0;
        if (ev.key == Key::F5) { build_and_run(); return true; }
        if (ev.key == Key::F7 && ctrl) { check_current(); return true; }
        if (ev.key == Key::F12) { goto_definition(); return true; }
        if (ev.key == Key::F2 && focus_ == Focus::EDITOR) { begin_rename(); return true; }
        if (ctrl && ev.key == Key::CHAR) {
            uint32_t k = (ev.cp >= 'A' && ev.cp <= 'Z') ? (ev.cp | 0x20) : ev.cp;
            switch (k) {
                case 's': save_all(); return true;
                case 'b': build_only(); return true;
                case 'f': begin_find(false); return true;
                case 'h': begin_find(true); return true;
                case 'p': cycle_profile(); return true;
                case 'j': assistant_ = !assistant_; return true;
                case '1': focus_ = Focus::TREE; return true;
                case '2': focus_ = Focus::EDITOR; return true;
                case '3': case '`': focus_ = Focus::TERMINAL; bottom_ = Bottom::TERMINAL; return true;
                case 'k': if (shift || true) { begin_ask(); return true; } break;
                default: break;
            }
        }
        switch (focus_) {
            case Focus::TERMINAL:
                if (ev.key == Key::ESC) { focus_ = Focus::EDITOR; return true; }
                term_.handle_key(ev);
                return true;
            case Focus::TREE: return tree_key(ev);
            case Focus::FIND: case Focus::REPLACE: case Focus::RENAME: case Focus::ASK: case Focus::GOTO: return input_key(ev);
            default: return editor_key(ev);
        }
    }

    // clique dentro do corpo da janela (coordenadas de tela)
    void click(int32_t x, int32_t y, uint64_t now_ms) {
        for (int i = nhot_ - 1; i >= 0; --i) {
            if (!hot_[i].r.contains(x, y)) continue;
            HotIde h = hot_[i];
            switch (h.kind) {
                case H::PROFILE: cycle_profile(); return;
                case H::SAVE: save_all(); return;
                case H::RUN: build_and_run(); return;
                case H::CHECK: check_current(); return;
                case H::ASSIST: assistant_ = !assistant_; return;
                case H::NEWFILE: new_file(); return;
                case H::TREE_ROW: {
                    focus_ = Focus::TREE;
                    tree_sel_ = h.arg;
                    if (fs_->node(h.arg).is_dir) toggle_expand(h.arg);
                    else open_file(h.arg);
                    return;
                }
                case H::TAB: active_ = h.arg; focus_ = Focus::EDITOR; return;
                case H::TAB_CLOSE: close_tab(h.arg); return;
                case H::BOTTOM_TAB: bottom_ = static_cast<Bottom>(h.arg); if (bottom_ == Bottom::TERMINAL) focus_ = Focus::TERMINAL; return;
                case H::BOTTOM: if (bottom_ == Bottom::TERMINAL) focus_ = Focus::TERMINAL; return;
                case H::PROBLEM: jump_to_problem(h.arg); return;
                case H::ASSIST_ITEM: if (h.arg >= 0 && static_cast<size_t>(h.arg) < symbols_.size) jump_to(symbols_[static_cast<size_t>(h.arg)].node, symbols_[static_cast<size_t>(h.arg)].line); return;
                case H::COMPLETE_ITEM: complete_sel_ = h.arg; accept_completion(); return;
                case H::EDITOR: {
                    focus_ = Focus::EDITOR;
                    Tab* t = cur();
                    if (!t) return;
                    layout(*t);
                    int32_t line = t->top + (y - h.r.y) / lh_;
                    int32_t col = t->left + (x - h.r.x + cw_ / 2) / cw_;
                    if (line >= static_cast<int32_t>(t->lines.size)) line = static_cast<int32_t>(t->lines.size) - 1;
                    if (line < 0) line = 0;
                    t->cursor = offset_at(*t, line, col);
                    bool dbl = now_ms - last_click_ms_ < 400 && last_click_off_ == t->cursor;
                    last_click_ms_ = now_ms;
                    last_click_off_ = t->cursor;
                    if (dbl) select_word(*t); else t->anchor = -1;
                    completing_ = false;
                    return;
                }
                default: return;
            }
        }
    }

    // ------------------------------------------------------------ acoes
    void save_all() {
        int saved = 0;
        for (int i = 0; i < ntabs_; ++i) {
            Tab& t = tabs_[i];
            if (!t.dirty) continue;
            if (fs_->write_bin(t.node, t.text.c_str(), t.text.size, false) == FsError::OK) { t.dirty = false; ++saved; }
            else out_con_.line("falha ao salvar (arquivo protegido?)", Tone::ERR);
        }
        char l[64] = "salvo(s): ";
        kstd::cat_u64(l, static_cast<uint64_t>(saved), sizeof(l));
        kstd::strcat_safe(l, " arquivo(s)", sizeof(l));
        status(l);
        if (saved) reindex();
    }

    // "Compilar e Executar": salva, analisa (GiraForge), compila/empacota em .gapp e executa
    void build_and_run() {
        save_all();
        out_con_.clear();
        bottom_ = Bottom::OUTPUT;
        const ProfileInfo& pi = profile_info(profile_);
        char h[160] = "== ";
        kstd::strcat_safe(h, pi.run_label, sizeof(h));
        kstd::strcat_safe(h, " — perfil ", sizeof(h));
        kstd::strcat_safe(h, pi.name, sizeof(h));
        kstd::strcat_safe(h, " ==", sizeof(h));
        out_con_.line(h, Tone::ACCENT);
        problems_.clear();
        // binarios estrangeiros que o perfil executa diretamente (APK/DEX, .exe, Mach-O)
        int native = find_native_for_profile();
        if (native >= 0) {
            last_run_ok_ = apps::run_node(*fs_, native, out_con_);
            status(last_run_ok_ ? "execucao concluida" : "execucao falhou");
            return;
        }
        int app = -1;
        if (!apps::build_dir(*fs_, workspace_, out_con_, &app)) {
            collect_problems_from_output();
            if (problems_.size) bottom_ = Bottom::PROBLEMS;
            last_run_ok_ = false;
            status("build falhou");
            return;
        }
        const OmniNode& an = fs_->node(app);
        forge::RunResult R = forge::run_gapp(*fs_, reinterpret_cast<const uint8_t*>(an.content), an.size_bytes);
        apps::report_run(out_con_, an.name, R.engine, R.ok, R.exit_code, R.instructions, R.out, &R.err);
        last_run_ok_ = R.ok;
        if (!R.ok) collect_problems_from(R.err.c_str());
        R.release();
        status(last_run_ok_ ? "compilado e executado" : "execucao com erros");
    }

    void build_only() {
        save_all();
        out_con_.clear();
        bottom_ = Bottom::OUTPUT;
        problems_.clear();
        bool ok = apps::build_dir(*fs_, workspace_, out_con_);
        if (!ok) { collect_problems_from_output(); if (problems_.size) bottom_ = Bottom::PROBLEMS; }
        status(ok ? "build concluido (.gapp em /apps)" : "build falhou");
    }

    // verificacao real de sintaxe usando os front-ends do GiraForge + analise estatica
    void check_current() {
        Tab* t = cur();
        problems_.clear();
        if (!t) return;
        const OmniNode& n = fs_->node(t->node);
        if (t->lang == Lang::PYTHON || t->lang == Lang::JS) {
            forge::Vm vm;
            vm.lang = t->lang == Lang::PYTHON ? forge::Lang::PYTHON : forge::Lang::JS;
            kvec<forge::Token> toks;
            forge::Lexer lx;
            const char* e = nullptr;
            int el = 0;
            kbuf src;
            src.append(t->text.c_str(), t->text.size);
            src.push('\n');
            if (!lx.run(src.c_str(), vm.lang, toks, e, el)) add_problem(t->node, el, e, true);
            else {
                forge::Parser ps;
                ps.lang = vm.lang;
                ps.pool = &vm.nodes_;
                if (!ps.parse_module(toks)) add_problem(t->node, ps.err_line, ps.err, true);
            }
            toks.release();
            src.release();
            vm.release();
        } else if (t->lang == Lang::C || t->lang == Lang::CPP) {
            // compila o arquivo atual com o GiraForge CC (unidade isolada; sem gerar binario)
            kvec<int> one;
            if (forge::detail_f::is_c_source(n.name)) {
                save_tab(*t);
                one.push(t->node);
                forge::cc::CompileResult C = forge::cc::compile_project(*fs_, n.parent_idx, one, false, false);
                if (!C.ok && !contains(C.error, "funcao 'main'") && !contains(C.error, "referencia indefinida")) collect_problems_from(C.error);
                C.release();
            }
            one.release();
        }
        static_analysis(*t);
        bottom_ = Bottom::PROBLEMS;
        char l[64] = "verificacao: ";
        kstd::cat_u64(l, problems_.size, sizeof(l));
        kstd::strcat_safe(l, " ocorrencia(s)", sizeof(l));
        status(l);
    }

    // ------------------------------------------------------------ desenho
    // v1.2: visual do sistema (tema claro/escuro, Inter na interface, JetBrains
    // Mono no codigo com a grade medida pela propria fonte). Antes a grade era
    // fixa em 9 px por caractere e a fonte avancava ~7 px: abria um vao depois
    // de cada token realcado.
    int32_t cell_width() const { return cw_; }      // grade do editor (testes)
    int32_t ui_scale() const { return s_; }
    void render(Compositor& g, Rect b, bool focused, const Theme& th, int32_t s) {
        g_ = &g; s_ = s; th_ = &th;
        cw_ = kstd::max_i32(1, g.mono_advance(code_font()));
        lh_ = 19 * s;
        nhot_ = 0;
        const ProfileInfo& pi = profile_info(profile_);
        Color acc = th.accent;
        focused_ = focused;
        g.fill_rect(b, th.window);
        // barra de ferramentas
        Rect tb = {b.x, b.y, b.w, 40 * s};
        g.fill_rect(tb, th.window_alt);
        g.hline(tb.x, tb.right(), tb.bottom() - 1, th.divider);
        int32_t x = tb.x + 10 * s;
        {
            Font f = ui_font(13, Weight::MEDIUM);
            int32_t w = 30 * s + g.text_width(pi.name, f) + 22 * s;
            Rect r = {x, tb.y + 7 * s, w, tb.h - 14 * s};
            g.fill_round(r, 13 * s, th.input);
            g.fill_round({r.x + 10 * s, r.y + (r.h - 8 * s) / 2, 8 * s, 8 * s}, 4 * s, pi.accent);   // identidade do perfil
            g.text(r.x + 24 * s, g.vcenter(r, f), pi.name, th.text, f);
            g.icon_center({r.right() - 20 * s, r.y, 14 * s, r.h}, 10 * s, gfont::ICON_CHEV_DOWN, th.text3);
            hot(r, H::PROFILE);
            x = r.right() + 10 * s;
            g.fill_rect(x, tb.y + 10 * s, 1, tb.h - 20 * s, th.divider);
            x += 10 * s;
        }
        x = tool_button(g, x, tb, gfont::ICON_RUN, "Executar", H::RUN, true);
        x = tool_button(g, x, tb, gfont::ICON_SAVE, "Salvar", H::SAVE, false);
        x = tool_button(g, x, tb, gfont::ICON_CHECK, "Verificar", H::CHECK, false);
        x = tool_button(g, x, tb, gfont::ICON_PLUS, "Novo", H::NEWFILE, false);
        x = tool_button(g, x, tb, gfont::ICON_SPLIT, "Assistente", H::ASSIST, false, assistant_);
        (void)x;
        // barra de estado e paineis
        Rect sb = {b.x, b.bottom() - 24 * s, b.w, 24 * s};
        int32_t bottom_h = b.h >= 460 * s ? 170 * s : (b.h >= 320 * s ? 110 * s : 0);
        Rect area = {b.x, tb.bottom(), b.w, sb.y - tb.bottom() - bottom_h};
        int32_t tree_w = b.w >= 640 * s ? 220 * s : 0;
        int32_t assist_w = (assistant_ && b.w >= 860 * s) ? 250 * s : 0;
        if (tree_w) render_tree(g, {area.x, area.y, tree_w, area.h}, acc, pi.tree_title);
        Rect ed = {area.x + tree_w, area.y, area.w - tree_w - assist_w, area.h};
        render_editor(g, ed, acc);
        if (assist_w) render_assistant(g, {ed.right(), area.y, assist_w, area.h}, acc);
        if (bottom_h) render_bottom(g, {b.x, area.bottom(), b.w, bottom_h}, acc, pi.output_title);
        render_status(g, sb, acc);
    }

private:
    struct HotIde { Rect r{0, 0, 0, 0}; H kind = H::NONE; int32_t arg = 0; };
    ShellContext ctx_{};
    OmniFS* fs_ = nullptr;
    Shell term_{};
    Console term_con_{};
    Console out_con_{};
    Profile profile_ = Profile::VISUAL_STUDIO;
    bool assistant_ = false;
    bool focused_ = false;
    int workspace_ = 0;
    kvec<int> expanded_{};
    int tree_sel_ = -1, tree_scroll_ = 0;
    Tab tabs_[MAX_TABS]{};
    int ntabs_ = 0, active_ = -1;
    Focus focus_ = Focus::EDITOR;
    Bottom bottom_ = Bottom::OUTPUT;
    kbuf clipboard_{};
    kvec<Symbol> symbols_{};
    kvec<Problem> problems_{};
    char find_[96] = {0}, replace_[96] = {0}, rename_[64] = {0}, ask_[64] = {0}, goto_[16] = {0};
    char status_[128] = {0};
    bool completing_ = false;
    kvec<int> completions_{};   // indices em symbols_ (>=0) ou -(1+k) palavras-chave
    int complete_sel_ = 0;
    char complete_prefix_[48] = {0};
    bool last_run_ok_ = false;
    uint64_t last_click_ms_ = 0;
    size_t last_click_off_ = ~size_t(0);
    Compositor* g_ = nullptr;
    const Theme* th_ = nullptr;
    int32_t s_ = 1, cw_ = 9, lh_ = 13;
    Font ui_font(int32_t size, Weight w = Weight::REGULAR) const { return Font{static_cast<uint16_t>(size * s_), w, false}; }
    Font code_font() const { return Font{static_cast<uint16_t>(13 * s_), Weight::REGULAR, true}; }
    Font out_font() const { return Font{static_cast<uint16_t>(12 * s_), Weight::REGULAR, true}; }
    int32_t editor_rows_ = 20, editor_cols_ = 80;
    HotIde hot_[256]{};
    int nhot_ = 0;
    kvec<int> scratch_{};

    void hot(Rect r, H k, int32_t arg = 0) { if (nhot_ < 256 && !r.intersect(g_->clip()).empty()) hot_[nhot_++] = {r.intersect(g_->clip()), k, arg}; }
    Tab* cur() { return active_ >= 0 && active_ < ntabs_ ? &tabs_[active_] : nullptr; }
    void status(const char* m) { kstd::strcpy_safe(status_, m, sizeof(status_)); }

    void close_tab(int i) {
        if (i < 0 || i >= ntabs_) return;
        tabs_[i].release();
        for (int k = i; k < ntabs_ - 1; ++k) { tabs_[k] = tabs_[k + 1]; }
        tabs_[ntabs_ - 1] = Tab();
        --ntabs_;
        // [INTEGRACAO v2.2 / P-01] Fechar uma aba ANTES da ativa deslocava a
        // ativa para a aba seguinte (o indice nao era ajustado): a aba
        // "ativa" mudava sem o usuario pedir. O clamp abaixo so cobria o
        // caso da ultima aba.
        if (i < active_) --active_;
        if (active_ >= ntabs_) active_ = ntabs_ - 1;
        if (ntabs_ == 0) active_ = -1;
    }
    void save_tab(Tab& t) {
        if (t.dirty && fs_->write_bin(t.node, t.text.c_str(), t.text.size, false) == FsError::OK) {
            t.dirty = false;
            persist_to_boot_volume(*fs_, ctx_.info, t.node);
        }
    }

    void new_file() {
        int dir = workspace_;
        char name[48];
        for (int i = 1; i < 100; ++i) {
            kstd::strcpy_safe(name, "novo_", sizeof(name));
            kstd::cat_u64(name, static_cast<uint64_t>(i), sizeof(name));
            kstd::strcat_safe(name, profile_ == Profile::PYCHARM ? ".py" : profile_ == Profile::CURSOR ? ".js" : profile_ == Profile::XCODE ? ".swift" : profile_ == Profile::ANDROID_STUDIO ? ".kt" : profile_ == Profile::INTELLIJ ? ".java" : ".c", sizeof(name));
            if (fs_->find_child(dir, name) < 0) break;
        }
        int n = fs_->create(dir, name, false, "");
        if (n >= 0) { open_file(n); status("arquivo criado"); }
    }

    int find_native_for_profile() {
        // perfis nativos de plataforma executam binarios da plataforma presentes no workspace
        archive::Kind want[2] = {archive::Kind::UNKNOWN, archive::Kind::UNKNOWN};
        if (profile_ == Profile::ANDROID_STUDIO) { want[0] = archive::Kind::APK; want[1] = archive::Kind::DEX; }
        else if (profile_ == Profile::VISUAL_STUDIO) want[0] = archive::Kind::PE;
        else if (profile_ == Profile::XCODE) want[0] = archive::Kind::MACHO;
        else return -1;
        // so quando nao ha codigo-fonte compilavel (senao compila o projeto)
        forge::Project p;
        forge::Analyzer an(*fs_);
        bool buildable = an.analyze(workspace_, p);
        p.release();
        if (buildable) return -1;
        kvec<int> kids;
        fs_->children_of(workspace_, kids);
        int found = -1;
        for (size_t i = 0; i < kids.size && found < 0; ++i) {
            archive::TypeInfo t = apps::type_of(*fs_, kids[i]);
            if (t.kind == want[0] || (want[1] != archive::Kind::UNKNOWN && t.kind == want[1])) found = kids[i];
        }
        kids.release();
        return found;
    }

    void add_problem(int node, int line, const char* msg, bool error) {
        Problem p{};
        if (node >= 0) kstd::strcpy_safe(p.file, fs_->node(node).name, sizeof(p.file));
        p.node = node;
        p.line = line;
        kstd::strcpy_safe(p.msg, msg ? msg : "erro", sizeof(p.msg));
        p.error = error;
        problems_.push(p);
    }
    // "arquivo:linha: mensagem" (formato do GiraForge CC e das VMs)
    void collect_problems_from(const char* text) {
        const char* s = text;
        while (*s) {
            const char* l = s;
            while (*s && *s != '\n') ++s;
            const char* le = s;
            if (*s) ++s;
            const char* colon = l;
            while (colon < le && *colon != ':') ++colon;
            if (colon >= le) continue;
            char file[64];
            size_t fl = static_cast<size_t>(colon - l) < 63 ? static_cast<size_t>(colon - l) : 63;
            memcpy(file, l, fl);
            file[fl] = 0;
            const char* q = colon + 1;
            int line = 0;
            while (q < le && *q >= '0' && *q <= '9') line = line * 10 + (*q++ - '0');
            if (!line || q >= le || *q != ':') continue;
            ++q;
            while (q < le && *q == ' ') ++q;
            char msg[160];
            size_t ml = static_cast<size_t>(le - q) < 159 ? static_cast<size_t>(le - q) : 159;
            memcpy(msg, q, ml);
            msg[ml] = 0;
            int node = find_in_workspace(file);
            add_problem(node, line, msg, true);
            if (node < 0) kstd::strcpy_safe(problems_.back().file, file, sizeof(problems_.back().file));
        }
    }
    void collect_problems_from_output() {
        Tone tn;
        for (int32_t i = 0; i < out_con_.line_count(); ++i) {
            const char* l = out_con_.text_at(i, tn);
            if (tn == Tone::ERR) collect_problems_from(l);
        }
    }
    int find_in_workspace(const char* name) {
        kvec<int> stack;
        stack.push(workspace_);
        int found = -1;
        int guard = 0;
        while (stack.size && found < 0 && ++guard < 400) {
            int d = stack.back();
            stack.size--;
            kvec<int> kids;
            fs_->children_of(d, kids);
            for (size_t i = 0; i < kids.size; ++i) {
                if (fs_->node(kids[i]).is_dir) stack.push(kids[i]);
                else if (kstd::streq(fs_->node(kids[i]).name, name)) { found = kids[i]; break; }
            }
            kids.release();
        }
        stack.release();
        return found;
    }
    void jump_to_problem(int i) {
        if (i < 0 || static_cast<size_t>(i) >= problems_.size) return;
        if (problems_[static_cast<size_t>(i)].node >= 0) jump_to(problems_[static_cast<size_t>(i)].node, problems_[static_cast<size_t>(i)].line);
    }
    void jump_to(int node, int line) {
        if (!open_file(node)) return;
        Tab* t = cur();
        if (!t) return;  // [INTEGRACAO v2.2 / P-01] open_file() true implica aba ativa, mas nunca dereferenciar sem guarda
        layout(*t);
        int32_t l = kstd::clamp_i32(line - 1, 0, static_cast<int32_t>(t->lines.size) - 1);
        t->cursor = t->lines[static_cast<size_t>(l)];
        t->anchor = -1;
        t->top = kstd::max_i32(0, l - editor_rows_ / 3);
        focus_ = Focus::EDITOR;
    }

    // analise estatica: balanceamento, marcadores pendentes, linhas longas, espacos finais, tabs+espacos
    void static_analysis(Tab& t) {
        layout(t);
        int depth[3] = {0, 0, 0};
        int first_neg_line[3] = {0, 0, 0};
        int todo = 0;
        int state = 0;
        bool mixed_reported = false;
        bool seen_tab = false, seen_space = false;
        for (size_t li = 0; li < t.lines.size; ++li) {
            size_t b = t.lines[li];
            size_t e = li + 1 < t.lines.size ? t.lines[li + 1] - 1 : t.text.size;
            const char* s = t.text.c_str() + b;
            size_t n = e - b;
            int line = static_cast<int>(li) + 1;
            if (n && (s[0] == '\t')) seen_tab = true;
            if (n && s[0] == ' ') seen_space = true;
            if (seen_tab && seen_space && !mixed_reported && t.lang == Lang::PYTHON) { add_problem(t.node, line, "mistura de tabs e espacos na indentacao", false); mixed_reported = true; }
            if (n > 120) add_problem(t.node, line, "linha com mais de 120 colunas", false);
            if (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) add_problem(t.node, line, "espacos no fim da linha", false);
            static constexpr char kTagA[5] = {'T','O','D','O',0};
            static constexpr char kTagB[6] = {'F','I','X','M','E',0};
            for (size_t k = 0; k + 4 <= n; ++k) if (!memcmp(s + k, kTagA, 4) || (k + 5 <= n && !memcmp(s + k, kTagB, 5))) { if (todo++ < 20) add_problem(t.node, line, "marcador de pendencia encontrado", false); break; }
            // balanceamento so fora de strings/comentarios
            state = Highlighter::line(t.lang, s, n, state, [&](size_t a, size_t z, Tk k) {
                if (k != Tk::PUNCT) return;
                for (size_t q = a; q < z; ++q) {
                    int idx = s[q] == '(' || s[q] == ')' ? 0 : s[q] == '[' || s[q] == ']' ? 1 : s[q] == '{' || s[q] == '}' ? 2 : -1;
                    if (idx < 0) continue;
                    bool open = s[q] == '(' || s[q] == '[' || s[q] == '{';
                    depth[idx] += open ? 1 : -1;
                    if (depth[idx] < 0 && !first_neg_line[idx]) first_neg_line[idx] = line;
                }
            });
        }
        static const char* NAMES[3] = {"parenteses", "colchetes", "chaves"};
        for (int i = 0; i < 3; ++i) {
            char m[96];
            if (first_neg_line[i]) { kstd::strcpy_safe(m, "fechamento sem abertura de ", sizeof(m)); kstd::strcat_safe(m, NAMES[i], sizeof(m)); add_problem(t.node, first_neg_line[i], m, true); }
            else if (depth[i] > 0) { kstd::strcpy_safe(m, NAMES[i], sizeof(m)); kstd::strcat_safe(m, " sem fechamento (", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(depth[i]), sizeof(m)); kstd::strcat_safe(m, ")", sizeof(m)); add_problem(t.node, static_cast<int>(t.lines.size), m, true); }
        }
        // simbolos definidos e nunca referenciados no projeto
        for (size_t i = 0; i < symbols_.size; ++i) {
            if (symbols_[i].node != t.node) continue;
            if (kstd::streq(symbols_[i].name, "main") || kstd::streq(symbols_[i].kind, "classe") || kstd::streq(symbols_[i].kind, "tipo")) continue;
            if (count_references(symbols_[i].name) <= 1) {
                char m[120] = "'";
                kstd::strcat_safe(m, symbols_[i].name, sizeof(m));
                kstd::strcat_safe(m, "' definido mas nunca usado no projeto", sizeof(m));
                add_problem(t.node, symbols_[i].line, m, false);
            }
        }
    }

    // ------------------------------------------------------------ indice de simbolos
    void reindex() {
        symbols_.clear();
        kvec<int> stack;
        stack.push(workspace_);
        int files = 0;
        while (stack.size && files < 400) {
            int d = stack.back();
            stack.size--;
            kvec<int> kids;
            fs_->children_of(d, kids);
            for (size_t i = 0; i < kids.size; ++i) {
                const OmniNode& k = fs_->node(kids[i]);
                if (k.is_dir) { stack.push(kids[i]); continue; }
                if (k.size_bytes > (2u << 20)) continue;
                index_file(*fs_, kids[i], symbols_);
                ++files;
            }
            kids.release();
        }
        stack.release();
    }

    int count_references(const char* name) {
        size_t n = kstd::strlen(name);
        int count = 0;
        kvec<int> stack;
        stack.push(workspace_);
        int guard = 0;
        while (stack.size && ++guard < 400) {
            int d = stack.back();
            stack.size--;
            kvec<int> kids;
            fs_->children_of(d, kids);
            for (size_t i = 0; i < kids.size; ++i) {
                const OmniNode& k = fs_->node(kids[i]);
                if (k.is_dir) { stack.push(kids[i]); continue; }
                if (lang_of(k.name) == Lang::PLAIN) continue;
                const char* s = k.content;
                for (size_t p = 0; p + n <= k.size_bytes; ++p)
                    if (!memcmp(s + p, name, n) && (p == 0 || !ident_char(s[p - 1])) && (p + n >= k.size_bytes || !ident_char(s[p + n]))) ++count;
            }
            kids.release();
        }
        stack.release();
        return count;
    }

    // ------------------------------------------------------------ texto
    void layout(Tab& t) {
        if (!t.layout_dirty) return;
        t.lines.clear();
        t.states.clear();
        t.lines.push(0);
        const char* s = t.text.c_str();
        for (size_t i = 0; i < t.text.size; ++i) if (s[i] == '\n') t.lines.push(static_cast<uint32_t>(i + 1));
        int st = 0;
        for (size_t li = 0; li < t.lines.size; ++li) {
            t.states.push(static_cast<uint8_t>(st));
            size_t b = t.lines[li];
            size_t e = li + 1 < t.lines.size ? t.lines[li + 1] - 1 : t.text.size;
            st = Highlighter::line(t.lang, s + b, e - b, st, [](size_t, size_t, Tk) {});
        }
        t.layout_dirty = false;
    }
    int32_t line_of(Tab& t, size_t off) {
        layout(t);
        int32_t lo = 0, hi = static_cast<int32_t>(t.lines.size) - 1;
        while (lo < hi) { int32_t mid = (lo + hi + 1) / 2; if (t.lines[static_cast<size_t>(mid)] <= off) lo = mid; else hi = mid - 1; }
        return lo;
    }
    size_t line_end(Tab& t, int32_t l) { return static_cast<size_t>(l) + 1 < t.lines.size ? t.lines[static_cast<size_t>(l) + 1] - 1 : t.text.size; }
    int32_t col_of(Tab& t, size_t off) {
        int32_t l = line_of(t, off);
        const char* s = t.text.c_str();
        int32_t col = 0;
        for (size_t i = t.lines[static_cast<size_t>(l)]; i < off; ) { const char* p = s + i; kstd::utf8_next(p); i = static_cast<size_t>(p - s); ++col; }
        return col;
    }
    size_t offset_at(Tab& t, int32_t line, int32_t col) {
        layout(t);
        line = kstd::clamp_i32(line, 0, static_cast<int32_t>(t.lines.size) - 1);
        size_t i = t.lines[static_cast<size_t>(line)], e = line_end(t, line);
        const char* s = t.text.c_str();
        while (col > 0 && i < e) { const char* p = s + i; kstd::utf8_next(p); i = static_cast<size_t>(p - s); --col; }
        return i < e ? i : e;
    }

    void push_undo(Tab& t, int kind) {
        if (kind != 0 && kind == t.undo_kind && t.undo_count) return; // agrupa digitacao continua
        t.undo_kind = kind;
        for (int i = 0; i < t.redo_count; ++i) t.redo[i].text.release();
        t.redo_count = 0;
        if (t.undo_count == 24) { t.undo[0].text.release(); for (int i = 0; i < 23; ++i) t.undo[i] = t.undo[i + 1]; t.undo[23] = Tab::Undo(); t.undo_count = 23; }
        Tab::Undo& u = t.undo[t.undo_count++];
        u.text = kbuf();
        u.text.append(t.text.c_str(), t.text.size);
        u.cursor = t.cursor;
    }
    void undo(Tab& t) {
        if (!t.undo_count) { status("nada para desfazer"); return; }
        if (t.redo_count == 24) { t.redo[0].text.release(); for (int i = 0; i < 23; ++i) t.redo[i] = t.redo[i + 1]; t.redo[23] = Tab::Undo(); t.redo_count = 23; }
        Tab::Undo& r = t.redo[t.redo_count++];
        r.text = kbuf();
        r.text.append(t.text.c_str(), t.text.size);
        r.cursor = t.cursor;
        Tab::Undo& u = t.undo[--t.undo_count];
        t.text.release();
        t.text = u.text;
        u.text = kbuf();
        t.cursor = u.cursor < t.text.size ? u.cursor : t.text.size;
        t.anchor = -1;
        t.dirty = true;
        t.layout_dirty = true;
        t.undo_kind = 0;
    }
    void redo(Tab& t) {
        if (!t.redo_count) { status("nada para refazer"); return; }
        if (t.undo_count == 24) { t.undo[0].text.release(); for (int i = 0; i < 23; ++i) t.undo[i] = t.undo[i + 1]; t.undo[23] = Tab::Undo(); t.undo_count = 23; }
        Tab::Undo& u = t.undo[t.undo_count++];
        u.text = kbuf();
        u.text.append(t.text.c_str(), t.text.size);
        u.cursor = t.cursor;
        Tab::Undo& r = t.redo[--t.redo_count];
        t.text.release();
        t.text = r.text;
        r.text = kbuf();
        t.cursor = r.cursor < t.text.size ? r.cursor : t.text.size;
        t.anchor = -1;
        t.dirty = true;
        t.layout_dirty = true;
        t.undo_kind = 0;
    }

    void insert_text(Tab& t, const char* s, size_t n) {
        if (t.anchor >= 0) delete_selection(t);
        size_t old = t.text.size;
        if (!t.text.reserve(old + n)) return;
        memmove(t.text.data + t.cursor + n, t.text.data + t.cursor, old - t.cursor);
        memcpy(t.text.data + t.cursor, s, n);
        t.text.size = old + n;
        t.text.data[t.text.size] = 0;
        t.cursor += n;
        t.dirty = true;
        t.layout_dirty = true;
    }
    void erase(Tab& t, size_t a, size_t b) {
        if (b <= a || b > t.text.size) return;
        memmove(t.text.data + a, t.text.data + b, t.text.size - b);
        t.text.size -= b - a;
        t.text.data[t.text.size] = 0;
        if (t.cursor > b) t.cursor -= b - a; else if (t.cursor > a) t.cursor = a;
        t.dirty = true;
        t.layout_dirty = true;
    }
    bool sel_range(Tab& t, size_t& a, size_t& b) {
        if (t.anchor < 0 || static_cast<size_t>(t.anchor) == t.cursor) return false;
        a = static_cast<size_t>(t.anchor) < t.cursor ? static_cast<size_t>(t.anchor) : t.cursor;
        b = static_cast<size_t>(t.anchor) < t.cursor ? t.cursor : static_cast<size_t>(t.anchor);
        if (b > t.text.size) b = t.text.size;
        return true;
    }
    void delete_selection(Tab& t) {
        size_t a, b;
        if (sel_range(t, a, b)) { t.anchor = -1; erase(t, a, b); t.cursor = a; }
        t.anchor = -1;
    }
    void select_word(Tab& t) {
        size_t a = t.cursor, b = t.cursor;
        const char* s = t.text.c_str();
        while (a > 0 && ident_char(s[a - 1])) --a;
        while (b < t.text.size && ident_char(s[b])) ++b;
        if (b > a) { t.anchor = static_cast<int64_t>(a); t.cursor = b; }
    }
    void word_at_cursor(Tab& t, char* out, size_t n) {
        size_t a = t.cursor, b = t.cursor;
        const char* s = t.text.c_str();
        while (a > 0 && ident_char(s[a - 1])) --a;
        while (b < t.text.size && ident_char(s[b])) ++b;
        size_t l = b - a < n - 1 ? b - a : n - 1;
        memcpy(out, s + a, l);
        out[l] = 0;
    }

    void move_cursor(Tab& t, size_t to, bool shift) {
        if (shift) { if (t.anchor < 0) t.anchor = static_cast<int64_t>(t.cursor); }
        else t.anchor = -1;
        t.cursor = to > t.text.size ? t.text.size : to;
        t.undo_kind = 0;
    }

    bool editor_key(const InputEvent& ev) {
        Tab* tp = cur();
        if (!tp) { if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL) && ev.cp == 'n') { new_file(); return true; } return false; }
        Tab& t = *tp;
        layout(t);
        bool ctrl = (ev.mods & Mod::CTRL) != 0;
        bool shift = (ev.mods & Mod::SHIFT) != 0;
        const char* s = t.text.c_str();
        if (completing_) {
            if (ev.key == Key::UP) { complete_sel_ = kstd::max_i32(0, complete_sel_ - 1); return true; }
            if (ev.key == Key::DOWN) { complete_sel_ = kstd::min_i32(static_cast<int32_t>(completions_.size) - 1, complete_sel_ + 1); return true; }
            if (ev.key == Key::ENTER || ev.key == Key::TAB) { accept_completion(); return true; }
            if (ev.key == Key::ESC) { completing_ = false; return true; }
            completing_ = false;
        }
        int32_t line = line_of(t, t.cursor);
        int32_t col = col_of(t, t.cursor);
        switch (ev.key) {
            case Key::LEFT: {
                size_t c = t.cursor;
                if (ctrl) { while (c > 0 && !ident_char(s[c - 1])) --c; while (c > 0 && ident_char(s[c - 1])) --c; }
                else if (c > 0) { --c; while (c > 0 && (static_cast<uint8_t>(s[c]) & 0xC0) == 0x80) --c; }
                move_cursor(t, c, shift);
                return true;
            }
            case Key::RIGHT: {
                size_t c = t.cursor;
                if (ctrl) { while (c < t.text.size && !ident_char(s[c])) ++c; while (c < t.text.size && ident_char(s[c])) ++c; }
                else if (c < t.text.size) { const char* p = s + c; kstd::utf8_next(p); c = static_cast<size_t>(p - s); }
                move_cursor(t, c, shift);
                return true;
            }
            case Key::UP: move_cursor(t, line > 0 ? offset_at(t, line - 1, col) : 0, shift); return true;
            case Key::DOWN: move_cursor(t, line + 1 < static_cast<int32_t>(t.lines.size) ? offset_at(t, line + 1, col) : t.text.size, shift); return true;
            case Key::PGUP: move_cursor(t, offset_at(t, line - editor_rows_, col), shift); t.top = kstd::max_i32(0, t.top - editor_rows_); return true;
            case Key::PGDN: move_cursor(t, offset_at(t, line + editor_rows_, col), shift); t.top += editor_rows_; return true;
            case Key::HOME: {
                size_t b = t.lines[static_cast<size_t>(line)], f = b;
                while (f < t.text.size && (s[f] == ' ' || s[f] == '\t')) ++f;
                move_cursor(t, ctrl ? 0 : (t.cursor == f ? b : f), shift); // home inteligente
                return true;
            }
            case Key::END: move_cursor(t, ctrl ? t.text.size : line_end(t, line), shift); return true;
            case Key::BACKSPACE: {
                push_undo(t, 2);
                size_t a, b;
                if (sel_range(t, a, b)) { delete_selection(t); return true; }
                if (!t.cursor) return true;
                size_t c = t.cursor - 1;
                while (c > 0 && (static_cast<uint8_t>(s[c]) & 0xC0) == 0x80) --c;
                // apaga indentacao em blocos de 4
                size_t lb = t.lines[static_cast<size_t>(line)];
                bool only_spaces = true;
                for (size_t i = lb; i < t.cursor; ++i) if (s[i] != ' ') only_spaces = false;
                if (only_spaces && t.cursor - lb >= 4 && (t.cursor - lb) % 4 == 0) c = t.cursor - 4;
                erase(t, c, t.cursor);
                t.cursor = c;
                return true;
            }
            case Key::DEL: {
                push_undo(t, 3);
                size_t a, b;
                if (sel_range(t, a, b)) { delete_selection(t); return true; }
                if (t.cursor >= t.text.size) return true;
                const char* p = s + t.cursor;
                kstd::utf8_next(p);
                erase(t, t.cursor, static_cast<size_t>(p - s));
                return true;
            }
            case Key::ENTER: {
                push_undo(t, 0);
                // indentacao inteligente: copia a da linha atual e aumenta apos ':' '{' '(' '['
                size_t lb = t.lines[static_cast<size_t>(line)];
                char ind[128];
                size_t k = 0;
                while (lb + k < t.cursor && (s[lb + k] == ' ' || s[lb + k] == '\t') && k < 100) { ind[k] = s[lb + k]; ++k; }
                size_t q = t.cursor;
                while (q > lb && (s[q - 1] == ' ')) --q;
                char last = q > lb ? s[q - 1] : 0;
                bool more = last == '{' || last == '(' || last == '[' || (last == ':' && t.lang == Lang::PYTHON);
                char next = t.cursor < t.text.size ? s[t.cursor] : 0;
                bool split_braces = (last == '{' && next == '}') || (last == '[' && next == ']') || (last == '(' && next == ')');
                kbuf ins;
                ins.push('\n');
                ins.append(ind, k);
                if (more) ins.append("    ");
                size_t caret = ins.size;
                if (split_braces) { ins.push('\n'); ins.append(ind, k); }
                insert_text(t, ins.c_str(), ins.size);
                t.cursor -= ins.size - caret;
                ins.release();
                return true;
            }
            case Key::TAB: {
                push_undo(t, 0);
                size_t a, b;
                if (sel_range(t, a, b)) { indent_lines(t, a, b, !shift); return true; }
                if (shift) { indent_lines(t, t.cursor, t.cursor, false); return true; }
                insert_text(t, "    ", 4);
                return true;
            }
            case Key::ESC: t.anchor = -1; return true;
            case Key::CHAR: {
                if (ctrl) {
                    uint32_t k = (ev.cp >= 'A' && ev.cp <= 'Z') ? (ev.cp | 0x20) : ev.cp;
                    switch (k) {
                        case 'a': t.anchor = 0; t.cursor = t.text.size; return true;
                        case 'c': copy_sel(t, false); return true;
                        case 'x': push_undo(t, 0); copy_sel(t, true); return true;
                        case 'v': {
                            const kbuf& cb = ::clipboard();
                            if (cb.size) { push_undo(t, 0); insert_text(t, cb.c_str(), cb.size); }
                            return true;
                        }
                        case 'z': if (shift) redo(t); else undo(t); return true;
                        case 'y': redo(t); return true;
                        case 'd': duplicate_line(t, line); return true;
                        case '/': toggle_comment(t, line); return true;
                        case ' ': begin_completion(t); return true;
                        case 'w': save_tab(t); close_tab(active_); return true;
                        case 'n': new_file(); return true;
                        case 'g': goto_[0] = 0; focus_ = Focus::GOTO; return true;
                        default: return false;
                    }
                }
                if (ev.cp < 0x20) return false;
                push_undo(t, 1);
                char enc[4];
                int n = kstd::utf8_encode(ev.cp, enc);
                // fecha pares automaticamente
                char close = ev.cp == '(' ? ')' : ev.cp == '[' ? ']' : ev.cp == '{' ? '}' : (ev.cp == '"' || ev.cp == '\'') ? static_cast<char>(ev.cp) : 0;
                char nextc = t.cursor < t.text.size ? s[t.cursor] : 0;
                if ((ev.cp == ')' || ev.cp == ']' || ev.cp == '}' || ev.cp == '"' || ev.cp == '\'') && nextc == static_cast<char>(ev.cp) && t.anchor < 0) { ++t.cursor; return true; }
                if (ev.cp == '}' && t.anchor < 0) { // des-indenta '}' em linha vazia
                    size_t lb = t.lines[static_cast<size_t>(line)];
                    bool blank = true;
                    for (size_t i = lb; i < t.cursor; ++i) if (s[i] != ' ') blank = false;
                    if (blank && t.cursor - lb >= 4) { erase(t, t.cursor - 4, t.cursor); }
                }
                insert_text(t, enc, static_cast<size_t>(n));
                if (close && (nextc == 0 || nextc == ' ' || nextc == '\n' || nextc == ')' || nextc == ']' || nextc == '}' || nextc == ';' || nextc == ',')) {
                    if (!((ev.cp == '"' || ev.cp == '\'') && t.cursor >= 2 && ident_char(t.text.c_str()[t.cursor - 2]))) { insert_text(t, &close, 1); --t.cursor; }
                }
                if (ident_char(static_cast<char>(ev.cp)) && t.lang != Lang::PLAIN && t.lang != Lang::MARKDOWN) begin_completion(t, true);
                return true;
            }
            default: return false;
        }
    }

    void indent_lines(Tab& t, size_t a, size_t b, bool in) {
        int32_t la = line_of(t, a), lb = line_of(t, b > a && b > 0 ? b - 1 : b);
        for (int32_t l = lb; l >= la; --l) {
            layout(t);
            size_t st = t.lines[static_cast<size_t>(l)];
            if (in) { size_t save = t.cursor; t.cursor = st; int64_t an = t.anchor; t.anchor = -1; insert_text(t, "    ", 4); t.anchor = an; t.cursor = save + (save >= st ? 4 : 0); if (an >= 0 && static_cast<size_t>(an) >= st) t.anchor = an + 4; }
            else { size_t k = 0; while (k < 4 && st + k < t.text.size && t.text.data[st + k] == ' ') ++k; if (k) { int64_t an = t.anchor; erase(t, st, st + k); if (an >= 0 && static_cast<size_t>(an) > st) t.anchor = an - static_cast<int64_t>(k) < static_cast<int64_t>(st) ? static_cast<int64_t>(st) : an - static_cast<int64_t>(k); } }
        }
    }
    void copy_sel(Tab& t, bool cut) {
        size_t a, b;
        if (!sel_range(t, a, b)) { // sem selecao: linha inteira
            int32_t l = line_of(t, t.cursor);
            a = t.lines[static_cast<size_t>(l)];
            b = line_end(t, l) < t.text.size ? line_end(t, l) + 1 : t.text.size;
        }
        kbuf& cb = ::clipboard();
        cb.clear();
        cb.append(t.text.c_str() + a, b - a);
        clipboard_.clear();
        clipboard_.append(t.text.c_str() + a, b - a);
        if (cut) { t.anchor = -1; erase(t, a, b); t.cursor = a; }
        status(cut ? "recortado" : "copiado");
    }
    void duplicate_line(Tab& t, int32_t l) {
        push_undo(t, 0);
        size_t a = t.lines[static_cast<size_t>(l)], b = line_end(t, l);
        kbuf c;
        c.push('\n');
        c.append(t.text.c_str() + a, b - a);
        size_t save = t.cursor;
        t.cursor = b;
        t.anchor = -1;
        insert_text(t, c.c_str(), c.size);
        t.cursor = save + c.size;
        c.release();
    }
    void toggle_comment(Tab& t, int32_t l) {
        push_undo(t, 0);
        const char* mark = (t.lang == Lang::PYTHON || t.lang == Lang::SHELL) ? "# " : "// ";
        size_t ml = kstd::strlen(mark);
        size_t a = t.lines[static_cast<size_t>(l)];
        size_t f = a;
        while (f < t.text.size && t.text.data[f] == ' ') ++f;
        if (t.text.size - f >= ml - 1 && !memcmp(t.text.data + f, mark, ml - 1)) {
            size_t len = (f + ml <= t.text.size && t.text.data[f + ml - 1] == ' ') ? ml : ml - 1;
            erase(t, f, f + len);
        } else {
            size_t save = t.cursor;
            t.cursor = f;
            t.anchor = -1;
            insert_text(t, mark, ml);
            t.cursor = save + ml;
        }
    }

    // ------------------------------------------------------------ autocompletar / refatorar
    void begin_completion(Tab& t, bool automatic = false) {
        size_t a = t.cursor;
        const char* s = t.text.c_str();
        while (a > 0 && ident_char(s[a - 1])) --a;
        size_t n = t.cursor - a;
        if (n == 0 || n > 40 || (automatic && n < 2)) { completing_ = false; return; }
        memcpy(complete_prefix_, s + a, n);
        complete_prefix_[n] = 0;
        completions_.clear();
        for (size_t i = 0; i < symbols_.size && completions_.size < 12; ++i) {
            if (!kstd::starts_with(symbols_[i].name, complete_prefix_) || kstd::strlen(symbols_[i].name) == n) continue;
            bool dup = false;
            for (size_t k = 0; k < completions_.size; ++k) if (completions_[k] >= 0 && kstd::streq(symbols_[static_cast<size_t>(completions_[k])].name, symbols_[i].name)) dup = true;
            if (!dup) completions_.push(static_cast<int>(i));
        }
        const char* const* kw = Highlighter::keywords(t.lang);
        for (int k = 0; kw[k] && completions_.size < 16; ++k) if (kstd::starts_with(kw[k], complete_prefix_) && kstd::strlen(kw[k]) > n) completions_.push(-(k + 1));
        completing_ = completions_.size > 0;
        complete_sel_ = 0;
    }
    const char* completion_text(int c) {
        Tab* t = cur();
        // [INTEGRACAO v2.2 / P-01] indice de simbolo fora da faixa nao pode
        // ler symbols_[] sem guarda (o completador so deveria gerar indices
        // validos, mas um estado inconsistente nao pode virar OOB).
        if (c >= 0) return static_cast<size_t>(c) < symbols_.size ? symbols_[static_cast<size_t>(c)].name : "";
        return Highlighter::keywords(t ? t->lang : Lang::PLAIN)[-c - 1];
    }
    void accept_completion() {
        Tab* t = cur();
        if (!t || !completing_ || complete_sel_ < 0 || static_cast<size_t>(complete_sel_) >= completions_.size) { completing_ = false; return; }
        const char* w = completion_text(completions_[static_cast<size_t>(complete_sel_)]);
        size_t pl = kstd::strlen(complete_prefix_);
        push_undo(*t, 0);
        insert_text(*t, w + pl, kstd::strlen(w) - pl);
        completing_ = false;
    }
    void goto_definition() {
        Tab* t = cur();
        if (!t) return;
        char w[48];
        word_at_cursor(*t, w, sizeof(w));
        if (!w[0]) return;
        for (size_t i = 0; i < symbols_.size; ++i) if (kstd::streq(symbols_[i].name, w)) { jump_to(symbols_[i].node, symbols_[i].line); status("definicao encontrada"); return; }
        status("definicao nao encontrada no projeto");
    }
    void begin_find(bool replace) {
        // pre-preenche com a selecao atual (como nas IDEs); senao comeca vazio
        find_[0] = 0;
        replace_[0] = 0;
        Tab* t = cur();
        size_t a, b;
        if (t && sel_range(*t, a, b) && b - a < sizeof(find_) - 1) { bool one_line = true; for (size_t i = a; i < b; ++i) if (t->text.c_str()[i] == '\n') one_line = false; if (one_line) { memcpy(find_, t->text.c_str() + a, b - a); find_[b - a] = 0; } }
        focus_ = Focus::FIND;
        replace_mode_ = replace;
    }
    bool replace_mode_ = false;
    void begin_rename() {
        Tab* t = cur();
        if (!t) return;
        word_at_cursor(*t, rename_from_, sizeof(rename_from_));
        if (!rename_from_[0]) { status("posicione o cursor sobre um identificador"); return; }
        kstd::strcpy_safe(rename_, rename_from_, sizeof(rename_));
        focus_ = Focus::RENAME;
    }
    char rename_from_[48] = {0};
    void begin_ask() { focus_ = Focus::ASK; ask_[0] = 0; assistant_ = true; }

    void find_next(bool from_start = false) {
        Tab* t = cur();
        if (!t || !find_[0]) return;
        size_t n = kstd::strlen(find_);
        size_t start = from_start ? 0 : t->cursor;
        for (int pass = 0; pass < 2; ++pass) {
            for (size_t i = start; i + n <= t->text.size; ++i)
                if (!memcmp(t->text.c_str() + i, find_, n)) { t->anchor = static_cast<int64_t>(i); t->cursor = i + n; ensure_visible(*t); status("encontrado"); return; }
            start = 0;
        }
        status("nao encontrado");
    }
    void replace_all() {
        Tab* t = cur();
        if (!t || !find_[0]) return;
        push_undo(*t, 0);
        size_t n = kstd::strlen(find_), rn = kstd::strlen(replace_);
        kbuf o;
        int count = 0;
        for (size_t i = 0; i < t->text.size;) {
            if (i + n <= t->text.size && !memcmp(t->text.c_str() + i, find_, n)) { o.append(replace_, rn); i += n; ++count; }
            else o.push(t->text.c_str()[i++]);
        }
        t->text.release();
        t->text = o;
        t->cursor = t->cursor < t->text.size ? t->cursor : t->text.size;
        t->anchor = -1;
        t->dirty = true;
        t->layout_dirty = true;
        char m[64] = "substituicoes: ";
        kstd::cat_u64(m, static_cast<uint64_t>(count), sizeof(m));
        status(m);
    }
    // renomeia um identificador em todos os arquivos do projeto (palavra inteira, fora de nada especial)
    int rename_symbol(const char* from, const char* to) {
        save_all();
        size_t n = kstd::strlen(from), tn = kstd::strlen(to);
        int total = 0, files = 0;
        kvec<int> stack;
        stack.push(workspace_);
        int guard = 0;
        while (stack.size && ++guard < 400) {
            int d = stack.back();
            stack.size--;
            kvec<int> kids;
            fs_->children_of(d, kids);
            for (size_t i = 0; i < kids.size; ++i) {
                const OmniNode& k = fs_->node(kids[i]);
                if (k.is_dir) { stack.push(kids[i]); continue; }
                if (lang_of(k.name) == Lang::PLAIN || lang_of(k.name) == Lang::MARKDOWN) continue;
                kbuf o;
                int c = 0;
                const char* s = k.content;
                Lang fl = lang_of(k.name);
                int st = 0;
                // percorre linha a linha com o realce: so troca identificadores de codigo
                // (nunca dentro de strings ou comentarios)
                for (size_t lb = 0; lb <= k.size_bytes;) {
                    size_t le = lb;
                    while (le < k.size_bytes && s[le] != '\n') ++le;
                    size_t emitted = lb;
                    st = Highlighter::line(fl, s + lb, le - lb, st, [&](size_t a, size_t z, Tk kind) {
                        size_t A = lb + a, Z = lb + z;
                        if (A > emitted) o.append(s + emitted, A - emitted);
                        bool code = kind == Tk::TEXT || kind == Tk::FUNC || kind == Tk::TYPE || kind == Tk::PREPROC;
                        if (code && Z - A == n && !memcmp(s + A, from, n)) { o.append(to, tn); ++c; }
                        else if (kind == Tk::PREPROC && Z - A > n) { // diretiva: troca palavras inteiras (ex.: #define NOME)
                            for (size_t p = A; p < Z;) {
                                if (p + n <= Z && !memcmp(s + p, from, n) && (p == A || !ident_char(s[p - 1])) && (p + n >= Z || !ident_char(s[p + n]))) { o.append(to, tn); p += n; ++c; }
                                else o.push(s[p++]);
                            }
                        } else o.append(s + A, Z - A);
                        emitted = Z;
                    });
                    if (le > emitted) o.append(s + emitted, le - emitted);
                    if (le < k.size_bytes) o.push('\n');
                    lb = le + 1;
                    if (le >= k.size_bytes) break;
                }
                if (c) {
                    fs_->write_bin(kids[i], o.c_str(), o.size, false);
                    total += c;
                    ++files;
                    for (int ti = 0; ti < ntabs_; ++ti) if (tabs_[ti].node == kids[i]) { Tab& t = tabs_[ti]; size_t cur_off = t.cursor; t.text.clear(); t.text.append(o.c_str(), o.size); t.cursor = cur_off < t.text.size ? cur_off : t.text.size; t.anchor = -1; t.layout_dirty = true; t.dirty = false; }
                }
                o.release();
            }
            kids.release();
        }
        stack.release();
        reindex();
        char m[96] = "renomeado: ";
        kstd::cat_u64(m, static_cast<uint64_t>(total), sizeof(m));
        kstd::strcat_safe(m, " ocorrencia(s) em ", sizeof(m));
        kstd::cat_u64(m, static_cast<uint64_t>(files), sizeof(m));
        kstd::strcat_safe(m, " arquivo(s)", sizeof(m));
        status(m);
        out_con_.line(m, Tone::OK);
        return total;
    }

    bool input_key(const InputEvent& ev) {
        char* buf = focus_ == Focus::FIND ? find_ : focus_ == Focus::REPLACE ? replace_ : focus_ == Focus::RENAME ? rename_ : focus_ == Focus::GOTO ? goto_ : ask_;
        size_t cap = focus_ == Focus::RENAME ? sizeof(rename_) : focus_ == Focus::ASK ? sizeof(ask_) : focus_ == Focus::GOTO ? sizeof(goto_) : sizeof(find_);
        if (ev.key == Key::ESC) { focus_ = Focus::EDITOR; return true; }
        if (ev.key == Key::BACKSPACE) { size_t l = kstd::strlen(buf); if (l) { --l; while (l > 0 && (static_cast<uint8_t>(buf[l]) & 0xC0) == 0x80) --l; buf[l] = 0; } return true; }
        if (ev.key == Key::ENTER) {
            if (focus_ == Focus::FIND) { if (replace_mode_) { focus_ = Focus::REPLACE; return true; } find_next(); return true; }
            if (focus_ == Focus::REPLACE) { replace_all(); focus_ = Focus::EDITOR; return true; }
            if (focus_ == Focus::RENAME) { if (rename_[0] && !kstd::streq(rename_, rename_from_)) rename_symbol(rename_from_, rename_); focus_ = Focus::EDITOR; return true; }
            if (focus_ == Focus::GOTO) {
                int64_t ln = 0;
                if (goto_[0] && kstd::parse_i64(goto_, ln) && ln > 0 && cur()) jump_to(cur()->node, static_cast<int>(ln));
                focus_ = Focus::EDITOR;
                return true;
            }
            if (focus_ == Focus::ASK) { focus_ = Focus::EDITOR; return true; }
        }
        if (ev.key == Key::CHAR && !(ev.mods & Mod::CTRL) && ev.cp >= 0x20) {
            char enc[4];
            int n = kstd::utf8_encode(ev.cp, enc);
            size_t l = kstd::strlen(buf);
            if (focus_ == Focus::RENAME && !ident_char(static_cast<char>(ev.cp))) return true;
            if (focus_ == Focus::GOTO && !(ev.cp >= '0' && ev.cp <= '9')) return true;
            if (l + static_cast<size_t>(n) < cap) { memcpy(buf + l, enc, static_cast<size_t>(n)); buf[l + static_cast<size_t>(n)] = 0; }
            return true;
        }
        return true;
    }

    bool tree_key(const InputEvent& ev) {
        kvec<int>& rows = scratch_;
        rows.clear();
        flatten_tree(workspace_, 0, rows, nullptr);
        int pos = -1;
        for (size_t i = 0; i < rows.size; ++i) if (rows[i] == tree_sel_) pos = static_cast<int>(i);
        if (ev.key == Key::UP) { if (rows.size) tree_sel_ = rows[static_cast<size_t>(pos > 0 ? pos - 1 : 0)]; return true; }
        if (ev.key == Key::DOWN) { if (rows.size) tree_sel_ = rows[static_cast<size_t>(pos + 1 < static_cast<int>(rows.size) ? pos + 1 : pos < 0 ? 0 : pos)]; return true; }
        if (ev.key == Key::ENTER || ev.key == Key::RIGHT) { if (fs_->is_valid(tree_sel_)) { if (fs_->node(tree_sel_).is_dir) toggle_expand(tree_sel_); else open_file(tree_sel_); } return true; }
        if (ev.key == Key::LEFT) { if (is_expanded(tree_sel_)) toggle_expand(tree_sel_); return true; }
        if (ev.key == Key::ESC) { focus_ = Focus::EDITOR; return true; }
        return true;
    }
    bool is_expanded(int n) const { for (size_t i = 0; i < expanded_.size; ++i) if (expanded_[i] == n) return true; return false; }
    void toggle_expand(int n) {
        for (size_t i = 0; i < expanded_.size; ++i) if (expanded_[i] == n) { expanded_.erase(i); return; }
        expanded_.push(n);
    }
    void flatten_tree(int dir, int depth, kvec<int>& out, kvec<int>* depths) {
        kvec<int> kids;
        fs_->children_of(dir, kids);
        for (size_t i = 0; i < kids.size && out.size < 2000; ++i) {
            out.push(kids[i]);
            if (depths) depths->push(depth);
            if (fs_->node(kids[i]).is_dir && is_expanded(kids[i]) && depth < 12) flatten_tree(kids[i], depth + 1, out, depths);
        }
        kids.release();
    }
    void ensure_visible(Tab& t) {
        int32_t l = line_of(t, t.cursor);
        if (l < t.top) t.top = l;
        if (l >= t.top + editor_rows_) t.top = l - editor_rows_ + 1;
        int32_t c = col_of(t, t.cursor);
        if (c < t.left) t.left = c;
        if (c >= t.left + editor_cols_ - 1) t.left = c - editor_cols_ + 2;
    }

    // ------------------------------------------------------------ desenho
    int32_t tool_button(Compositor& g, int32_t x, Rect tb, uint16_t icon, const char* label, H kind, bool primary, bool toggled = false) {
        const Theme& th = *th_;
        int32_t s = s_;
        Font f = ui_font(13, Weight::MEDIUM);
        int32_t w = 34 * s + g.text_width(label, f) + 12 * s;
        if (x + w > tb.right() - 8 * s) return x;
        Rect r = {x, tb.y + 7 * s, w, tb.h - 14 * s};
        g.fill_round(r, 7 * s, primary ? th.accent : (toggled ? th.accent_soft : th.input));
        g.icon_center({r.x + 9 * s, r.y, 16 * s, r.h}, 14 * s, icon, primary ? th.on_accent : (toggled ? th.accent : th.text2));
        g.text(r.x + 31 * s, g.vcenter(r, f), label, primary ? th.on_accent : th.text, f);
        hot(r, kind);
        return x + w + 6 * s;
    }

    void render_tree(Compositor& g, Rect r, Color acc, const char* title) {
        const Theme& th = *th_;
        int32_t s = s_;
        g.fill_rect(r, th.window_alt);
        g.fill_rect(r.right() - 1, r.y, 1, r.h, th.divider);
        Font cap = ui_font(11, Weight::SEMIBOLD), f = ui_font(13), fb = ui_font(13, Weight::SEMIBOLD);
        g.text(r.x + 14 * s, r.y + 10 * s, title, focus_ == Focus::TREE && focused_ ? acc : th.text3, cap, r.w - 28 * s);
        g.icon_center({r.x + 12 * s, r.y + 26 * s, 16 * s, 20 * s}, 14 * s, gfont::ICON_FOLDER, th.yellow);
        g.text(r.x + 32 * s, g.vcenter({r.x, r.y + 26 * s, r.w, 20 * s}, fb), fs_->node(workspace_).name, th.text, fb, r.w - 44 * s);
        kvec<int> rows, depths;
        flatten_tree(workspace_, 0, rows, &depths);
        int32_t rh = 24 * s;
        int32_t y0 = r.y + 52 * s;
        int32_t vis = kstd::max_i32(1, (r.bottom() - y0) / rh);
        int sel_pos = 0;
        for (size_t i = 0; i < rows.size; ++i) if (rows[i] == tree_sel_) sel_pos = static_cast<int>(i);
        if (sel_pos < tree_scroll_) tree_scroll_ = sel_pos;
        if (sel_pos >= tree_scroll_ + vis) tree_scroll_ = sel_pos - vis + 1;
        Rect c = g.clip();
        g.set_clip(r.intersect(c));
        for (int32_t i = 0; i < vis && static_cast<size_t>(tree_scroll_ + i) < rows.size; ++i) {
            size_t k = static_cast<size_t>(tree_scroll_ + i);
            int node = rows[k];
            const OmniNode& nd = fs_->node(node);
            Rect row = {r.x + 6 * s, y0 + i * rh, r.w - 12 * s, rh - 2 * s};
            bool open_tab = active_tab() && active_tab()->node == node;
            if (node == tree_sel_ && focus_ == Focus::TREE) g.fill_round(row, 6 * s, with_alpha(acc, th.dark ? 70 : 45));
            else if (open_tab) g.fill_round(row, 6 * s, th.hover);
            int32_t x = row.x + (6 + depths[k] * 14) * s;
            if (nd.is_dir) g.icon_center({x, row.y, 12 * s, row.h}, 10 * s, is_expanded(node) ? gfont::ICON_CHEV_DOWN : gfont::ICON_CHEV_RIGHT, th.text3);
            g.icon_center({x + 14 * s, row.y, 16 * s, row.h}, 14 * s, nd.is_dir ? gfont::ICON_FOLDER : gfont::ICON_FILE, nd.is_dir ? th.yellow : lang_color(lang_of(nd.name)));
            g.text(x + 36 * s, g.vcenter(row, f), nd.name, open_tab ? th.text : th.text2, f, row.right() - x - 40 * s);
            hot(row, H::TREE_ROW, node);
        }
        g.set_clip(c);
        rows.release();
        depths.release();
    }

    static Color lang_color(Lang l) {
        switch (l) {
            case Lang::C: case Lang::CPP: return {90, 150, 230, 255};
            case Lang::PYTHON: return {240, 200, 60, 255};
            case Lang::JAVA: return {230, 120, 50, 255};
            case Lang::KOTLIN: return {170, 110, 250, 255};
            case Lang::SWIFT: return {250, 100, 60, 255};
            case Lang::JS: return {240, 220, 80, 255};
            case Lang::MARKDOWN: return {120, 200, 240, 255};
            case Lang::JSON: return {160, 200, 120, 255};
            case Lang::SHELL: return {120, 220, 140, 255};
            default: return {150, 160, 180, 255};
        }
    }
    Color tk_color(Tk k, Color acc) const {
        bool dark = !th_ || th_->dark;
        switch (k) {
            case Tk::KEYWORD: return dark ? Color{198, 120, 221, 255} : Color{166, 38, 164, 255};
            case Tk::TYPE:    return dark ? Color{86, 182, 194, 255}  : Color{1, 132, 188, 255};
            case Tk::STRING:  return dark ? Color{152, 195, 121, 255} : Color{80, 161, 79, 255};
            case Tk::NUMBER:  return dark ? Color{209, 154, 102, 255} : Color{152, 104, 1, 255};
            case Tk::COMMENT: return dark ? Color{110, 120, 140, 255} : Color{160, 161, 167, 255};
            case Tk::PREPROC: return dark ? Color{224, 108, 117, 255} : Color{228, 86, 73, 255};
            case Tk::FUNC:    return dark ? Color{97, 175, 239, 255}  : Color{64, 120, 242, 255};
            case Tk::HEADING: return acc;
            case Tk::KEY:     return dark ? Color{229, 192, 123, 255} : Color{193, 132, 1, 255};
            case Tk::PUNCT:   return dark ? Color{171, 178, 191, 255} : Color{56, 58, 66, 255};
            default:          return th_ ? th_->text : Color{220, 223, 228, 255};
        }
    }

    void render_editor(Compositor& g, Rect r, Color acc) {
        const Theme& th = *th_;
        int32_t s = s_;
        g.fill_rect(r, th.code_bg);
        // abas
        Rect tabs = {r.x, r.y, r.w, 34 * s};
        g.fill_rect(tabs, th.window_alt);
        g.hline(tabs.x, tabs.right(), tabs.bottom() - 1, th.divider);
        Font tf = ui_font(13), tfa = ui_font(13, Weight::MEDIUM);
        int32_t x = tabs.x;
        for (int i = 0; i < ntabs_; ++i) {
            const char* nm = fs_->node(tabs_[i].node).name;
            bool act = i == active_;
            int32_t w = kstd::min_i32(g.text_width(nm, act ? tfa : tf) + 60 * s, 200 * s);
            if (x + w > tabs.right()) break;
            Rect tr = {x, tabs.y, w, tabs.h};
            if (act) { g.fill_rect(tr, th.code_bg); g.fill_rect(tr.x, tr.y, tr.w, 2 * s, acc); }
            g.fill_rect(tr.right() - 1, tr.y + 8 * s, 1, tr.h - 16 * s, th.divider);
            g.icon_center({tr.x + 10 * s, tr.y, 16 * s, tr.h}, 13 * s, gfont::ICON_FILE, lang_color(tabs_[i].lang));
            g.text(tr.x + 30 * s, g.vcenter(tr, act ? tfa : tf), nm, act ? th.text : th.text2, act ? tfa : tf, w - 58 * s);
            hot(tr, H::TAB, i);
            Rect cx = {tr.right() - 24 * s, tr.y + (tr.h - 16 * s) / 2, 16 * s, 16 * s};
            if (tabs_[i].dirty) g.fill_round({cx.x + 4 * s, cx.y + 4 * s, 8 * s, 8 * s}, 4 * s, acc);
            else g.icon_center(cx, 9 * s, gfont::ICON_CLOSE, act ? th.text2 : th.text3);
            hot(cx, H::TAB_CLOSE, i);
            x += w;
        }
        Rect body = {r.x, tabs.bottom(), r.w, r.h - tabs.h};
        // barra de busca/renomear/ir para linha
        if (focus_ == Focus::FIND || focus_ == Focus::REPLACE || focus_ == Focus::RENAME || focus_ == Focus::ASK || focus_ == Focus::GOTO) {
            Rect fb = {body.x, body.y, body.w, 36 * s};
            g.fill_rect(fb, th.window_alt);
            g.hline(fb.x, fb.right(), fb.bottom() - 1, th.divider);
            char l[220];
            uint16_t ic = gfont::ICON_SEARCH;
            if (focus_ == Focus::RENAME) { ic = gfont::ICON_EDIT; kstd::strcpy_safe(l, "Renomear '", sizeof(l)); kstd::strcat_safe(l, rename_from_, sizeof(l)); kstd::strcat_safe(l, "' para: ", sizeof(l)); kstd::strcat_safe(l, rename_, sizeof(l)); }
            else if (focus_ == Focus::ASK) { ic = gfont::ICON_SPLIT; kstd::strcpy_safe(l, "Assistente — símbolo: ", sizeof(l)); kstd::strcat_safe(l, ask_, sizeof(l)); }
            else if (focus_ == Focus::GOTO) { ic = gfont::ICON_CODE; kstd::strcpy_safe(l, "Ir para a linha: ", sizeof(l)); kstd::strcat_safe(l, goto_, sizeof(l)); }
            else { kstd::strcpy_safe(l, "Buscar: ", sizeof(l)); kstd::strcat_safe(l, find_, sizeof(l)); if (replace_mode_) { kstd::strcat_safe(l, "   Substituir por: ", sizeof(l)); kstd::strcat_safe(l, replace_, sizeof(l)); } }
            Rect field = {fb.x + 10 * s, fb.y + 6 * s, kstd::min_i32(fb.w - 20 * s, 560 * s), fb.h - 12 * s};
            g.fill_round(field, 7 * s, th.input);
            g.icon_center({field.x + 8 * s, field.y, 16 * s, field.h}, 13 * s, ic, acc);
            Font ff = ui_font(13);
            int32_t ex = g.text(field.x + 30 * s, g.vcenter(field, ff), l, th.text, ff, field.w - 40 * s);
            g.fill_rect(ex + s, field.y + 6 * s, 2 * s, field.h - 12 * s, acc);
            body.y += fb.h; body.h -= fb.h;
        }
        Tab* t = cur();
        if (!t) {
            Font f = ui_font(14);
            g.icon_center({body.x, body.y + body.h / 2 - 60 * s, body.w, 48 * s}, 40 * s, gfont::ICON_CODE, th.text3);
            g.text_center({body.x, body.y + body.h / 2, body.w, 20 * s}, "Abra um arquivo no explorador (Ctrl+1) ou crie um com Ctrl+N", th.text2, f);
            return;
        }
        layout(*t);
        Font cf = code_font(), nf = out_font();
        int32_t nlines = static_cast<int32_t>(t->lines.size);
        int32_t digits = nlines >= 10000 ? 5 : nlines >= 1000 ? 4 : 3;
        int32_t gutter = (digits + 2) * g.mono_advance(nf) + 8 * s;
        Rect text = {body.x + gutter + 10 * s, body.y + 6 * s, body.w - gutter - 18 * s, body.h - 8 * s};
        editor_rows_ = kstd::max_i32(1, text.h / lh_);
        editor_cols_ = kstd::max_i32(10, text.w / cw_);
        ensure_visible(*t);
        t->top = kstd::clamp_i32(t->top, 0, kstd::max_i32(0, nlines - 1));
        g.fill_rect(body.x + gutter, body.y, 1, body.h, th.divider);
        hot(text, H::EDITOR);
        int32_t cur_line = line_of(*t, t->cursor);
        size_t sa = 0, sb = 0;
        bool has_sel = sel_range(*t, sa, sb);
        Rect clip = g.clip();
        Color cur_bg = th.dark ? Color{255, 255, 255, 10} : Color{0, 0, 0, 10};
        for (int32_t row = 0; row < editor_rows_ && t->top + row < nlines; ++row) {
            int32_t li = t->top + row;
            int32_t y = text.y + row * lh_;
            size_t b = t->lines[static_cast<size_t>(li)], e = line_end(*t, li);
            char num[12];
            kstd::u64_to_str(static_cast<uint64_t>(li + 1), num);
            g.set_clip(clip);
            if (li == cur_line) g.fill_rect(body.x, y, body.w, lh_, cur_bg);
            g.text_right(body.x + gutter - 10 * s, g.vcenter({0, y, 1, lh_}, nf), num, li == cur_line ? th.text : th.text3, nf);
            g.set_clip(text.intersect(clip));
            // selecao
            if (has_sel && sb > b && sa <= e) {
                size_t x0 = sa > b ? sa : b, x1 = sb < e ? sb : e;
                int32_t c0 = col_of(*t, x0) - t->left, c1 = col_of(*t, x1) - t->left + (sb > e ? 1 : 0);
                g.fill_rect(text.x + c0 * cw_, y, (c1 - c0) * cw_, lh_, with_alpha(acc, th.dark ? 80 : 60));
            }
            // texto com realce (cada token na coluna exata da grade monoespacada)
            const char* s0 = t->text.c_str() + b;
            int32_t left = t->left;
            int32_t ty = g.vcenter({0, y, 1, lh_}, cf);
            Highlighter::line(t->lang, s0, e - b, t->states[static_cast<size_t>(li)], [&](size_t a, size_t z, Tk k) {
                int32_t col = 0;
                for (const char* p = s0; p < s0 + a;) { kstd::utf8_next(p); ++col; }
                char tmp[256];
                size_t n = 0;
                for (const char* p = s0 + a; p < s0 + z && n < sizeof(tmp) - 5;) {
                    if (*p == '\t') { tmp[n++] = ' '; ++p; continue; }
                    const char* q = p; kstd::utf8_next(q);
                    while (p < q && n < sizeof(tmp) - 5) tmp[n++] = *p++;
                }
                tmp[n] = 0;
                const char* draw = tmp;
                int32_t skip = left - col;
                while (skip > 0 && *draw) { kstd::utf8_next(draw); --skip; ++col; }
                int32_t px = text.x + (col - left) * cw_;
                if (px < text.right() && *draw) g.text(px, ty, draw, tk_color(k, acc), cf);
            });
            // cursor
            if (li == cur_line && focused_ && focus_ == Focus::EDITOR) {
                int32_t cc = col_of(*t, t->cursor) - t->left;
                g.fill_rect(text.x + cc * cw_, y + 2 * s, 2 * s, lh_ - 4 * s, acc);
            }
        }
        g.set_clip(clip);
        // barra de rolagem
        if (nlines > editor_rows_) {
            Rect track = {body.right() - 8 * s, body.y + 4 * s, 4 * s, body.h - 8 * s};
            int32_t th_h = kstd::max_i32(24 * s, track.h * editor_rows_ / nlines);
            int32_t ty = track.y + (track.h - th_h) * t->top / kstd::max_i32(1, nlines - editor_rows_);
            g.fill_round({track.x, ty, track.w, th_h}, 2 * s, with_alpha(th.text, 70));
        }
        // popup de autocompletar
        if (completing_ && completions_.size) {
            Font pf = ui_font(13), kf = ui_font(11);
            int32_t cc = col_of(*t, t->cursor) - t->left;
            int32_t cy = text.y + (cur_line - t->top + 1) * lh_;
            int32_t ih = 24 * s;
            int32_t pw = 260 * s, ph = static_cast<int32_t>(completions_.size) * ih + 8 * s;
            Rect pr = {kstd::min_i32(text.x + cc * cw_, text.right() - pw), cy, pw, ph};
            if (pr.bottom() > body.bottom()) pr.y = cy - lh_ - ph;
            g.shadow(pr, 10 * s);
            g.fill_round(pr, 8 * s, th.card);
            for (size_t i = 0; i < completions_.size; ++i) {
                Rect it = {pr.x + 4 * s, pr.y + 4 * s + static_cast<int32_t>(i) * ih, pw - 8 * s, ih};
                if (static_cast<int>(i) == complete_sel_) g.fill_round(it, 5 * s, with_alpha(acc, th.dark ? 90 : 60));
                int c = completions_[i];
                g.icon_center({it.x + 4 * s, it.y, 16 * s, it.h}, 12 * s, c >= 0 ? gfont::ICON_CODE : gfont::ICON_TEXT, c >= 0 ? acc : th.text3);
                g.text(it.x + 26 * s, g.vcenter(it, pf), completion_text(c), th.text, pf, 150 * s);
                g.text_right(it.right() - 8 * s, g.vcenter(it, kf), c >= 0 ? symbols_[static_cast<size_t>(c)].kind : "palavra", th.text3, kf);
                hot(it, H::COMPLETE_ITEM, static_cast<int32_t>(i));
            }
        }
    }

    void render_assistant(Compositor& g, Rect r, Color acc) {
        const Theme& th = *th_;
        int32_t s = s_;
        g.fill_rect(r, th.window_alt);
        g.fill_rect(r.x, r.y, 1, r.h, th.divider);
        Font cap = ui_font(11, Weight::SEMIBOLD), f = ui_font(13), fs = ui_font(12);
        g.icon_center({r.x + 12 * s, r.y + 8 * s, 16 * s, 16 * s}, 14 * s, gfont::ICON_SPLIT, acc);
        g.text(r.x + 34 * s, r.y + 10 * s, "ASSISTENTE LOCAL", th.text3, cap, r.w - 44 * s);
        g.text(r.x + 14 * s, r.y + 30 * s, "Análise estática do projeto, sem rede", th.text3, fs, r.w - 28 * s);
        int32_t y = r.y + 54 * s;
        Tab* t = cur();
        char l[128];
        if (t) {
            layout(*t);
            int defs = 0;
            for (size_t i = 0; i < symbols_.size; ++i) if (symbols_[i].node == t->node) ++defs;
            kstd::strcpy_safe(l, lang_name(t->lang), sizeof(l));
            kstd::strcat_safe(l, " · ", sizeof(l));
            kstd::cat_u64(l, t->lines.size, sizeof(l));
            kstd::strcat_safe(l, " linhas · ", sizeof(l));
            kstd::cat_u64(l, static_cast<uint64_t>(defs), sizeof(l));
            kstd::strcat_safe(l, " símbolos", sizeof(l));
            g.text(r.x + 14 * s, y, l, th.text, f, r.w - 28 * s);
            y += 22 * s;
            char w[48];
            word_at_cursor(*t, w, sizeof(w));
            if (ask_[0]) kstd::strcpy_safe(w, ask_, sizeof(w));
            if (w[0]) {
                int refs = count_references(w);
                Rect card = {r.x + 10 * s, y, r.w - 20 * s, 48 * s};
                g.fill_round(card, 8 * s, th.card);
                kstd::strcpy_safe(l, w, sizeof(l));
                g.text(card.x + 10 * s, card.y + 8 * s, l, acc, ui_font(13, Weight::SEMIBOLD), card.w - 20 * s);
                l[0] = 0; kstd::cat_u64(l, static_cast<uint64_t>(refs), sizeof(l)); kstd::strcat_safe(l, " referências no projeto", sizeof(l));
                for (size_t i = 0; i < symbols_.size; ++i) if (kstd::streq(symbols_[i].name, w)) {
                    kstd::strcat_safe(l, " · ", sizeof(l)); kstd::strcat_safe(l, fs_->node(symbols_[i].node).name, sizeof(l)); kstd::strcat_safe(l, ":", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(symbols_[i].line), sizeof(l));
                    break;
                }
                g.text(card.x + 10 * s, card.y + 27 * s, l, th.text2, fs, card.w - 20 * s);
                y += card.h + 8 * s;
            }
            g.text(r.x + 14 * s, y, "F12 definição · F2 renomear · Ctrl+Espaço completar", th.text3, fs, r.w - 28 * s);
            y += 24 * s;
        }
        g.hline(r.x + 12 * s, r.right() - 12 * s, y, th.divider);
        y += 10 * s;
        g.text(r.x + 14 * s, y, "SÍMBOLOS DO PROJETO", th.text3, cap);
        y += 20 * s;
        Rect c = g.clip();
        g.set_clip(r.intersect(c));
        for (size_t i = 0; i < symbols_.size && y + 22 * s < r.bottom(); ++i) {
            Rect it = {r.x + 8 * s, y, r.w - 16 * s, 22 * s};
            bool here = t && symbols_[i].node == t->node;
            bool type = kstd::streq(symbols_[i].kind, "classe") || kstd::streq(symbols_[i].kind, "tipo");
            g.icon_center({it.x + 2 * s, it.y, 16 * s, it.h}, 12 * s, type ? gfont::ICON_CUBE : gfont::ICON_CODE, type ? th.teal : (here ? acc : th.text3));
            g.text(it.x + 24 * s, g.vcenter(it, f), symbols_[i].name, here ? th.text : th.text2, f, it.w - 100 * s);
            g.text_right(it.right() - 4 * s, g.vcenter(it, fs), symbols_[i].kind, th.text3, fs);
            hot(it, H::ASSIST_ITEM, static_cast<int32_t>(i));
            y += 24 * s;
        }
        g.set_clip(c);
    }

    void render_bottom(Compositor& g, Rect r, Color acc, const char* out_title) {
        const Theme& th = *th_;
        int32_t s = s_;
        g.fill_rect(r, th.window_alt);
        g.fill_rect(r.x, r.y, r.w, 1, th.divider);
        const char* names[3] = {out_title, "Problemas", "Terminal"};
        const uint16_t icons[3] = {gfont::ICON_LIST, gfont::ICON_WARN, gfont::ICON_TERMINAL};
        Font tf = ui_font(12, Weight::MEDIUM), bf = ui_font(11, Weight::SEMIBOLD);
        int32_t x = r.x + 8 * s;
        for (int i = 0; i < 3; ++i) {
            bool act = static_cast<int>(bottom_) == i;
            int32_t w = 30 * s + g.text_width(names[i], tf) + 12 * s;
            char badge[12] = "";
            if (i == 1 && problems_.size) { kstd::cat_u64(badge, problems_.size, sizeof(badge)); w += g.text_width(badge, bf) + 14 * s; }
            Rect tr = {x, r.y + 4 * s, w, 26 * s};
            if (act) g.fill_round(tr, 6 * s, th.hover);
            g.icon_center({tr.x + 8 * s, tr.y, 14 * s, tr.h}, 12 * s, icons[i], act ? acc : th.text3);
            int32_t ex = g.text(tr.x + 28 * s, g.vcenter(tr, tf), names[i], act ? th.text : th.text2, tf);
            if (badge[0]) {
                Rect br = {ex + 6 * s, tr.y + 6 * s, g.text_width(badge, bf) + 10 * s, tr.h - 12 * s};
                g.fill_round(br, br.h / 2, th.red);
                g.text_center(br, badge, th.on_accent, bf);
            }
            hot(tr, H::BOTTOM_TAB, i);
            x += w + 4 * s;
        }
        Rect body = {r.x + 12 * s, r.y + 36 * s, r.w - 24 * s, r.h - 40 * s};
        if (bottom_ == Bottom::TERMINAL) g.fill_round({body.x - 6 * s, body.y - 4 * s, body.w + 12 * s, body.h + 4 * s}, 6 * s, th.term_bg);
        hot(body, H::BOTTOM);
        Rect c = g.clip();
        g.set_clip(body.intersect(c));
        Font of = out_font(), pf = ui_font(13);
        int32_t lh = 18 * s;
        int32_t rows = kstd::max_i32(1, body.h / lh);
        int32_t ocw = kstd::max_i32(1, g.mono_advance(of));
        if (bottom_ == Bottom::PROBLEMS) {
            if (!problems_.size) {
                g.icon_center({body.x, body.y, 16 * s, lh}, 13 * s, gfont::ICON_CHECK, th.green);
                g.text(body.x + 22 * s, g.vcenter({0, body.y, 1, lh}, pf), "Nenhum problema encontrado (Ctrl+F7 verifica o arquivo atual)", th.text2, pf);
            }
            for (size_t i = 0; i < problems_.size && static_cast<int32_t>(i) < rows; ++i) {
                const Problem& p = problems_[i];
                Rect it = {body.x, body.y + static_cast<int32_t>(i) * lh, body.w, lh};
                g.icon_center({it.x, it.y, 16 * s, it.h}, 13 * s, p.error ? gfont::ICON_BUG : gfont::ICON_WARN, p.error ? th.red : th.orange);
                int32_t xx = g.text(it.x + 22 * s, g.vcenter(it, pf), p.msg, th.text, pf, it.w * 2 / 3);
                char loc[160];
                kstd::strcpy_safe(loc, p.file, sizeof(loc)); kstd::strcat_safe(loc, ":", sizeof(loc)); kstd::cat_u64(loc, static_cast<uint64_t>(p.line), sizeof(loc));
                g.text(xx + 10 * s, g.vcenter(it, pf), loc, th.text3, pf, it.right() - xx - 10 * s);
                hot(it, H::PROBLEM, static_cast<int32_t>(i));
            }
        } else {
            Console& con = bottom_ == Bottom::TERMINAL ? term_con_ : out_con_;
            con.set_columns(kstd::max_i32(20, body.w / ocw));
            int32_t total = con.line_count();
            int32_t hist = bottom_ == Bottom::TERMINAL ? rows - 1 : rows;
            int32_t first = kstd::max_i32(0, total - hist);
            int32_t drawn = 0;
            for (int32_t i = 0; i < hist && first + i < total; ++i, ++drawn) {
                Tone tn;
                const char* l = con.text_at(first + i, tn);
                Color col = tn == Tone::ERR ? th.red : tn == Tone::OK ? th.green : tn == Tone::WARN ? th.orange : tn == Tone::ACCENT ? acc : tn == Tone::DIM ? th.text3 : th.text;
                g.text(body.x, g.vcenter({0, body.y + i * lh, 1, lh}, of), l, col, of, body.w);
            }
            if (bottom_ == Bottom::TERMINAL) {
                char pr[200];
                term_.prompt(pr, sizeof(pr));
                int32_t y = body.y + drawn * lh;
                int32_t yy = g.vcenter({0, y, 1, lh}, of);
                int32_t xx = g.text(body.x, yy, pr, acc, of);
                xx = g.text(xx, yy, term_.input(), th.text, of, body.right() - xx);
                if (focus_ == Focus::TERMINAL && focused_) g.fill_rect(body.x + (static_cast<int32_t>(kstd::utf8_len(pr)) + term_.cursor_cp()) * ocw, y + 3 * s, 2 * s, lh - 6 * s, acc);
            }
        }
        g.set_clip(c);
    }

    void render_status(Compositor& g, Rect r, Color acc) {
        const Theme& th = *th_;
        int32_t s = s_;
        g.fill_rect(r, acc);
        Color fg = th.on_accent;
        Font f = ui_font(12), fb = ui_font(12, Weight::SEMIBOLD);
        int32_t x = r.x + 10 * s;
        g.icon_center({x, r.y, 14 * s, r.h}, 12 * s, gfont::ICON_BRANCH, fg);
        x = g.text(x + 20 * s, g.vcenter(r, fb), profile_info(profile_).name, fg, fb) + 16 * s;
        Tab* t = cur();
        char rgt[160] = "";
        if (status_[0]) { kstd::strcat_safe(rgt, status_, sizeof(rgt)); kstd::strcat_safe(rgt, "    ", sizeof(rgt)); }
        if (t) {
            kstd::strcat_safe(rgt, "Ln ", sizeof(rgt)); kstd::cat_u64(rgt, static_cast<uint64_t>(line_of(*t, t->cursor) + 1), sizeof(rgt));
            kstd::strcat_safe(rgt, ", Col ", sizeof(rgt)); kstd::cat_u64(rgt, static_cast<uint64_t>(col_of(*t, t->cursor) + 1), sizeof(rgt));
            kstd::strcat_safe(rgt, "    ", sizeof(rgt)); kstd::strcat_safe(rgt, lang_name(t->lang), sizeof(rgt));
            kstd::strcat_safe(rgt, "    UTF-8    LF", sizeof(rgt));
        }
        if (g.text_width(rgt, f) > r.w * 3 / 5 && t) {               // nao cabe: so posicao e linguagem
            rgt[0] = 0;
            kstd::strcat_safe(rgt, "Ln ", sizeof(rgt)); kstd::cat_u64(rgt, static_cast<uint64_t>(line_of(*t, t->cursor) + 1), sizeof(rgt)); kstd::strcat_safe(rgt, ":", sizeof(rgt));
            kstd::cat_u64(rgt, static_cast<uint64_t>(col_of(*t, t->cursor) + 1), sizeof(rgt)); kstd::strcat_safe(rgt, "  ", sizeof(rgt)); kstd::strcat_safe(rgt, lang_name(t->lang), sizeof(rgt));
        }
        int32_t rw = g.text_width(rgt, f);
        g.text_right(r.right() - 10 * s, g.vcenter(r, f), rgt, fg, f);
        if (t) {
            char p[96];
            fs_->build_path(t->node, p, sizeof(p));
            if (t->dirty) kstd::strcat_safe(p, "  ●", sizeof(p));
            g.icon_center({x, r.y, 14 * s, r.h}, 12 * s, gfont::ICON_FILE, fg);
            g.text(x + 20 * s, g.vcenter(r, f), p, fg, f, kstd::max_i32(0, r.right() - rw - x - 46 * s));
        }
    }
};
} // namespace ide

