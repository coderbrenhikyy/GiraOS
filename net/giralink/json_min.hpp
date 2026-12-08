#pragma once
// GiraLink L1 — JSON canonico minimo + base64 + hex.
//
// JSON canonico (PROTOCOL.md 2.3, mailbox.md 4.4): objetos com chaves
// ordenadas por byte, sem espacos. O mesmo canonico e usado nos dois
// lados (C++ aqui, Python em work/gira-link/l1_sealedbox.py); qualquer
// divergencia quebra o HMAC, entao o escape de strings esta fixado aqui:
//   '"' -> \", '\' -> \\, \n -> \n, \r -> \r, \t -> \t,
//   outros < 0x20 -> \u00xx (hex minusculo). Bytes >= 0x20 passam crus
//   (UTF-8 ja vem pronto do chamador).
// Sem alocacao: tudo em buffers do chamador. Freestanding.
#include "../../include/types.hpp"
#include "../../kernel/crypto/sha2.hpp"

namespace giralink {

// ---------------------------------------------------------------- base64
inline size_t b64_encode(const uint8_t* in, size_t n, char* out, size_t cap) {
    static constexpr char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t need = (n + 2) / 3 * 4;
    if (need + 1 > cap) return 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = static_cast<uint32_t>(in[i]) << 16 |
                     (i + 1 < n ? static_cast<uint32_t>(in[i + 1]) << 8 : 0) |
                     (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[(v >> 18) & 63];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = i + 1 < n ? T[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
    return o;
}

// Decodifica base64 padrao (com '='). Rejeita caracteres fora do alfabeto,
// espacos e padding mal posicionado. Retorna bytes escritos, ou 0 em erro
// (entrada vazia legitima tambem retorna 0 — o chamador distingue por n==0).
inline size_t b64_decode(const char* in, size_t n, uint8_t* out, size_t cap) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (n % 4 != 0) return 0;
    size_t pad = 0;
    if (n >= 1 && in[n - 1] == '=') ++pad;
    if (n >= 2 && in[n - 2] == '=') ++pad;
    if (pad > 2) return 0;
    size_t need = n / 4 * 3 - pad;
    if (need > cap) return 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 4) {
        if (i + 4 == n && pad) {
            // Ultimo quarteto com padding: so os 2 ou 3 primeiros sao dados.
            int v0 = val(in[i]), v1 = val(in[i + 1]);
            if (v0 < 0 || v1 < 0) return 0;
            if (pad == 2) {
                if (in[i + 2] != '=' || in[i + 3] != '=') return 0;
                if (v1 & 0x0F) return 0;  // bits nao-zero no padding: rejeita
                out[o++] = static_cast<uint8_t>((v0 << 2) | (v1 >> 4));
            } else {
                int v2 = val(in[i + 2]);
                if (v2 < 0 || in[i + 3] != '=') return 0;
                if (v2 & 0x03) return 0;
                out[o++] = static_cast<uint8_t>((v0 << 2) | (v1 >> 4));
                out[o++] = static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2));
            }
            continue;
        }
        int v0 = val(in[i]), v1 = val(in[i + 1]), v2 = val(in[i + 2]), v3 = val(in[i + 3]);
        if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) return 0;
        out[o++] = static_cast<uint8_t>((v0 << 2) | (v1 >> 4));
        out[o++] = static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2));
        out[o++] = static_cast<uint8_t>(((v2 & 0x03) << 6) | v3);
    }
    return o;
}

// ---------------------------------------------------------------- hex
inline size_t hex_encode(const uint8_t* in, size_t n, char* out, size_t cap) {
    static constexpr char H[] = "0123456789abcdef";
    if (n * 2 + 1 > cap) return 0;
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = H[in[i] >> 4];
        out[2 * i + 1] = H[in[i] & 0x0F];
    }
    out[2 * n] = 0;
    return 2 * n;
}

inline bool hex_decode(const char* in, size_t n, uint8_t* out, size_t cap) {
    if (n % 2 != 0 || n / 2 > cap) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < n; i += 2) {
        int hi = nib(in[i]), lo = nib(in[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i / 2] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

inline void sha256_hex(const void* data, size_t n, char out[65]) {
    uint8_t d[32]{};
    crypto::Sha256::hash(data, n, d);
    hex_encode(d, 32, out, 65);
    crypto::wipe(d, sizeof(d));
}

// ---------------------------------------------------------------- JSON canonico
// Um par chave -> fragmento de valor ja renderizado (string com aspas,
// numero, true/false/null, ou objeto/array pre-renderizado).
struct JsonPair {
    const char* key = nullptr;
    const char* val = nullptr;  // fragmento JSON valido, sem espacos
};

namespace detail {
inline size_t json_escape_into(const char* s, char* out, size_t cap) {
    // Escreve a string COM aspas. Retorna tamanho escrito (sem NUL) ou 0.
    static constexpr char HX[] = "0123456789abcdef";
    size_t o = 0;
    auto put = [&](char c) -> bool {
        if (o + 1 >= cap) return false;
        out[o++] = c;
        return true;
    };
    if (!put('"')) return 0;
    for (const uint8_t* p = reinterpret_cast<const uint8_t*>(s); *p; ++p) {
        uint8_t c = *p;
        if (c == '"') { if (!put('\\') || !put('"')) return 0; }
        else if (c == '\\') { if (!put('\\') || !put('\\')) return 0; }
        else if (c == '\n') { if (!put('\\') || !put('n')) return 0; }
        else if (c == '\r') { if (!put('\\') || !put('r')) return 0; }
        else if (c == '\t') { if (!put('\\') || !put('t')) return 0; }
        else if (c < 0x20) {
            if (!put('\\') || !put('u') || !put('0') || !put('0') || !put(HX[c >> 4]) || !put(HX[c & 0x0F])) return 0;
        } else if (!put(static_cast<char>(c))) return 0;
    }
    if (!put('"')) return 0;
    out[o] = 0;
    return o;
}
} // namespace detail

// Renderiza uma string JSON (com aspas + escapes) em `out`. 0 = sem espaco.
inline size_t json_str(const char* s, char* out, size_t cap) {
    return detail::json_escape_into(s, out, cap);
}

// Renderiza um objeto canonico: pares ordenados por chave (ordem de bytes),
// sem espacos. `pairs` pode vir em qualquer ordem. Retorna tamanho ou 0.
inline size_t json_object(const JsonPair* pairs, size_t count, char* out, size_t cap) {
    // Ordenacao por insercao (count pequeno: jobs tem <= 10 chaves).
    const JsonPair* sorted[16];
    if (count > 16) return 0;
    for (size_t i = 0; i < count; ++i) sorted[i] = &pairs[i];
    for (size_t i = 1; i < count; ++i) {
        const JsonPair* t = sorted[i];
        size_t j = i;
        while (j > 0 && kstd::strcmp(sorted[j - 1]->key, t->key) > 0) { sorted[j] = sorted[j - 1]; --j; }
        sorted[j] = t;
    }
    size_t o = 0;
    auto putc = [&](char c) -> bool { if (o + 1 >= cap) return false; out[o++] = c; return true; };
    auto puts = [&](const char* s) -> bool {
        size_t n = kstd::strlen(s);
        if (o + n >= cap) return false;
        for (size_t i = 0; i < n; ++i) out[o++] = s[i];
        return true;
    };
    if (!putc('{')) return 0;
    for (size_t i = 0; i < count; ++i) {
        if (i && !putc(',')) return 0;
        char kb[128];
        if (!detail::json_escape_into(sorted[i]->key, kb, sizeof(kb))) return 0;
        if (!puts(kb) || !putc(':') || !puts(sorted[i]->val)) return 0;
    }
    if (!putc('}')) return 0;
    out[o] = 0;
    return o;
}

// Helpers de valor: numero / booleano / nulo em buffer do chamador.
inline size_t json_num_u64(uint64_t v, char* out, size_t cap) {
    char t[24];
    kstd::u64_to_str(v, t);
    size_t n = kstd::strlen(t);
    if (n + 1 > cap) return 0;
    for (size_t i = 0; i <= n; ++i) out[i] = t[i];
    return n;
}
inline size_t json_num_i64(int64_t v, char* out, size_t cap) {
    char t[24];
    kstd::i64_to_str(v, t);
    size_t n = kstd::strlen(t);
    if (n + 1 > cap) return 0;
    for (size_t i = 0; i <= n; ++i) out[i] = t[i];
    return n;
}
inline const char* json_bool(bool b) { return b ? "true" : "false"; }
inline const char* json_null() { return "null"; }

} // namespace giralink
