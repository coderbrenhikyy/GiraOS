#pragma once
// DNS (RFC 1035): montagem de consultas tipo A e leitura defensiva de respostas.
//
// A resposta vem da rede e e tratada como hostil:
//   * toda leitura e conferida contra o tamanho da mensagem;
//   * ponteiros de compressao so podem apontar para TRAS da posicao atual
//     (isso sozinho ja impede ciclos) e no maximo DNS_MAX_JUMPS saltos;
//   * rotulos de tipos reservados (0x40/0x80), nomes acima de 253 bytes e
//     caracteres de controle ou '.' dentro de rotulo sao recusados;
//   * cadeias de CNAME tem limite de DNS_MAX_CNAME.
#include "proto.hpp"

namespace net::dns {

constexpr size_t   NAME_MAX = 253;     // sem o ponto final
constexpr size_t   HDR = 12;
constexpr int      MAX_JUMPS = 16;
constexpr int      MAX_CNAME = 8;
constexpr uint16_t TYPE_A = 1, TYPE_CNAME = 5, CLASS_IN = 1;
constexpr uint16_t PORT = 53;

enum class Err : int8_t {
    OK = 0, TRUNCATED = -1, LOOP = -2, BAD_POINTER = -3, BAD_LABEL = -4, TOO_LONG = -5
};

// Le um nome (com compressao) a partir de `off`. `out` recebe "a.b.c" e
// `next` a posicao logo apos o nome na mensagem (antes de qualquer salto).
inline Err read_name(const uint8_t* msg, size_t len, size_t off, char* out, size_t cap, size_t* next) {
    size_t pos = off, n = 0, after = 0;
    bool jumped = false;
    int jumps = 0;
    if (cap) out[0] = 0;
    for (;;) {
        if (pos >= len) return Err::TRUNCATED;
        uint8_t b = msg[pos];
        if ((b & 0xC0) == 0xC0) {
            if (pos + 1 >= len) return Err::TRUNCATED;
            size_t ptr = (static_cast<size_t>(b & 0x3F) << 8) | msg[pos + 1];
            if (!jumped) { after = pos + 2; jumped = true; }
            if (++jumps > MAX_JUMPS) return Err::LOOP;
            if (ptr < HDR || ptr >= pos) return Err::BAD_POINTER;     // so para tras e fora do cabecalho: sem ciclos
            pos = ptr;
            continue;
        }
        if (b & 0xC0) return Err::BAD_LABEL;              // 0x40/0x80: tipos reservados
        if (b == 0) { if (!jumped) after = pos + 1; break; }
        if (pos + 1 + b > len) return Err::TRUNCATED;
        if (n + (n ? 1u : 0u) + b > NAME_MAX) return Err::TOO_LONG;
        if (n) { if (n + 1 < cap) out[n] = '.'; ++n; }
        for (uint8_t i = 0; i < b; ++i) {
            uint8_t c = msg[pos + 1 + i];
            if (c <= 0x20 || c == '.' || c >= 0x7F) return Err::BAD_LABEL;
            if (n + 1 < cap) out[n] = static_cast<char>(c);
            ++n;
        }
        pos += 1 + static_cast<size_t>(b);
    }
    if (cap) out[n < cap ? n : cap - 1] = 0;
    if (next) *next = after;
    return Err::OK;
}

inline bool name_eq(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) if (kstd::to_lower(*a) != kstd::to_lower(*b)) return false;
    return *a == *b;
}

// Valida e normaliza um nome digitado pelo usuario ("www.exemplo.test." ->
// "www.exemplo.test"). Letras, digitos, '-' e '_'; rotulos de 1 a 63 bytes.
inline bool normalize_name(const char* in, char* out, size_t cap) {
    size_t n = kstd::strlen(in);
    if (n && in[n - 1] == '.') --n;
    if (n == 0 || n > NAME_MAX || n + 1 > cap) return false;
    size_t label = 0;
    for (size_t i = 0; i < n; ++i) {
        char c = in[i];
        if (c == '.') {
            if (label == 0) return false;
            label = 0;
        } else {
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
            if (!ok || ++label > 63) return false;
        }
        out[i] = c;
    }
    if (label == 0) return false;
    out[n] = 0;
    return true;
}

// Monta uma consulta A recursiva. Retorna o tamanho ou 0 se nao couber.
inline size_t build_query(uint8_t* buf, size_t cap, uint16_t id, const char* name) {
    if (!buf || !name) return 0;
    size_t n = kstd::strlen(name);
    if (n > NAME_MAX) return 0;
    size_t need = HDR + n + 2 + 4;
    if (need > cap) return 0;
    memset(buf, 0, HDR);
    wr16(buf, id);
    wr16(buf + 2, 0x0100);     // RD: pede recursao
    wr16(buf + 4, 1);          // QDCOUNT
    size_t pos = HDR;
    const char* p = name;
    while (*p) {
        const char* dot = p;
        while (*dot && *dot != '.') ++dot;
        size_t l = static_cast<size_t>(dot - p);
        if (l == 0 || l > 63) return 0;
        buf[pos++] = static_cast<uint8_t>(l);
        memcpy(buf + pos, p, l);
        pos += l;
        p = *dot ? dot + 1 : dot;
    }
    buf[pos++] = 0;
    wr16(buf + pos, TYPE_A); wr16(buf + pos + 2, CLASS_IN);
    return pos + 4;
}

enum class Result : int8_t { OK, NXDOMAIN, NO_ANSWER, SERVFAIL, TRUNCATED, MALFORMED, MISMATCH };

inline const char* result_str(Result r) {
    switch (r) {
        case Result::OK:        return "ok";
        case Result::NXDOMAIN:  return "dominio inexistente";
        case Result::NO_ANSWER: return "sem registro A";
        case Result::SERVFAIL:  return "falha no servidor DNS";
        case Result::TRUNCATED: return "resposta truncada";
        case Result::MALFORMED: return "resposta DNS malformada";
        case Result::MISMATCH:  return "resposta nao corresponde a consulta";
    }
    return "?";
}

// Interpreta a resposta a uma consulta A por `qname` com identificador `id`.
inline Result parse_a(const uint8_t* msg, size_t len, uint16_t id, const char* qname, uint32_t& ip, uint32_t& ttl) {
    if (len < HDR) return Result::MALFORMED;
    if (rd16(msg) != id) return Result::MISMATCH;
    uint16_t flags = rd16(msg + 2);
    if (!(flags & 0x8000)) return Result::MISMATCH;                 // nao e resposta
    if (((flags >> 11) & 0xF) != 0) return Result::MISMATCH;        // opcode diferente de QUERY
    if (flags & 0x0200) return Result::TRUNCATED;                   // TC: precisaria de TCP
    uint16_t rcode = flags & 0xF;
    uint16_t qd = rd16(msg + 4), an = rd16(msg + 6);
    if (qd != 1) return Result::MALFORMED;
    char name[NAME_MAX + 1];
    size_t pos = 0;
    if (read_name(msg, len, HDR, name, sizeof(name), &pos) != Err::OK) return Result::MALFORMED;
    if (pos + 4 > len) return Result::MALFORMED;
    if (!name_eq(name, qname) || rd16(msg + pos) != TYPE_A || rd16(msg + pos + 2) != CLASS_IN) return Result::MISMATCH;
    pos += 4;
    if (rcode == 3) return Result::NXDOMAIN;
    if (rcode != 0) return Result::SERVFAIL;
    if (an > 64) return Result::MALFORMED;

    // Indexa as respostas uma vez (validando os limites de cada uma).
    struct Rr { size_t name_off, rdata; uint16_t type, cls, rdlen; uint32_t ttl; };
    Rr rr[64];
    for (uint16_t i = 0; i < an; ++i) {
        size_t after = 0;
        if (read_name(msg, len, pos, name, sizeof(name), &after) != Err::OK) return Result::MALFORMED;
        if (after + 10 > len) return Result::MALFORMED;
        Rr& r = rr[i];
        r.name_off = pos;
        r.type = rd16(msg + after);
        r.cls = rd16(msg + after + 2);
        r.ttl = rd32(msg + after + 4);
        r.rdlen = rd16(msg + after + 8);
        r.rdata = after + 10;
        if (r.rdata + r.rdlen > len) return Result::MALFORMED;
        pos = r.rdata + r.rdlen;
    }
    // Segue CNAMEs a partir do nome consultado ate achar um A.
    char target[NAME_MAX + 1];
    kstd::strcpy_safe(target, qname, sizeof(target));
    for (int hop = 0; hop <= MAX_CNAME; ++hop) {
        bool moved = false;
        for (uint16_t i = 0; i < an; ++i) {
            const Rr& r = rr[i];
            if (r.cls != CLASS_IN) continue;
            if (read_name(msg, len, r.name_off, name, sizeof(name), nullptr) != Err::OK) return Result::MALFORMED;
            if (!name_eq(name, target)) continue;
            if (r.type == TYPE_A) {
                if (r.rdlen != 4) return Result::MALFORMED;
                ip = rd32(msg + r.rdata);
                ttl = r.ttl > 0x7FFFFFFFu ? 0 : r.ttl;   // RFC 2181: bit alto => 0
                return Result::OK;
            }
            if (r.type == TYPE_CNAME) {
                size_t end = 0;
                if (read_name(msg, len, r.rdata, name, sizeof(name), &end) != Err::OK || end != r.rdata + r.rdlen) return Result::MALFORMED;
                kstd::strcpy_safe(target, name, sizeof(target));
                moved = true;
                break;
            }
        }
        if (!moved) break;
    }
    return Result::NO_ANSWER;
}

} // namespace net::dns

