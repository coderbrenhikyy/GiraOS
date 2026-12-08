#pragma once
// Cliente TLS 1.3 (RFC 8446) sobre o TCP da pilha. Nao bloqueia: start() e
// depois poll() a cada quadro; read()/write() trocam dados da aplicacao.
//
//   troca de chaves   X25519
//   cifras            TLS_AES_128_GCM_SHA256 (obrigatoria) e TLS_CHACHA20_POLY1305_SHA256
//   assinatura        ECDSA P-256/P-384 e RSA-PSS (CertificateVerify);
//                     RSA PKCS#1 v1.5 e ECDSA nos certificados da cadeia
//   certificados      cadeia validada ate as raizes de net/roots.hpp (+ extras)
//
// Nao suportado (falha com mensagem clara): TLS 1.2 ou anterior,
// HelloRetryRequest (servidor que recusa X25519), retomada de sessao/0-RTT,
// certificado de cliente (responde com certificado vazio, como manda a RFC).
#include "net.hpp"
#include "x509.hpp"
#if __has_include("roots.hpp")
#include "roots.hpp"
#else
namespace net::roots {
inline constexpr x509::Anchor ALL[] = {{nullptr, 0}};
inline constexpr int COUNT = 0;
} // namespace net::roots
#endif
#include "../kernel/crypto/aes.hpp"
#include "../kernel/crypto/chacha.hpp"
#include "../kernel/crypto/x25519.hpp"
#include "../kernel/crypto/random.hpp"
#include "../kernel/heap.hpp"

namespace net::tls {

constexpr uint16_t SUITE_AES128 = 0x1301, SUITE_CHACHA = 0x1303;
enum : uint8_t { OFFER_AES = 1, OFFER_CHACHA = 2, OFFER_BOTH = 3 };

struct Config {
    int64_t              now = 0;                 // segundos desde 1970 (validade dos certificados)
    uint8_t              suites = OFFER_BOTH;
    bool                 system_roots = true;
    const x509::Anchor*  extra = nullptr;         // raizes adicionais (testes, raizes importadas)
    int                  nextra = 0;
    bool                 allow_weak_rng = false;  // [T-16] opt-in explicito para entropia WEAK
};

// Raizes adicionadas pelo usuario (arquivos .der em /disco/certificados, lidos
// no boot). Somam-se as raizes do sistema em todas as conexoes.
//
// [SEGURANCA-v2.2 2026-12-06] P-03: add() guardava {der, len} apontando para
// o buffer do chamador sem copiar os bytes: se o buffer fosse liberado ou
// reutilizado (ex.: buffer de leitura de arquivo descartado apos o boot),
// a ancora passava a apontar para lixo e a validacao da cadeia lia memoria
// invalida. Agora os bytes DER sao COPIADOS para um buffer interno gerenciado
// (store_) e a Anchor aponta sempre para ele: o tempo de vida da ancora e o
// tempo de vida do proprio UserAnchors (global, programa inteiro). O teto
// MAX_DER = 4096 bytes cobre todas as raizes do sistema (a maior tem ~2 KB)
// e certificados RSA-4096 tipicos; DER maior que isso e recusado com false
// (falha segura, documentada) em vez de truncado. O armazenamento e estatico
// de proposito: add() funciona antes mesmo de o heap existir e nao pode
// falhar por falta de memoria.
struct UserAnchors {
    static constexpr int MAX = 16;
    static constexpr size_t MAX_DER = 4096;
    x509::Anchor a[MAX] = {};
    int n = 0;
    bool add(const uint8_t* der, size_t len) {
        if (n >= MAX || !der || len == 0 || len > MAX_DER) return false;
        uint8_t* dst = store_[n];
        for (size_t i = 0; i < len; ++i) dst[i] = der[i];   // copia propria (sem <cstring> aqui)
        x509::Cert c;
        if (!x509::parse(dst, len, c) || c.key == x509::Key::NONE) return false;
        a[n] = {dst, len};
        ++n;
        return true;
    }
    // Bytes DER de propriedade deste objeto (a[i].der aponta para store_[i]).
    uint8_t store_[MAX][MAX_DER] = {};
};
inline UserAnchors& user_anchors() {
    static constinit UserAnchors u{};
    return u;
}

class Client {
public:
    enum class State : uint8_t { IDLE, HANDSHAKE, OPEN, CLOSED, FAILED };
    static constexpr size_t MAX_RECORD = 16384;
    static constexpr uint32_t MAX_KEY_UPDATES = 32;

    void start(Stack& s, int sock, const char* host, const Config& cfg) {
        reset();
        sock_ = sock;
        cfg_ = cfg;
        kstd::strcpy_safe(host_, host, sizeof(host_));
        crypto::Rng& r = crypto::rng();
        if (r.strength() == crypto::Rng::Strength::NONE) {
            fail(s, "gerador aleatorio nao semeado (TLS recusado)", 0);
            return;
        }
        if (r.strength() == crypto::Rng::Strength::WEAK && !cfg_.allow_weak_rng) {
            fail(s, "entropia fraca (TLS recusado; habilite virtio-rng/RDRAND ou confirme modo degradado)", 0);
            return;
        }
        st_ = State::HANDSHAKE;
        if (!r.fill_ephemeral(client_random_, 32, cfg_.allow_weak_rng) ||
            !r.fill_ephemeral(session_id_, 32, cfg_.allow_weak_rng) ||
            !r.fill_ephemeral(priv_, 32, cfg_.allow_weak_rng)) {
            fail(s, "falha na politica de entropia ao gerar chaves efemeras TLS", 0);
            return;
        }
        crypto::x25519_base(pub_, priv_);
        send_client_hello();
        poll(s);
    }

    void poll(Stack& s) {
        if (st_ != State::HANDSHAKE && st_ != State::OPEN) return;
        flush(s);
        uint8_t buf[4096];
        for (int guard = 0; guard < 32; ++guard) {
            size_t n = s.tcp_read(sock_, buf, sizeof(buf));
            if (!n) break;
            if (in_.size + n > (16u << 20)) { fail(s, "limite de buffer de entrada TLS excedido", 80); return; }
            in_.append(buf, n);
            if (!records(s)) return;
        }
        flush(s);
        if (s.tcp_state(sock_) == TcpState::CLOSED && !s.tcp_eof(sock_)) { fail(s, s.tcp_error(sock_) ? s.tcp_error(sock_) : "conexao encerrada", 0); return; }
        if (s.tcp_eof(sock_) && in_.size == in_off_) {
            tcp_eof_ = true;
            if (st_ == State::HANDSHAKE) fail(s, "o servidor encerrou a conexao durante o handshake TLS", 0);
        }
    }

    // Dados da aplicacao (so depois do handshake). Retorna bytes aceitos.
    size_t write(Stack& s, const void* d, size_t n) {
        if (st_ != State::OPEN) return 0;
        const uint8_t* p = static_cast<const uint8_t*>(d);
        size_t done = 0;
        while (done < n) {
            size_t take = n - done < MAX_RECORD ? n - done : MAX_RECORD;
            if (!seal_record(23, p + done, take)) break;
            done += take;
        }
        flush(s);
        return done;
    }
    size_t read(void* out, size_t n) {
        size_t avail = app_.size - app_off_;
        if (n > avail) n = avail;
        if (!n) return 0;                                           // buffer vazio pode ter data == nullptr
        memcpy(out, app_.data + app_off_, n);
        app_off_ += n;
        if (app_off_ == app_.size) { app_.clear(); app_off_ = 0; }
        return n;
    }
    // Fim dos dados: close_notify recebido, ou TCP encerrado (truncated() diz qual).
    bool eof() const { return app_off_ == app_.size && (peer_closed_ || tcp_eof_); }
    bool truncated() const { return !peer_closed_; }
    void close(Stack& s) {
        if (st_ == State::OPEN) { uint8_t a[2] = {1, 0}; seal_record(21, a, 2); flush(s); }
        if (st_ == State::OPEN || st_ == State::HANDSHAKE) st_ = State::CLOSED;
        wipe_secrets();
    }

    State       state() const { return st_; }
    const char* error() const { return err_; }
    uint16_t    suite() const { return suite_; }
    const char* suite_name() const { return suite_ == SUITE_AES128 ? "TLS_AES_128_GCM_SHA256" : suite_ == SUITE_CHACHA ? "TLS_CHACHA20_POLY1305_SHA256" : "-"; }
    const char* sig_name() const { return sig_name_; }
    const char* peer_name() const { return peer_cn_; }
    uint32_t    key_updates() const { return key_updates_; }
    void        release() { wipe_secrets(); in_.release(); hs_.release(); app_.release(); out_.release(); certs_.release(); }

private:
    enum Expect : uint8_t { E_SH, E_EE, E_CERT, E_CV, E_FIN, E_DONE };
    struct Dir { uint8_t key[32] = {}; uint8_t iv[12] = {}; uint64_t seq = 0; bool on = false; };

    void wipe_secrets() {
        crypto::wipe(priv_, sizeof(priv_));
        crypto::wipe(hs_secret_, sizeof(hs_secret_));
        crypto::wipe(c_hs_, sizeof(c_hs_));
        crypto::wipe(s_hs_, sizeof(s_hs_));
        crypto::wipe(c_ap_, sizeof(c_ap_));
        crypto::wipe(s_ap_, sizeof(s_ap_));
        crypto::wipe(&rd_, sizeof(rd_));
        crypto::wipe(&wr_, sizeof(wr_));
    }

    void reset() {
        st_ = State::IDLE; expect_ = E_SH; sock_ = -1; err_[0] = 0;
        in_.clear(); hs_.clear(); app_.clear(); out_.clear(); certs_.clear();
        in_off_ = app_off_ = out_off_ = 0;
        wipe_secrets();
        rd_ = Dir{}; wr_ = Dir{};
        th_.init();
        suite_ = 0; ncerts_ = 0; peer_closed_ = tcp_eof_ = cert_req_ = key_changed_now_ = false; req_ctx_len_ = 0;
        sig_name_ = "-"; peer_cn_[0] = 0; key_updates_ = 0;
    }

    // ---------------------------------------------------------------- utilidades
    static void put16(kbuf& b, size_t v) { uint8_t t[2] = {static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)}; b.append(t, 2); }
    static void put24(kbuf& b, size_t v) { uint8_t t[3] = {static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)}; b.append(t, 3); }
    static size_t rd24(const uint8_t* p) { return static_cast<size_t>(p[0]) << 16 | static_cast<size_t>(p[1]) << 8 | p[2]; }

    void transcript_hash(uint8_t out[32]) const { crypto::Sha256 c = th_; c.final(out); }

    static void expand_label(const uint8_t* secret, const char* label, const uint8_t* ctx, size_t clen, uint8_t* out, size_t olen) {
        uint8_t info[2 + 1 + 6 + 16 + 1 + 32];
        size_t ll = kstd::strlen(label), i = 0;
        info[i++] = static_cast<uint8_t>(olen >> 8); info[i++] = static_cast<uint8_t>(olen);
        info[i++] = static_cast<uint8_t>(6 + ll);
        memcpy(info + i, "tls13 ", 6); i += 6;
        memcpy(info + i, label, ll); i += ll;
        info[i++] = static_cast<uint8_t>(clen);
        if (clen) memcpy(info + i, ctx, clen);
        i += clen;
        crypto::hkdf_expand<crypto::Sha256>(secret, 32, info, i, out, olen);
    }
    void set_keys(Dir& d, const uint8_t* secret) {
        expand_label(secret, "key", nullptr, 0, d.key, suite_ == SUITE_AES128 ? 16 : 32);
        expand_label(secret, "iv", nullptr, 0, d.iv, 12);
        d.seq = 0;
        d.on = true;
    }
    void nonce_of(const Dir& d, uint8_t n[12]) const {
        memcpy(n, d.iv, 12);
        for (int i = 0; i < 8; ++i) n[11 - i] ^= static_cast<uint8_t>(d.seq >> (8 * i));
    }

    void fail(Stack& s, const char* e, uint8_t alert) {
        if (st_ == State::FAILED) return;
        if (alert && sock_ >= 0) {                                  // avisa o servidor do motivo
            uint8_t a[2] = {2, alert};
            if (wr_.on) seal_record(21, a, 2);
            else { uint8_t r[7] = {21, 3, 3, 0, 2, 2, alert}; out_.append(r, 7); }
            flush(s);
        }
        kstd::strcpy_safe(err_, e, sizeof(err_));
        st_ = State::FAILED;
        wipe_secrets();
    }

    void flush(Stack& s) {
        if (out_off_ < out_.size) {
            out_off_ += s.tcp_write(sock_, out_.data + out_off_, out_.size - out_off_);
            if (out_off_ == out_.size) { out_.clear(); out_off_ = 0; }
        }
    }

    bool seal_record(uint8_t type, const uint8_t* d, size_t n) {
        size_t inner = n + 1, total = inner + 16;
        uint8_t hdr[5] = {23, 3, 3, static_cast<uint8_t>(total >> 8), static_cast<uint8_t>(total)};
        kbuf pt;
        if ((n && !pt.append(d, n)) || !pt.push(static_cast<char>(type))) {
            if (pt.data) crypto::wipe(pt.data, pt.size);
            pt.release();
            return false;
        }
        uint8_t* ct = static_cast<uint8_t*>(kmalloc(total));
        if (!ct) { crypto::wipe(pt.data, pt.size); pt.release(); return false; }
        uint8_t nonce[12];
        nonce_of(wr_, nonce);
        const uint8_t* ptb = reinterpret_cast<const uint8_t*>(pt.data);
        if (suite_ == SUITE_AES128) crypto::AesGcm::seal(wr_.key, 16, nonce, hdr, 5, ptb, inner, ct);
        else crypto::ChaChaPoly::seal(wr_.key, nonce, hdr, 5, ptb, inner, ct);
        crypto::wipe(pt.data, pt.size);
        pt.release();
        size_t prev_out = out_.size;
        if (!out_.append(hdr, 5) || !out_.append(ct, total)) {
            out_.size = prev_out;
            if (out_.data) out_.data[prev_out] = '\0';
            kfree(ct);
            return false;
        }
        ++wr_.seq;
        kfree(ct);
        return true;
    }

    void handshake_msg(uint8_t type, const kbuf& body, bool encrypt) {
        kbuf m;
        uint8_t h[4] = {type, static_cast<uint8_t>(body.size >> 16), static_cast<uint8_t>(body.size >> 8), static_cast<uint8_t>(body.size)};
        m.append(h, 4);
        m.append(body.data, body.size);
        th_.update(m.data, m.size);
        if (encrypt) seal_record(22, reinterpret_cast<const uint8_t*>(m.data), m.size);
        else {
            uint8_t r[5] = {22, 3, 1, static_cast<uint8_t>(m.size >> 8), static_cast<uint8_t>(m.size)};
            out_.append(r, 5);
            out_.append(m.data, m.size);
        }
        m.release();
    }

    void send_client_hello() {
        kbuf b, ext;
        put16(b, 0x0303);
        b.append(client_random_, 32);
        b.push(32); b.append(session_id_, 32);                      // modo de compatibilidade com middleboxes
        size_t ns = (cfg_.suites & OFFER_AES ? 1 : 0) + (cfg_.suites & OFFER_CHACHA ? 1 : 0);
        put16(b, ns * 2);
        if (cfg_.suites & OFFER_AES) put16(b, SUITE_AES128);
        if (cfg_.suites & OFFER_CHACHA) put16(b, SUITE_CHACHA);
        b.push(1); b.push(0);                                       // compressao: nenhuma
        uint32_t ip;
        if (!parse_ipv4(host_, ip)) {                               // SNI (nao vai para IP literal)
            size_t hl = kstd::strlen(host_);
            put16(ext, 0x0000); put16(ext, hl + 5); put16(ext, hl + 3); ext.push(0); put16(ext, hl); ext.append(host_, hl);
        }
        put16(ext, 0x000a); put16(ext, 4); put16(ext, 2); put16(ext, 0x001d);          // supported_groups: x25519
        static constexpr uint16_t sigs[] = {0x0403, 0x0503, 0x0804, 0x0805, 0x0806, 0x0401, 0x0501, 0x0601};
        put16(ext, 0x000d); put16(ext, 2 + sizeof(sigs)); put16(ext, sizeof(sigs));
        for (uint16_t a : sigs) put16(ext, a);
        put16(ext, 0x002b); put16(ext, 3); ext.push(2); put16(ext, 0x0304);           // supported_versions: TLS 1.3
        put16(ext, 0x0033); put16(ext, 38); put16(ext, 36); put16(ext, 0x001d); put16(ext, 32); ext.append(pub_, 32);
        put16(ext, 0x0010); put16(ext, 11); put16(ext, 9); ext.push(8); ext.append("http/1.1", 8);   // ALPN
        put16(b, ext.size);
        b.append(ext.data, ext.size);
        handshake_msg(1, b, false);
        b.release(); ext.release();
    }

    // ---------------------------------------------------------------- registros
    bool records(Stack& s) {
        while (in_.size - in_off_ >= 5) {
            const uint8_t* h = reinterpret_cast<const uint8_t*>(in_.data + in_off_);
            size_t len = static_cast<size_t>(h[3]) << 8 | h[4];
            if (h[1] != 3) { fail(s, "registro TLS malformado", 50); return false; }
            if (len > MAX_RECORD + 256) { fail(s, "registro TLS grande demais", 22); return false; }
            if (in_.size - in_off_ < 5 + len) break;
            uint8_t type = h[0];
            bool ok = record(s, type, h, h + 5, len);
            in_off_ += 5 + len;
            if (!ok) return false;
        }
        if (in_off_ == in_.size) { in_.clear(); in_off_ = 0; }
        else if (in_off_ > 32768) { kbuf rest; rest.append(in_.data + in_off_, in_.size - in_off_); in_.clear(); in_.append(rest.data, rest.size); rest.release(); in_off_ = 0; }
        return true;
    }

    bool record(Stack& s, uint8_t type, const uint8_t* hdr, const uint8_t* d, size_t n) {
        if (type == 20) {                                            // ChangeCipherSpec de compatibilidade: ignora
            if (st_ != State::HANDSHAKE || n != 1 || d[0] != 1) { fail(s, "ChangeCipherSpec inesperado", 10); return false; }
            return true;
        }
        if (!rd_.on) {
            if (type == 21) return alert(s, d, n);
            if (type != 22) { fail(s, "registro inesperado antes da criptografia", 10); return false; }
            return handshake_bytes(s, d, n);
        }
        if (type != 23 || n < 17) { fail(s, "registro sem criptografia depois da troca de chaves", 10); return false; }
        uint8_t* pt = static_cast<uint8_t*>(kmalloc(n));
        if (!pt) { fail(s, "memoria insuficiente", 80); return false; }
        uint8_t nonce[12];
        nonce_of(rd_, nonce);
        bool ok = suite_ == SUITE_AES128 ? crypto::AesGcm::open(rd_.key, 16, nonce, hdr, 5, d, n, pt)
                                         : crypto::ChaChaPoly::open(rd_.key, nonce, hdr, 5, d, n, pt);
        if (!ok) { kfree(pt); fail(s, "registro TLS com autenticacao invalida (dados adulterados?)", 20); return false; }
        ++rd_.seq;
        size_t len = n - 16;
        while (len && pt[len - 1] == 0) --len;                       // remove o preenchimento
        if (!len) { kfree(pt); fail(s, "registro TLS sem tipo de conteudo", 10); return false; }
        uint8_t inner = pt[--len];
        bool r;
        if (inner == 22) r = handshake_bytes(s, pt, len);
        else if (inner == 21) r = alert(s, pt, len);
        else if (inner == 23) {
            if (st_ != State::OPEN) { fail(s, "dados da aplicacao antes do fim do handshake", 10); r = false; }
            else if (app_.size + len > (16u << 20)) { fail(s, "limite de buffer de aplicacao TLS excedido", 80); r = false; }
            else { app_.append(pt, len); r = true; }
        } else { fail(s, "tipo de registro TLS desconhecido", 10); r = false; }
        crypto::wipe(pt, n);
        kfree(pt);
        return r;
    }

    bool alert(Stack& s, const uint8_t* d, size_t n) {
        if (n != 2) { fail(s, "alerta TLS malformado", 50); return false; }
        if (d[1] == 0) { peer_closed_ = true; return true; }         // close_notify
        const char* m = "alerta TLS do servidor";
        if (expect_ == E_SH && (d[1] == 40 || d[1] == 70 || d[1] == 71)) {   // recusou o proprio ClientHello
            fail(s, "o servidor recusou o TLS 1.3 do GiraOS (provavelmente so aceita TLS 1.2 ou anterior)", 0);
            return false;
        }
        switch (d[1]) {
            case 40: m = "o servidor recusou o handshake (handshake_failure)"; break;
            case 42: case 43: m = "o servidor recusou um certificado"; break;
            case 47: m = "o servidor achou um parametro ilegal no handshake"; break;
            case 50: m = "o servidor nao entendeu uma mensagem (decode_error)"; break;
            case 51: m = "falha de verificacao criptografica no servidor (decrypt_error)"; break;
            case 70: m = "o servidor nao aceita esta versao do TLS"; break;
            case 71: m = "o servidor exige seguranca que este cliente nao oferece"; break;
            case 80: m = "erro interno no servidor TLS"; break;
            case 112: m = "o servidor nao reconhece este nome (SNI)"; break;
            case 116: m = "o servidor exige certificado de cliente"; break;
            default: break;
        }
        fail(s, m, 0);
        return false;
    }

    // ---------------------------------------------------------------- handshake
    bool handshake_bytes(Stack& s, const uint8_t* d, size_t n) {
        if (n && !hs_.append(d, n)) { fail(s, "memoria insuficiente no handshake", 80); return false; }
        size_t off = 0;
        while (hs_.size - off >= 4) {
            const uint8_t* m = reinterpret_cast<const uint8_t*>(hs_.data + off);
            size_t len = rd24(m + 1);
            if (len > 65536) { fail(s, "mensagem de handshake grande demais", 50); return false; }
            if (hs_.size - off < 4 + len) break;
            key_changed_now_ = false;
            if (!message(s, m[0], m, len)) return false;
            off += 4 + len;
            if (key_changed_now_ && off < hs_.size) {
                fail(s, "mensagem de handshake coalescida apos troca de chaves", 10);
                return false;
            }
            key_changed_now_ = false;
        }
        if (off) {
            size_t rem = hs_.size - off;
            if (rem) memmove(hs_.data, hs_.data + off, rem);
            hs_.size = rem;
            if (hs_.data) hs_.data[rem] = '\0';
        }
        return true;
    }

    bool message(Stack& s, uint8_t type, const uint8_t* m, size_t len) {
        const uint8_t* b = m + 4;
        if (st_ == State::OPEN) {
            if (type == 4) return true;                              // NewSessionTicket: sem retomada de sessao
            if (type == 24 && len == 1 && b[0] <= 1) return key_update(s, b[0]);
            fail(s, "mensagem de handshake inesperada depois do inicio da sessao", 10);
            return false;
        }
        switch (expect_) {
            case E_SH:  if (type != 2) break; return server_hello(s, m, len);
            case E_EE:  if (type != 8) break; th_.update(m, 4 + len); expect_ = E_CERT; return extensions_ok(s, b, len);
            case E_CERT:
                if (type == 13 && !cert_req_) {                     // CertificateRequest: responderemos sem certificado
                    if (len < 1 || b[0] > 32 || 1u + b[0] > len) { fail(s, "CertificateRequest malformado", 50); return false; }
                    cert_req_ = true; req_ctx_len_ = b[0]; memcpy(req_ctx_, b + 1, b[0]);
                    th_.update(m, 4 + len);
                    return true;
                }
                if (type != 11) break;
                return certificate(s, m, len);
            case E_CV:  if (type != 15) break; return certificate_verify(s, m, len);
            case E_FIN: if (type != 20) break; return finished(s, m, len);
            default: break;
        }
        fail(s, "mensagem de handshake fora de ordem", 10);
        return false;
    }

    bool extensions_ok(Stack& s, const uint8_t* b, size_t len) {
        if (len < 2 || (static_cast<size_t>(b[0]) << 8 | b[1]) != len - 2) { fail(s, "EncryptedExtensions malformado", 50); return false; }
        return true;
    }

    bool server_hello(Stack& s, const uint8_t* m, size_t len) {
        static constexpr uint8_t HRR[32] = {0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65, 0xB8, 0x91,
                                            0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C};
        const uint8_t* b = m + 4;
        size_t i = 0;
        auto need = [&](size_t k) { return i + k <= len; };
        if (!need(2 + 32 + 1) || rd16(b) != 0x0303) { fail(s, "ServerHello malformado", 50); return false; }
        const uint8_t* rnd = b + 2;
        i = 34;
        if (!memcmp(rnd, HRR, 32)) { fail(s, "o servidor pediu outra troca de chaves (HelloRetryRequest): so X25519 e suportado", 40); return false; }
        size_t sl = b[i++];
        if (!need(sl + 3) || sl != 32 || memcmp(b + i, session_id_, 32)) { fail(s, "ServerHello com sessao divergente", 47); return false; }
        i += sl;
        uint16_t suite = rd16(b + i); i += 2;
        if (b[i++] != 0) { fail(s, "ServerHello com compressao", 47); return false; }
        bool offered = (suite == SUITE_AES128 && (cfg_.suites & OFFER_AES)) || (suite == SUITE_CHACHA && (cfg_.suites & OFFER_CHACHA));
        bool tls13 = false, have_key = false;
        uint8_t peer[32] = {};
        if (need(2)) {
            size_t el = rd16(b + i); i += 2;
            if (!need(el)) { fail(s, "ServerHello malformado", 50); return false; }
            size_t end = i + el;
            while (i + 4 <= end) {
                uint16_t et = rd16(b + i), elen = rd16(b + i + 2);
                i += 4;
                if (i + elen > end) { fail(s, "extensao do ServerHello malformada", 50); return false; }
                if (et == 0x002b && elen == 2 && rd16(b + i) == 0x0304) tls13 = true;
                if (et == 0x0033) {
                    if (elen != 36 || rd16(b + i) != 0x001d || rd16(b + i + 2) != 32) { fail(s, "key_share do servidor invalido", 47); return false; }
                    memcpy(peer, b + i + 4, 32);
                    have_key = true;
                }
                i += elen;
            }
            if (i != end) { fail(s, "ServerHello malformado", 50); return false; }
        }
        if (!tls13) {
            bool downgrade = !memcmp(rnd + 24, "DOWNGRD", 7);
            fail(s, downgrade ? "o servidor so fala TLS 1.2 ou anterior (o GiraOS exige TLS 1.3)" : "o servidor nao oferece TLS 1.3", 70);
            return false;
        }
        if (!offered) { fail(s, "o servidor escolheu uma cifra que nao foi oferecida", 47); return false; }
        if (!have_key) { fail(s, "o servidor nao enviou chave X25519", 109); return false; }
        suite_ = suite;
        th_.update(m, 4 + len);
        uint8_t shared[32];
        crypto::x25519(shared, priv_, peer);
        crypto::wipe(priv_, sizeof(priv_));
        uint8_t zero_check = 0;
        for (uint8_t c : shared) zero_check |= c;
        if (!zero_check) { fail(s, "chave X25519 invalida do servidor", 47); return false; }
        static constexpr uint8_t EMPTY[32] = {0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14, 0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
                                              0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c, 0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55};
        uint8_t zero[32] = {}, early[32], derived[32], th[32];
        crypto::hkdf_extract<crypto::Sha256>(zero, 32, zero, 32, early);
        expand_label(early, "derived", EMPTY, 32, derived, 32);
        crypto::hkdf_extract<crypto::Sha256>(derived, 32, shared, 32, hs_secret_);
        crypto::wipe(shared, sizeof(shared));
        transcript_hash(th);
        expand_label(hs_secret_, "c hs traffic", th, 32, c_hs_, 32);
        expand_label(hs_secret_, "s hs traffic", th, 32, s_hs_, 32);
        set_keys(rd_, s_hs_);
        set_keys(wr_, c_hs_);
        expect_ = E_EE;
        key_changed_now_ = true;
        return true;
    }

    bool certificate(Stack& s, const uint8_t* m, size_t len) {
        const uint8_t* b = m + 4;
        if (len < 4 || b[0] != 0) { fail(s, "Certificate malformado", 50); return false; }
        size_t i = 1, list = rd24(b + 1);
        i = 4;
        if (4 + list != len) { fail(s, "Certificate malformado", 50); return false; }
        certs_.clear();
        ncerts_ = 0;
        size_t offs[8], lens[8];
        while (i < len) {
            if (i + 3 > len) { fail(s, "Certificate malformado", 50); return false; }
            size_t cl = rd24(b + i); i += 3;
            if (!cl || i + cl + 2 > len) { fail(s, "Certificate malformado", 50); return false; }
            if (ncerts_ < 8) {
                offs[ncerts_] = certs_.size;
                lens[ncerts_] = cl;
                if (!certs_.append(b + i, cl)) { fail(s, "memoria insuficiente para certificados", 80); return false; }
                ++ncerts_;
            }
            i += cl;
            size_t el = rd16(b + i); i += 2;
            if (i + el > len) { fail(s, "Certificate malformado", 50); return false; }
            i += el;
        }
        th_.update(m, 4 + len);
        x509::Der chain[8];
        for (int k = 0; k < ncerts_; ++k) chain[k] = {reinterpret_cast<const uint8_t*>(certs_.data) + offs[k], lens[k]};
        if (!cfg_.now) { fail(s, "relogio do sistema desconhecido: impossivel validar o certificado", 46); return false; }
        const char* e = x509::validate(chain, ncerts_, host_, cfg_.now, cfg_.system_roots ? roots::ALL : nullptr, cfg_.system_roots ? roots::COUNT : 0,
                                       cfg_.extra, cfg_.nextra, peer_cn_, sizeof(peer_cn_));
        if (e) {
            uint8_t alert = 42;
            if (has(e, "expirado")) alert = 45;
            else if (has(e, "confiavel") || has(e, "autoassinado")) alert = 48;
            else if (has(e, "endereco")) alert = 42;
            fail(s, e, alert);
            return false;
        }
        leaf_off_ = offs[0]; leaf_len_ = lens[0];
        expect_ = E_CV;
        return true;
    }

    static bool has(const char* h, const char* n) {
        for (; *h; ++h) { size_t k = 0; while (n[k] && h[k] == n[k]) ++k; if (!n[k]) return true; }
        return false;
    }

    bool certificate_verify(Stack& s, const uint8_t* m, size_t len) {
        const uint8_t* b = m + 4;
        if (len < 4 || 4u + rd16(b + 2) != len) { fail(s, "CertificateVerify malformado", 50); return false; }
        uint16_t alg = rd16(b);
        const uint8_t* sig = b + 4;
        size_t sl = rd16(b + 2);
        uint8_t content[64 + 34 + 32], th[32];
        memset(content, 0x20, 64);
        memcpy(content + 64, "TLS 1.3, server CertificateVerify", 33);
        content[97] = 0;
        transcript_hash(th);
        memcpy(content + 98, th, 32);
        x509::Cert leaf;
        if (!x509::parse(reinterpret_cast<const uint8_t*>(certs_.data) + leaf_off_, leaf_len_, leaf)) { fail(s, "certificado do servidor invalido", 42); return false; }
        bool ok = false;
        using crypto::HashAlg;
        uint8_t dig[64];
        if (alg == 0x0403 || alg == 0x0503) {
            bool p256 = alg == 0x0403;
            if (leaf.key != (p256 ? x509::Key::EC256 : x509::Key::EC384)) { fail(s, "assinatura incompativel com a chave do certificado", 47); return false; }
            HashAlg h = p256 ? HashAlg::SHA256 : HashAlg::SHA384;
            crypto::hash_of(h, content, sizeof(content), dig);
            crypto::Curve c;
            const uint8_t *r, *sv;
            size_t rl, svl;
            ok = (p256 ? c.p256() : c.p384()) && crypto::ecdsa_der(sig, sl, r, rl, sv, svl) &&
                 crypto::ecdsa_verify(c, leaf.ec_pub.p, leaf.ec_pub.n, dig, crypto::hash_size(h), r, rl, sv, svl);
            sig_name_ = p256 ? "ECDSA P-256 + SHA-256" : "ECDSA P-384 + SHA-384";
        } else if (alg >= 0x0804 && alg <= 0x0806) {
            if (leaf.key != x509::Key::RSA) { fail(s, "assinatura incompativel com a chave do certificado", 47); return false; }
            HashAlg h = alg == 0x0804 ? HashAlg::SHA256 : alg == 0x0805 ? HashAlg::SHA384 : HashAlg::SHA512;
            crypto::hash_of(h, content, sizeof(content), dig);
            ok = crypto::rsa_pss_verify(leaf.rsa_n.p, leaf.rsa_n.n, leaf.rsa_e.p, leaf.rsa_e.n, h, dig, sig, sl, static_cast<int>(crypto::hash_size(h)));
            sig_name_ = alg == 0x0804 ? "RSA-PSS + SHA-256" : alg == 0x0805 ? "RSA-PSS + SHA-384" : "RSA-PSS + SHA-512";
        } else { fail(s, "algoritmo de assinatura do servidor nao suportado", 40); return false; }
        if (!ok) { fail(s, "assinatura do servidor invalida (CertificateVerify)", 51); return false; }
        th_.update(m, 4 + len);
        expect_ = E_FIN;
        return true;
    }

    bool finished(Stack& s, const uint8_t* m, size_t len) {
        uint8_t fk[32], th[32], want[32];
        expand_label(s_hs_, "finished", nullptr, 0, fk, 32);
        transcript_hash(th);
        crypto::Hmac<crypto::Sha256>::mac(fk, 32, th, 32, want);
        if (len != 32 || !crypto::ct_equal(want, m + 4, 32)) { fail(s, "Finished do servidor invalido", 51); return false; }
        th_.update(m, 4 + len);
        static constexpr uint8_t EMPTY[32] = {0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14, 0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
                                              0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c, 0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55};
        uint8_t derived[32], zero[32] = {}, master[32];
        expand_label(hs_secret_, "derived", EMPTY, 32, derived, 32);
        crypto::hkdf_extract<crypto::Sha256>(derived, 32, zero, 32, master);
        transcript_hash(th);                                        // ate o Finished do servidor
        expand_label(master, "c ap traffic", th, 32, c_ap_, 32);
        expand_label(master, "s ap traffic", th, 32, s_ap_, 32);
        crypto::wipe(master, sizeof(master));
        uint8_t ccs[6] = {20, 3, 3, 0, 1, 1};
        out_.append(ccs, 6);
        if (cert_req_) {                                            // certificado de cliente vazio
            kbuf c;
            c.push(static_cast<char>(req_ctx_len_));
            c.append(req_ctx_, req_ctx_len_);
            put24(c, 0);
            handshake_msg(11, c, true);
            c.release();
        }
        expand_label(c_hs_, "finished", nullptr, 0, fk, 32);
        transcript_hash(th);
        uint8_t vd[32];
        crypto::Hmac<crypto::Sha256>::mac(fk, 32, th, 32, vd);
        kbuf f;
        f.append(vd, 32);
        handshake_msg(20, f, true);
        f.release();
        set_keys(wr_, c_ap_);
        set_keys(rd_, s_ap_);
        crypto::wipe(c_hs_, 32); crypto::wipe(s_hs_, 32); crypto::wipe(hs_secret_, 32); crypto::wipe(fk, 32);
        expect_ = E_DONE;
        st_ = State::OPEN;
        key_changed_now_ = true;
        flush(s);
        return true;
    }

    bool key_update(Stack& s, uint8_t requested) {
        if (key_updates_ >= MAX_KEY_UPDATES) {
            fail(s, "excesso de KeyUpdate na conexao TLS", 10);
            return false;
        }
        uint8_t next[32];
        expand_label(s_ap_, "traffic upd", nullptr, 0, next, 32);
        memcpy(s_ap_, next, 32);
        set_keys(rd_, s_ap_);
        ++key_updates_;
        if (requested) {
            uint8_t ku[5] = {24, 0, 0, 1, 0};
            if (!seal_record(22, ku, sizeof(ku))) {   // fora da transcricao (pos-handshake)
                crypto::wipe(next, 32);
                fail(s, "memoria insuficiente no KeyUpdate", 80);
                return false;
            }
            expand_label(c_ap_, "traffic upd", nullptr, 0, next, 32);
            memcpy(c_ap_, next, 32);
            set_keys(wr_, c_ap_);
            flush(s);
        }
        crypto::wipe(next, 32);
        key_changed_now_ = true;
        return true;
    }

    State    st_ = State::IDLE;
    Expect   expect_ = E_SH;
    Config   cfg_{};
    int      sock_ = -1;
    char     host_[256] = "";
    char     err_[160] = "";
    uint8_t  client_random_[32] = {}, session_id_[32] = {}, priv_[32] = {}, pub_[32] = {};
    uint8_t  hs_secret_[32] = {}, c_hs_[32] = {}, s_hs_[32] = {}, c_ap_[32] = {}, s_ap_[32] = {};
    crypto::Sha256 th_{};
    Dir      rd_{}, wr_{};
    uint16_t suite_ = 0;
    kbuf     in_{}, hs_{}, app_{}, out_{}, certs_{};
    size_t   in_off_ = 0, app_off_ = 0, out_off_ = 0;
    int      ncerts_ = 0;
    size_t   leaf_off_ = 0, leaf_len_ = 0;
    bool     peer_closed_ = false, tcp_eof_ = false, cert_req_ = false, key_changed_now_ = false;
    uint8_t  req_ctx_len_ = 0, req_ctx_[32] = {};
    const char* sig_name_ = "-";
    char     peer_cn_[64] = "";
    uint32_t key_updates_ = 0;
};

} // namespace net::tls

