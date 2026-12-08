#pragma once
// Pilha IPv6 basica do GiraOS Elite v1.4 (RFC 8200 / RFC 4443 / RFC 4861 / RFC 4862 / RFC 5952):
//   * Endereco link-local automatico (fe80::/64 por EUI-64 a partir do MAC);
//   * SLAAC (autoconfiguracao sem estado por Router Advertisement / prefixo /64);
//   * NDP (Neighbor Solicitation / Neighbor Advertisement + cache de vizinhos);
//   * ICMPv6 Echo Request e Echo Reply (ping6 / ping <ipv6>);
//   * Formatacao canonica RFC 5952 (compressao ::) e parser rigoroso de literais IPv6.
#include "proto.hpp"

namespace net {

struct Ipv6Addr {
    uint8_t b[16]{};
    bool is_zero() const {
        uint8_t x = 0;
        for (int i = 0; i < 16; ++i) x |= b[i];
        return x == 0;
    }
    bool operator==(const Ipv6Addr& o) const { return memcmp(b, o.b, 16) == 0; }
    bool operator!=(const Ipv6Addr& o) const { return !(*this == o); }
};

constexpr uint16_t ETH_IPV6 = 0x86DD;
constexpr uint8_t  IPV6_NEXT_TCP    = 6;
constexpr uint8_t  IPV6_NEXT_UDP    = 17;
constexpr uint8_t  IPV6_NEXT_ICMPV6 = 58;
constexpr size_t   IPV6_HDR         = 40;

constexpr uint8_t ICMP6_ECHO_REQ = 128;
constexpr uint8_t ICMP6_ECHO_REP = 129;
constexpr uint8_t ICMP6_RS       = 133;
constexpr uint8_t ICMP6_RA       = 134;
constexpr uint8_t ICMP6_NS       = 135;
constexpr uint8_t ICMP6_NA       = 136;

// Gera fe80:: + EUI-64 a partir de um endereco MAC de 6 bytes.
inline Ipv6Addr ipv6_link_local(const uint8_t mac[6]) {
    Ipv6Addr a{};
    a.b[0] = 0xFE; a.b[1] = 0x80;
    a.b[8]  = static_cast<uint8_t>(mac[0] ^ 0x02u);
    a.b[9]  = mac[1];
    a.b[10] = mac[2];
    a.b[11] = 0xFF;
    a.b[12] = 0xFE;
    a.b[13] = mac[3];
    a.b[14] = mac[4];
    a.b[15] = mac[5];
    return a;
}

inline Ipv6Addr ipv6_all_routers() {
    Ipv6Addr a{};
    a.b[0] = 0xFF; a.b[1] = 0x02; a.b[15] = 0x02;
    return a;
}

inline Ipv6Addr ipv6_all_nodes() {
    Ipv6Addr a{};
    a.b[0] = 0xFF; a.b[1] = 0x02; a.b[15] = 0x01;
    return a;
}

inline Ipv6Addr ipv6_solicited_node(const Ipv6Addr& target) {
    Ipv6Addr a{};
    a.b[0] = 0xFF; a.b[1] = 0x02; a.b[11] = 0x01; a.b[12] = 0xFF;
    a.b[13] = target.b[13]; a.b[14] = target.b[14]; a.b[15] = target.b[15];
    return a;
}

inline void ipv6_multicast_mac(const Ipv6Addr& dst, uint8_t mac[6]) {
    mac[0] = 0x33; mac[1] = 0x33;
    mac[2] = dst.b[12]; mac[3] = dst.b[13]; mac[4] = dst.b[14]; mac[5] = dst.b[15];
}

// Soma RFC 8200 / RFC 1071 com pseudo-cabecalho IPv6.
inline uint16_t ipv6_checksum(const Ipv6Addr& src, const Ipv6Addr& dst, uint8_t next_hdr, const uint8_t* payload, size_t len) {
    uint32_t s = 0;
    for (int i = 0; i < 16; i += 2) s += static_cast<uint32_t>((src.b[i] << 8) | src.b[i + 1]);
    for (int i = 0; i < 16; i += 2) s += static_cast<uint32_t>((dst.b[i] << 8) | dst.b[i + 1]);
    s += static_cast<uint32_t>(len >> 16);
    s += static_cast<uint32_t>(len & 0xFFFFu);
    s += next_hdr;
    for (size_t i = 0; i + 1 < len; i += 2) s += static_cast<uint32_t>((payload[i] << 8) | payload[i + 1]);
    if (len & 1) s += static_cast<uint32_t>(payload[len - 1]) << 8;
    while (s >> 16) s = (s & 0xFFFFu) + (s >> 16);
    return static_cast<uint16_t>(~s);
}

// Formatacao canonica RFC 5952 (maior sequencia de zeros >= 2 vira "::").
inline void format_ipv6(const Ipv6Addr& a, char* out, size_t cap) {
    if (!cap) return;
    uint16_t w[8];
    for (int i = 0; i < 8; ++i) w[i] = static_cast<uint16_t>((a.b[i * 2] << 8) | a.b[i * 2 + 1]);
    int best_s = -1, best_l = 0;
    for (int i = 0; i < 8; ) {
        if (w[i] != 0) { ++i; continue; }
        int j = i;
        while (j < 8 && w[j] == 0) ++j;
        if (j - i > best_l) { best_s = i; best_l = j - i; }
        i = j;
    }
    if (best_l < 2) { best_s = -1; best_l = 0; }
    out[0] = 0;
    static constexpr char H[] = "0123456789abcdef";
    for (int i = 0; i < 8; ) {
        if (i == best_s) {
            kstd::strcat_safe(out, "::", cap);
            i += best_l;
            continue;
        }
        if (i > 0 && !(best_s >= 0 && i == best_s + best_l)) kstd::strcat_safe(out, ":", cap);
        char grp[5];
        int g = 0;
        uint16_t v = w[i];
        bool started = false;
        for (int sh = 12; sh >= 0; sh -= 4) {
            uint8_t nib = static_cast<uint8_t>((v >> sh) & 15);
            if (nib || started || sh == 0) { grp[g++] = H[nib]; started = true; }
        }
        grp[g] = 0;
        kstd::strcat_safe(out, grp, cap);
        ++i;
    }
}

// Le um endereco IPv6 (com ou sem colchetes "[fe80::1]").
inline bool parse_ipv6(const char* s, Ipv6Addr& out) {
    out = Ipv6Addr{};
    if (!s || !*s) return false;
    const char* p = s;
    bool bracket = (*p == '[');
    if (bracket) ++p;

    uint16_t head[8]{}, tail[8]{};
    int nh = 0, nt = 0;
    bool seen_dc = false;

    if (p[0] == ':' && p[1] == ':') {
        seen_dc = true;
        p += 2;
    }

    while (*p && (!bracket || *p != ']')) {
        if (*p == ':') return false;
        uint32_t v = 0;
        int d = 0;
        while (*p) {
            char c = *p;
            int nib = -1;
            if (c >= '0' && c <= '9') nib = c - '0';
            else if (c >= 'a' && c <= 'f') nib = 10 + (c - 'a');
            else if (c >= 'A' && c <= 'F') nib = 10 + (c - 'A');
            else break;
            if (++d > 4) return false;
            v = (v << 4) | static_cast<uint32_t>(nib);
            ++p;
        }
        if (!d) return false;
        if (!seen_dc) { if (nh >= 8) return false; head[nh++] = static_cast<uint16_t>(v); }
        else { if (nt >= 8) return false; tail[nt++] = static_cast<uint16_t>(v); }
        if (*p == ':') {
            ++p;
            if (*p == ':') {
                if (seen_dc) return false;
                seen_dc = true;
                ++p;
                if (!*p || (bracket && *p == ']')) break;
            } else if (!*p || (bracket && *p == ']')) {
                return false;
            }
        } else {
            break;
        }
    }
    if (bracket) { if (*p != ']') return false; ++p; }
    if (*p != 0) return false;
    if (!seen_dc && nh != 8) return false;
    if (seen_dc && nh + nt >= 8) return false;

    uint16_t full[8]{};
    for (int i = 0; i < nh; ++i) full[i] = head[i];
    for (int i = 0; i < nt; ++i) full[8 - nt + i] = tail[i];
    for (int i = 0; i < 8; ++i) {
        out.b[i * 2] = static_cast<uint8_t>(full[i] >> 8);
        out.b[i * 2 + 1] = static_cast<uint8_t>(full[i] & 0xFF);
    }
    return true;
}

class Ipv6State {
public:
    static constexpr size_t NDP_CAP = 16;

    struct NdpEntry {
        Ipv6Addr ip{};
        uint8_t  mac[6]{};
        uint64_t expire_us = 0;
        bool     valid = false;
    };

    struct PingReply {
        bool     ready = false;
        Ipv6Addr from{};
        uint16_t id = 0, seq = 0;
        uint8_t  hop_limit = 0;
        uint64_t rtt_us = 0;
    };

    void reset(const uint8_t mac[6]) {
        memcpy(mac_, mac, 6);
        ll_ = ipv6_link_local(mac);
        global_ = Ipv6Addr{};
        router_ = Ipv6Addr{};
        prefix_len_ = 0;
        rs_sent_ = false;
        rx_pkts_ = tx_pkts_ = 0;
        ping_wait_ = false;
        ping_reply_ = PingReply{};
        for (auto& e : ndp_) e = NdpEntry{};
    }

    const Ipv6Addr& link_local() const { return ll_; }
    const Ipv6Addr& global() const { return global_; }
    const Ipv6Addr& router() const { return router_; }
    uint8_t prefix_len() const { return prefix_len_; }
    bool has_global() const { return !global_.is_zero(); }
    uint64_t rx_packets() const { return rx_pkts_; }
    uint64_t tx_packets() const { return tx_pkts_; }

    void ndp_learn(const Ipv6Addr& ip, const uint8_t mac[6], uint64_t now_us) {
        if (ip.is_zero() || (mac[0] & 1)) return;
        NdpEntry* slot = nullptr;
        for (auto& e : ndp_) {
            if (e.valid && e.ip == ip) { slot = &e; break; }
            if (!e.valid && !slot) slot = &e;
        }
        if (!slot) {
            slot = &ndp_[0];
            for (auto& e : ndp_) if (e.expire_us < slot->expire_us) slot = &e;
        }
        slot->ip = ip;
        memcpy(slot->mac, mac, 6);
        slot->expire_us = now_us + 60ULL * 1000000ULL;
        slot->valid = true;
    }

    bool ndp_lookup(const Ipv6Addr& ip, uint8_t mac[6], uint64_t now_us) const {
        if (ip.b[0] == 0xFF) { ipv6_multicast_mac(ip, mac); return true; }
        for (const auto& e : ndp_) {
            if (e.valid && e.ip == ip && now_us <= e.expire_us) {
                memcpy(mac, e.mac, 6);
                return true;
            }
        }
        return false;
    }

    // Constroi quadro Ethernet + IPv6 + ICMPv6. Retorna tamanho total (0 em erro).
    size_t build_icmpv6(uint8_t* frame, size_t cap, const uint8_t dst_mac[6],
                        const Ipv6Addr& src, const Ipv6Addr& dst,
                        const uint8_t* icmp, size_t ilen, uint8_t hop = 255) {
        if (ETH_HDR + IPV6_HDR + ilen > cap || ilen < 4) return 0;
        memcpy(frame, dst_mac, 6);
        memcpy(frame + 6, mac_, 6);
        wr16(frame + 12, ETH_IPV6);
        uint8_t* ip = frame + ETH_HDR;
        ip[0] = 0x60; ip[1] = 0; ip[2] = 0; ip[3] = 0;
        wr16(ip + 4, static_cast<uint16_t>(ilen));
        ip[6] = IPV6_NEXT_ICMPV6;
        ip[7] = hop;
        memcpy(ip + 8, src.b, 16);
        memcpy(ip + 24, dst.b, 16);
        uint8_t* ic = ip + IPV6_HDR;
        memcpy(ic, icmp, ilen);
        ic[2] = 0; ic[3] = 0;
        wr16(ic + 2, ipv6_checksum(src, dst, IPV6_NEXT_ICMPV6, ic, ilen));
        ++tx_pkts_;
        return ETH_HDR + IPV6_HDR + ilen;
    }

    // Router Solicitation (RFC 4861 4.1) com Source Link-Layer Address.
    size_t build_rs(uint8_t* frame, size_t cap) {
        uint8_t icmp[16]{};
        icmp[0] = ICMP6_RS;
        icmp[8] = 1; icmp[9] = 1; // Option: Source Link-Layer Address (type 1, len 1*8)
        memcpy(icmp + 10, mac_, 6);
        Ipv6Addr dst = ipv6_all_routers();
        uint8_t dmac[6];
        ipv6_multicast_mac(dst, dmac);
        rs_sent_ = true;
        return build_icmpv6(frame, cap, dmac, ll_, dst, icmp, sizeof(icmp), 255);
    }

    // Neighbor Solicitation (RFC 4861 4.3).
    size_t build_ns(uint8_t* frame, size_t cap, const Ipv6Addr& target) {
        uint8_t icmp[32]{};
        icmp[0] = ICMP6_NS;
        memcpy(icmp + 8, target.b, 16);
        icmp[24] = 1; icmp[25] = 1;
        memcpy(icmp + 26, mac_, 6);
        Ipv6Addr dst = ipv6_solicited_node(target);
        uint8_t dmac[6];
        ipv6_multicast_mac(dst, dmac);
        return build_icmpv6(frame, cap, dmac, ll_, dst, icmp, sizeof(icmp), 255);
    }

    // Ping ICMPv6 Echo Request.
    size_t build_ping(uint8_t* frame, size_t cap, const Ipv6Addr& dst, uint16_t id, uint16_t seq, uint64_t now_us) {
        uint8_t dmac[6];
        Ipv6Addr next_hop = (dst.b[0] == 0xFE && (dst.b[1] & 0xC0) == 0x80) ? dst : (router_.is_zero() ? dst : router_);
        if (!ndp_lookup(next_hop, dmac, now_us)) return 0;
        const Ipv6Addr& src = (!global_.is_zero() && !(dst.b[0] == 0xFE && (dst.b[1] & 0xC0) == 0x80)) ? global_ : ll_;
        uint8_t icmp[16]{};
        icmp[0] = ICMP6_ECHO_REQ;
        wr16(icmp + 4, id);
        wr16(icmp + 6, seq);
        memcpy(icmp + 8, "GIRAOSv6", 8);
        ping_wait_ = true;
        ping_id_ = id;
        ping_seq_ = seq;
        ping_t0_ = now_us;
        ping_reply_ = PingReply{};
        return build_icmpv6(frame, cap, dmac, src, dst, icmp, sizeof(icmp), 64);
    }

    bool take_ping_reply(PingReply& out) {
        if (!ping_reply_.ready) return false;
        out = ping_reply_;
        ping_reply_.ready = false;
        return true;
    }

    bool rs_sent() const { return rs_sent_; }

    // Processa quadro IPv6 recebido (apos cabecalho Ethernet de 14 bytes).
    // Se gerar resposta (Echo Reply ou Neighbor Advertisement), grava em `reply` e retorna o tamanho.
    size_t on_rx(const uint8_t* eth_src, const uint8_t* pkt, size_t len, uint64_t now_us, uint8_t* reply, size_t rcap) {
        if (len < IPV6_HDR || (pkt[0] >> 4) != 6) return 0;
        uint16_t plen = rd16(pkt + 4);
        if (IPV6_HDR + plen > len) return 0;
        uint8_t nh = pkt[6];
        uint8_t hop = pkt[7];
        Ipv6Addr src, dst;
        memcpy(src.b, pkt + 8, 16);
        memcpy(dst.b, pkt + 24, 16);
        if (!for_us(dst)) return 0;
        ++rx_pkts_;

        if (nh != IPV6_NEXT_ICMPV6 || plen < 8) return 0;
        const uint8_t* ic = pkt + IPV6_HDR;
        if (ipv6_checksum(src, dst, IPV6_NEXT_ICMPV6, ic, plen) != 0) return 0;

        uint8_t type = ic[0];
        uint8_t code = ic[1];
        if (type == ICMP6_ECHO_REQ && code == 0 && plen <= 1440) {
            // Rejeita Echo Request para multicast/nao-especificado ou de origem invalida (anti-amplificacao).
            if (dst.b[0] == 0xFF || dst.is_zero() || src.is_zero() || src.b[0] == 0xFF) return 0;
            uint8_t out_ic[1440];
            memcpy(out_ic, ic, plen);
            out_ic[0] = ICMP6_ECHO_REP;
            const Ipv6Addr& me = (dst == global_ && has_global()) ? global_ : ll_;
            return build_icmpv6(reply, rcap, eth_src, me, src, out_ic, plen, 64);
        }
        if (type == ICMP6_ECHO_REP && code == 0 && ping_wait_ && rd16(ic + 4) == ping_id_ && rd16(ic + 6) == ping_seq_) {
            ping_wait_ = false;
            ping_reply_.ready = true;
            ping_reply_.from = src;
            ping_reply_.id = ping_id_;
            ping_reply_.seq = ping_seq_;
            ping_reply_.hop_limit = hop;
            ping_reply_.rtt_us = now_us >= ping_t0_ ? now_us - ping_t0_ : 0;
            return 0;
        }
        if (type == ICMP6_NS && code == 0 && plen >= 24 && hop == 255) {
            Ipv6Addr target;
            memcpy(target.b, ic + 8, 16);
            if (!src.is_zero() && src.b[0] != 0xFF) {
                const uint8_t* slla = find_ndp_opt(ic + 24, plen - 24, 1);
                ndp_learn(src, slla ? slla : eth_src, now_us);
            }
            if (target == ll_ || (has_global() && target == global_)) {
                // Responde com Neighbor Advertisement (S=1, O=1) + Target Link-Layer Address
                uint8_t na[32]{};
                na[0] = ICMP6_NA;
                na[4] = 0x60; // Solicited + Override
                memcpy(na + 8, target.b, 16);
                na[24] = 2; na[25] = 1; // Option: Target Link-Layer Address
                memcpy(na + 26, mac_, 6);
                Ipv6Addr rep_dst = src.is_zero() ? ipv6_all_nodes() : src;
                uint8_t dmac[6];
                if (src.is_zero()) ipv6_multicast_mac(rep_dst, dmac);
                else memcpy(dmac, eth_src, 6);
                return build_icmpv6(reply, rcap, dmac, target, rep_dst, na, sizeof(na), 255);
            }
        }
        if (type == ICMP6_NA && code == 0 && plen >= 24 && hop == 255) {
            Ipv6Addr target;
            memcpy(target.b, ic + 8, 16);
            const uint8_t na_flags = ic[4];
            const bool solicited = (na_flags & 0x40u) != 0;
            if (!target.is_zero() && target.b[0] != 0xFF) {
                // [GIRA-37] Ignora NA nao solicitado tentando sobrescrever entrada NDP ja valida (anti-spoofing)
                uint8_t existing_mac[6]{};
                const bool known = ndp_lookup(target, existing_mac, now_us);
                if (solicited || !known) {
                    const uint8_t* tlla = find_ndp_opt(ic + 24, plen - 24, 2);
                    ndp_learn(target, tlla ? tlla : eth_src, now_us);
                }
            }
        }
        if (type == ICMP6_RA && code == 0 && plen >= 16 && hop == 255) {
            // [GIRA-37] Permite desabilitar SLAAC/RA em redes nao confiaveis
            if (!accept_ra_) return 0;
            // RFC 4861 6.1.2: origem de Router Advertisement DEVE ser link-local (fe80::/10).
            if (src.b[0] != 0xFE || (src.b[1] & 0xC0) != 0x80) return 0;
            router_ = src;
            const uint8_t* slla = find_ndp_opt(ic + 16, plen - 16, 1);
            ndp_learn(src, slla ? slla : eth_src, now_us);
            // Procura opcao Prefix Information (tipo 3, tamanho 4*8 = 32 bytes) com flag A (0x40), /64 e prefixo valido
            size_t off = 16;
            while (off + 2 <= plen) {
                uint8_t ot = ic[off], ol = ic[off + 1];
                if (ol == 0 || off + static_cast<size_t>(ol) * 8 > plen) break;
                if (ot == 3 && ol == 4 && ic[off + 2] == 64 && (ic[off + 3] & 0x40u)) {
                    uint32_t valid_lt = static_cast<uint32_t>(ic[off + 4]) << 24 | static_cast<uint32_t>(ic[off + 5]) << 16 |
                                        static_cast<uint32_t>(ic[off + 6]) << 8  | static_cast<uint32_t>(ic[off + 7]);
                    const uint8_t* pfx = ic + off + 16;
                    bool all_zero = true;
                    for (int k = 0; k < 8; ++k) if (pfx[k] != 0) all_zero = false;
                    bool bad_pfx = all_zero || pfx[0] == 0xFF || (pfx[0] == 0xFE && (pfx[1] & 0xC0) == 0x80);
                    if (valid_lt > 0 && !bad_pfx) {
                        Ipv6Addr g = ll_;
                        memcpy(g.b, pfx, 8);
                        global_ = g;
                        prefix_len_ = 64;
                        break;
                    }
                }
                off += static_cast<size_t>(ol) * 8;
            }
        }
        return 0;
    }

private:
    bool for_us(const Ipv6Addr& dst) const {
        if (dst == ll_) return true;
        if (has_global() && dst == global_) return true;
        if (dst == ipv6_all_nodes()) return true;
        if (dst == ipv6_solicited_node(ll_)) return true;
        if (has_global() && dst == ipv6_solicited_node(global_)) return true;
        return false;
    }

    static const uint8_t* find_ndp_opt(const uint8_t* o, size_t len, uint8_t want) {
        size_t p = 0;
        while (p + 2 <= len) {
            uint8_t t = o[p], l = o[p + 1];
            if (l == 0 || p + static_cast<size_t>(l) * 8 > len) break;
            if (t == want && l >= 1 && p + 8 <= len) return o + p + 2;
            p += static_cast<size_t>(l) * 8;
        }
        return nullptr;
    }

    uint8_t   mac_[6]{};
    Ipv6Addr  ll_{};
    Ipv6Addr  global_{};
    Ipv6Addr  router_{};
    uint8_t   prefix_len_ = 0;
    bool      rs_sent_ = false;
    bool      accept_ra_ = true;
public:
    void set_accept_ra(bool on) { accept_ra_ = on; }
    bool accept_ra() const { return accept_ra_; }
private:
    uint64_t  rx_pkts_ = 0, tx_pkts_ = 0;
    NdpEntry  ndp_[NDP_CAP]{};
    bool      ping_wait_ = false;
    uint16_t  ping_id_ = 0, ping_seq_ = 0;
    uint64_t  ping_t0_ = 0;
    PingReply ping_reply_{};
};

} // namespace net

