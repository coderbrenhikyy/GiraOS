#pragma once
// Roteador virtual do simulador hospedeiro (somente testes; nao vai para a
// imagem UEFI). Faz o papel da rede "do outro lado do cabo" da virtio-net:
//
//   10.0.2.2   gateway: ARP, eco ICMP, servidor DHCP (porta 67), eco UDP (porta 7)
//   10.0.2.3   servidor DNS (porta 53), zona fixa abaixo
//   10.0.2.15  endereco concedido ao GiraOS por DHCP
//   198.51.100.10   "host remoto" atras do gateway (responde ping, ~12 ms)
//   198.51.100.99   remoto mudo (ping sem resposta)
//   203.0.113.0/24  o gateway responde "destino inalcancavel"
//
// Os enderecos imitam a rede "user" do QEMU (slirp) e os nomes usam o TLD
// reservado .test (RFC 2606): nada aqui finge ser a Internet real.
//
// De proposito, este arquivo NAO usa net/proto.hpp: soma de verificacao,
// montagem e leitura de pacotes foram escritas de novo, para que os testes
// confiram a pilha do GiraOS contra uma implementacao independente.
#include "../../include/types.hpp"   // so tipos basicos e memcpy/memcmp

namespace vnet {

inline uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
inline uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
inline void put16(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
inline void put32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }

// Soma da Internet calculada byte a byte (implementacao independente).
inline uint16_t inet_sum(const uint8_t* p, size_t n, uint64_t extra = 0) {
    uint64_t s = extra;
    for (size_t i = 0; i < n; ++i) s += (i & 1) ? p[i] : uint64_t(p[i]) << 8;
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return uint16_t(~s & 0xFFFF);
}
inline uint64_t pseudo(uint32_t s, uint32_t d, uint8_t proto, size_t len) {
    return uint64_t(s >> 16) + (s & 0xFFFF) + (d >> 16) + (d & 0xFFFF) + proto + len;
}
constexpr uint32_t A(int a, int b, int c, int d) { return uint32_t(a) << 24 | uint32_t(b) << 16 | uint32_t(c) << 8 | uint32_t(d); }

class Router {
public:
    static constexpr uint32_t GW = A(10, 0, 2, 2), DNS = A(10, 0, 2, 3), CLIENT = A(10, 0, 2, 15), MASK = 0xFFFFFF00u;
    static constexpr uint32_t REMOTE = A(198, 51, 100, 10), REMOTE_MUTE = A(198, 51, 100, 99);
    static constexpr int QCAP = 48;

    // ---- parametros de teste
    uint32_t lease_s = 86400;
    int      drop_dhcp = 0;          // ignora as proximas N mensagens DHCP do cliente
    bool     nak_next_request = false;
    uint64_t latency_us = 800;       // gateway e DNS
    uint64_t remote_latency_us = 12000;
    bool     corrupt_next_echo = false;   // estraga a soma do proximo eco de resposta
    bool     link = true;

    // ---- contadores observados
    struct Counters {
        uint64_t frames_in = 0, arp_requests = 0, dhcp_discover = 0, dhcp_request = 0, dhcp_renew_unicast = 0,
                 dns_queries = 0, echo_requests = 0, echo_replies_from_client = 0, udp_echo = 0, gratuitous_arp = 0,
                 bad_ip_sum = 0, bad_icmp_sum = 0, bad_udp_sum = 0, short_frames = 0, port_unreach_from_client = 0;
    } c;
    uint8_t  client_mac[6] = {};
    bool     client_known = false;
    uint16_t last_echo_seq_from_client = 0;
    uint8_t  last_arp_reply_mac[6] = {};
    uint32_t last_arp_reply_ip = 0;

    static constexpr uint8_t MAC[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};

    void reset() { *this = Router{}; }

    // Quadro enviado pelo GiraOS (o "fio" entrega aqui).
    void input(const uint8_t* f, size_t n, uint64_t now) {
        ++c.frames_in;
        if (!link) return;
        if (n < 60) { ++c.short_frames; }                 // o cliente deve preencher ate 60 bytes
        if (n < 14) return;
        if (memcmp(f + 6, MAC, 6) != 0) { memcpy(client_mac, f + 6, 6); client_known = true; }
        uint16_t type = be16(f + 12);
        if (type == 0x0806) arp(f + 14, n - 14, now);
        else if (type == 0x0800) ip(f + 14, n - 14, now);
    }

    // Proximo quadro pronto para o GiraOS no instante `now`.
    bool pop(uint64_t now, uint8_t* out, size_t& n) {
        int best = -1;
        for (int i = 0; i < QCAP; ++i) if (q_[i].len && q_[i].at <= now && (best < 0 || q_[i].seq < q_[best].seq)) best = i;
        if (best < 0) return false;
        n = q_[best].len;
        memcpy(out, q_[best].data, n);
        q_[best].len = 0;
        return true;
    }
    int queued() const { int k = 0; for (const auto& e : q_) k += e.len ? 1 : 0; return k; }

    // Acoes iniciadas pelo roteador (para testar o lado servidor da pilha).
    void ping_client(uint16_t seq, uint64_t now, size_t payload = 32) {
        uint8_t m[8 + 64];
        if (payload > 64) payload = 64;
        m[0] = 8; m[1] = 0; put16(m + 2, 0); put16(m + 4, 0xBEEF); put16(m + 6, seq);
        for (size_t i = 0; i < payload; ++i) m[8 + i] = uint8_t(0xA0 ^ i);
        put16(m + 2, inet_sum(m, 8 + payload));
        send_ip(GW, CLIENT, 1, m, 8 + payload, now + latency_us);
    }
    void ping_broadcast(uint16_t seq, uint64_t now) {
        uint8_t m[16] = {8, 0, 0, 0, 0xBE, 0xEF};
        put16(m + 6, seq);
        put16(m + 2, inet_sum(m, sizeof(m)));
        send_ip(GW, A(10, 0, 2, 255), 1, m, sizeof(m), now + latency_us, true);
    }
    void arp_ask_client(uint64_t now) {
        uint8_t a[28];
        put16(a, 1); put16(a + 2, 0x0800); a[4] = 6; a[5] = 4; put16(a + 6, 1);
        memcpy(a + 8, MAC, 6); put32(a + 14, GW); memset(a + 18, 0, 6); put32(a + 24, CLIENT);
        static constexpr uint8_t B[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        frame(B, 0x0806, a, 28, now + latency_us);
    }
    void udp_to_client(uint16_t sport, uint16_t dport, const char* msg, uint64_t now) {
        send_udp(GW, CLIENT, sport, dport, reinterpret_cast<const uint8_t*>(msg), kstd::strlen(msg), now + latency_us);
    }
    // Quadro arbitrario (testes de robustez).
    void raw_to_client(const uint8_t* f, size_t n, uint64_t now) { enqueue(f, n, now); }

private:
    struct Q { size_t len = 0; uint64_t at = 0, seq = 0; uint8_t data[1514] = {}; };
    Q q_[QCAP];
    uint64_t seq_ = 0;
    uint16_t ip_id_ = 0x100;

    void enqueue(const uint8_t* f, size_t n, uint64_t at) {
        if (n > 1514) return;
        for (auto& e : q_) if (!e.len) { memcpy(e.data, f, n); e.len = n < 60 ? 60 : n; if (n < 60) memset(e.data + n, 0, 60 - n); e.at = at; e.seq = ++seq_; return; }
    }
    void frame(const uint8_t* dst, uint16_t type, const uint8_t* p, size_t n, uint64_t at) {
        uint8_t f[1514];
        memcpy(f, dst, 6); memcpy(f + 6, MAC, 6); put16(f + 12, type);
        memcpy(f + 14, p, n);
        enqueue(f, 14 + n, at);
    }
    void send_ip(uint32_t src, uint32_t dst, uint8_t proto, const uint8_t* p, size_t n, uint64_t at, bool bcast = false) {
        uint8_t pk[1500];
        if (n > 1480) return;
        pk[0] = 0x45; pk[1] = 0; put16(pk + 2, uint32_t(20 + n)); put16(pk + 4, ip_id_++); put16(pk + 6, 0);
        pk[8] = 64; pk[9] = proto; put16(pk + 10, 0); put32(pk + 12, src); put32(pk + 16, dst);
        put16(pk + 10, inet_sum(pk, 20));
        memcpy(pk + 20, p, n);
        static constexpr uint8_t B[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        frame((bcast || dst == 0xFFFFFFFFu || !client_known) ? B : client_mac, 0x0800, pk, 20 + n, at);
    }
    void send_udp(uint32_t src, uint32_t dst, uint16_t sport, uint16_t dport, const uint8_t* d, size_t n, uint64_t at) {
        uint8_t u[1480];
        if (n > 1472) return;
        put16(u, sport); put16(u + 2, dport); put16(u + 4, uint32_t(8 + n)); put16(u + 6, 0);
        memcpy(u + 8, d, n);
        uint16_t s = inet_sum(u, 8 + n, pseudo(src, dst, 17, 8 + n));
        put16(u + 6, s ? s : 0xFFFF);
        send_ip(src, dst, 17, u, 8 + n, at, dst == 0xFFFFFFFFu);
    }

    // ---------------------------------------------------------------- ARP
    void arp(const uint8_t* a, size_t n, uint64_t now) {
        if (n < 28 || be16(a) != 1 || be16(a + 2) != 0x0800) return;
        uint16_t op = be16(a + 6);
        uint32_t spa = be32(a + 14), tpa = be32(a + 24);
        if (op == 2) { memcpy(last_arp_reply_mac, a + 8, 6); last_arp_reply_ip = spa; return; }
        if (op != 1) return;
        if (spa == tpa) { ++c.gratuitous_arp; return; }
        ++c.arp_requests;
        if (tpa != GW && tpa != DNS) return;               // ninguem mais na sub-rede responde
        uint8_t r[28];
        put16(r, 1); put16(r + 2, 0x0800); r[4] = 6; r[5] = 4; put16(r + 6, 2);
        memcpy(r + 8, MAC, 6); put32(r + 14, tpa);
        memcpy(r + 18, a + 8, 6); put32(r + 24, spa);
        frame(a + 8, 0x0806, r, 28, now + latency_us);
    }

    // ---------------------------------------------------------------- IPv4
    void ip(const uint8_t* p, size_t n, uint64_t now) {
        if (n < 20 || (p[0] >> 4) != 4) return;
        size_t ihl = size_t(p[0] & 15) * 4, tot = be16(p + 2);
        if (ihl < 20 || tot < ihl || tot > n) return;
        if (inet_sum(p, ihl) != 0) { ++c.bad_ip_sum; return; }
        uint32_t src = be32(p + 12), dst = be32(p + 16);
        const uint8_t* l4 = p + ihl;
        size_t len = tot - ihl;
        if (p[9] == 1) icmp(src, dst, l4, len, now);
        else if (p[9] == 17) udp(src, dst, l4, len, now);
    }

    void icmp(uint32_t src, uint32_t dst, const uint8_t* m, size_t n, uint64_t now) {
        if (n < 8) return;
        if (inet_sum(m, n) != 0) { ++c.bad_icmp_sum; return; }
        if (m[0] == 0) { ++c.echo_replies_from_client; last_echo_seq_from_client = be16(m + 6); return; }
        if (m[0] == 3 && m[1] == 3) { ++c.port_unreach_from_client; return; }
        if (m[0] != 8) return;
        ++c.echo_requests;
        uint64_t at;
        if (dst == GW || dst == DNS) at = now + latency_us;
        else if (dst == REMOTE) at = now + remote_latency_us;
        else if ((dst >> 8) == (A(203, 0, 113, 0) >> 8)) {  // rede sem rota: "host inalcancavel"
            uint8_t e[8 + 28];
            e[0] = 3; e[1] = 1; put16(e + 2, 0); put32(e + 4, 0);
            uint8_t ih[20] = {0x45, 0, 0, 0, 0, 0, 0x40, 0, 64, 1, 0, 0};
            put16(ih + 2, uint32_t(20 + n)); put32(ih + 12, src); put32(ih + 16, dst);
            put16(ih + 10, inet_sum(ih, 20));
            memcpy(e + 8, ih, 20); memcpy(e + 28, m, 8);
            put16(e + 2, inet_sum(e, sizeof(e)));
            send_ip(GW, src, 1, e, sizeof(e), now + latency_us);
            return;
        } else return;                                      // REMOTE_MUTE e o resto: silencio
        uint8_t r[1480];
        if (n > sizeof(r)) return;
        memcpy(r, m, n);
        r[0] = 0; put16(r + 2, 0); put16(r + 2, inet_sum(r, n));
        if (corrupt_next_echo) { corrupt_next_echo = false; r[2] ^= 0x5A; }
        send_ip(dst, src, 1, r, n, at);
    }

    // ---------------------------------------------------------------- UDP
    void udp(uint32_t src, uint32_t dst, const uint8_t* u, size_t n, uint64_t now) {
        if (n < 8) return;
        size_t ul = be16(u + 4);
        if (ul < 8 || ul > n) return;
        if (be16(u + 6) && inet_sum(u, ul, pseudo(src, dst, 17, ul)) != 0) { ++c.bad_udp_sum; return; }
        uint16_t sp = be16(u), dp = be16(u + 2);
        const uint8_t* d = u + 8;
        size_t dl = ul - 8;
        if (dp == 67 && sp == 68) dhcp(src, dst, d, dl, now);
        else if (dp == 53 && dst == DNS) dns(src, sp, d, dl, now);
        else if (dp == 7 && dst == GW) { ++c.udp_echo; send_udp(GW, src, 7, sp, d, dl, now + latency_us); }
    }

    // ---------------------------------------------------------------- DHCP
    void dhcp(uint32_t src, uint32_t dst, const uint8_t* m, size_t n, uint64_t now) {
        if (n < 240 || m[0] != 1 || be32(m + 236) != 0x63825363u) return;
        uint8_t type = 0;
        uint32_t req_ip = 0, server = 0;
        for (size_t i = 240; i < n;) {
            uint8_t code = m[i];
            if (code == 0) { ++i; continue; }
            if (code == 255 || i + 1 >= n) break;
            size_t l = m[i + 1];
            if (i + 2 + l > n) return;
            if (code == 53 && l == 1) type = m[i + 2];
            if (code == 50 && l == 4) req_ip = be32(m + i + 2);
            if (code == 54 && l == 4) server = be32(m + i + 2);
            i += 2 + l;
        }
        if (drop_dhcp > 0) { --drop_dhcp; return; }
        uint32_t ciaddr = be32(m + 12);
        uint8_t reply;
        if (type == 1) { ++c.dhcp_discover; reply = 2; }
        else if (type == 3) {
            ++c.dhcp_request;
            if (dst == GW && src == CLIENT) ++c.dhcp_renew_unicast;
            uint32_t want = req_ip ? req_ip : ciaddr;
            bool ok = want == CLIENT && (server == 0 || server == GW) && !nak_next_request;
            nak_next_request = false;
            reply = ok ? 5 : 6;
        } else return;
        uint8_t r[300];
        memset(r, 0, sizeof(r));
        r[0] = 2; r[1] = 1; r[2] = 6;
        memcpy(r + 4, m + 4, 4);                           // xid
        if (reply != 6) put32(r + 16, CLIENT);
        put32(r + 20, GW);
        memcpy(r + 28, m + 28, 16);                        // chaddr
        put32(r + 236, 0x63825363u);
        size_t i = 240;
        auto opt32 = [&](uint8_t code, uint32_t v) { r[i] = code; r[i + 1] = 4; put32(r + i + 2, v); i += 6; };
        r[i++] = 53; r[i++] = 1; r[i++] = reply;
        opt32(54, GW);
        if (reply != 6) { opt32(51, lease_s); opt32(1, MASK); opt32(3, GW); opt32(6, DNS); }
        r[i++] = 255;
        bool unicast = ciaddr != 0 && dst == GW && reply == 5;
        send_udp(GW, unicast ? CLIENT : 0xFFFFFFFFu, 67, 68, r, sizeof(r), now + latency_us);
    }

    // ---------------------------------------------------------------- DNS
    // Le o nome da pergunta (sem compressao, como todo cliente envia).
    static bool qname(const uint8_t* m, size_t n, char* out, size_t cap, size_t& end) {
        size_t i = 12, o = 0;
        while (i < n && m[i]) {
            size_t l = m[i];
            if (l > 63 || i + 1 + l > n || o + l + 2 > cap) return false;
            if (o) out[o++] = '.';
            for (size_t k = 0; k < l; ++k) { char ch = char(m[i + 1 + k]); out[o++] = (ch >= 'A' && ch <= 'Z') ? char(ch + 32) : ch; }
            i += 1 + l;
        }
        if (i + 5 > n) return false;
        out[o] = 0;
        end = i + 1;
        return true;
    }

    void dns(uint32_t src, uint16_t sport, const uint8_t* m, size_t n, uint64_t now) {
        ++c.dns_queries;
        char name[256];
        size_t qend = 0;
        if (n < 12 || !qname(m, n, name, sizeof(name), qend)) return;
        if (kstd::streq(name, "lento.giraos.test")) return;   // servidor mudo: o cliente deve desistir sozinho
        uint8_t r[512];
        size_t qlen = qend + 4;                             // pergunta inteira (nome + tipo + classe)
        memcpy(r, m, qlen);
        put16(r + 2, 0x8180);                               // resposta, RD, RA
        put16(r + 6, 0); put16(r + 8, 0); put16(r + 10, 0);
        size_t i = qlen;
        auto rr_a = [&](uint16_t name_ptr, uint32_t ip, uint32_t ttl) {
            put16(r + i, 0xC000 | name_ptr); put16(r + i + 2, 1); put16(r + i + 4, 1); put32(r + i + 6, ttl);
            put16(r + i + 10, 4); put32(r + i + 12, ip); i += 16;
        };
        uint16_t an = 0;
        if (kstd::streq(name, "gateway.test")) { rr_a(12, GW, 600); an = 1; }
        else if (kstd::streq(name, "servidor.giraos.test")) { rr_a(12, REMOTE, 300); an = 1; }
        else if (kstd::streq(name, "mudo.giraos.test")) { rr_a(12, REMOTE_MUTE, 300); an = 1; }
        else if (kstd::streq(name, "www.giraos.test")) {
            // CNAME www -> servidor.giraos.test, com o sufixo "giraos.test" comprimido
            put16(r + i, 0xC00C); put16(r + i + 2, 5); put16(r + i + 4, 1); put32(r + i + 6, 300);
            size_t rdlen_at = i + 10;                       // nome(2) tipo(2) classe(2) ttl(4) -> rdlength
            i += 12;
            size_t cname_at = i;
            r[i++] = 8; memcpy(r + i, "servidor", 8); i += 8;
            put16(r + i, 0xC000 | 16); i += 2;              // 12 + len("\3www") = 16 -> "giraos.test"
            put16(r + rdlen_at, uint32_t(i - cname_at));
            rr_a(uint16_t(cname_at), REMOTE, 300);
            an = 2;
        } else if (kstd::streq(name, "laco.giraos.test")) {
            // resposta hostil: o nome da resposta e um ponteiro para si mesmo
            put16(r + i, 0xC000 | uint32_t(i)); put16(r + i + 2, 1); put16(r + i + 4, 1); put32(r + i + 6, 60);
            put16(r + i + 10, 4); put32(r + i + 12, A(6, 6, 6, 6)); i += 16;
            an = 1;
        } else if (kstd::streq(name, "truncado.giraos.test")) {
            rr_a(12, A(6, 6, 6, 6), 60);
            an = 1;
            i -= 3;                                         // corta o fim do RDATA
        } else if (kstd::streq(name, "tc.giraos.test")) {
            put16(r + 2, 0x8380);                           // bit TC ligado
        } else {
            put16(r + 2, 0x8183);                           // NXDOMAIN
        }
        put16(r + 6, an);
        send_udp(DNS, src, 53, sport, r, i, now + latency_us);
    }
};

} // namespace vnet
