#pragma once
// Ancoragem / Roteador (hotspot) — v2.6.
// Compartilha a conexao que o sistema ja esta usando (Wi-Fi, cabo, dados
// moveis via PPP...) com outros aparelhos ligados a uma SEGUNDA interface
// (cabo USB/Ethernet, ponto de acesso, PAN Bluetooth), sem derrubar o uplink —
// o mesmo principio do "Baidu Wi-Fi"/Connectify: NAPT em software.
//
//   * NAPT (RFC 3022) para TCP, UDP e ICMP eco: porta/identificador de origem
//     remapeados para 57344..65535 (a pilha local usa 49152..57343);
//   * servidor DHCP (RFC 2131) com concessoes por MAC (192.168.77.100..149);
//   * DNS: o cliente recebe o proprio roteador como DNS e a consulta e
//     encaminhada (DNAT) ao DNS do uplink — funciona com qualquer uplink;
//   * eco ICMP no IP do roteador; ARP da LAN;
//   * MSS do TCP limitado ao MTU do uplink (evita "buracos negros" de PMTU);
//   * contagem de trafego e COTA opcional por aparelho; isolamento de clientes.
// Uplink = net::Stack (gancho set_ip_hook); LAN = qualquer net::Nic.
#include "../include/types.hpp"
#include "nic.hpp"
#include "proto.hpp"
#include "net.hpp"

namespace router {

constexpr uint16_t NAT_LO = 57344, NAT_HI = 65535;

struct Client {
    bool     used = false;
    uint8_t  mac[6]{};
    uint32_t ip = 0;
    uint64_t lease_until_us = 0;
    uint64_t tx_bytes = 0, rx_bytes = 0;       // do ponto de vista do cliente (enviou/recebeu)
    uint64_t limit_bytes = 0;                   // 0 = sem cota
    uint64_t last_seen_us = 0;
    char     host[24]{};
    bool     blocked = false;
};

struct Stats {
    uint64_t fwd_out = 0, fwd_in = 0, bytes_out = 0, bytes_in = 0;
    uint32_t dhcp_offers = 0, dhcp_acks = 0, dhcp_naks = 0, dns_relayed = 0, nat_evictions = 0;
    uint32_t dropped_quota = 0, dropped_no_route = 0, dropped_ttl = 0, dropped_isolated = 0, mss_clamped = 0;
};

class Router {
public:
    static constexpr int CT_N = 256, CLIENT_N = 50;
    static constexpr uint64_t SEC = 1000000;

    void start(net::Stack* wan, net::Nic* lan, uint32_t lan_ip = 0xC0A84D01u /*192.168.77.1*/, uint32_t lan_mask = 0xFFFFFF00u) {
        wan_ = wan; lan_ = lan; lan_ip_ = lan_ip; lan_mask_ = lan_mask;
        for (auto& c : ct_) c = Ct{};
        for (auto& c : cl_) c = Client{};
        st_ = Stats{};
        next_nat_ = NAT_LO;
        running_ = wan_ && lan_;
        if (running_) wan_->set_ip_hook(&Router::wan_hook, this);
    }
    void stop() {
        if (wan_) wan_->set_ip_hook(nullptr, nullptr);
        running_ = false;
    }
    bool running() const { return running_; }
    const Stats& stats() const { return st_; }
    uint32_t lan_ip() const { return lan_ip_; }
    int clients(const Client** out, int max) const {
        int n = 0;
        for (const Client& c : cl_) if (c.used && n < max) out[n++] = &c;
        return n;
    }
    int client_count() const { int n = 0; for (const Client& c : cl_) n += c.used; return n; }
    int active_flows() const { int n = 0; for (const Ct& c : ct_) n += c.used; return n; }
    void set_isolation(bool on) { isolate_ = on; }
    void set_quota(uint32_t ip, uint64_t bytes) { if (Client* c = by_ip(ip)) c->limit_bytes = bytes; }
    void set_block(uint32_t ip, bool b) { if (Client* c = by_ip(ip)) c->blocked = b; }
    void set_wan_mtu(uint32_t m) { wan_mtu_ = m < 576 ? 576 : m > 1500 ? 1500 : m; }

    void poll(uint64_t now_us) {
        now_ = now_us;
        if (!running_) return;
        for (int i = 0; i < 32; ++i) {
            size_t n = lan_->recv(f_, sizeof(f_));
            if (!n) break;
            lan_input(f_, n);
        }
        if (now_us - last_gc_ > 5 * SEC) { last_gc_ = now_us; gc(); }
    }

private:
    struct Ct {
        bool used = false;
        uint8_t proto = 0;
        uint32_t cip = 0; uint16_t cport = 0;  // cliente
        uint32_t oip = 0; uint16_t oport = 0;  // destino original (o que o cliente pediu)
        uint32_t rip = 0; uint16_t rport = 0;  // destino real (difere no DNS DNAT)
        uint16_t nport = 0;                    // porta/ID traduzida no uplink
        uint64_t last = 0;
        uint8_t fin = 0;
    };

    // ------------------------------------------------------------ LAN
    void lan_input(const uint8_t* f, size_t n) {
        if (n < net::ETH_HDR) return;
        const uint8_t* dmac = f;
        if (!net::mac_eq(dmac, lan_->mac()) && !net::mac_is_broadcast(dmac)) return;
        uint16_t type = net::rd16(f + 12);
        if (type == net::ETH_ARP) { arp_in(f, n); return; }
        if (type != net::ETH_IPV4) return;
        uint8_t* p = f_ + net::ETH_HDR;            // f == f_; editamos no lugar
        size_t len = n - net::ETH_HDR;
        if (len < net::IP_HDR || (p[0] >> 4) != 4) return;
        size_t ihl = static_cast<size_t>(p[0] & 15) * 4;
        size_t tot = net::rd16(p + 2);
        if (ihl < 20 || tot < ihl || tot > len || net::checksum(p, ihl) != 0) return;
        if ((net::rd16(p + 6) & 0x3FFFu) != 0) return; // descarta fragmentos IPv4 na LAN
        uint32_t src = net::rd32(p + 12), dst = net::rd32(p + 16);
        uint8_t proto = p[9];
        if (Client* c = by_ip(src)) {
            bool zero_mac = true;
            for (int k = 0; k < 6; ++k) if (c->mac[k] != 0) { zero_mac = false; break; }
            if (!zero_mac && memcmp(c->mac, f + 6, 6) != 0) return; // bloqueia IP/MAC spoofing
            c->last_seen_us = now_;
            if (zero_mac) memcpy(c->mac, f + 6, 6);
        }
        // DHCP (cliente ainda sem IP)
        if (proto == net::PROTO_UDP && tot >= ihl + 8 && net::rd16(p + ihl + 2) == 67) { dhcp_in(f + 6, p + ihl + 8, tot - ihl - 8); return; }
        if (dst == lan_ip_) {
            if (proto == net::PROTO_ICMP && tot >= ihl + 8 && p[ihl] == net::ICMP_ECHO_REQUEST) { echo_reply(f + 6, p, tot, ihl); return; }
            if (proto == net::PROTO_UDP && tot >= ihl + 8 && net::rd16(p + ihl + 2) == 53 && wan_->dns()) {
                ++st_.dns_relayed;
                forward_out(p, tot, ihl, wan_->dns(), 53);
                return;
            }
            return;
        }
        if (dst == 0xFFFFFFFFu || (dst & ~lan_mask_) == ~lan_mask_) return;        // broadcast da LAN
        if ((dst & lan_mask_) == (lan_ip_ & lan_mask_)) {                            // cliente -> cliente
            if (isolate_) { ++st_.dropped_isolated; return; }
            Client* d = by_ip(dst);
            if (d) lan_send_ip(d->mac, p, tot);
            return;
        }
        if ((dst >> 28) == 0xE) return;                                              // multicast nao sai
        forward_out(p, tot, ihl, 0, 0);
    }

    // Saida: SNAT (e DNAT opcional p/ DNS) e envio pelo uplink.
    void forward_out(uint8_t* p, size_t tot, size_t ihl, uint32_t dnat_ip, uint16_t dnat_port) {
        uint32_t src = net::rd32(p + 12), dst = net::rd32(p + 16);
        uint8_t proto = p[9];
        Client* cl = by_ip(src);
        if (!cl) { ++st_.dropped_no_route; return; }                                 // so quem tem concessao
        if (cl->blocked || (cl->limit_bytes && cl->tx_bytes + cl->rx_bytes >= cl->limit_bytes)) { ++st_.dropped_quota; return; }
        if (!wan_->up()) { ++st_.dropped_no_route; return; }
        if (p[8] <= 1) { ++st_.dropped_ttl; return; }
        uint8_t* l4 = p + ihl;
        size_t l4n = tot - ihl;
        uint16_t sport, dport;
        if (proto == net::PROTO_TCP || proto == net::PROTO_UDP) {
            if (l4n < (proto == net::PROTO_TCP ? 20u : 8u)) return;
            sport = net::rd16(l4); dport = net::rd16(l4 + 2);
        } else if (proto == net::PROTO_ICMP) {
            if (l4n < 8 || l4[0] != net::ICMP_ECHO_REQUEST) return;                  // so eco (ping)
            sport = net::rd16(l4 + 4); dport = 0;
        } else { ++st_.dropped_no_route; return; }
        uint32_t rip = dnat_ip ? dnat_ip : dst;
        uint16_t rport = dnat_ip ? dnat_port : dport;
        Ct* c = ct_find_out(proto, src, sport, dst, dport);
        if (!c) {
            c = ct_new();
            if (!c) return;
            c->proto = proto; c->cip = src; c->cport = sport; c->oip = dst; c->oport = dport;
            c->rip = rip; c->rport = rport; c->nport = alloc_port(proto);
            if (!c->nport) { *c = Ct{}; return; }
        }
        c->last = now_;
        uint32_t wip = wan_->ip();
        p[8] = static_cast<uint8_t>(p[8] - 1);
        net::wr32(p + 12, wip);
        net::wr32(p + 16, rip);
        if (proto == net::PROTO_ICMP) net::wr16(l4 + 4, c->nport);
        else { net::wr16(l4, c->nport); net::wr16(l4 + 2, rport); }
        if (proto == net::PROTO_TCP) { tcp_flags(c, l4); clamp_mss(l4, l4n); }
        fix_l4(p, ihl, tot);
        cl->tx_bytes += tot;
        st_.bytes_out += tot; ++st_.fwd_out;
        wan_->ip_send_raw(p, tot);
    }

    // ------------------------------------------------------------ WAN (gancho)
    static bool wan_hook(void* ctx, const uint8_t* pkt, size_t len) { return static_cast<Router*>(ctx)->wan_in(pkt, len); }
    bool wan_in(const uint8_t* pkt, size_t tot) {
        if (!running_ || tot > sizeof(w_)) return false;
        size_t ihl = static_cast<size_t>(pkt[0] & 15) * 4;
        uint8_t proto = pkt[9];
        if (net::rd32(pkt + 16) != wan_->ip()) return false;
        const uint8_t* l4 = pkt + ihl;
        size_t l4n = tot - ihl;
        uint16_t key;
        if (proto == net::PROTO_TCP || proto == net::PROTO_UDP) { if (l4n < (proto == net::PROTO_TCP ? 20u : 8u)) return false; key = net::rd16(l4 + 2); }
        else if (proto == net::PROTO_ICMP) { if (l4n < 8 || l4[0] != net::ICMP_ECHO_REPLY) return false; key = net::rd16(l4 + 4); }
        else return false;
        if (key < NAT_LO) return false;                                              // trafego local da pilha
        uint32_t src = net::rd32(pkt + 12);
        uint16_t sport = proto == net::PROTO_ICMP ? 0 : net::rd16(l4);
        Ct* c = nullptr;
        for (Ct& e : ct_) if (e.used && e.proto == proto && e.nport == key && e.rip == src && (proto == net::PROTO_ICMP || e.rport == sport)) { c = &e; break; }
        if (!c) return true;                                                         // porta NAT sem fluxo: descarta (fechado)
        Client* cl = by_ip(c->cip);
        if (!cl) return true;
        memcpy(w_, pkt, tot);
        uint8_t* p = w_;
        uint8_t* q = p + ihl;
        net::wr32(p + 12, c->oip);                                                   // desfaz o DNAT do DNS
        net::wr32(p + 16, c->cip);
        if (proto == net::PROTO_ICMP) net::wr16(q + 4, c->cport);
        else { net::wr16(q, c->oport); net::wr16(q + 2, c->cport); }
        if (proto == net::PROTO_TCP) { tcp_flags(c, q); clamp_mss(q, l4n); }
        if (p[8] > 1) p[8] = static_cast<uint8_t>(p[8] - 1);
        fix_l4(p, ihl, tot);
        c->last = now_;
        cl->rx_bytes += tot;
        st_.bytes_in += tot; ++st_.fwd_in;
        lan_send_ip(cl->mac, p, tot);
        return true;
    }

    // ------------------------------------------------------------ somas
    void fix_l4(uint8_t* p, size_t ihl, size_t tot) {
        net::wr16(p + 10, 0);
        net::wr16(p + 10, net::checksum(p, ihl));
        uint8_t proto = p[9];
        uint8_t* l4 = p + ihl;
        size_t n = tot - ihl;
        uint32_t s = net::rd32(p + 12), d = net::rd32(p + 16);
        if (proto == net::PROTO_UDP) {
            if (net::rd16(l4 + 6) == 0) return;                                      // remetente sem soma: mantem
            net::wr16(l4 + 6, 0);
            net::wr16(l4 + 6, net::udp_checksum(s, d, l4, n));
        } else if (proto == net::PROTO_TCP) {
            net::wr16(l4 + 16, 0);
            net::wr16(l4 + 16, net::csum_fold(net::csum_partial(l4, n, net::pseudo_sum(s, d, net::PROTO_TCP, n))));
        } else if (proto == net::PROTO_ICMP) {
            net::wr16(l4 + 2, 0);
            net::wr16(l4 + 2, net::checksum(l4, n));
        }
    }
    void clamp_mss(uint8_t* t, size_t n) {
        if (!(t[13] & 0x02)) return;                                                 // so SYN
        size_t hl = static_cast<size_t>(t[12] >> 4) * 4;
        if (hl > n) return;
        uint16_t lim = static_cast<uint16_t>(wan_mtu_ - 40);
        for (size_t i = 20; i < hl;) {
            uint8_t k = t[i];
            if (k == 0) break;
            if (k == 1) { ++i; continue; }
            if (i + 1 >= hl) break;
            uint8_t l = t[i + 1];
            if (l < 2 || i + l > hl) break;
            if (k == 2 && l == 4 && net::rd16(t + i + 2) > lim) { net::wr16(t + i + 2, lim); ++st_.mss_clamped; }
            i += l;
        }
    }
    void tcp_flags(Ct* c, const uint8_t* t) {
        uint8_t f = t[13];
        if (f & 0x04) c->fin = 2;                                                    // RST: encerra ja
        else if (f & 0x01) c->fin = c->fin ? 2 : 1;
    }

    // ------------------------------------------------------------ conntrack
    Ct* ct_find_out(uint8_t proto, uint32_t cip, uint16_t cport, uint32_t oip, uint16_t oport) {
        for (Ct& e : ct_) if (e.used && e.proto == proto && e.cip == cip && e.cport == cport && e.oip == oip && (proto == net::PROTO_ICMP || e.oport == oport)) return &e;
        return nullptr;
    }
    Ct* ct_new() {
        for (Ct& e : ct_) if (!e.used) { e = Ct{}; e.used = true; return &e; }
        Ct* old = &ct_[0];                                                           // cheio: despeja o mais antigo (LRU)
        for (Ct& e : ct_) if (e.last < old->last) old = &e;
        ++st_.nat_evictions;
        *old = Ct{}; old->used = true;
        return old;
    }
    uint16_t alloc_port(uint8_t proto) {
        for (uint32_t tries = 0; tries <= NAT_HI - NAT_LO; ++tries) {
            uint16_t p = next_nat_;
            next_nat_ = next_nat_ == NAT_HI ? NAT_LO : static_cast<uint16_t>(next_nat_ + 1);
            bool used = false;
            for (const Ct& e : ct_) if (e.used && e.proto == proto && e.nport == p) { used = true; break; }
            if (!used) return p;
        }
        return 0;
    }
    uint64_t timeout(const Ct& c) const {
        if (c.proto == net::PROTO_TCP) return c.fin >= 2 ? 10 * SEC : c.fin ? 60 * SEC : 7200 * SEC;
        if (c.proto == net::PROTO_UDP) return c.rport == 53 ? 15 * SEC : 120 * SEC;
        return 30 * SEC;
    }
    void gc() {
        for (Ct& e : ct_) if (e.used && now_ - e.last > timeout(e)) e = Ct{};
        for (Client& c : cl_) if (c.used && c.lease_until_us && now_ > c.lease_until_us) c = Client{};
    }

    // ------------------------------------------------------------ L2
    void lan_send_ip(const uint8_t* mac, const uint8_t* ip, size_t n) {
        size_t fl = net::ETH_HDR + n;
        memcpy(o_, mac, 6); memcpy(o_ + 6, lan_->mac(), 6); net::wr16(o_ + 12, net::ETH_IPV4);
        memcpy(o_ + net::ETH_HDR, ip, n);
        if (fl < net::ETH_MIN) { memset(o_ + fl, 0, net::ETH_MIN - fl); fl = net::ETH_MIN; }
        lan_->send(o_, fl);
    }
    void arp_in(const uint8_t* f, size_t n) {
        if (n < net::ETH_HDR + 28) return;
        const uint8_t* a = f + net::ETH_HDR;
        if (net::rd16(a + 6) != 1 || net::rd32(a + 24) != lan_ip_) {
            // Nao permite sobrescrever MAC de cliente ja autenticado via ARP (anti-MITM)
            if (Client* c = by_ip(net::rd32(a + 14))) {
                bool zero_mac = true;
                for (int k = 0; k < 6; ++k) if (c->mac[k] != 0) { zero_mac = false; break; }
                if (zero_mac) memcpy(c->mac, a + 8, 6);
            }
            return;
        }
        uint8_t r[60] = {};
        memcpy(r, a + 8, 6); memcpy(r + 6, lan_->mac(), 6); net::wr16(r + 12, net::ETH_ARP);
        uint8_t* b = r + net::ETH_HDR;
        net::wr16(b, 1); net::wr16(b + 2, 0x0800); b[4] = 6; b[5] = 4; net::wr16(b + 6, 2);
        memcpy(b + 8, lan_->mac(), 6); net::wr32(b + 14, lan_ip_);
        memcpy(b + 18, a + 8, 6); memcpy(b + 24, a + 14, 4);
        lan_->send(r, sizeof(r));
    }
    void echo_reply(const uint8_t* smac, const uint8_t* p, size_t tot, size_t ihl) {
        uint8_t r[net::ETH_MTU];
        memcpy(r, p, tot);
        net::wr32(r + 12, lan_ip_); memcpy(r + 16, p + 12, 4);
        r[8] = 64;
        r[ihl] = net::ICMP_ECHO_REPLY;
        fix_l4(r, ihl, tot);
        lan_send_ip(smac, r, tot);
    }

    // ------------------------------------------------------------ DHCP (servidor)
    Client* by_ip(uint32_t ip) { for (Client& c : cl_) if (c.used && c.ip == ip) return &c; return nullptr; }
    Client* by_mac(const uint8_t* m) { for (Client& c : cl_) if (c.used && net::mac_eq(c.mac, m)) return &c; return nullptr; }
    Client* lease_for(const uint8_t* mac) {
        if (Client* c = by_mac(mac)) return c;
        uint32_t base = (lan_ip_ & lan_mask_) | 100;
        for (int i = 0; i < CLIENT_N; ++i) {
            uint32_t ip = base + static_cast<uint32_t>(i);
            if (by_ip(ip) || ip == lan_ip_) continue;
            for (Client& c : cl_) if (!c.used) { c = Client{}; c.used = true; c.ip = ip; memcpy(c.mac, mac, 6); return &c; }
        }
        return nullptr;
    }
    void dhcp_in(const uint8_t* smac, const uint8_t* d, size_t n) {
        if (n < 240 || d[0] != 1 || net::rd32(d + 236) != 0x63825363u) return;
        uint8_t type = 0; uint32_t req_ip = 0; char host[24] = {};
        for (size_t i = 240; i < n;) {
            uint8_t o = d[i];
            if (o == 255) break;
            if (o == 0) { ++i; continue; }
            if (i + 1 >= n) break;
            uint8_t l = d[i + 1];
            if (i + 2 + l > n) break;
            if (o == 53 && l == 1) type = d[i + 2];
            if (o == 50 && l == 4) req_ip = net::rd32(d + i + 2);
            if (o == 12) { size_t k = l < sizeof(host) - 1 ? l : sizeof(host) - 1; memcpy(host, d + i + 2, k); host[k] = 0; }
            i += 2 + static_cast<size_t>(l);
        }
        const uint8_t* chaddr = d + 28;
        (void)smac;
        if (type == 7) { if (Client* c = by_mac(chaddr)) *c = Client{}; return; }   // RELEASE
        if (type != 1 && type != 3) return;
        Client* c = lease_for(chaddr);
        if (!c) return;
        if (host[0]) kstd::strcpy_safe(c->host, host, sizeof(c->host));
        uint8_t reply = 2;                                                           // OFFER
        if (type == 3) {
            uint32_t want = req_ip ? req_ip : net::rd32(d + 12);
            if (want && want != c->ip) { reply = 6; ++st_.dhcp_naks; }               // NAK
            else { reply = 5; ++st_.dhcp_acks; c->lease_until_us = now_ + 3600 * SEC; }
        } else ++st_.dhcp_offers;
        uint8_t r[300] = {};
        r[0] = 2; r[1] = 1; r[2] = 6;
        memcpy(r + 4, d + 4, 4);                                                     // xid
        memcpy(r + 10, d + 10, 2);                                                   // flags
        if (reply != 6) net::wr32(r + 16, c->ip);
        net::wr32(r + 20, lan_ip_);
        memcpy(r + 28, chaddr, 16);
        net::wr32(r + 236, 0x63825363u);
        size_t o = 240;
        r[o++] = 53; r[o++] = 1; r[o++] = reply;
        r[o++] = 54; r[o++] = 4; net::wr32(r + o, lan_ip_); o += 4;
        if (reply != 6) {
            r[o++] = 51; r[o++] = 4; net::wr32(r + o, 3600); o += 4;
            r[o++] = 58; r[o++] = 4; net::wr32(r + o, 1800); o += 4;
            r[o++] = 1;  r[o++] = 4; net::wr32(r + o, lan_mask_); o += 4;
            r[o++] = 3;  r[o++] = 4; net::wr32(r + o, lan_ip_); o += 4;
            r[o++] = 6;  r[o++] = 4; net::wr32(r + o, lan_ip_); o += 4;
            r[o++] = 26; r[o++] = 2; net::wr16(r + o, static_cast<uint16_t>(wan_mtu_)); o += 2;
            static constexpr char DOM[] = "ancoragem.lan";
            r[o++] = 15; r[o++] = sizeof(DOM) - 1; memcpy(r + o, DOM, sizeof(DOM) - 1); o += sizeof(DOM) - 1;
        }
        r[o++] = 255;
        while (o < 300) r[o++] = 0;
        // UDP 67 -> 68, IP broadcast (cliente ainda sem endereco)
        uint8_t ip[20 + 8 + 300];
        uint8_t* u = ip + 20;
        net::wr16(u, 67); net::wr16(u + 2, 68); net::wr16(u + 4, 8 + 300); net::wr16(u + 6, 0);
        memcpy(u + 8, r, 300);
        uint32_t dst = 0xFFFFFFFFu;
        ip[0] = 0x45; ip[1] = 0; net::wr16(ip + 2, sizeof(ip)); net::wr16(ip + 4, 0); net::wr16(ip + 6, 0);
        ip[8] = 64; ip[9] = net::PROTO_UDP; net::wr16(ip + 10, 0);
        net::wr32(ip + 12, lan_ip_); net::wr32(ip + 16, dst);
        net::wr16(u + 6, net::udp_checksum(lan_ip_, dst, u, 8 + 300));
        net::wr16(ip + 10, net::checksum(ip, 20));
        lan_send_ip(net::MAC_BROADCAST, ip, sizeof(ip));
    }

    net::Stack* wan_ = nullptr;
    net::Nic* lan_ = nullptr;
    uint32_t lan_ip_ = 0, lan_mask_ = 0, wan_mtu_ = 1500;
    bool running_ = false, isolate_ = false;
    uint64_t now_ = 0, last_gc_ = 0;
    uint16_t next_nat_ = NAT_LO;
    Ct ct_[CT_N]{};
    Client cl_[CLIENT_N]{};
    Stats st_{};
    uint8_t f_[net::ETH_MAX + 4]{};
    uint8_t o_[net::ETH_MAX + 4]{};
    uint8_t w_[net::ETH_MTU]{};
};

// v2.6: instancia unica do sistema (Ancoragem); o laco principal chama poll().
inline Router& global() { static Router r; return r; }

} // namespace router
