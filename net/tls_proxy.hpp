#pragma once
// GiraOS Elite v2.4 (T-22) — Proxy HTTP CONNECT endurecido para tuneis TLS 1.3.
// RFC 9110 §9.3.6: falha (sem truncar) se buffer nao couber, valida linha de status
// estritamente, recusa Basic auth sem TLS sem consentimento e zeroiza credenciais.
#include "../include/types.hpp"

namespace tls_proxy {

struct Config {
    bool     enabled = false;
    char     host[128]{};
    uint16_t port = 8080;
    char     basic_auth_b64[128]{};     // opcional: base64("user:pass")
    bool     proxy_uses_tls = false;    // true se o canal ate o proxy usa TLS
    bool     allow_cleartext_basic_auth = false; // opt-in explicito para Basic sem TLS

    Config() = default;
    Config(const Config&) = default;
    Config& operator=(const Config&) = default;
    ~Config() { wipe_credentials(); }

    // [T-22] Zeroizacao volatil de credenciais apos uso (evita eliminacao pelo compilador).
    void wipe_credentials() noexcept {
        volatile char* p = basic_auth_b64;
        for (size_t i = 0; i < sizeof(basic_auth_b64); ++i) p[i] = 0;
    }
};

struct ConnectResult {
    bool     ok = false;
    uint16_t status_code = 0;
    size_t   header_bytes = 0;
    char     reason[48]{};
};

namespace detail {
inline bool append_str(char* out, size_t& pos, size_t cap, const char* s) {
    if (!s) return true;
    while (*s) {
        if (pos + 1 >= cap) return false; // [T-22] falha sem truncar
        out[pos++] = *s++;
    }
    out[pos] = '\0';
    return true;
}
inline bool append_u64(char* out, size_t& pos, size_t cap, uint64_t v) {
    char tmp[32];
    kstd::u64_to_str(v, tmp);
    return append_str(out, pos, cap, tmp);
}
} // namespace detail

// Monta a requisicao HTTP CONNECT para o destino (host:port) antes do TLS.
// Retorna 0 se houver erro, CRLF, credencial insegura ou falta de espaco (NUNCA trunca).
inline size_t build_connect_request(const char* target_host, uint16_t target_port,
                                    const Config& cfg, char* out, size_t cap) {
    if (!target_host || !target_host[0] || target_port == 0 || !out || cap < 64) return 0;
    for (const char* p = target_host; *p; ++p) {
        char c = *p;
        bool ok_ch = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok_ch) return 0;
    }
    if (cfg.basic_auth_b64[0]) {
        if (!cfg.proxy_uses_tls && !cfg.allow_cleartext_basic_auth) return 0;
        for (const char* p = cfg.basic_auth_b64; *p; ++p) {
            char c = *p;
            bool ok_b64 = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=';
            if (!ok_b64) return 0;
        }
    }
    size_t pos = 0;
    out[0] = '\0';
    bool ok =
        detail::append_str(out, pos, cap, "CONNECT ") &&
        detail::append_str(out, pos, cap, target_host) &&
        detail::append_str(out, pos, cap, ":") &&
        detail::append_u64(out, pos, cap, target_port) &&
        detail::append_str(out, pos, cap, " HTTP/1.1\r\nHost: ") &&
        detail::append_str(out, pos, cap, target_host) &&
        detail::append_str(out, pos, cap, ":") &&
        detail::append_u64(out, pos, cap, target_port) &&
        detail::append_str(out, pos, cap, "\r\nProxy-Connection: Keep-Alive\r\n");
    if (ok && cfg.basic_auth_b64[0]) {
        ok = detail::append_str(out, pos, cap, "Proxy-Authorization: Basic ") &&
             detail::append_str(out, pos, cap, cfg.basic_auth_b64) &&
             detail::append_str(out, pos, cap, "\r\n");
    }
    if (ok) ok = detail::append_str(out, pos, cap, "\r\n");
    if (!ok) {
        out[0] = '\0';
        return 0;
    }
    return pos;
}

// Analisa a resposta do proxy. Exige terminador "\r\n\r\n", sem NUL, e linha estrita "HTTP/1.x 200".
inline ConnectResult parse_connect_response(const uint8_t* buf, size_t len) {
    ConnectResult r{};
    if (!buf || len < 16) return r;
    size_t hdr_end = 0;
    for (size_t i = 0; i + 3 < len; ++i) {
        if (buf[i] == 0) return r; // NUL em cabecalho HTTP: rejeita
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            hdr_end = i + 4;
            break;
        }
    }
    if (hdr_end == 0) return r;
    r.header_bytes = hdr_end;
    const char* s = reinterpret_cast<const char*>(buf);
    if (memcmp(s, "HTTP/1.", 7) != 0 || (s[7] != '0' && s[7] != '1') || s[8] != ' ') return r;
    if (s[9] < '0' || s[9] > '9' || s[10] < '0' || s[10] > '9' || s[11] < '0' || s[11] > '9') return r;
    if (!(s[12] == ' ' || (s[12] == '\r' && s[13] == '\n'))) return r; // rejeita "2000" ou lixo colado no codigo
    r.status_code = static_cast<uint16_t>((s[9] - '0') * 100 + (s[10] - '0') * 10 + (s[11] - '0'));
    size_t ri = 12;
    while (ri < hdr_end && s[ri] == ' ') ++ri;
    size_t o = 0;
    while (ri < hdr_end && s[ri] != '\r' && s[ri] != '\n' && o + 1 < sizeof(r.reason)) {
        r.reason[o++] = s[ri++];
    }
    r.reason[o] = '\0';
    r.ok = (r.status_code == 200);
    return r;
}

}  // namespace tls_proxy
