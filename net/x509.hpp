#pragma once
// Certificados X.509 (RFC 5280) para o TLS: leitura DER estrita, verificacao
// de assinatura (RSA PKCS#1 v1.5 e ECDSA P-256/P-384 com SHA-256/384/512),
// montagem e validacao da cadeia ate uma raiz confiavel, datas de validade e
// nome do servidor (RFC 6125: so subjectAltName, curinga apenas no rotulo
// mais a esquerda).
//
// Politica conservadora: extensao critica desconhecida = certificado
// recusado (inclui nameConstraints, que ainda nao e aplicada).
#include "proto.hpp"
#include "../kernel/crypto/rsa.hpp"
#include "../kernel/crypto/ecc.hpp"

namespace net::x509 {

// ---------------------------------------------------------------- DER
struct Der {
    const uint8_t* p = nullptr;
    size_t n = 0;
    bool empty() const { return n == 0; }
    // Le o proximo elemento: tag, conteudo e (opcional) o elemento inteiro.
    bool next(uint8_t& tag, Der& content, Der* whole = nullptr) {
        if (n < 2) return false;
        tag = p[0];
        if ((tag & 0x1F) == 0x1F) return false;                  // tags de varios bytes: nao usadas no X.509
        size_t i = 2, len = p[1];
        if (len & 0x80) {
            size_t k = len & 0x7F;
            if (k == 0 || k > 3 || n < 2 + k) return false;      // sem comprimento indefinido; ate 16 MiB
            len = 0;
            for (size_t j = 0; j < k; ++j) len = (len << 8) | p[2 + j];
            if (len < 0x80 || (k > 1 && p[2] == 0)) return false; // DER: forma mais curta
            i = 2 + k;
        }
        if (len > n - i) return false;
        content.p = p + i; content.n = len;
        if (whole) { whole->p = p; whole->n = i + len; }
        p += i + len; n -= i + len;
        return true;
    }
    bool expect(uint8_t want, Der& content, Der* whole = nullptr) {
        uint8_t t;
        Der save = *this;
        if (!next(t, content, whole) || t != want) { *this = save; return false; }
        return true;
    }
    bool peek(uint8_t& tag) const { if (!n) return false; tag = p[0]; return true; }
};

inline bool oid_is(const Der& d, const uint8_t* o, size_t n) { return d.n == n && !memcmp(d.p, o, n); }
#define X509_OID(name, ...) static constexpr uint8_t name[] = {__VA_ARGS__};
X509_OID(OID_RSA, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01)
X509_OID(OID_RSA_SHA256, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0B)
X509_OID(OID_RSA_SHA384, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0C)
X509_OID(OID_RSA_SHA512, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0D)
X509_OID(OID_EC_PUB, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01)
X509_OID(OID_P256, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07)
X509_OID(OID_P384, 0x2B, 0x81, 0x04, 0x00, 0x22)
X509_OID(OID_ECDSA_SHA256, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02)
X509_OID(OID_ECDSA_SHA384, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x03)
X509_OID(OID_ECDSA_SHA512, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x04)
X509_OID(OID_BASIC, 0x55, 0x1D, 0x13)
X509_OID(OID_KU, 0x55, 0x1D, 0x0F)
X509_OID(OID_SAN, 0x55, 0x1D, 0x11)
X509_OID(OID_EKU, 0x55, 0x1D, 0x25)
X509_OID(OID_SKI, 0x55, 0x1D, 0x0E)
X509_OID(OID_AKI, 0x55, 0x1D, 0x23)
X509_OID(OID_POLICIES, 0x55, 0x1D, 0x20)
X509_OID(OID_CRLDP, 0x55, 0x1D, 0x1F)
X509_OID(OID_SERVER_AUTH, 0x2B, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01)
X509_OID(OID_ANY_EKU, 0x55, 0x1D, 0x25, 0x00)
X509_OID(OID_CN, 0x55, 0x04, 0x03)
#undef X509_OID

enum class Key : uint8_t { NONE, RSA, EC256, EC384 };
enum class Sig : uint8_t { NONE, RSA256, RSA384, RSA512, EC256, EC384, EC512 };

struct Cert {
    Der      der, tbs, issuer, subject, san, sig;
    int64_t  not_before = 0, not_after = 0;
    Key      key = Key::NONE;
    Der      rsa_n, rsa_e, ec_pub;
    Sig      sig_alg = Sig::NONE;
    bool     is_ca = false, has_ku = false, ku_cert_sign = false, ku_digital_sig = false;
    bool     has_eku = false, eku_server = false;
    int      path_len = -1;
    char     cn[64] = "";
};

// UTCTime (AAMMDDhhmmssZ) e GeneralizedTime (AAAAMMDDhhmmssZ) -> segundos desde 1970.
inline bool parse_time(uint8_t tag, const Der& d, int64_t& out) {
    size_t yl = tag == 0x17 ? 2 : tag == 0x18 ? 4 : 0;
    if (!yl || d.n != yl + 11 || d.p[d.n - 1] != 'Z') return false;
    int v[7] = {};
    const uint8_t* s = d.p;
    for (size_t i = 0; i < d.n - 1; ++i) if (s[i] < '0' || s[i] > '9') return false;
    auto num = [&](size_t at, size_t len) { int x = 0; for (size_t i = 0; i < len; ++i) x = x * 10 + (s[at + i] - '0'); return x; };
    int year = num(0, yl);
    if (yl == 2) year += year >= 50 ? 1900 : 2000;
    v[0] = year; v[1] = num(yl, 2); v[2] = num(yl + 2, 2); v[3] = num(yl + 4, 2); v[4] = num(yl + 6, 2); v[5] = num(yl + 8, 2);
    if (v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31 || v[3] > 23 || v[4] > 59 || v[5] > 60) return false;
    int64_t y = v[0];
    uint32_t m = static_cast<uint32_t>(v[1]), dd = static_cast<uint32_t>(v[2]);
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = static_cast<uint32_t>(y - era * 400);
    uint32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + dd - 1;
    uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    out = (era * 146097 + doe - 719468) * 86400 + v[3] * 3600 + v[4] * 60 + v[5];
    return true;
}

inline bool parse_alg(Der& seq, Sig& s) {
    Der a, oid;
    if (!seq.expect(0x30, a) || !a.expect(0x06, oid)) return false;
    if (oid_is(oid, OID_RSA_SHA256, sizeof(OID_RSA_SHA256))) s = Sig::RSA256;
    else if (oid_is(oid, OID_RSA_SHA384, sizeof(OID_RSA_SHA384))) s = Sig::RSA384;
    else if (oid_is(oid, OID_RSA_SHA512, sizeof(OID_RSA_SHA512))) s = Sig::RSA512;
    else if (oid_is(oid, OID_ECDSA_SHA256, sizeof(OID_ECDSA_SHA256))) s = Sig::EC256;
    else if (oid_is(oid, OID_ECDSA_SHA384, sizeof(OID_ECDSA_SHA384))) s = Sig::EC384;
    else if (oid_is(oid, OID_ECDSA_SHA512, sizeof(OID_ECDSA_SHA512))) s = Sig::EC512;
    else s = Sig::NONE;                                           // desconhecido: so falha se for usado
    return true;
}

inline void copy_cn(const Der& name, char* out, size_t cap) {
    if (!out || cap == 0) return;
    Der n = name, rdn;
    while (n.expect(0x31, rdn)) {
        Der atv, oid, val;
        uint8_t t;
        while (rdn.expect(0x30, atv)) {
            if (!atv.expect(0x06, oid) || !atv.next(t, val)) return;
            if (oid_is(oid, OID_CN, sizeof(OID_CN))) {
                size_t k = val.n < cap - 1 ? val.n : cap - 1;
                for (size_t i = 0; i < k; ++i) out[i] = (val.p[i] >= 0x20 && val.p[i] < 0x7F) || val.p[i] >= 0x80 ? static_cast<char>(val.p[i]) : '?';
                out[k] = 0;
                return;
            }
        }
    }
}

inline bool parse_extensions(Der exts, Cert& c, const char*& err) {
    Der e;
    while (exts.expect(0x30, e)) {
        Der oid, val, crit;
        bool critical = false;
        if (!e.expect(0x06, oid)) { err = "extensao malformada"; return false; }
        if (e.expect(0x01, crit)) critical = crit.n == 1 && crit.p[0] != 0;
        if (!e.expect(0x04, val) || !e.empty()) { err = "extensao malformada"; return false; }
        Der v = val;
        if (oid_is(oid, OID_BASIC, sizeof(OID_BASIC))) {
            Der s, b, pl;
            if (!v.expect(0x30, s)) { err = "basicConstraints malformada"; return false; }
            if (s.expect(0x01, b)) c.is_ca = b.n == 1 && b.p[0] != 0;
            if (s.expect(0x02, pl)) { if (pl.n != 1 || pl.p[0] > 127) { err = "pathLen invalido"; return false; } c.path_len = pl.p[0]; }
        } else if (oid_is(oid, OID_KU, sizeof(OID_KU))) {
            Der bits;
            if (!v.expect(0x03, bits) || bits.n < 2 || bits.p[0] > 7) { err = "keyUsage malformada"; return false; }
            uint8_t b0 = bits.p[1];
            if (bits.n == 2) b0 = static_cast<uint8_t>(b0 & (0xFFu << bits.p[0]));
            c.has_ku = true;
            c.ku_digital_sig = (b0 & 0x80) != 0;
            c.ku_cert_sign = (b0 & 0x04) != 0;
        } else if (oid_is(oid, OID_SAN, sizeof(OID_SAN))) {
            Der s;
            if (!v.expect(0x30, s)) { err = "subjectAltName malformada"; return false; }
            c.san = s;
        } else if (oid_is(oid, OID_EKU, sizeof(OID_EKU))) {
            Der s, o;
            if (!v.expect(0x30, s)) { err = "extKeyUsage malformada"; return false; }
            c.has_eku = true;
            while (s.expect(0x06, o)) if (oid_is(o, OID_SERVER_AUTH, sizeof(OID_SERVER_AUTH)) || oid_is(o, OID_ANY_EKU, sizeof(OID_ANY_EKU))) c.eku_server = true;
        } else if (critical && !oid_is(oid, OID_SKI, sizeof(OID_SKI)) && !oid_is(oid, OID_AKI, sizeof(OID_AKI)) &&
                   !oid_is(oid, OID_POLICIES, sizeof(OID_POLICIES)) && !oid_is(oid, OID_CRLDP, sizeof(OID_CRLDP))) {
            err = "extensao critica nao suportada";
            return false;
        }
    }
    if (!exts.empty()) { err = "extensoes malformadas"; return false; }
    return true;
}

inline bool parse(const uint8_t* d, size_t n, Cert& c, const char** errp = nullptr) {
    const char* err = "certificado malformado";
    c = Cert{};
    Der all{d, n}, cert, tbs_whole, tbs;
    auto bad = [&](const char* e) { if (errp) *errp = e; return false; };
    if (!all.expect(0x30, cert, &c.der) || !all.empty()) return bad(err);
    if (!cert.expect(0x30, tbs, &tbs_whole)) return bad(err);
    c.tbs = tbs_whole;
    Sig outer = Sig::NONE, inner = Sig::NONE;
    if (!parse_alg(cert, outer)) return bad(err);
    Der sigbits;
    if (!cert.expect(0x03, sigbits) || sigbits.n < 2 || sigbits.p[0] != 0 || !cert.empty()) return bad(err);
    c.sig = {sigbits.p + 1, sigbits.n - 1};
    c.sig_alg = outer;
    Der ver, tmp;
    uint8_t t;
    if (tbs.expect(0xA0, ver)) { Der vi; if (!ver.expect(0x02, vi) || vi.n != 1 || vi.p[0] > 2) return bad("versao invalida"); }
    if (!tbs.expect(0x02, tmp)) return bad(err);                  // numero de serie
    if (!parse_alg(tbs, inner) || inner != outer) return bad("algoritmo de assinatura divergente");
    if (!tbs.expect(0x30, tmp, &c.issuer)) return bad(err);
    Der validity, tv;
    if (!tbs.expect(0x30, validity)) return bad(err);
    if (!validity.next(t, tv) || !parse_time(t, tv, c.not_before)) return bad("data de validade invalida");
    if (!validity.next(t, tv) || !parse_time(t, tv, c.not_after)) return bad("data de validade invalida");
    Der subj;
    if (!tbs.expect(0x30, subj, &c.subject)) return bad(err);
    copy_cn(subj, c.cn, sizeof(c.cn));
    Der spki, alg, aoid, keybits;
    if (!tbs.expect(0x30, spki) || !spki.expect(0x30, alg) || !alg.expect(0x06, aoid) || !spki.expect(0x03, keybits) || keybits.n < 2 || keybits.p[0] != 0)
        return bad(err);
    Der key{keybits.p + 1, keybits.n - 1};
    if (oid_is(aoid, OID_RSA, sizeof(OID_RSA))) {
        Der rk;
        if (!key.expect(0x30, rk) || !rk.expect(0x02, c.rsa_n) || !rk.expect(0x02, c.rsa_e)) return bad("chave RSA malformada");
        c.key = Key::RSA;
    } else if (oid_is(aoid, OID_EC_PUB, sizeof(OID_EC_PUB))) {
        Der curve;
        if (!alg.expect(0x06, curve)) return bad("curva eliptica nao informada");
        if (oid_is(curve, OID_P256, sizeof(OID_P256))) c.key = Key::EC256;
        else if (oid_is(curve, OID_P384, sizeof(OID_P384))) c.key = Key::EC384;
        c.ec_pub = key;
    }
    while (tbs.peek(t) && (t == 0x81 || t == 0x82)) tbs.next(t, tmp);   // issuer/subjectUniqueID
    Der ext_wrap, exts;
    if (tbs.expect(0xA3, ext_wrap)) {
        if (!ext_wrap.expect(0x30, exts) || !ext_wrap.empty()) return bad(err);
        if (!parse_extensions(exts, c, err)) return bad(err);
    }
    if (!tbs.empty()) return bad(err);
    return true;
}

// A assinatura de `child` confere com a chave publica de `issuer`?
inline bool signed_by(const Cert& child, const Cert& issuer) {
    using namespace crypto;
    HashAlg h;
    switch (child.sig_alg) {
        case Sig::RSA256: case Sig::EC256: h = HashAlg::SHA256; break;
        case Sig::RSA384: case Sig::EC384: h = HashAlg::SHA384; break;
        case Sig::RSA512: case Sig::EC512: h = HashAlg::SHA512; break;
        default: return false;
    }
    uint8_t dig[64];
    hash_of(h, child.tbs.p, child.tbs.n, dig);
    bool rsa_sig = child.sig_alg == Sig::RSA256 || child.sig_alg == Sig::RSA384 || child.sig_alg == Sig::RSA512;
    if (rsa_sig) {
        if (issuer.key != Key::RSA) return false;
        return rsa_pkcs1_verify(issuer.rsa_n.p, issuer.rsa_n.n, issuer.rsa_e.p, issuer.rsa_e.n, h, dig, child.sig.p, child.sig.n);
    }
    if (issuer.key != Key::EC256 && issuer.key != Key::EC384) return false;
    Curve c;
    if (!(issuer.key == Key::EC256 ? c.p256() : c.p384())) return false;
    const uint8_t *r, *s;
    size_t rl, sl;
    if (!ecdsa_der(child.sig.p, child.sig.n, r, rl, s, sl)) return false;
    return ecdsa_verify(c, issuer.ec_pub.p, issuer.ec_pub.n, dig, hash_size(h), r, rl, s, sl);
}

inline bool same_der(const Der& a, const Der& b) { return a.n == b.n && !memcmp(a.p, b.p, a.n); }

// Nome do servidor contra o subjectAltName (sem recorrer ao CN, como os navegadores atuais).
inline bool host_matches(const Cert& c, const char* host) {
    uint32_t ip4 = 0;
    bool is_ip = parse_ipv4(host, ip4);
    Der s = c.san, gn;
    uint8_t t;
    size_t hl = kstd::strlen(host);
    while (s.next(t, gn)) {
        if (is_ip) {
            if (t == 0x87 && gn.n == 4 && rd32(gn.p) == ip4) return true;
            continue;
        }
        if (t != 0x82 || gn.n == 0 || gn.n > 253) continue;
        const char* p = reinterpret_cast<const char*>(gn.p);
        size_t n = gn.n;
        auto eq = [](const char* a, const char* b, size_t k) { for (size_t i = 0; i < k; ++i) if (kstd::to_lower(a[i]) != kstd::to_lower(b[i])) return false; return true; };
        if (n == hl && eq(p, host, n)) return true;
        if (n > 2 && p[0] == '*' && p[1] == '.') {
            size_t dots = 0;
            for (size_t i = 2; i < n; ++i) dots += p[i] == '.';
            if (dots < 1) continue;                                  // nada de "*.com"
            const char* first_dot = host;
            while (*first_dot && *first_dot != '.') ++first_dot;
            if (!*first_dot || first_dot == host) continue;
            size_t rest = hl - static_cast<size_t>(first_dot - host);
            if (rest == n - 1 && eq(first_dot, p + 1, rest)) return true;
        }
    }
    return false;
}

struct Anchor { const uint8_t* der; size_t len; };

// [R3-A1 / GIRA-36] Denylist compacta versionada e assinada (ECDSA P-256, formato GDL1).
// Nota honesta: mecanismo de denylist local (nao e OneCRL completa nem CRLite completa);
// so tem efeito em producao quando alimentada por arquivo GDL1 assinado no boot.
enum class DenylistPolicy : uint8_t {
    FAIL_OPEN_WARN    = 0, // Padrao offline-first: nao bloqueia HTTPS se arquivo ausente/expirado
    FAIL_CLOSED_STRICT = 1 // Modo estrito: bloqueia TLS se denylist ausente ou expirada
};

enum class DenylistLoadErr : uint8_t {
    OK = 0,
    MALFORMED = 1,
    BAD_SIGNATURE = 2,
    EXPIRED = 3,
    ROLLBACK = 4
};

struct RevocationDenylist {
    static constexpr size_t MAX_ENTRIES = 64u;
    static constexpr size_t HEADER_BYTES = 24u; // "GDL1"(4) + ver(4) + seq(4) + not_after(8) + count(4)
    static constexpr size_t SIG_BYTES    = 64u; // ECDSA P-256 r(32) || s(32)

    uint8_t hashes[MAX_ENTRIES][32]{};
    size_t  count = 0;
    uint32_t seq = 0;
    int64_t  not_after = 0;
    bool     loaded = false;
    DenylistPolicy policy = DenylistPolicy::FAIL_OPEN_WARN;

    void clear() { count = 0; seq = 0; not_after = 0; loaded = false; }
    void set_policy(DenylistPolicy p) { policy = p; }
    bool is_expired(int64_t now) const { return loaded && not_after > 0 && now > not_after; }

    static uint32_t rd_le32(const uint8_t* p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }
    static uint64_t rd_le64(const uint8_t* p) {
        return uint64_t(rd_le32(p)) | (uint64_t(rd_le32(p + 4)) << 32);
    }

    // Verifica assinatura ECDSA P-256, expiracao e anti-rollback ANTES de aceitar entradas.
    bool load_signed(const uint8_t* blob, size_t len, const uint8_t pub65[65], int64_t now, DenylistLoadErr* out_err = nullptr) {
        auto fail = [&](DenylistLoadErr e) { if (out_err) *out_err = e; return false; };
        if (!blob || !pub65 || len < HEADER_BYTES + SIG_BYTES) return fail(DenylistLoadErr::MALFORMED);
        if (blob[0] != 'G' || blob[1] != 'D' || blob[2] != 'L' || blob[3] != '1') return fail(DenylistLoadErr::MALFORMED);
        const uint32_t ver = rd_le32(blob + 4);
        const uint32_t new_seq = rd_le32(blob + 8);
        const int64_t  new_not_after = static_cast<int64_t>(rd_le64(blob + 12));
        const uint32_t cnt = rd_le32(blob + 20);
        if (ver != 1u || new_seq == 0u || cnt > MAX_ENTRIES) return fail(DenylistLoadErr::MALFORMED);
        const size_t payload_len = HEADER_BYTES + static_cast<size_t>(cnt) * 32u;
        if (len != payload_len + SIG_BYTES) return fail(DenylistLoadErr::MALFORMED);

        // 1) Verifica assinatura ECDSA P-256 ANTES de qualquer mutacao de estado
        uint8_t digest[32]{};
        crypto::Sha256::hash(blob, payload_len, digest);
        const uint8_t* sig = blob + payload_len;
        crypto::Curve c; if (!c.p256() || !crypto::ecdsa_verify(c, pub65, 65u, digest, 32u, sig, 32u, sig + 32u, 32u)) {
            return fail(DenylistLoadErr::BAD_SIGNATURE);
        }
        // 2) Expiracao e anti-rollback
        if (now > new_not_after) return fail(DenylistLoadErr::EXPIRED);
        if (loaded && new_seq <= seq) return fail(DenylistLoadErr::ROLLBACK);

        // 3) Commit atomico das entradas verificadas
        count = 0;
        for (uint32_t i = 0; i < cnt; ++i) {
            (void)add_sha256(blob + HEADER_BYTES + static_cast<size_t>(i) * 32u);
        }
        seq = new_seq;
        not_after = new_not_after;
        loaded = true;
        if (out_err) *out_err = DenylistLoadErr::OK;
        return true;
    }

    bool add_sha256(const uint8_t h[32]) {
        if (!h) return false;
        for (size_t i = 0; i < count; ++i) {
            if (crypto::ct_equal(hashes[i], h, 32u)) return true;
        }
        if (count >= MAX_ENTRIES) return false;
        memcpy(hashes[count], h, 32u);
        ++count;
        return true;
    }

    bool add_der(const uint8_t* der, size_t len) {
        if (!der || len == 0) return false;
        uint8_t h[32]{};
        crypto::Sha256::hash(der, len, h);
        return add_sha256(h);
    }

    bool is_revoked_der(const uint8_t* der, size_t len) const {
        if (!der || len == 0 || count == 0) return false;
        uint8_t h[32]{};
        crypto::Sha256::hash(der, len, h);
        for (size_t i = 0; i < count; ++i) {
            if (crypto::ct_equal(hashes[i], h, 32u)) return true;
        }
        return false;
    }
};

inline RevocationDenylist& revocation_denylist() {
    static RevocationDenylist dl;
    return dl;
}

// Valida a cadeia enviada pelo servidor (folha primeiro). nullptr = valida.
inline const char* validate(const Der* chain, int count, const char* host, int64_t now, const Anchor* anchors, int nanchors,
                            const Anchor* extra = nullptr, int nextra = 0, char* subject_out = nullptr, size_t subject_cap = 0) {
    constexpr int MAXC = 8;
    if (count <= 0) return "o servidor nao enviou certificado";
    if (count > MAXC) count = MAXC;
    // [R3-A1 / GIRA-36] Politica explicita de denylist + checagem de folha e intermediarios
    const RevocationDenylist& dl = revocation_denylist();
    if (dl.policy == DenylistPolicy::FAIL_CLOSED_STRICT) {
        if (!dl.loaded) return "denylist_unavailable";
        if (dl.is_expired(now)) return "denylist_expired";
    }
    if (dl.count > 0) {
        for (int i = 0; i < count; ++i) {
            if (dl.is_revoked_der(chain[i].p, chain[i].n)) return "certificate_revoked";
        }
    }
    Cert c[MAXC];
    for (int i = 0; i < count; ++i) {
        const char* e = nullptr;
        if (!parse(chain[i].p, chain[i].n, c[i], &e)) return i == 0 ? "certificado do servidor invalido" : "certificado intermediario invalido";
    }
    const Cert& leaf = c[0];
    if (subject_out) kstd::strcpy_safe(subject_out, leaf.cn, subject_cap);
    if (now < leaf.not_before) return "certificado do servidor ainda nao e valido (confira a data do sistema)";
    if (now > leaf.not_after) return "certificado do servidor expirado";
    if (!host_matches(leaf, host)) return "o certificado nao pertence a este endereco";
    if (leaf.has_ku && !leaf.ku_digital_sig) return "certificado do servidor nao permite assinatura digital";
    if (leaf.has_eku && !leaf.eku_server) return "certificado nao autorizado para servidores web";
    if (leaf.key == Key::NONE) return "tipo de chave do servidor nao suportado";
    const Cert* cur = &c[0];
    bool used[MAXC] = {true};
    for (int depth = 0; depth < MAXC; ++depth) {
        for (int pass = 0; pass < 2; ++pass) {                     // 1) raizes do sistema  2) raizes extras
            const Anchor* a = pass ? extra : anchors;
            int na = pass ? nextra : nanchors;
            for (int i = 0; i < na; ++i) {
                Cert root;
                if (!parse(a[i].der, a[i].len, root)) continue;
                if (now < root.not_before || now > root.not_after) continue;
                if (root.has_ku && !root.ku_cert_sign) continue;
                if (!same_der(root.subject, cur->issuer)) continue;
                if (root.path_len >= 0 && depth > root.path_len) continue;   // intermediarios abaixo da raiz
                if (signed_by(*cur, root)) { if (dl.is_revoked_der(a[i].der, a[i].len)) return "certificate_revoked"; return nullptr; }
            }
        }
        const Cert* next = nullptr;
        for (int i = 1; i < count; ++i) {
            if (used[i] || !same_der(c[i].subject, cur->issuer) || !signed_by(*cur, c[i])) continue;
            if (!c[i].is_ca) return "intermediario sem permissao de autoridade (basicConstraints)";
            if (c[i].has_ku && !c[i].ku_cert_sign) return "intermediario sem permissao de assinar certificados";
            if (c[i].has_eku && !c[i].eku_server) return "intermediario nao autorizado para servidores web (EKU)";
            if (now < c[i].not_before || now > c[i].not_after) return "certificado intermediario fora da validade";
            if (c[i].path_len >= 0 && depth > c[i].path_len) return "cadeia mais longa que o permitido (pathLen)";
            used[i] = true;
            next = &c[i];
            break;
        }
        if (!next) return same_der(cur->issuer, cur->subject) ? "certificado autoassinado nao confiavel" : "a cadeia nao chega a uma autoridade confiavel";
        cur = next;
    }
    return "cadeia de certificados longa demais";
}

} // namespace net::x509

