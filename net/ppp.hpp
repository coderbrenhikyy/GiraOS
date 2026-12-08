#pragma once
// PPP sobre porta serial do modem (dados moveis 2G/3G/4G/5G) — v2.6.
//   RFC 1662  quadros HDLC assincronos (0x7E, escape 0x7D, FCS-16)
//   RFC 1661  LCP (MRU, ACCM, Auth, Magic, PFC, ACFC; Echo; Terminate; Protocol-Reject)
//   RFC 1334  PAP        RFC 1994  CHAP-MD5
//   RFC 1332  IPCP       RFC 1877  DNS primario/secundario pelo IPCP
// A classe implementa net::Nic emulando Ethernet: a pilha (net::Stack) nao
// precisa saber que o enlace e ponto a ponto. ARP para qualquer endereco e
// respondido localmente com o MAC ficticio do par; quadros IPv4 viram PPP 0x0021.
// Papel SERVIDOR (o mesmo codigo) permite testar ponta a ponta no hospedeiro e
// tambem serve como "PPP do lado do roteador" para clientes discados.
#include "../include/types.hpp"
#include "nic.hpp"
#include "proto.hpp"
#include "../kernel/telephony/at_modem.hpp"
#include "../kernel/crypto/md5.hpp"
#include "../kernel/crypto/random.hpp"

namespace ppp {

constexpr uint16_t P_IP = 0x0021, P_LCP = 0xC021, P_PAP = 0xC023, P_CHAP = 0xC223, P_IPCP = 0x8021;
enum : uint8_t { CONF_REQ = 1, CONF_ACK, CONF_NAK, CONF_REJ, TERM_REQ, TERM_ACK, CODE_REJ, PROTO_REJ, ECHO_REQ, ECHO_REP, DISCARD_REQ };

inline uint16_t fcs16(uint16_t fcs, const uint8_t* p, size_t n) {
    while (n--) {
        fcs ^= *p++;
        for (int i = 0; i < 8; ++i) fcs = (fcs & 1) ? static_cast<uint16_t>((fcs >> 1) ^ 0x8408) : static_cast<uint16_t>(fcs >> 1);
    }
    return fcs;
}
constexpr uint16_t FCS_INIT = 0xFFFF, FCS_GOOD = 0xF0B8;

enum class Role : uint8_t { CLIENT, SERVER };
enum class Phase : uint8_t { DEAD, ESTABLISH, AUTH, NETWORK, OPEN, TERMINATING };

inline const char* phase_name(Phase p) {
    switch (p) {
    case Phase::DEAD: return "desligado";
    case Phase::ESTABLISH: return "negociando enlace (LCP)";
    case Phase::AUTH: return "autenticando";
    case Phase::NETWORK: return "obtendo IP (IPCP)";
    case Phase::OPEN: return "conectado";
    case Phase::TERMINATING: return "encerrando";
    }
    return "?";
}

struct Config {
    Role role = Role::CLIENT;
    char user[48]{}, pass[48]{};
    // servidor: enderecos que entrega
    uint32_t server_ip = 0, client_ip = 0, dns1 = 0, dns2 = 0;
    bool require_auth = true;      // servidor exige autenticacao
    bool chap = false;             // servidor: CHAP-MD5 em vez de PAP
};

struct Stats { uint32_t tx_frames = 0, rx_frames = 0, rx_bad_fcs = 0, rx_too_long = 0, retrans = 0, echo_rx = 0, proto_rej = 0; };

class Link : public net::Nic {
public:
    static constexpr size_t MRU = 1500;
    static constexpr int RXQ = 8;

    void attach(modem::Transport* t, const Config& c, uint32_t magic_seed) {
        t_ = t; cfg_ = c;
        magic_ = magic_seed ? magic_seed : 0x47495241u;
        reset_state();
    }
    void open(uint64_t now_ms) {
        reset_state();
        now_ = now_ms;
        phase_ = Phase::ESTABLISH;
        send_lcp_req();
    }
    void close() {
        if (phase_ == Phase::DEAD) return;
        phase_ = Phase::TERMINATING;
        uint8_t d[1] = {0};
        send_ctl(P_LCP, TERM_REQ, ++id_, d, 0);
        term_ms_ = now_;
    }

    Phase phase() const { return phase_; }
    bool is_open() const { return phase_ == Phase::OPEN; }
    uint32_t ip() const { return my_ip_; }
    uint32_t peer_ip() const { return peer_ip_; }
    uint32_t dns1() const { return dns1_; }
    uint32_t dns2() const { return dns2_; }
    const Stats& stats() const { return st_; }
    const char* auth_used() const { return auth_proto_ == P_CHAP ? "CHAP-MD5" : auth_proto_ == P_PAP ? "PAP" : "nenhuma"; }
    const char* fail_reason() const { return fail_; }
    uint32_t peer_mru() const { return peer_mru_; }

    void poll(uint64_t now_ms) {
        now_ = now_ms;
        if (!t_) return;
        uint8_t buf[512];
        for (int g = 0; g < 32; ++g) {
            size_t n = t_->read(buf, sizeof(buf));
            if (!n) break;
            for (size_t i = 0; i < n; ++i) rx_byte(buf[i]);
        }
        // retransmissao (RFC 1661 sec. 4.6: Restart timer 3 s, Max-Configure 10)
        if (phase_ == Phase::TERMINATING && now_ms - term_ms_ > 3000) { phase_ = Phase::DEAD; }
        if (resend_ms_ && now_ms >= resend_ms_) {
            if (++tries_ > 10) { fail("sem resposta do par"); return; }
            ++st_.retrans;
            if (phase_ == Phase::ESTABLISH && !lcp_acked_) send_lcp_req();
            else if (phase_ == Phase::AUTH && cfg_.role == Role::CLIENT && auth_proto_ == P_PAP && !auth_ok_) send_pap();
            else if (phase_ == Phase::NETWORK && !ipcp_acked_) send_ipcp_req();
            else resend_ms_ = 0;
        }
        // keepalive LCP: eco a cada 30 s, cai apos 4 perdidos
        if (phase_ == Phase::OPEN && now_ms - last_echo_ms_ >= 30000) {
            last_echo_ms_ = now_ms;
            if (echo_out_ >= 4) { fail("par parou de responder ao eco LCP"); return; }
            uint8_t m[4]; net::wr32(m, magic_);
            send_ctl(P_LCP, ECHO_REQ, ++id_, m, 4);
            ++echo_out_;
        }
    }

    // ------------------------------------------------------------ net::Nic
    const char* name() const override { return "ppp0 (dados moveis)"; }
    const uint8_t* mac() const override { return MY_MAC; }
    bool link_up() const override { return phase_ == Phase::OPEN; }
    bool send(const uint8_t* f, size_t len) override {
        if (len < net::ETH_HDR) return false;
        uint16_t type = net::rd16(f + 12);
        if (type == net::ETH_ARP && len >= net::ETH_HDR + 28) {
            const uint8_t* a = f + net::ETH_HDR;
            uint32_t spa = net::rd32(a + 14), tpa = net::rd32(a + 24);
            if (net::rd16(a + 6) == 1 && spa != tpa && tpa != my_ip_) {       // pedido (nao gratuito)
                uint8_t r[60] = {};
                memcpy(r, MY_MAC, 6); memcpy(r + 6, PEER_MAC, 6); net::wr16(r + 12, net::ETH_ARP);
                uint8_t* b = r + net::ETH_HDR;
                net::wr16(b, 1); net::wr16(b + 2, 0x0800); b[4] = 6; b[5] = 4; net::wr16(b + 6, 2);
                memcpy(b + 8, PEER_MAC, 6); net::wr32(b + 14, tpa);
                memcpy(b + 18, MY_MAC, 6); net::wr32(b + 24, spa);
                rxq_push(r, sizeof(r));
            }
            return true;
        }
        if (type == net::ETH_IPV4) {
            if (phase_ != Phase::OPEN) return false;
            send_frame(P_IP, f + net::ETH_HDR, len - net::ETH_HDR);
            return true;
        }
        return true;                                  // IPv6/outros: descartados em silencio (IPV6CP nao negociado)
    }
    size_t recv(uint8_t* out, size_t cap) override {
        if (!rq_n_) return 0;
        Frame& fr = rq_[rq_h_];
        size_t n = fr.len <= cap ? fr.len : 0;
        if (n) memcpy(out, fr.d, n);
        rq_h_ = (rq_h_ + 1) % RXQ; --rq_n_;
        return n;
    }

    static constexpr uint8_t MY_MAC[6] = {0x02, 0x50, 0x50, 0x00, 0x00, 0x01};
    static constexpr uint8_t PEER_MAC[6] = {0x02, 0x50, 0x50, 0x00, 0x00, 0x02};

private:
    struct Frame { uint16_t len = 0; uint8_t d[net::ETH_MAX]{}; };

    void reset_state() {
        phase_ = Phase::DEAD;
        lcp_acked_ = lcp_peer_acked_ = ipcp_acked_ = ipcp_peer_acked_ = auth_ok_ = false;
        auth_proto_ = 0; peer_wants_auth_ = 0;
        my_ip_ = cfg_.role == Role::SERVER ? cfg_.server_ip : 0;
        peer_ip_ = 0; dns1_ = dns2_ = 0;
        ask_dns_ = cfg_.role == Role::CLIENT;
        resend_ms_ = 0; tries_ = 0; echo_out_ = 0; last_echo_ms_ = now_;
        rx_n_ = 0; rx_esc_ = false; rx_in_ = false;
        rq_n_ = rq_h_ = 0;
        fail_ = "";
        peer_mru_ = 1500;
    }
    void fail(const char* why) { fail_ = why; phase_ = Phase::DEAD; resend_ms_ = 0; }

    // ------------------------------------------------------------ HDLC
    void put_esc(uint8_t* o, size_t& n, uint8_t b) {
        if (b < 0x20 || b == 0x7E || b == 0x7D) { o[n++] = 0x7D; o[n++] = static_cast<uint8_t>(b ^ 0x20); }
        else o[n++] = b;
    }
    void send_frame(uint16_t proto, const uint8_t* p, size_t len) {
        if (!t_ || len > MRU) return;
        static uint8_t raw[MRU + 8];
        static uint8_t out[2 * (MRU + 8) + 4];
        size_t r = 0;
        raw[r++] = 0xFF; raw[r++] = 0x03;           // nunca comprimimos o que enviamos (ACFC/PFC sao do par)
        raw[r++] = static_cast<uint8_t>(proto >> 8); raw[r++] = static_cast<uint8_t>(proto);
        memcpy(raw + r, p, len); r += len;
        uint16_t f = static_cast<uint16_t>(~fcs16(FCS_INIT, raw, r));
        raw[r++] = static_cast<uint8_t>(f); raw[r++] = static_cast<uint8_t>(f >> 8);
        size_t n = 0;
        out[n++] = 0x7E;
        for (size_t i = 0; i < r; ++i) put_esc(out, n, raw[i]);
        out[n++] = 0x7E;
        t_->write(out, n);
        ++st_.tx_frames;
    }
    void rx_byte(uint8_t b) {
        if (b == 0x7E) {
            if (rx_in_ && rx_n_ >= 4) end_frame();
            rx_n_ = 0; rx_esc_ = false; rx_in_ = true;
            return;
        }
        if (!rx_in_) return;
        if (b == 0x7D) { rx_esc_ = true; return; }
        if (b < 0x20 && !rx_esc_) return;           // ACCM: caracteres de controle nao escapados sao ruido
        if (rx_esc_) { b ^= 0x20; rx_esc_ = false; }
        if (rx_n_ >= sizeof(rx_)) { ++st_.rx_too_long; rx_in_ = false; return; }
        rx_[rx_n_++] = b;
    }
    void end_frame() {
        if (fcs16(FCS_INIT, rx_, rx_n_) != FCS_GOOD) { ++st_.rx_bad_fcs; return; }
        size_t n = rx_n_ - 2, o = 0;
        if (n >= 2 && rx_[0] == 0xFF && rx_[1] == 0x03) o = 2;        // ACFC opcional
        if (o >= n) return;
        uint16_t proto;
        if (rx_[o] & 1) { proto = rx_[o]; o += 1; }                     // PFC
        else { if (o + 2 > n) return; proto = net::rd16(rx_ + o); o += 2; }
        ++st_.rx_frames;
        dispatch(proto, rx_ + o, n - o);
    }

    // ------------------------------------------------------------ controle
    void send_ctl(uint16_t proto, uint8_t code, uint8_t id, const uint8_t* data, size_t len) {
        uint8_t p[300];
        if (len + 4 > sizeof(p)) return;
        p[0] = code; p[1] = id; net::wr16(p + 2, static_cast<uint16_t>(len + 4));
        if (len) memcpy(p + 4, data, len);
        send_frame(proto, p, len + 4);
    }
    void arm() { resend_ms_ = now_ + 3000; }

    void send_lcp_req() {
        uint8_t o[32]; size_t n = 0;
        o[n++] = 1; o[n++] = 4; net::wr16(o + n, static_cast<uint16_t>(MRU)); n += 2;        // MRU
        o[n++] = 5; o[n++] = 6; net::wr32(o + n, magic_); n += 4;                            // Magic
        if (cfg_.role == Role::SERVER && cfg_.require_auth) {
            if (cfg_.chap) { o[n++] = 3; o[n++] = 5; net::wr16(o + n, P_CHAP); n += 2; o[n++] = 5; }
            else { o[n++] = 3; o[n++] = 4; net::wr16(o + n, P_PAP); n += 2; }
        }
        lcp_req_id_ = ++id_;
        send_ctl(P_LCP, CONF_REQ, lcp_req_id_, o, n);
        arm();
    }
    void send_ipcp_req() {
        uint8_t o[32]; size_t n = 0;
        o[n++] = 3; o[n++] = 6; net::wr32(o + n, my_ip_); n += 4;
        if (ask_dns_) {
            o[n++] = 129; o[n++] = 6; net::wr32(o + n, dns1_); n += 4;
            o[n++] = 131; o[n++] = 6; net::wr32(o + n, dns2_); n += 4;
        }
        ipcp_req_id_ = ++id_;
        send_ctl(P_IPCP, CONF_REQ, ipcp_req_id_, o, n);
        arm();
    }
    void send_pap() {
        uint8_t d[100]; size_t n = 0;
        size_t ul = kstd::strlen(cfg_.user), pl = kstd::strlen(cfg_.pass);
        d[n++] = static_cast<uint8_t>(ul); memcpy(d + n, cfg_.user, ul); n += ul;
        d[n++] = static_cast<uint8_t>(pl); memcpy(d + n, cfg_.pass, pl); n += pl;
        send_ctl(P_PAP, 1, ++id_, d, n);
        arm();
    }

    void dispatch(uint16_t proto, const uint8_t* p, size_t n) {
        if (proto == P_IP) {
            if (phase_ != Phase::OPEN || n < 20 || n > net::ETH_MTU) return;
            Frame& fr = rq_slot();
            memcpy(fr.d, MY_MAC, 6); memcpy(fr.d + 6, PEER_MAC, 6); net::wr16(fr.d + 12, net::ETH_IPV4);
            memcpy(fr.d + 14, p, n);
            fr.len = static_cast<uint16_t>(14 + n);
            return;
        }
        if (n < 4) return;
        uint8_t code = p[0], id = p[1];
        size_t len = net::rd16(p + 2);
        if (len < 4 || len > n) return;
        const uint8_t* d = p + 4;
        size_t dl = len - 4;
        if (proto == P_LCP) lcp(code, id, d, dl, p, len);
        else if (proto == P_PAP) pap(code, id, d, dl);
        else if (proto == P_CHAP) chap(code, id, d, dl);
        else if (proto == P_IPCP) ipcp(code, id, d, dl);
        else if (phase_ != Phase::DEAD && phase_ != Phase::ESTABLISH) {
            // Protocol-Reject: protocolo (2) + pacote original
            uint8_t r[260]; net::wr16(r, proto);
            size_t k = len < sizeof(r) - 2 ? len : sizeof(r) - 2;
            memcpy(r + 2, p, k);
            send_ctl(P_LCP, PROTO_REJ, ++id_, r, k + 2);
            ++st_.proto_rej;
        }
    }

    // ------------------------------------------------------------ LCP
    void lcp(uint8_t code, uint8_t id, const uint8_t* d, size_t n, const uint8_t* raw, size_t raw_len) {
        switch (code) {
        case CONF_REQ: {
            uint8_t ack[200], nak[64], rej[200]; size_t an = 0, nn = 0, rn = 0;
            uint16_t want_auth = 0;
            for (size_t i = 0; i + 2 <= n;) {
                uint8_t t = d[i], l = d[i + 1];
                if (l < 2 || i + l > n) return;
                const uint8_t* v = d + i + 2;
                bool ok = true, bad = false;
                switch (t) {
                case 1: if (l == 4) peer_mru_ = net::rd16(v); else bad = true; break;
                case 2: if (l != 6) bad = true; break;                       // ACCM: sempre escapamos tudo, aceito
                case 3:
                    if (l >= 4) {
                        uint16_t ap = net::rd16(v);
                        if (cfg_.role == Role::CLIENT && ap == P_PAP && l == 4) want_auth = P_PAP;
                        else if (cfg_.role == Role::CLIENT && ap == P_CHAP && l == 5 && v[2] == 5) want_auth = P_CHAP;
                        else { ok = false; if (nn + 4 <= sizeof(nak)) { nak[nn++] = 3; nak[nn++] = 4; net::wr16(nak + nn, P_PAP); nn += 2; } }
                    } else bad = true;
                    break;
                case 5:
                    if (l == 6 && net::rd32(v) == magic_ && magic_) { ok = false; if (nn + 6 <= sizeof(nak)) { nak[nn++] = 5; nak[nn++] = 6; net::wr32(nak + nn, magic_ ^ 0x5A5A5A5Au); nn += 4; } }   // laco detectado
                    else if (l != 6) bad = true;
                    break;
                case 7: case 8: if (l != 2) bad = true; break;               // PFC/ACFC: sabemos receber
                default: bad = true;
                }
                if (bad) { if (rn + l <= sizeof(rej)) { memcpy(rej + rn, d + i, l); rn += l; } }
                else if (ok) { if (an + l <= sizeof(ack)) { memcpy(ack + an, d + i, l); an += l; } }
                i += l;
            }
            if (rn) send_ctl(P_LCP, CONF_REJ, id, rej, rn);
            else if (nn) send_ctl(P_LCP, CONF_NAK, id, nak, nn);
            else {
                send_ctl(P_LCP, CONF_ACK, id, d, n);
                lcp_peer_acked_ = true;
                peer_wants_auth_ = want_auth;
                if (phase_ == Phase::DEAD) phase_ = Phase::ESTABLISH;
                // par renegociando com o enlace aberto: recomeca (RFC 1661 tabela de estados)
                if (phase_ == Phase::OPEN || phase_ == Phase::NETWORK) { lcp_acked_ = false; ipcp_acked_ = ipcp_peer_acked_ = false; phase_ = Phase::ESTABLISH; send_lcp_req(); }
                lcp_maybe_up();
            }
            break;
        }
        case CONF_ACK:
            if (id == lcp_req_id_ && !lcp_acked_) { lcp_acked_ = true; resend_ms_ = 0; tries_ = 0; lcp_maybe_up(); }
            break;
        case CONF_NAK: case CONF_REJ:
            if (id != lcp_req_id_) break;
            // Se o par rejeitar autenticacao obrigatoria no servidor, encerra o enlace (sem downgrade)
            for (size_t i = 0; i + 2 <= n;) {
                uint8_t t = d[i], l = d[i + 1];
                if (l < 2 || i + l > n) break;
                if (t == 3 && code == CONF_REJ && cfg_.role == Role::SERVER && cfg_.require_auth) {
                    fail("par recusou autenticacao obrigatoria");
                    return;
                }
                if (t == 5 && code == CONF_NAK && l == 6) magic_ = net::rd32(d + i + 2);
                i += l;
            }
            send_lcp_req();
            break;
        case TERM_REQ:
            send_ctl(P_LCP, TERM_ACK, id, nullptr, 0);
            fail("par encerrou o enlace");
            break;
        case TERM_ACK:
            if (phase_ == Phase::TERMINATING) phase_ = Phase::DEAD;
            break;
        case ECHO_REQ:
            if (phase_ == Phase::OPEN || phase_ == Phase::NETWORK || phase_ == Phase::AUTH) {
                uint8_t r[260]; net::wr32(r, magic_);
                size_t k = n > 4 ? (n - 4 < sizeof(r) - 4 ? n - 4 : sizeof(r) - 4) : 0;
                if (k) memcpy(r + 4, d + 4, k);
                send_ctl(P_LCP, ECHO_REP, id, r, 4 + k);
                ++st_.echo_rx;
            }
            break;
        case ECHO_REP: echo_out_ = 0; break;
        case PROTO_REJ: case DISCARD_REQ: break;
        default: {
            uint8_t r[260]; size_t k = raw_len < sizeof(r) ? raw_len : sizeof(r);
            memcpy(r, raw, k);
            send_ctl(P_LCP, CODE_REJ, ++id_, r, k);
        }
        }
    }
    void lcp_maybe_up() {
        if (!(lcp_acked_ && lcp_peer_acked_) || phase_ != Phase::ESTABLISH) return;
        bool need = cfg_.role == Role::CLIENT ? peer_wants_auth_ != 0 : cfg_.require_auth;
        if (need) {
            phase_ = Phase::AUTH;
            auth_proto_ = cfg_.role == Role::CLIENT ? peer_wants_auth_ : (cfg_.chap ? P_CHAP : P_PAP);
            if (cfg_.role == Role::CLIENT && auth_proto_ == P_PAP) send_pap();
            if (cfg_.role == Role::SERVER && auth_proto_ == P_CHAP) send_challenge();
            // CHAP: o cliente espera o desafio do servidor
        } else net_phase();
    }
    void net_phase() { phase_ = Phase::NETWORK; tries_ = 0; send_ipcp_req(); }

    // ------------------------------------------------------------ PAP/CHAP
    void pap(uint8_t code, uint8_t id, const uint8_t* d, size_t n) {
        if (cfg_.role == Role::SERVER && code == 1) {
            if (n < 1) return;
            size_t ul = d[0];
            if (1 + ul + 1 > n) return;
            size_t pl = d[1 + ul];
            if (2 + ul + pl > n) return;
            bool ok = ul == kstd::strlen(cfg_.user) && pl == kstd::strlen(cfg_.pass) &&
                      memcmp(d + 1, cfg_.user, ul) == 0 && memcmp(d + 2 + ul, cfg_.pass, pl) == 0;
            static constexpr char OKM[] = "\x02OK", NOK[] = "\x04Nega";
            send_ctl(P_PAP, ok ? 2 : 3, id, reinterpret_cast<const uint8_t*>(ok ? OKM : NOK), ok ? 3 : 5);
            if (ok && phase_ == Phase::AUTH) { auth_ok_ = true; net_phase(); }
            return;
        }
        if (cfg_.role == Role::CLIENT && phase_ == Phase::AUTH) {
            if (code == 2) { auth_ok_ = true; resend_ms_ = 0; net_phase(); }
            else if (code == 3) fail("operadora recusou usuario/senha (PAP)");
        }
    }
    void send_challenge() {
        uint8_t c[1 + 16 + 8];
        c[0] = 16;
        // [GIRA-32] Exige entropia validada SP 800-90B (falha fechado se Strength::NONE/WEAK)
        if (!crypto::rng().fill_ephemeral(chal_, sizeof(chal_))) {
            fail("entropia insuficiente para desafio CHAP");
            return;
        }
        for (int i = 0; i < 16; ++i) c[1 + i] = chal_[i];
        memcpy(c + 17, "GiraOS", 6);
        chal_id_ = ++id_;
        send_ctl(P_CHAP, 1, chal_id_, c, 23);
    }
    void chap(uint8_t code, uint8_t id, const uint8_t* d, size_t n) {
        if (cfg_.role == Role::SERVER) {
            if (code != 2 || phase_ != Phase::AUTH || id != chal_id_ || n < 17 || d[0] != 16) return;
            md5::Ctx c; md5::init(c);
            md5::update(c, &id, 1);
            md5::update(c, cfg_.pass, kstd::strlen(cfg_.pass));
            md5::update(c, chal_, 16);
            uint8_t want[16]; md5::final(c, want);
            size_t ul = n - 17;
            bool ok = memcmp(want, d + 1, 16) == 0 && ul == kstd::strlen(cfg_.user) && memcmp(d + 17, cfg_.user, ul) == 0;
            send_ctl(P_CHAP, ok ? 3 : 4, id, reinterpret_cast<const uint8_t*>(ok ? "OK" : "Nega"), ok ? 2 : 4);
            if (ok) { auth_ok_ = true; net_phase(); }
            return;
        }
        if (phase_ != Phase::AUTH) return;
        if (code == 1) {                                  // Challenge: valor = MD5(id || segredo || desafio)
            if (n < 1 || 1 + static_cast<size_t>(d[0]) > n) return;
            size_t vl = d[0];
            md5::Ctx c; md5::init(c);
            md5::update(c, &id, 1);
            md5::update(c, cfg_.pass, kstd::strlen(cfg_.pass));
            md5::update(c, d + 1, vl);
            uint8_t r[80]; r[0] = 16; md5::final(c, r + 1);
            size_t ul = kstd::strlen(cfg_.user); if (ul > 60) ul = 60;
            memcpy(r + 17, cfg_.user, ul);
            send_ctl(P_CHAP, 2, id, r, 17 + ul);
        } else if (code == 3) { auth_ok_ = true; net_phase(); }
        else if (code == 4) fail("operadora recusou usuario/senha (CHAP)");
    }

    // ------------------------------------------------------------ IPCP
    void ipcp(uint8_t code, uint8_t id, const uint8_t* d, size_t n) {
        if (phase_ != Phase::NETWORK && phase_ != Phase::OPEN) return;   // o par retransmite depois
        switch (code) {
        case CONF_REQ: {
            uint8_t ack[64], nak[64], rej[64]; size_t an = 0, nn = 0, rn = 0;
            for (size_t i = 0; i + 2 <= n;) {
                uint8_t t = d[i], l = d[i + 1];
                if (l < 2 || i + l > n) return;
                const uint8_t* v = d + i + 2;
                if (t == 3 && l == 6) {
                    uint32_t a = net::rd32(v);
                    if (cfg_.role == Role::SERVER && a != cfg_.client_ip) { if (nn + 6 <= sizeof(nak)) { nak[nn++] = 3; nak[nn++] = 6; net::wr32(nak + nn, cfg_.client_ip); nn += 4; } }
                    else if (cfg_.role == Role::CLIENT && a == 0) { if (nn + 6 <= sizeof(nak)) { nak[nn++] = 3; nak[nn++] = 6; net::wr32(nak + nn, 0x0A404041u); nn += 4; } }   // par sem IP: sugere 10.64.64.65
                    else { if (an + l <= sizeof(ack)) { memcpy(ack + an, d + i, l); an += l; } peer_ip_ = a; }
                } else if ((t == 129 || t == 131) && l == 6 && cfg_.role == Role::SERVER) {
                    uint32_t want = t == 129 ? cfg_.dns1 : cfg_.dns2;
                    if (net::rd32(v) != want) { if (nn + 6 <= sizeof(nak)) { nak[nn++] = t; nak[nn++] = 6; net::wr32(nak + nn, want); nn += 4; } }
                    else { if (an + l <= sizeof(ack)) { memcpy(ack + an, d + i, l); an += l; } }
                } else { if (rn + l <= sizeof(rej)) { memcpy(rej + rn, d + i, l); rn += l; } }   // VJ (2), etc.
                i += l;
            }
            if (rn) send_ctl(P_IPCP, CONF_REJ, id, rej, rn);
            else if (nn) send_ctl(P_IPCP, CONF_NAK, id, nak, nn);
            else {
                send_ctl(P_IPCP, CONF_ACK, id, ack, an);
                if (cfg_.role == Role::SERVER) peer_ip_ = cfg_.client_ip;
                ipcp_peer_acked_ = true;
                ipcp_maybe_up();
            }
            break;
        }
        case CONF_NAK:
            if (id != ipcp_req_id_) break;
            for (size_t i = 0; i + 2 <= n;) {
                uint8_t t = d[i], l = d[i + 1];
                if (l < 2 || i + l > n) break;
                if (l == 6) {
                    uint32_t v = net::rd32(d + i + 2);
                    if (t == 3) my_ip_ = v; else if (t == 129) dns1_ = v; else if (t == 131) dns2_ = v;
                }
                i += l;
            }
            send_ipcp_req();
            break;
        case CONF_REJ:
            if (id != ipcp_req_id_) break;
            for (size_t i = 0; i + 2 <= n;) { uint8_t t = d[i], l = d[i + 1]; if (l < 2) break; if (t == 129 || t == 131) ask_dns_ = false; i += l; }
            send_ipcp_req();
            break;
        case CONF_ACK:
            if (id == ipcp_req_id_ && !ipcp_acked_) { ipcp_acked_ = true; resend_ms_ = 0; ipcp_maybe_up(); }
            break;
        case TERM_REQ: send_ctl(P_IPCP, TERM_ACK, id, nullptr, 0); phase_ = Phase::NETWORK; ipcp_acked_ = ipcp_peer_acked_ = false; break;
        default: break;
        }
    }
    void ipcp_maybe_up() {
        if (ipcp_acked_ && ipcp_peer_acked_ && my_ip_) { phase_ = Phase::OPEN; last_echo_ms_ = now_; echo_out_ = 0; }
    }

    Frame& rq_slot() {
        if (rq_n_ == RXQ) { rq_h_ = (rq_h_ + 1) % RXQ; --rq_n_; }   // fila cheia: descarta o mais antigo
        Frame& f = rq_[(rq_h_ + rq_n_) % RXQ];
        ++rq_n_;
        return f;
    }
    void rxq_push(const uint8_t* d, size_t n) { Frame& f = rq_slot(); memcpy(f.d, d, n); f.len = static_cast<uint16_t>(n); }

    modem::Transport* t_ = nullptr;
    Config cfg_{};
    Stats st_{};
    Phase phase_ = Phase::DEAD;
    uint32_t magic_ = 0;
    uint8_t id_ = 0, lcp_req_id_ = 0, ipcp_req_id_ = 0;
    bool lcp_acked_ = false, lcp_peer_acked_ = false, ipcp_acked_ = false, ipcp_peer_acked_ = false, auth_ok_ = false, ask_dns_ = true;
    uint16_t auth_proto_ = 0, peer_wants_auth_ = 0;
    uint32_t my_ip_ = 0, peer_ip_ = 0, dns1_ = 0, dns2_ = 0, peer_mru_ = 1500;
    uint64_t now_ = 0, resend_ms_ = 0, term_ms_ = 0, last_echo_ms_ = 0;
    int tries_ = 0, echo_out_ = 0;
    const char* fail_ = "";
    uint8_t chal_[16]{};
    uint8_t chal_id_ = 0;
    uint8_t rx_[MRU + 16]{};
    size_t rx_n_ = 0;
    bool rx_esc_ = false, rx_in_ = false;
    Frame rq_[RXQ]{};
    int rq_h_ = 0, rq_n_ = 0;
};

} // namespace ppp
