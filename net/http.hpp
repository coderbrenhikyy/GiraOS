#pragma once
// Cliente HTTP/1.1 (RFC 9110/9112) sobre o TCP da pilha. Nao bloqueia:
// start() e depois poll() a cada quadro ate DONE ou FAILED.
//
// Suporta: GET, Host com porta, corpo por Content-Length, "chunked" e ate o
// fechamento; redirecionamentos 301/302/303/307/308 (ate 5, so http://).
// HTTPS: TLS 1.3 (net/tls.hpp) com validacao de certificado; um corpo
// delimitado pelo fechamento sem close_notify e tratado como truncado.
//
// Limites contra servidores hostis: cabecalho ate 32 KiB, corpo ate 8 MiB,
// linha de tamanho de bloco ate 7 digitos hexadecimais, Content-Length
// duplicado e divergente recusado, 30 s sem progresso = tempo esgotado.
#include "net.hpp"
#include "tls.hpp"
#include "tls_proxy.hpp"
#include "../include/versao.hpp"
#include "../kernel/heap.hpp"

namespace net::http {

constexpr size_t URL_MAX = 600;

inline bool starts_ci(const char* s, const char* pre) {
    for (; *pre; ++s, ++pre) if (kstd::to_lower(*s) != *pre) return false;
    return true;
}

struct Url {
    bool     https = false;
    char     host[128] = "";
    uint16_t port = 80;
    char     path[512] = "/";      // caminho + consulta, ja com %XX onde preciso
};

// Le "http[s]://host[:porta][/caminho][?consulta][#fragmento]".
inline bool parse_url(const char* s, Url& u) {
    u = Url{};
    const char* p;
    if (starts_ci(s, "http://")) p = s + 7;
    else if (starts_ci(s, "https://")) { p = s + 8; u.https = true; u.port = 443; }
    else return false;
    size_t h = 0;
    while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#') {
        if (*p == '@' || *p == '[' || static_cast<uint8_t>(*p) <= 0x20 || h + 1 >= sizeof(u.host)) return false;   // sem usuario@ nem IPv6
        u.host[h++] = kstd::to_lower(*p++);
    }
    u.host[h] = 0;
    uint32_t ip;
    char norm[dns::NAME_MAX + 1];
    if (!h || (!parse_ipv4(u.host, ip) && !dns::normalize_name(u.host, norm, sizeof(norm)))) return false;
    if (*p == ':') {
        ++p;
        uint32_t port = 0;
        int d = 0;
        while (*p >= '0' && *p <= '9') { port = port * 10 + static_cast<uint32_t>(*p++ - '0'); if (++d > 5 || port > 65535) return false; }
        if (!d || !port) return false;
        u.port = static_cast<uint16_t>(port);
    }
    if (*p && *p != '/' && *p != '?' && *p != '#') return false;   // lixo depois da porta
    size_t o = 0;
    if (*p != '/') u.path[o++] = '/';
    static constexpr char H[] = "0123456789ABCDEF";
    for (; *p && *p != '#'; ++p) {
        uint8_t c = static_cast<uint8_t>(*p);
        if (c == '\r' || c == '\n') return false;
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>') {       // codifica (RFC 3986)
            if (o + 4 > sizeof(u.path)) return false;
            u.path[o++] = '%'; u.path[o++] = H[c >> 4]; u.path[o++] = H[c & 15];
        } else {
            if (o + 2 > sizeof(u.path)) return false;
            u.path[o++] = static_cast<char>(c);
        }
    }
    u.path[o] = 0;
    return true;
}

inline void format_url(const Url& u, char* out, size_t cap) {
    kstd::strcpy_safe(out, u.https ? "https://" : "http://", cap);
    kstd::strcat_safe(out, u.host, cap);
    if (u.port != (u.https ? 443 : 80)) { kstd::strcat_safe(out, ":", cap); kstd::cat_u64(out, u.port, cap); }
    kstd::strcat_safe(out, u.path, cap);
}

// Remove "." e ".." de um caminho absoluto (RFC 3986 5.2.4), preservando a consulta.
inline void remove_dots(char* path) {
    char* q = path;
    while (*q && *q != '?') ++q;
    char query[512];
    kstd::strcpy_safe(query, q, sizeof(query));
    *q = 0;
    char out[512];
    size_t o = 0;
    const char* in = path;
    while (*in) {
        if (in[0] == '/' && in[1] == '.' && (in[2] == '/' || in[2] == 0)) { in += 2; if (!*in) { if (o + 1 < sizeof(out)) out[o++] = '/'; } continue; }
        if (in[0] == '/' && in[1] == '.' && in[2] == '.' && (in[3] == '/' || in[3] == 0)) {
            in += 3;
            while (o > 0 && out[o - 1] != '/') --o;
            if (o > 0) --o;
            if (!*in) { if (o + 1 < sizeof(out)) out[o++] = '/'; }
            continue;
        }
        do { if (o + 1 < sizeof(out)) out[o++] = *in; ++in; } while (*in && *in != '/');
    }
    if (o == 0) out[o++] = '/';
    out[o] = 0;
    kstd::strcpy_safe(path, out, 512);
    kstd::strcat_safe(path, query, 512);
}

// Resolve uma referencia (link, Location) em relacao a uma URL base.
inline bool resolve(const char* base, const char* ref, char* out, size_t cap) {
    Url b, r;
    if (starts_ci(ref, "http://") || starts_ci(ref, "https://")) {
        if (!parse_url(ref, r)) return false;
        format_url(r, out, cap);
        return true;
    }
    {   // RFC 3986 3.1: scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) ":" -> URI absoluta de outro esquema
        const char* q = ref;
        if ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z')) {
            ++q;
            while ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '+' || *q == '-' || *q == '.') ++q;
            if (*q == ':') return false;                         // rtmp:, ftp:, udp:, data:... nao suportados
        }
    }
    if (!parse_url(base, b)) return false;
    if (ref[0] == '/' && ref[1] == '/') {                        // sem esquema: herda o da base
        char tmp[URL_MAX];
        kstd::strcpy_safe(tmp, b.https ? "https:" : "http:", sizeof(tmp));
        kstd::strcat_safe(tmp, ref, sizeof(tmp));
        if (!parse_url(tmp, r)) return false;
        format_url(r, out, cap);
        return true;
    }
    char path[512];
    if (ref[0] == '/') kstd::strcpy_safe(path, ref, sizeof(path));
    else if (ref[0] == 0 || ref[0] == '#') kstd::strcpy_safe(path, b.path, sizeof(path));
    else if (ref[0] == '?') {
        kstd::strcpy_safe(path, b.path, sizeof(path));
        for (char* q = path; *q; ++q) if (*q == '?') { *q = 0; break; }
        kstd::strcat_safe(path, ref, sizeof(path));
    } else {
        kstd::strcpy_safe(path, b.path, sizeof(path));
        for (char* q = path; *q; ++q) if (*q == '?') { *q = 0; break; }
        char* slash = path;
        for (char* q = path; *q; ++q) if (*q == '/') slash = q;
        slash[1] = 0;
        kstd::strcat_safe(path, ref, sizeof(path));
    }
    for (char* q = path; *q; ++q) if (*q == '#') { *q = 0; break; }
    remove_dots(path);
    char tmp[URL_MAX];
    Url o = b;
    kstd::strcpy_safe(o.path, "", sizeof(o.path));
    format_url(o, tmp, sizeof(tmp));
    kstd::strcat_safe(tmp, path, sizeof(tmp));
    if (!parse_url(tmp, r)) return false;
    format_url(r, out, cap);
    return true;
}

class Client {
public:
    enum class State : uint8_t { IDLE, RESOLVING, CONNECTING, SECURING, WAITING, DONE, FAILED };
    static constexpr size_t   MAX_HEADER = 32768;
    static constexpr size_t   MAX_BODY = 48u << 20;
    static constexpr int      MAX_REDIRECTS = 5;
    static constexpr uint64_t IDLE_TIMEOUT_US = 30 * Stack::SEC;

    void start(Stack& s, const char* url) { start_ex(s, url, "GET", nullptr, nullptr, 0, nullptr); }

    // v2.6: requisicao completa (POST/PUT/PROPFIND/REPORT de CardDAV, APIs JSON).
    // `headers` = linhas "Nome: valor\r\n" extras; `ua` = User-Agent (nullptr =
    // padrao do sistema; alguns servicos publicos, como o INMET, exigem um UA de
    // navegador). Os dados sao copiados: o chamador pode liberar seus buffers.
    void start_ex(Stack& s, const char* url, const char* method, const char* headers, const void* body, size_t body_len, const char* ua) {
        kstd::strcpy_safe(method_, method && method[0] ? method : "GET", sizeof(method_));
        xhdr_.clear(); if (headers) xhdr_.append(headers, kstd::strlen(headers));
        rbody_.clear(); if (body && body_len) rbody_.append(body, body_len);
        kstd::strcpy_safe(ua_, ua && ua[0] ? ua : DEFAULT_UA, sizeof(ua_));
        cancel(s);
        redirects_ = 0;
        body_.clear(); body_got_ = 0;
        for (const char* p = method_; *p; ++p) {
            uint8_t c = static_cast<uint8_t>(*p);
            if (c <= 0x20 || c >= 0x7F) { fail(s, "metodo HTTP invalido"); return; }
        }
        for (const char* p = ua_; *p; ++p) {
            if (*p == '\r' || *p == '\n') { fail(s, "User-Agent invalido"); return; }
        }
        if (!parse_url(url, url_)) { fail(s, "endereco invalido"); return; }
        begin(s);
    }

    void poll(Stack& s) {
        uint64_t now = s.now_us();
        if (st_ == State::RESOLVING) {
            const char* err = nullptr;
            Resolve r = s.resolve(url_.host, ip_, &err);
            if (r == Resolve::PENDING) { check_idle(s, now); return; }
            if (r == Resolve::FAILED) { set_err("nao foi possivel encontrar o servidor ", url_.host, err); fail(s, nullptr); return; }
            sock_ = s.tcp_connect(ip_, url_.port);
            if (sock_ < 0) { fail(s, sock_ == -1 ? "sem conexao de rede" : "conexoes demais abertas"); return; }
            st_ = State::CONNECTING;
            last_us_ = now;
        }
        if (st_ == State::CONNECTING) {
            TcpState ts = s.tcp_state(sock_);
            if (ts == TcpState::CLOSED) { fail(s, s.tcp_error(sock_)); return; }
            if (ts == TcpState::SYN_SENT) return;                // o TCP tem o proprio tempo de desistencia
            if (url_.https) {
                tls::Config c = tls_cfg_;
                c.now = s.epoch_now();
                if (!c.extra) { c.extra = tls::user_anchors().a; c.nextra = tls::user_anchors().n; }
                tls_.start(s, sock_, url_.host, c);
                st_ = State::SECURING;
                last_us_ = now;
            } else {
                build_request();
                st_ = State::WAITING;
                last_us_ = now;
            }
        }
        if (st_ == State::SECURING) {
            tls_.poll(s);
            if (tls_.state() == tls::Client::State::FAILED) { set_err("conexao segura falhou: ", tls_.error()); fail(s, nullptr); return; }
            if (tls_.state() != tls::Client::State::OPEN) { check_idle(s, now); return; }
            secure_ = true;
            build_request();
            st_ = State::WAITING;
            last_us_ = now;
        }
        if (st_ != State::WAITING) return;
        if (url_.https) tls_.poll(s);
        if (req_off_ < req_.size) {
            size_t w = url_.https ? tls_.write(s, req_.data + req_off_, req_.size - req_off_) : s.tcp_write(sock_, req_.data + req_off_, req_.size - req_off_);
            req_off_ += w;
            if (w) last_us_ = now;
        }
        uint8_t buf[4096];
        for (int guard = 0; guard < 64; ++guard) {
            if (streaming_ && head_done_ && body_.size >= STREAM_HIGH) { last_us_ = now; break; }   // contrapressao
            size_t n = url_.https ? tls_.read(buf, sizeof(buf)) : s.tcp_read(sock_, buf, sizeof(buf));
            if (!n) break;
            last_us_ = now;
            received_ += n;
            if (!feed(s, buf, n)) return;                        // falhou, terminou ou redirecionou
            if (st_ != State::WAITING) return;
            if (url_.https) tls_.poll(s);
        }
        if (url_.https) {
            if (tls_.state() == tls::Client::State::FAILED) { set_err("conexao segura falhou: ", tls_.error()); fail(s, nullptr); return; }
            if (tls_.eof()) { finish_at_eof(s); return; }
        } else if (s.tcp_eof(sock_)) { finish_at_eof(s); return; }
        if (s.tcp_state(sock_) == TcpState::CLOSED && !s.tcp_eof(sock_)) { fail(s, s.tcp_error(sock_) ? s.tcp_error(sock_) : "conexao encerrada"); return; }
        check_idle(s, now);
    }

    void cancel(Stack& s) {
        tls_.release();
        if (sock_ >= 0) { s.tcp_abort(sock_); sock_ = -1; }
        st_ = State::IDLE;
    }

    void release() { body_.release(); head_.release(); req_.release(); xhdr_.release(); rbody_.release(); tls_.release(); }
    void set_tls_config(const tls::Config& c) { tls_cfg_ = c; }
    bool        secure() const { return secure_; }                 // ultima pagina veio por TLS valido
    const char* tls_suite() const { return tls_.suite_name(); }
    const char* tls_signature() const { return tls_.sig_name(); }
    const char* tls_peer() const { return tls_.peer_name(); }

    State       state() const { return st_; }
    bool        busy() const { return st_ == State::RESOLVING || st_ == State::CONNECTING || st_ == State::SECURING || st_ == State::WAITING; }
    int         status() const { return status_; }
    const kbuf& body() const { return body_; }
    const char* content_type() const { return ctype_; }
    // ---- v4.5 GiraLink L1: cabeçalhos de resposta (Date:/ETag:/Retry-After:) ----
    // Antes o parse_head() so extraia content-length/transfer-encoding/
    // location/content-type/icy-* e head_ era privado sem acessor (analise
    // L1 3.3). Sem ETag nao ha If-None-Match (poll gastaria quota cheia) e
    // sem Date: nao ha refinamento do relogio (R3). "" = ausente.
    const char* header(const char* name) const {
        if (!name) return "";
        if (kstd::strcasecmp(name, "date") == 0) return date_;
        if (kstd::strcasecmp(name, "etag") == 0) return etag_;
        if (kstd::strcasecmp(name, "retry-after") == 0) return retry_after_;
        return "";
    }
    const char* error() const { return err_; }
    const char* url() const { return url_str_; }       // URL final (depois de redirecionamentos)
    uint64_t    received() const { return received_; }
    int         redirects() const { return redirects_; }
    int64_t     content_length() const { return clen_; }
    bool        was_chunked() const { return chunked_; }

    // ---- v1.9: modo streaming (radio pela Internet, Icecast/SHOUTcast) ----
    // Antes de start(): o corpo nao tem limite de tamanho; o consumidor retira os bytes
    // com take(). Contrapressao real: acima de STREAM_HIGH bytes pendentes o cliente
    // para de ler o socket (a janela TCP enche e o servidor espera), sem descartar nada.
    static constexpr size_t STREAM_HIGH = 512 * 1024;
    void set_streaming(bool on, bool icy_metadata) { streaming_ = on; want_icy_ = on && icy_metadata; }
    bool streaming() const { return streaming_; }
    size_t take(uint8_t* out, size_t cap) {
        size_t n = body_.size < cap ? body_.size : cap;
        if (!n) return 0;
        memcpy(out, body_.data, n);
        memmove(body_.data, body_.data + n, body_.size - n);
        body_.size -= n;
        return n;
    }
    size_t      pending() const { return body_.size; }
    uint32_t    icy_metaint() const { return icy_metaint_; }
    const char* icy_name() const { return icy_name_; }
    const char* icy_genre() const { return icy_genre_; }
    uint32_t    icy_bitrate() const { return icy_br_; }
    bool        head_received() const { return head_done_; }

private:
    enum ChunkState : uint8_t { C_SIZE, C_EXT, C_SIZE_LF, C_DATA, C_DATA_CR, C_DATA_LF, C_TRAILER, C_DONE };

    void begin(Stack& s) {
        format_url(url_, url_str_, sizeof(url_str_));
        secure_ = false;
        if (!s.has_nic()) { fail(s, "nenhuma placa de rede"); return; }
        if (!s.up()) { fail(s, "sem conexao de rede (a placa nao tem endereco IP)"); return; }
        head_.clear(); req_.clear();
        req_off_ = 0; head_done_ = false; status_ = 0; clen_ = -1; chunked_ = false;
        interim_1xx_ = 0;
        icy_metaint_ = 0; icy_br_ = 0; icy_name_[0] = 0; icy_genre_[0] = 0;
        cstate_ = C_SIZE; chunk_left_ = 0; chunk_digits_ = 0; ext_len_ = 0; trailer_len_ = 0; trailer_total_ = 0;
        ctype_[0] = 0; location_[0] = 0; err_[0] = 0; date_[0] = 0; etag_[0] = 0; retry_after_[0] = 0;
        received_ = 0;
        body_.clear(); body_got_ = 0;
        last_us_ = s.now_us();
        st_ = State::RESOLVING;
        poll(s);
    }

    void build_request() {
        req_.clear();
        req_.append(method_); req_.append(" "); req_.append(url_.path); req_.append(" HTTP/1.1\r\nHost: "); req_.append(url_.host);
        if (url_.port != (url_.https ? 443 : 80)) { req_.append(":"); req_.append_u64(url_.port); }
        req_.append("\r\nUser-Agent: "); req_.append(ua_);
        bool has_accept = xhdr_.size && kstd::contains(xhdr_.data, "Accept:");
        if (!has_accept) req_.append("\r\nAccept: text/html,text/plain;q=0.9,*/*;q=0.5");
        req_.append("\r\nAccept-Encoding: identity\r\nConnection: close\r\n");
        if (want_icy_) req_.append("Icy-MetaData: 1\r\n");
        if (xhdr_.size) req_.append(xhdr_.data, xhdr_.size);
        bool has_body = rbody_.size || kstd::streq(method_, "POST") || kstd::streq(method_, "PUT");
        if (has_body) { req_.append("Content-Length: "); req_.append_u64(rbody_.size); req_.append("\r\n"); }
        req_.append("\r\n");
        if (rbody_.size) req_.append(rbody_.data, rbody_.size);
        req_off_ = 0;
    }

    void set_err(const char* a, const char* b = nullptr, const char* c = nullptr) {
        kstd::strcpy_safe(err_, a, sizeof(err_));
        if (b) kstd::strcat_safe(err_, b, sizeof(err_));
        if (c) { kstd::strcat_safe(err_, " (", sizeof(err_)); kstd::strcat_safe(err_, c, sizeof(err_)); kstd::strcat_safe(err_, ")", sizeof(err_)); }
    }

    void fail(Stack& s, const char* e) {
        if (e) set_err(e);
        tls_.release();
        if (sock_ >= 0) { s.tcp_abort(sock_); sock_ = -1; }
        st_ = State::FAILED;
    }

    void done(Stack& s) {
        if (url_.https) tls_.close(s);                          // close_notify
        if (sock_ >= 0) { s.tcp_close(sock_); sock_ = -1; }
        st_ = State::DONE;
    }

    void check_idle(Stack& s, uint64_t now) {
        if (now - last_us_ > IDLE_TIMEOUT_US) fail(s, "tempo esgotado aguardando o servidor");
    }

    static bool header_is(const char* line, size_t n, const char* name, const char*& value, size_t& vlen) {
        size_t k = kstd::strlen(name);
        if (n <= k || line[k] != ':') return false;
        for (size_t i = 0; i < k; ++i) if (kstd::to_lower(line[i]) != name[i]) return false;
        size_t v = k + 1;
        while (v < n && (line[v] == ' ' || line[v] == '\t')) ++v;
        size_t e = n;
        while (e > v && (line[e - 1] == ' ' || line[e - 1] == '\t')) --e;
        value = line + v; vlen = e - v;
        return true;
    }

    // Interpreta o cabecalho completo em head_[0..len). false = malformado.
    bool parse_head(size_t len) {
        const char* h = head_.data;
        size_t i = 0;
        auto line_end = [&](size_t from) { size_t e = from; while (e < len && h[e] != '\n') ++e; return e; };
        size_t e = line_end(0);
        size_t ll = (e > 0 && h[e - 1] == '\r') ? e - 1 : e;
        // SHOUTcast v1 responde "ICY 200 OK" no lugar de "HTTP/1.x 200 OK" (so no modo streaming).
        const bool icy_line = streaming_ && ll >= 7 && kstd::starts_with(h, "ICY ");
        if (!icy_line && (ll < 12 || !kstd::starts_with(h, "HTTP/1.") || h[8] != ' ')) return false;
        const int c0 = icy_line ? 4 : 9;
        int code = 0;
        for (int k = c0; k < c0 + 3; ++k) { if (h[k] < '0' || h[k] > '9') return false; code = code * 10 + (h[k] - '0'); }
        if (code < 100) return false;
        status_ = code;
        i = e + 1;
        while (i < len) {
            e = line_end(i);
            ll = (e > i && h[e - 1] == '\r') ? e - 1 : e;
            size_t n = ll - i;
            if (n == 0) break;
            const char* line = h + i;
            const char* v; size_t vl;
            if (header_is(line, n, "content-length", v, vl)) {
                if (!vl || vl > 10) return false;
                int64_t c = 0;
                for (size_t k = 0; k < vl; ++k) { if (v[k] < '0' || v[k] > '9') return false; c = c * 10 + (v[k] - '0'); }
                if (clen_ >= 0 && clen_ != c) return false;      // duplicado divergente (contrabando de requisicao)
                clen_ = c;
            } else if (header_is(line, n, "transfer-encoding", v, vl)) {
                chunked_ = (vl == 7);
                for (size_t k = 0; chunked_ && k < 7; ++k) if (kstd::to_lower(v[k]) != "chunked"[k]) chunked_ = false;
                if (!chunked_) return false;                     // outra codificacao ou concatenacao nao suportada
            } else if (header_is(line, n, "location", v, vl)) {
                size_t c = vl < sizeof(location_) - 1 ? vl : sizeof(location_) - 1;
                memcpy(location_, v, c); location_[c] = 0;
            } else if (header_is(line, n, "content-type", v, vl)) {
                size_t c = vl < sizeof(ctype_) - 1 ? vl : sizeof(ctype_) - 1;
                memcpy(ctype_, v, c); ctype_[c] = 0;
            } else if (header_is(line, n, "date", v, vl)) {
                size_t c = vl < sizeof(date_) - 1 ? vl : sizeof(date_) - 1;
                memcpy(date_, v, c); date_[c] = 0;
            } else if (header_is(line, n, "etag", v, vl)) {
                size_t c = vl < sizeof(etag_) - 1 ? vl : sizeof(etag_) - 1;
                memcpy(etag_, v, c); etag_[c] = 0;
            } else if (header_is(line, n, "retry-after", v, vl)) {
                size_t c = vl < sizeof(retry_after_) - 1 ? vl : sizeof(retry_after_) - 1;
                memcpy(retry_after_, v, c); retry_after_[c] = 0;
            } else if (header_is(line, n, "icy-metaint", v, vl)) {
                uint32_t m = 0; size_t k = 0;
                for (; k < vl && k < 7 && v[k] >= '0' && v[k] <= '9'; ++k) m = m * 10 + static_cast<uint32_t>(v[k] - '0');
                if (k != vl || m == 0 || m > 1000000) return false;   // intervalo absurdo: recusa
                icy_metaint_ = m;
            } else if (header_is(line, n, "icy-br", v, vl)) {
                uint32_t m = 0;
                for (size_t k = 0; k < vl && k < 5 && v[k] >= '0' && v[k] <= '9'; ++k) m = m * 10 + static_cast<uint32_t>(v[k] - '0');
                icy_br_ = m;
            } else if (header_is(line, n, "icy-name", v, vl)) {
                size_t c = vl < sizeof(icy_name_) - 1 ? vl : sizeof(icy_name_) - 1;
                memcpy(icy_name_, v, c); icy_name_[c] = 0;
            } else if (header_is(line, n, "icy-genre", v, vl)) {
                size_t c = vl < sizeof(icy_genre_) - 1 ? vl : sizeof(icy_genre_) - 1;
                memcpy(icy_genre_, v, c); icy_genre_[c] = 0;
            }
            i = e + 1;
        }
        if (chunked_) clen_ = -1;                                // RFC 9112 6.3: chunked vence
        if (!streaming_ && clen_ > static_cast<int64_t>(MAX_BODY)) { set_err("pagina grande demais (limite de 48 MiB)"); return false; }
        return true;
    }

    // Recebe bytes da conexao. false = parar (erro, fim ou redirecionamento).
    bool feed(Stack& s, const uint8_t* d, size_t n) {
        if (head_done_) return body_bytes(s, d, n);
        size_t old = head_.size;
        if (!head_.append(d, n)) { fail(s, "memoria insuficiente para o cabecalho"); return false; }
        for (;;) {
            size_t end = 0;
            for (size_t i = old >= 3 ? old - 3 : 0; i + 1 < head_.size; ++i) {
                if (head_.data[i] == '\n' && head_.data[i + 1] == '\n') { end = i + 2; break; }
                if (i + 3 < head_.size && head_.data[i] == '\r' && head_.data[i + 1] == '\n' && head_.data[i + 2] == '\r' && head_.data[i + 3] == '\n') { end = i + 4; break; }
            }
            if (!end) {
                if (head_.size > MAX_HEADER) { fail(s, "cabecalho de resposta grande demais"); return false; }
                return true;
            }
            if (!parse_head(end)) { fail(s, err_[0] ? nullptr : "resposta HTTP malformada"); return false; }
            head_done_ = true;
            if (status_ >= 100 && status_ < 200) {               // 1xx: iterativo (sem recursao) e limitado a 4
                if (++interim_1xx_ > 4) { fail(s, "respostas 1xx demais"); return false; }
                size_t rest = head_.size - end;
                if (rest) memmove(head_.data, head_.data + end, rest);
                head_.size = rest;
                if (head_.data) head_.data[rest] = '\0';
                head_done_ = false; status_ = 0; clen_ = -1; chunked_ = false;
                location_[0] = 0; ctype_[0] = 0; date_[0] = 0; etag_[0] = 0; retry_after_[0] = 0;
                old = 0;
                if (!rest) return true;
                continue;
            }
            bool redirect = (status_ == 301 || status_ == 302 || status_ == 303 || status_ == 307 || status_ == 308) && location_[0];
            if (redirect) {
                if (++redirects_ > MAX_REDIRECTS) { fail(s, "redirecionamentos demais"); return false; }
                bool was_https = url_.https;
                char next[URL_MAX];
                Url next_url{};
                if (!resolve(url_str_, location_, next, sizeof(next)) || !parse_url(next, next_url)) { fail(s, "redirecionamento para endereco invalido"); return false; }
                if (was_https && !next_url.https) { fail(s, "redirecionamento inseguro bloqueado (HTTPS para HTTP)"); return false; }
                bool cross_origin = (url_.https != next_url.https) || (url_.port != next_url.port) || !kstd::streq(url_.host, next_url.host);
                url_ = next_url;
                if (cross_origin) {
                    xhdr_.clear();
                    if (status_ == 307 || status_ == 308) rbody_.clear();
                }
                // 301/302/303 viram GET sem corpo (comportamento dos navegadores,
                // RFC 9110 sec. 15.4); 307/308 repetem metodo e corpo (exceto cross-origin).
                if (status_ == 303 || ((status_ == 301 || status_ == 302) && kstd::streq(method_, "POST"))) { kstd::strcpy_safe(method_, "GET", sizeof(method_)); rbody_.clear(); }
                tls_.release();
                if (sock_ >= 0) { s.tcp_abort(sock_); sock_ = -1; }
                begin(s);
                return false;
            }
            if (status_ == 204 || status_ == 304 || clen_ == 0) { done(s); return false; }
            size_t rest = head_.size - end;
            return rest ? body_bytes(s, reinterpret_cast<const uint8_t*>(head_.data + end), rest) : true;
        }
    }

    bool append_body(Stack& s, const uint8_t* d, size_t n) {
        if (!streaming_ && body_.size + n > MAX_BODY) { fail(s, "pagina grande demais (limite de 48 MiB)"); return false; }
        if (!body_.append(d, n)) { fail(s, "memoria insuficiente para a pagina"); return false; }
        body_got_ += n;                                          // total do corpo (em streaming body_ e consumido por take())
        return true;
    }

    bool body_bytes(Stack& s, const uint8_t* d, size_t n) {
        if (!chunked_) {
            if (clen_ >= 0) {
                uint64_t want = static_cast<uint64_t>(clen_) - body_got_;
                if (n > want) n = static_cast<size_t>(want);     // excesso: ignorado
                if (!append_body(s, d, n)) return false;
                if (body_got_ == static_cast<uint64_t>(clen_)) { done(s); return false; }
                return true;
            }
            return append_body(s, d, n);                         // ate o fechamento
        }
        for (size_t i = 0; i < n; ++i) {
            uint8_t c = d[i];
            switch (cstate_) {
                case C_SIZE: {
                    int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
                    if (v >= 0) {
                        if (++chunk_digits_ > 7) { fail(s, "bloco chunked grande demais"); return false; }
                        chunk_left_ = chunk_left_ * 16 + static_cast<uint64_t>(v);
                        break;
                    }
                    if (!chunk_digits_) { fail(s, "codificacao chunked malformada"); return false; }
                    if (c == ';' || c == ' ' || c == '\t') { cstate_ = C_EXT; ext_len_ = 0; break; }
                    if (c == '\r') { cstate_ = C_SIZE_LF; break; }
                    if (c == '\n') { cstate_ = chunk_left_ ? C_DATA : C_TRAILER; trailer_len_ = 0; trailer_total_ = 0; break; }
                    fail(s, "codificacao chunked malformada"); return false;
                }
                case C_EXT:
                    if (c == '\n') { cstate_ = chunk_left_ ? C_DATA : C_TRAILER; trailer_len_ = 0; trailer_total_ = 0; }
                    else if (c == '\r') cstate_ = C_SIZE_LF;
                    else if (++ext_len_ > 2048) { fail(s, "extensao chunked grande demais"); return false; }
                    break;
                case C_SIZE_LF:
                    if (c != '\n') { fail(s, "codificacao chunked malformada"); return false; }
                    cstate_ = chunk_left_ ? C_DATA : C_TRAILER;
                    trailer_len_ = 0;
                    trailer_total_ = 0;
                    break;
                case C_DATA: {
                    size_t take = n - i;
                    if (take > chunk_left_) take = static_cast<size_t>(chunk_left_);
                    if (!append_body(s, d + i, take)) return false;
                    chunk_left_ -= take;
                    i += take - 1;
                    if (!chunk_left_) cstate_ = C_DATA_CR;
                    break;
                }
                case C_DATA_CR:
                    if (c == '\n') { cstate_ = C_SIZE; chunk_digits_ = 0; break; }
                    if (c != '\r') { fail(s, "codificacao chunked malformada"); return false; }
                    cstate_ = C_DATA_LF;
                    break;
                case C_DATA_LF:
                    if (c != '\n') { fail(s, "codificacao chunked malformada"); return false; }
                    cstate_ = C_SIZE; chunk_digits_ = 0;
                    break;
                case C_TRAILER:
                    if (++trailer_total_ > 8192) { fail(s, "trailer chunked grande demais"); return false; }
                    if (c == '\n') {
                        if (trailer_len_ == 0) { cstate_ = C_DONE; done(s); return false; }
                        trailer_len_ = 0;
                    } else if (c != '\r') {
                        if (++trailer_len_ > 8192) { fail(s, "trailer chunked grande demais"); return false; }
                    }
                    break;
                case C_DONE: return false;
            }
        }
        return true;
    }

    void finish_at_eof(Stack& s) {
        if (!head_done_) { fail(s, head_.size ? "resposta HTTP malformada" : "o servidor fechou a conexao sem responder"); return; }
        if (chunked_ && cstate_ != C_DONE) { fail(s, "conexao encerrada antes do fim da resposta"); return; }
        if (!chunked_ && clen_ >= 0 && body_got_ < static_cast<uint64_t>(clen_)) { fail(s, "conexao encerrada antes do fim da resposta"); return; }
        if (url_.https && !chunked_ && clen_ < 0 && tls_.truncated()) { fail(s, "conexao segura encerrada sem aviso (resposta possivelmente truncada)"); return; }
        done(s);
    }

    State    st_ = State::IDLE;
    Url      url_{};
    char     url_str_[URL_MAX] = "";
    uint32_t ip_ = 0;
    int      sock_ = -1;
    int      redirects_ = 0;
    int      interim_1xx_ = 0;
    kbuf     req_{};
    size_t   req_off_ = 0;
    kbuf     head_{};
    bool     head_done_ = false;
    int      status_ = 0;
    int64_t  clen_ = -1;
    bool     chunked_ = false;
    ChunkState cstate_ = C_SIZE;
    uint64_t chunk_left_ = 0;
    int      chunk_digits_ = 0;
    size_t   ext_len_ = 0;
    size_t   trailer_len_ = 0;
    size_t   trailer_total_ = 0;
    kbuf     body_{};
    char     ctype_[96] = "";
    char     date_[64] = "";        // v4.5 GiraLink L1: Date: (refino do relogio, R3)
    char     etag_[128] = "";       // v4.5 GiraLink L1: ETag: (If-None-Match, R5)
    char     retry_after_[32] = ""; // v4.5 GiraLink L1: Retry-After: (rate limit 429)
    char     location_[URL_MAX] = "";
    char     err_[200] = "";
    uint64_t last_us_ = 0;
    uint64_t received_ = 0;
    uint64_t body_got_ = 0;                                      // bytes de corpo aceitos desde o inicio da resposta
    tls::Client tls_{};
    tls::Config tls_cfg_{};
    bool     secure_ = false;
    bool     streaming_ = false, want_icy_ = false;
    uint32_t icy_metaint_ = 0, icy_br_ = 0;
    char     icy_name_[96] = "";
    char     icy_genre_[64] = "";
    static constexpr const char* DEFAULT_UA = "GiraOS/" GIRAOS_VERSAO " (NavegadorGira)";
    char     method_[16] = "GET";
    char     ua_[160] = "";
    kbuf     xhdr_{};
    kbuf     rbody_{};
};

} // namespace net::http

