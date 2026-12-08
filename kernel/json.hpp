#pragma once
// JSON (RFC 8259) para o kernel — v2.6.
// DOM compacto: um vetor de nos com indices (pai/primeiro filho/proximo irmao)
// e um buffer unico de strings ja decodificadas (\uXXXX e pares substitutos ->
// UTF-8). Sem excecoes, sem recursao (pilha explicita), profundidade limitada
// e entrada nunca lida fora dos limites. Usado pelo Clima (Open-Meteo, INMET,
// METAR) e pela sincronizacao de contatos.
#include "../include/types.hpp"
#include "heap.hpp"

namespace json {

enum class Type : uint8_t { NUL, BOOL, NUM, STR, ARR, OBJ };

struct Node {
    Type     type = Type::NUL;
    bool     b = false;
    int32_t  parent = -1, first = -1, next = -1, last = -1;
    uint32_t count = 0;            // filhos (ARR/OBJ)
    uint32_t key_off = 0, key_len = 0;   // chave quando o pai e OBJ
    uint32_t str_off = 0, str_len = 0;   // STR
    double   num = 0;
};

// Converte numero JSON (ja validado pela gramatica) em double. Exato para
// inteiros ate 2^53 e para decimais com ate ~15 digitos significativos.
inline double to_double(const char* s, size_t n) {
    size_t i = 0;
    bool neg = false;
    if (i < n && s[i] == '-') { neg = true; ++i; }
    double ip = 0;
    while (i < n && s[i] >= '0' && s[i] <= '9') ip = ip * 10 + (s[i++] - '0');
    double fp = 0, scale = 1;
    if (i < n && s[i] == '.') {
        ++i;
        while (i < n && s[i] >= '0' && s[i] <= '9') { fp = fp * 10 + (s[i++] - '0'); scale *= 10; }
    }
    double v = ip + fp / scale;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        bool en = false;
        if (i < n && (s[i] == '+' || s[i] == '-')) en = s[i++] == '-';
        int e = 0;
        while (i < n && s[i] >= '0' && s[i] <= '9') { if (e < 400) e = e * 10 + (s[i] - '0'); ++i; }
        double p = 1, b = 10;
        while (e) { if (e & 1) p *= b; b *= b; e >>= 1; }
        v = en ? v / p : v * p;
    }
    return neg ? -v : v;
}

class Doc {
public:
    static constexpr int MAX_DEPTH = 64;
    static constexpr size_t MAX_NODES = 65536;
    static constexpr size_t MAX_STR_BYTES = 8ULL << 20;

    bool parse(const char* src, size_t n) {
        clear();
        src_ = src; n_ = n; pos_ = 0; err_ = nullptr;
        int32_t stack[MAX_DEPTH];
        int depth = 0;
        bool want_key = false;
        uint32_t pend_koff = 0, pend_klen = 0;
        bool have_key = false;
        ws();
        if (pos_ >= n_) return fail("documento vazio");
        for (;;) {
            ws();
            if (pos_ >= n_) return fail("fim inesperado");
            int32_t parent = depth ? stack[depth - 1] : -1;
            char c = src_[pos_];
            if (parent >= 0 && nodes_[static_cast<size_t>(parent)].type == Type::OBJ && want_key) {
                if (c == '}' && nodes_[static_cast<size_t>(parent)].count == 0) { ++pos_; --depth; goto after_value; }
                if (c != '"') return fail("esperava chave");
                if (!read_string(pend_koff, pend_klen)) return false;
                ws();
                if (pos_ >= n_ || src_[pos_] != ':') return fail("esperava ':'");
                ++pos_;
                have_key = true;
                want_key = false;
                continue;
            }
            if (parent >= 0 && nodes_[static_cast<size_t>(parent)].type == Type::ARR && c == ']' &&
                nodes_[static_cast<size_t>(parent)].count == 0) { ++pos_; --depth; goto after_value; }
            {
                int32_t id = add(parent);
                if (id < 0) return fail("memoria insuficiente");
                Node& nd = nodes_[static_cast<size_t>(id)];
                if (have_key) { nd.key_off = pend_koff; nd.key_len = pend_klen; have_key = false; }
                if (c == '{' || c == '[') {
                    nd.type = c == '{' ? Type::OBJ : Type::ARR;
                    ++pos_;
                    if (depth >= MAX_DEPTH) return fail("aninhamento profundo demais");
                    stack[depth++] = id;
                    want_key = nd.type == Type::OBJ;
                    continue;
                } else if (c == '"') {
                    uint32_t o, l;
                    if (!read_string(o, l)) return false;
                    Node& s = nodes_[static_cast<size_t>(id)];
                    s.type = Type::STR; s.str_off = o; s.str_len = l;
                } else if (c == 't' || c == 'f' || c == 'n') {
                    const char* w = c == 't' ? "true" : (c == 'f' ? "false" : "null");
                    size_t wl = kstd::strlen(w);
                    if (pos_ + wl > n_ || memcmp(src_ + pos_, w, wl) != 0) return fail("literal invalido");
                    pos_ += wl;
                    nd.type = c == 'n' ? Type::NUL : Type::BOOL;
                    nd.b = c == 't';
                } else if (c == '-' || (c >= '0' && c <= '9')) {
                    size_t st = pos_;
                    if (!scan_number()) return fail("numero invalido");
                    nodes_[static_cast<size_t>(id)].type = Type::NUM;
                    nodes_[static_cast<size_t>(id)].num = to_double(src_ + st, pos_ - st);
                } else return fail("valor invalido");
            }
        after_value:
            if (!depth) { ws(); if (pos_ != n_) return fail("lixo depois do documento"); return true; }
            ws();
            if (pos_ >= n_) return fail("fim inesperado");
            {
                int32_t top = stack[depth - 1];
                Type tt = nodes_[static_cast<size_t>(top)].type;
                char d = src_[pos_];
                if (d == ',') { ++pos_; want_key = tt == Type::OBJ; continue; }
                if ((tt == Type::OBJ && d == '}') || (tt == Type::ARR && d == ']')) { ++pos_; --depth; goto after_value; }
                return fail("esperava ',' ou fechamento");
            }
        }
    }

    void clear() { nodes_.clear(); strs_.clear(); }
    void release() { nodes_.release(); strs_.release(); }

    const char* error() const { return err_ ? err_ : ""; }
    size_t      error_pos() const { return pos_; }
    size_t      size() const { return nodes_.size; }
    int32_t     root() const { return nodes_.size ? 0 : -1; }
    const Node* node(int32_t i) const { return (i >= 0 && static_cast<size_t>(i) < nodes_.size) ? &nodes_.data[i] : nullptr; }
    Type        type(int32_t i) const { const Node* n = node(i); return n ? n->type : Type::NUL; }

    // Navegacao
    int32_t get(int32_t obj, const char* key) const {
        const Node* o = node(obj);
        if (!o || o->type != Type::OBJ) return -1;
        size_t kl = kstd::strlen(key);
        for (int32_t c = o->first; c >= 0; c = nodes_.data[c].next) {
            const Node& n = nodes_.data[c];
            if (n.key_len == kl && strs_.data && memcmp(strs_.data + n.key_off, key, kl) == 0) return c;
        }
        return -1;
    }
    int32_t at(int32_t arr, uint32_t idx) const {
        const Node* a = node(arr);
        if (!a || (a->type != Type::ARR && a->type != Type::OBJ)) return -1;
        int32_t c = a->first;
        for (uint32_t i = 0; c >= 0 && i < idx; ++i) c = nodes_.data[c].next;
        return c;
    }
    int32_t first(int32_t i) const { const Node* n = node(i); return n ? n->first : -1; }
    int32_t next(int32_t i) const { const Node* n = node(i); return n ? n->next : -1; }
    uint32_t count(int32_t i) const { const Node* n = node(i); return n ? n->count : 0; }
    const char* key(int32_t i) const { const Node* n = node(i); return n && strs_.data ? strs_.data + n->key_off : ""; }

    double num(int32_t i, double def = 0) const {
        const Node* n = node(i);
        if (!n) return def;
        if (n->type == Type::NUM) return n->num;
        if (n->type == Type::STR) return to_double(strs_.data + n->str_off, n->str_len);   // "12.5" de APIs frouxas
        return def;
    }
    bool is_null(int32_t i) const { const Node* n = node(i); return !n || n->type == Type::NUL; }
    bool boolean(int32_t i, bool def = false) const { const Node* n = node(i); return n && n->type == Type::BOOL ? n->b : def; }
    const char* str(int32_t i) const { const Node* n = node(i); return n && n->type == Type::STR && strs_.data ? strs_.data + n->str_off : ""; }
    uint32_t str_len(int32_t i) const { const Node* n = node(i); return n && n->type == Type::STR ? n->str_len : 0; }
    // Caminho "a.b.0.c" (indices numericos para arrays).
    int32_t path(const char* p) const {
        int32_t cur = root();
        char seg[64];
        while (cur >= 0 && *p) {
            size_t k = 0;
            while (*p && *p != '.' && k + 1 < sizeof(seg)) seg[k++] = *p++;
            seg[k] = 0;
            if (*p == '.') ++p;
            if (type(cur) == Type::ARR) {
                uint32_t idx = 0;
                for (size_t j = 0; j < k; ++j) { if (seg[j] < '0' || seg[j] > '9') return -1; idx = idx * 10 + static_cast<uint32_t>(seg[j] - '0'); }
                cur = at(cur, idx);
            } else cur = get(cur, seg);
        }
        return cur;
    }

private:
    bool fail(const char* e) { err_ = e; return false; }
    void ws() { while (pos_ < n_ && (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\n' || src_[pos_] == '\r')) ++pos_; }

    int32_t add(int32_t parent) {
        if (nodes_.size >= MAX_NODES) return -1;
        Node n;
        n.parent = parent;
        if (!nodes_.push(n)) return -1;
        int32_t id = static_cast<int32_t>(nodes_.size - 1);
        if (parent >= 0) {
            Node& p = nodes_.data[parent];
            if (p.last >= 0) nodes_.data[p.last].next = id; else p.first = id;
            p.last = id;
            ++p.count;
        }
        return id;
    }

    bool scan_number() {
        size_t i = pos_;
        if (i < n_ && src_[i] == '-') ++i;
        if (i >= n_) return false;
        if (src_[i] == '0') ++i;
        else if (src_[i] >= '1' && src_[i] <= '9') { while (i < n_ && src_[i] >= '0' && src_[i] <= '9') ++i; }
        else return false;
        if (i < n_ && src_[i] == '.') {
            ++i;
            size_t s = i;
            while (i < n_ && src_[i] >= '0' && src_[i] <= '9') ++i;
            if (i == s) return false;
        }
        if (i < n_ && (src_[i] == 'e' || src_[i] == 'E')) {
            ++i;
            if (i < n_ && (src_[i] == '+' || src_[i] == '-')) ++i;
            size_t s = i;
            while (i < n_ && src_[i] >= '0' && src_[i] <= '9') ++i;
            if (i == s) return false;
        }
        pos_ = i;
        return true;
    }

    static int hexv(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    bool hex4(uint32_t& v) {
        if (pos_ + 4 > n_) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) { int h = hexv(src_[pos_ + k]); if (h < 0) return false; v = (v << 4) | static_cast<uint32_t>(h); }
        pos_ += 4;
        return true;
    }
    bool str_append(const char* p, size_t l) {
        if (l > MAX_STR_BYTES || strs_.size > MAX_STR_BYTES - l) return fail("limite de strings excedido");
        if (!strs_.append(p, l)) return fail("memoria insuficiente");
        return true;
    }
    bool str_push(char c) {
        if (strs_.size >= MAX_STR_BYTES) return fail("limite de strings excedido");
        if (!strs_.push(c)) return fail("memoria insuficiente");
        return true;
    }
    bool put_utf8(uint32_t cp) {
        char b[4]; size_t l;
        if (cp < 0x80) { b[0] = static_cast<char>(cp); l = 1; }
        else if (cp < 0x800) { b[0] = static_cast<char>(0xC0 | (cp >> 6)); b[1] = static_cast<char>(0x80 | (cp & 0x3F)); l = 2; }
        else if (cp < 0x10000) { b[0] = static_cast<char>(0xE0 | (cp >> 12)); b[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); b[2] = static_cast<char>(0x80 | (cp & 0x3F)); l = 3; }
        else { b[0] = static_cast<char>(0xF0 | (cp >> 18)); b[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); b[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); b[3] = static_cast<char>(0x80 | (cp & 0x3F)); l = 4; }
        return str_append(b, l);
    }

    bool read_string(uint32_t& off, uint32_t& len) {
        ++pos_;                                   // aspas
        off = static_cast<uint32_t>(strs_.size);
        size_t run = pos_;
        while (pos_ < n_) {
            char c = src_[pos_];
            if (c == '"') {
                if (!str_append(src_ + run, pos_ - run)) return false;
                ++pos_;
                len = static_cast<uint32_t>(strs_.size - off);
                if (!str_push('\0')) return false;
                return true;
            }
            if (static_cast<uint8_t>(c) < 0x20) return fail("caractere de controle em string");
            if (c == '\\') {
                if (!str_append(src_ + run, pos_ - run)) return false;
                if (++pos_ >= n_) return fail("escape truncado");
                char e = src_[pos_++];
                switch (e) {
                    case '"': if (!str_push('"')) return false; break;
                    case '\\': if (!str_push('\\')) return false; break;
                    case '/': if (!str_push('/')) return false; break;
                    case 'b': if (!str_push('\b')) return false; break;
                    case 'f': if (!str_push('\f')) return false; break;
                    case 'n': if (!str_push('\n')) return false; break;
                    case 'r': if (!str_push('\r')) return false; break;
                    case 't': if (!str_push('\t')) return false; break;
                    case 'u': {
                        uint32_t cp;
                        if (!hex4(cp)) return fail("\\u invalido");
                        if (cp >= 0xD800 && cp < 0xDC00) {
                            uint32_t lo;
                            if (pos_ + 2 <= n_ && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                                pos_ += 2;
                                if (!hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return fail("par substituto invalido");
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else cp = 0xFFFD;
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFD;
                        if (!put_utf8(cp)) return false;
                        break;
                    }
                    default: return fail("escape desconhecido");
                }
                run = pos_;
                continue;
            }
            ++pos_;
        }
        return fail("string sem fechamento");
    }

    kvec<Node> nodes_{};
    kbuf       strs_{};
    const char* src_ = nullptr;
    size_t n_ = 0, pos_ = 0;
    const char* err_ = nullptr;
};

} // namespace json
