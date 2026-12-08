#pragma once
// CardDAV (RFC 6352 + WebDAV RFC 4918) — sincronizacao de contatos — v2.6.
// Funciona com iCloud (contacts.icloud.com, senha de app gerada em
// appleid.apple.com), Nextcloud/ownCloud, Fastmail, Zoho, Yahoo, Radicale,
// Baikal, Synology. Autenticacao HTTP Basic sobre TLS 1.3.
// Google Contatos NAO aceita mais Basic (so OAuth 2.0 com cliente registrado);
// para Google o caminho suportado e exportar/importar vCard ou CSV (contatos.hpp).
//
// Fluxo (descoberta RFC 6764 + listagem):
//   1. PROPFIND <base>/.well-known/carddav  -> current-user-principal
//   2. PROPFIND principal                    -> addressbook-home-set
//   3. PROPFIND home (Depth 1)               -> catalogos (resourcetype addressbook)
//   4. REPORT addressbook-query no catalogo  -> todos os vCards + ETag
//   5. PUT <catalogo>/<uid>.vcf (If-None-Match: *) para enviar contatos novos
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../kernel/contacts.hpp"
#include "../kernel/telephony/sms_pdu.hpp"
#include "http.hpp"

namespace carddav {

// ---------------------------------------------------------------- Base64 (RFC 4648)
inline size_t b64_encode(const uint8_t* in, size_t n, char* out, size_t cap) {
    static constexpr char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t need = (n + 2) / 3 * 4;
    if (need + 1 > cap) return 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = static_cast<uint32_t>(in[i]) << 16 | (i + 1 < n ? static_cast<uint32_t>(in[i + 1]) << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18 & 63]; out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
    return o;
}

// ---------------------------------------------------------------- XML minimo
// Leitor de elementos por NOME LOCAL (ignora prefixos de namespace: d:href,
// D:href, href). Suficiente para respostas multistatus; entidades decodificadas.
inline void xml_decode(const char* s, size_t n, kbuf& out) {
    for (size_t i = 0; i < n; ++i) {
        if (s[i] != '&') { out.push(s[i]); continue; }
        size_t j = i + 1; while (j < n && j - i < 10 && s[j] != ';') ++j;
        if (j >= n || s[j] != ';') { out.push('&'); continue; }
        const char* e = s + i + 1; size_t el = j - i - 1;
        auto is = [&](const char* k) { return el == kstd::strlen(k) && memcmp(e, k, el) == 0; };
        if (is("lt")) out.push('<'); else if (is("gt")) out.push('>'); else if (is("amp")) out.push('&');
        else if (is("quot")) out.push('"'); else if (is("apos")) out.push('\'');
        else if (el > 1 && e[0] == '#') {
            uint32_t cp = 0; bool hex = e[1] == 'x' || e[1] == 'X';
            for (size_t k = hex ? 2 : 1; k < el; ++k) { char c = e[k]; int d = c >= '0' && c <= '9' ? c - '0' : hex && (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : -1; if (d < 0) break; cp = cp * (hex ? 16 : 10) + static_cast<uint32_t>(d); }
            char u[5]; size_t un = sms::utf8_put(cp, u, sizeof(u), 0); out.append(u, un);
        } else { out.push('&'); continue; }
        i = j;
    }
}
// Procura o proximo elemento com nome local `name` a partir de `from`.
// Devolve inicio/fim do CONTEUDO. false se nao houver.
inline bool xml_find(const char* x, size_t n, size_t from, const char* name, size_t& cs, size_t& ce, size_t* after = nullptr) {
    size_t ln = kstd::strlen(name);
    for (size_t i = from; i + ln + 1 < n; ++i) {
        if (x[i] != '<' || x[i + 1] == '/' || x[i + 1] == '?' || x[i + 1] == '!') continue;
        size_t j = i + 1, ns = j;
        while (j < n && x[j] != '>' && x[j] != ' ' && x[j] != '/' && x[j] != '\t' && x[j] != '\n' && x[j] != '\r') { if (x[j] == ':') ns = j + 1; ++j; }
        if (j - ns != ln || memcmp(x + ns, name, ln) != 0) continue;
        size_t gt = j; while (gt < n && x[gt] != '>') ++gt;
        if (gt >= n) return false;
        if (x[gt - 1] == '/') { cs = ce = gt + 1; if (after) *after = gt + 1; return true; }   // <x/>
        // fecha: </prefixo:name>
        size_t depth = 1;
        for (size_t k = gt + 1; k + 1 < n; ++k) {
            if (x[k] != '<') continue;
            bool close = x[k + 1] == '/';
            size_t a = k + (close ? 2 : 1), b = a, ns2 = a;
            while (b < n && x[b] != '>' && x[b] != ' ' && x[b] != '/' && x[b] != '\t' && x[b] != '\n') { if (x[b] == ':') ns2 = b + 1; ++b; }
            if (b - ns2 == ln && memcmp(x + ns2, name, ln) == 0) {
                size_t g2 = b; while (g2 < n && x[g2] != '>') ++g2;
                bool selfclose = g2 > 0 && x[g2 - 1] == '/';
                if (close) { if (--depth == 0) { cs = gt + 1; ce = k; if (after) *after = g2 + 1; return true; } }
                else if (!selfclose) ++depth;
            }
        }
        return false;
    }
    return false;
}
inline bool xml_text(const char* x, size_t n, size_t from, const char* name, kbuf& out, size_t* after = nullptr) {
    size_t cs, ce;
    if (!xml_find(x, n, from, name, cs, ce, after)) return false;
    out.clear();
    // CDATA
    if (ce - cs >= 12 && memcmp(x + cs, "<![CDATA[", 9) == 0) {
        size_t e = cs + 9; while (e + 2 < ce && !(x[e] == ']' && x[e + 1] == ']' && x[e + 2] == '>')) ++e;
        out.append(x + cs + 9, e - cs - 9);
    } else xml_decode(x + cs, ce - cs, out);
    out.push(0); out.size--;
    // apara espacos
    size_t a = 0; while (a < out.size && (out.data[a] == ' ' || out.data[a] == '\n' || out.data[a] == '\r' || out.data[a] == '\t')) ++a;
    size_t b = out.size; while (b > a && (out.data[b - 1] == ' ' || out.data[b - 1] == '\n' || out.data[b - 1] == '\r' || out.data[b - 1] == '\t')) --b;
    if (a) memmove(out.data, out.data + a, b - a);
    out.size = b - a; out.push(0); out.size--;
    return true;
}

// Uma resposta <response> do multistatus.
struct Resource { char href[200]; char etag[64]; char name[64]; bool addressbook; };

// Itera <response>; para cada um chama fn(ctx, recurso, vcard, vcard_len).
template <typename F>
inline int multistatus(const char* x, size_t n, F&& fn) {
    size_t pos = 0, cs, ce, after;
    int count = 0;
    kbuf t, card;
    while (xml_find(x, n, pos, "response", cs, ce, &after)) {
        Resource r{};
        if (xml_text(x, ce, cs, "href", t)) kstd::strcpy_safe(r.href, t.data ? t.data : "", sizeof(r.href));
        if (xml_text(x, ce, cs, "getetag", t)) { const char* e = t.data ? t.data : ""; if (*e == '"') ++e; kstd::strcpy_safe(r.etag, e, sizeof(r.etag)); size_t l = kstd::strlen(r.etag); if (l && r.etag[l - 1] == '"') r.etag[l - 1] = 0; }
        if (xml_text(x, ce, cs, "displayname", t)) kstd::strcpy_safe(r.name, t.data ? t.data : "", sizeof(r.name));
        size_t rs, re;
        if (xml_find(x, ce, cs, "resourcetype", rs, re)) { size_t a, b; r.addressbook = xml_find(x, re, rs, "addressbook", a, b); }
        bool have_card = xml_text(x, ce, cs, "address-data", card);
        fn(r, have_card ? card.data : nullptr, have_card ? card.size : 0);
        ++count;
        pos = after;
    }
    t.release(); card.release();
    return count;
}

// ---------------------------------------------------------------- corpos
inline constexpr const char* PROPFIND_PRINCIPAL =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<d:propfind xmlns:d=\"DAV:\"><d:prop><d:current-user-principal/></d:prop></d:propfind>";
inline constexpr const char* PROPFIND_HOME =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<d:propfind xmlns:d=\"DAV:\" xmlns:card=\"urn:ietf:params:xml:ns:carddav\"><d:prop><card:addressbook-home-set/></d:prop></d:propfind>";
inline constexpr const char* PROPFIND_BOOKS =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/><d:displayname/></d:prop></d:propfind>";
inline constexpr const char* REPORT_ALL =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<card:addressbook-query xmlns:d=\"DAV:\" xmlns:card=\"urn:ietf:params:xml:ns:carddav\">"
    "<d:prop><d:getetag/><card:address-data/></d:prop></card:addressbook-query>";

// ---------------------------------------------------------------- sincronizacao
enum class Step : uint8_t { IDLE, PRINCIPAL, HOME, BOOKS, FETCH, UPLOAD, DONE, FAILED };
inline const char* step_name(Step s) {
    switch (s) {
    case Step::IDLE: return "parado";
    case Step::PRINCIPAL: return "descobrindo conta";
    case Step::HOME: return "localizando agenda";
    case Step::BOOKS: return "listando catalogos";
    case Step::FETCH: return "baixando contatos";
    case Step::UPLOAD: return "enviando contatos novos";
    case Step::DONE: return "sincronizado";
    case Step::FAILED: return "falhou";
    }
    return "?";
}

// Provedores com endereco conhecido (o usuario so digita e-mail e senha de app).
struct Provider { const char* nome; const char* base; const char* dica; };
inline constexpr Provider PROVEDORES[] = {
    {"iCloud",    "https://contacts.icloud.com",            "Use uma senha de app (appleid.apple.com > Seguranca)"},
    {"Fastmail",  "https://carddav.fastmail.com",            "Senha de app em Configuracoes > Privacidade"},
    {"Yahoo",     "https://carddav.address.yahoo.com",       "Gere uma senha de app na conta Yahoo"},
    {"Zoho",      "https://contacts.zoho.com",               "Senha de app no Zoho Accounts"},
    {"Nextcloud", "",                                        "Endereco: https://SEU-SERVIDOR/remote.php/dav"},
    {"Google",    "",                                        "Google exige OAuth: exporte em contacts.google.com (vCard/CSV) e importe"},
};

class Sync {
public:
    void configure(const char* base_url, const char* user, const char* pass) {
        kstd::strcpy_safe(base_, base_url, sizeof(base_));
        size_t bl = kstd::strlen(base_); while (bl && base_[bl - 1] == '/') base_[--bl] = 0;
        char up[200]; kstd::strcpy_safe(up, user, sizeof(up)); kstd::strcat_safe(up, ":", sizeof(up)); kstd::strcat_safe(up, pass, sizeof(up));
        char b64[300]; b64_encode(reinterpret_cast<const uint8_t*>(up), kstd::strlen(up), b64, sizeof(b64));
        kstd::strcpy_safe(auth_, "Authorization: Basic ", sizeof(auth_)); kstd::strcat_safe(auth_, b64, sizeof(auth_)); kstd::strcat_safe(auth_, "\r\n", sizeof(auth_));
        volatile char* w = up; for (size_t i = 0; i < sizeof(up); ++i) w[i] = 0;      // nao deixa a senha na pilha
        volatile char* wb = b64; for (size_t i = 0; i < sizeof(b64); ++i) wb[i] = 0;
    }
    const char* auth_header() const { return auth_; }

    void start(net::Stack& s, contatos::Book* book, const char* origem) {
        book_ = book; kstd::strcpy_safe(origem_, origem, sizeof(origem_));
        got_ = novos_ = mesclados_ = enviados_ = 0;
        err_[0] = 0;
        char u[400]; kstd::strcpy_safe(u, base_, sizeof(u)); kstd::strcat_safe(u, "/.well-known/carddav", sizeof(u));
        step_ = Step::PRINCIPAL;
        request(s, u, "PROPFIND", "0", PROPFIND_PRINCIPAL);
    }
    void poll(net::Stack& s) {
        if (step_ == Step::IDLE || step_ == Step::DONE || step_ == Step::FAILED) return;
        http_.poll(s);
        if (http_.busy()) return;
        if (http_.state() == net::http::Client::State::FAILED) { fail(http_.error()); return; }
        int st = http_.status();
        if (st == 401 || st == 403) { fail("usuario ou senha recusados (use uma senha de app)"); return; }
        if (step_ == Step::UPLOAD) { if (st >= 200 && st < 300) ++enviados_; upload_next(s); return; }
        if (st != 207 && !(st >= 200 && st < 300)) { char m[64] = "servidor respondeu HTTP "; kstd::cat_u64(m, static_cast<uint64_t>(st), sizeof(m)); fail(m); return; }
        on_multistatus(s, http_.body().data, http_.body().size);
    }
    // Para testes e para respostas obtidas por outro meio.
    void feed(net::Stack& s, Step at, const char* xml, size_t n) { step_ = at; on_multistatus(s, xml, n); }

    Step step() const { return step_; }
    const char* error() const { return err_; }
    const char* book_url() const { return book_url_; }
    size_t received() const { return got_; }
    size_t added() const { return novos_; }
    size_t merged() const { return mesclados_; }
    size_t uploaded() const { return enviados_; }
    const char* last_method() const { return method_; }
    const char* last_url() const { return url_; }
    ~Sync() { wipe_auth(); }
    void wipe_auth() { volatile char* p = auth_; for (size_t i = 0; i < sizeof(auth_); ++i) p[i] = 0; }
    void release() { http_.release(); upbuf_.release(); wipe_auth(); }
    void set_offline(bool on) { offline_ = on; }   // nao abre conexoes (testes)
    const char* last_body() const { return upbuf_.data ? upbuf_.data : ""; }

private:
    void fail(const char* e) { kstd::strcpy_safe(err_, e ? e : "erro", sizeof(err_)); step_ = Step::FAILED; }
    void absolute(const char* href, char* out, size_t cap) {
        if (kstd::starts_with(href, "http://") || kstd::starts_with(href, "https://")) { kstd::strcpy_safe(out, href, cap); return; }
        // origem (esquema://host[:porta]) da ultima requisicao: o iCloud
        // responde o home-set em outro servidor (pNN-contacts.icloud.com)
        const char* p = url_[0] ? url_ : base_; const char* sl = kstd::contains(p, "://") ? p : nullptr;
        size_t o = 0;
        if (sl) { const char* h = p; while (*h && !(h[0] == ':' && h[1] == '/' && h[2] == '/')) ++h; h += 3; while (*h && *h != '/') ++h; o = static_cast<size_t>(h - p); }
        if (o >= cap) o = cap - 1;
        memcpy(out, p, o); out[o] = 0;
        kstd::strcat_safe(out, href, cap);
    }
    static bool same_https_origin(const char* base, const char* target) {
        if (!base || !target) return false;
        if (!kstd::starts_with(target, "https://")) return false;
        if (!kstd::starts_with(base, "https://")) return false;
        const char* bh = base + 8;
        const char* th = target + 8;
        size_t bl = 0; while (bh[bl] && bh[bl] != '/') ++bl;
        size_t tl = 0; while (th[tl] && th[tl] != '/') ++tl;
        if (bl == tl && memcmp(bh, th, bl) == 0) return true;
        // Permite subdominio direto do mesmo host base em HTTPS (ex: pNN-contacts.icloud.com vs contacts.icloud.com)
        const char* bdot = nullptr;
        for (size_t i = 0; i < bl; ++i) if (bh[i] == '.') { bdot = bh + i; break; }
        if (bdot) {
            size_t suflen = bl - static_cast<size_t>(bdot - bh);
            if (tl > suflen && memcmp(th + tl - suflen, bdot, suflen) == 0) return true;
        }
        return false;
    }
    void request(net::Stack& s, const char* url, const char* method, const char* depth, const char* body) {
        kstd::strcpy_safe(method_, method, sizeof(method_));
        kstd::strcpy_safe(url_, url, sizeof(url_));
        char h[512]; h[0] = 0;
        if (same_https_origin(base_, url)) kstd::strcpy_safe(h, auth_, sizeof(h));
        if (depth) { kstd::strcat_safe(h, "Depth: ", sizeof(h)); kstd::strcat_safe(h, depth, sizeof(h)); kstd::strcat_safe(h, "\r\n", sizeof(h)); }
        kstd::strcat_safe(h, kstd::streq(method, "PUT") ? "Content-Type: text/vcard; charset=utf-8\r\nIf-None-Match: *\r\n" : "Content-Type: application/xml; charset=utf-8\r\n", sizeof(h));
        if (offline_) return;                     // testes: so registra a requisicao
        http_.start_ex(s, url, method, h, body, body ? kstd::strlen(body) : 0, nullptr);
    }
    void on_multistatus(net::Stack& s, const char* x, size_t n) {
        char next[400]; next[0] = 0;
        switch (step_) {
        case Step::PRINCIPAL: {
            size_t cs, ce; kbuf t;
            if (xml_find(x, n, 0, "current-user-principal", cs, ce) && xml_text(x, ce, cs, "href", t)) absolute(t.data, next, sizeof(next));
            t.release();
            if (!next[0]) { fail("servidor sem current-user-principal"); return; }
            step_ = Step::HOME; request(s, next, "PROPFIND", "0", PROPFIND_HOME);
            return;
        }
        case Step::HOME: {
            size_t cs, ce; kbuf t;
            if (xml_find(x, n, 0, "addressbook-home-set", cs, ce) && xml_text(x, ce, cs, "href", t)) absolute(t.data, next, sizeof(next));
            t.release();
            if (!next[0]) { fail("conta sem agenda de contatos (addressbook-home-set)"); return; }
            step_ = Step::BOOKS; request(s, next, "PROPFIND", "1", PROPFIND_BOOKS);
            return;
        }
        case Step::BOOKS: {
            book_url_[0] = 0;
            multistatus(x, n, [&](const Resource& r, const char*, size_t) { if (r.addressbook && !book_url_[0]) absolute(r.href, book_url_, sizeof(book_url_)); });
            if (!book_url_[0]) { fail("nenhum catalogo de contatos encontrado"); return; }
            step_ = Step::FETCH; request(s, book_url_, "REPORT", "1", REPORT_ALL);
            return;
        }
        case Step::FETCH: {
            multistatus(x, n, [&](const Resource& r, const char* card, size_t cl) {
                if (!card || !book_) return;
                kvec<contatos::Contact> one;
                if (contatos::parse_vcards(card, cl, one, origem_) == 1) {
                    kstd::strcpy_safe(one[0].href, r.href, sizeof(one[0].href));
                    kstd::strcpy_safe(one[0].etag, r.etag, sizeof(one[0].etag));
                    kbuf v; contatos::serialize(one[0], v);
                    contatos::Book::ImportResult ir = book_->import_vcf(v.data, v.size, origem_);
                    // href/etag do servidor ficam no contato (novo ou mesclado)
                    if (contatos::Contact* c = find_by_uid(one[0].uid)) { kstd::strcpy_safe(c->href, r.href, sizeof(c->href)); kstd::strcpy_safe(c->etag, r.etag, sizeof(c->etag)); }
                    novos_ += ir.novos; mesclados_ += ir.mesclados; ++got_;
                    v.release();
                }
                one.release();
            });
            step_ = Step::UPLOAD; up_i_ = 0;
            upload_next(s);
            return;
        }
        default: return;
        }
    }
    contatos::Contact* find_by_uid(const char* uid) {
        if (!book_ || !uid[0]) return nullptr;
        for (size_t i = 0; i < book_->v.size; ++i) if (kstd::streq(book_->v[i].uid, uid)) return &book_->v[i];
        return nullptr;
    }
    // Envia contatos locais que ainda nao existem no servidor (sem href).
    void upload_next(net::Stack& s) {
        if (!book_) { step_ = Step::DONE; return; }
        while (up_i_ < book_->v.size && book_->v[up_i_].href[0]) ++up_i_;
        if (up_i_ >= book_->v.size) { step_ = Step::DONE; return; }
        contatos::Contact& c = book_->v[up_i_++];
        char url[400]; kstd::strcpy_safe(url, book_url_, sizeof(url));
        if (!kstd::ends_with(url, "/")) kstd::strcat_safe(url, "/", sizeof(url));
        kstd::strcat_safe(url, c.uid, sizeof(url)); kstd::strcat_safe(url, ".vcf", sizeof(url));
        // href relativo ao servidor
        const char* path = url; if (kstd::contains(url, "://")) { path = url; while (*path && !(path[0] == ':' && path[1] == '/' && path[2] == '/')) ++path; path += 3; while (*path && *path != '/') ++path; }
        kstd::strcpy_safe(c.href, path, sizeof(c.href));
        upbuf_.clear(); contatos::serialize(c, upbuf_); upbuf_.push(0); upbuf_.size--;
        request(s, url, "PUT", nullptr, upbuf_.data);
    }

    net::http::Client http_{};
    contatos::Book* book_ = nullptr;
    Step step_ = Step::IDLE;
    char base_[200]{}, auth_[340]{}, book_url_[400]{}, origem_[12]{}, err_[120]{};
    char method_[12]{}, url_[400]{};
    size_t got_ = 0, novos_ = 0, mesclados_ = 0, enviados_ = 0, up_i_ = 0;
    kbuf upbuf_{};
    bool offline_ = false;
};

} // namespace carddav
