#pragma once
// DHCP (RFC 2131/2132): montagem das mensagens do cliente e leitura
// defensiva das respostas do servidor. A maquina de estados fica em net.hpp.
#include "proto.hpp"

namespace net::dhcp {

constexpr uint16_t SERVER_PORT = 67, CLIENT_PORT = 68;
constexpr uint32_t MAGIC = 0x63825363;
constexpr size_t   FIXED = 236;          // cabecalho BOOTP ate o fim de 'file'
constexpr size_t   MIN_MSG = 300;        // alguns servidores exigem o minimo do BOOTP

enum MsgType : uint8_t { DISCOVER = 1, OFFER = 2, REQUEST = 3, DECLINE = 4, ACK = 5, NAK = 6, RELEASE = 7, INFORM = 8 };

enum Opt : uint8_t {
    OPT_PAD = 0, OPT_MASK = 1, OPT_ROUTER = 3, OPT_DNS = 6, OPT_HOSTNAME = 12, OPT_REQ_IP = 50, OPT_LEASE = 51,
    OPT_MSG_TYPE = 53, OPT_SERVER_ID = 54, OPT_PARAMS = 55, OPT_MAX_SIZE = 57, OPT_T1 = 58, OPT_T2 = 59,
    OPT_CLIENT_ID = 61, OPT_END = 255
};

struct Reply {
    uint8_t  type = 0;
    uint32_t xid = 0;
    uint32_t yiaddr = 0;
    uint32_t mask = 0, router = 0, dns = 0, server_id = 0;
    uint32_t lease = 0, t1 = 0, t2 = 0;
    bool     has_mask = false, has_lease = false;
};

// Le uma mensagem BOOTREPLY destinada ao `mac`. false = malformada ou alheia.
inline bool parse(const uint8_t* p, size_t n, const uint8_t* mac, Reply& r) {
    if (n < FIXED + 4) return false;
    if (p[0] != 2 || p[1] != 1 || p[2] != 6) return false;          // BOOTREPLY, Ethernet, hlen 6
    if (rd32(p + FIXED) != MAGIC) return false;
    if (memcmp(p + 28, mac, 6) != 0) return false;                  // chaddr de outro cliente
    r = Reply{};
    r.xid = rd32(p + 4);
    r.yiaddr = rd32(p + 16);
    size_t i = FIXED + 4;
    bool ended = false;
    while (i < n) {
        uint8_t code = p[i];
        if (code == OPT_PAD) { ++i; continue; }
        if (code == OPT_END) { ended = true; break; }
        if (i + 1 >= n) return false;
        size_t len = p[i + 1];
        const uint8_t* v = p + i + 2;
        if (i + 2 + len > n) return false;
        auto u32 = [&](uint32_t& dst) { if (len >= 4) dst = rd32(v); };
        switch (code) {
            case OPT_MSG_TYPE:  if (len != 1) return false; r.type = v[0]; break;
            case OPT_MASK:      if (len != 4) return false; r.mask = rd32(v); r.has_mask = true; break;
            case OPT_ROUTER:    if (len < 4 || len % 4) return false; u32(r.router); break;
            case OPT_DNS:       if (len < 4 || len % 4) return false; u32(r.dns); break;
            case OPT_SERVER_ID: if (len != 4) return false; r.server_id = rd32(v); break;
            case OPT_LEASE:     if (len != 4) return false; r.lease = rd32(v); r.has_lease = true; break;
            case OPT_T1:        if (len != 4) return false; r.t1 = rd32(v); break;
            case OPT_T2:        if (len != 4) return false; r.t2 = rd32(v); break;
            default: break;
        }
        i += 2 + len;
    }
    return ended && (r.type == OFFER || r.type == ACK || r.type == NAK);
}

// Monta uma mensagem do cliente. `ciaddr` != 0 em renovacao (RFC 2131 4.3.2).
inline size_t build(uint8_t* p, size_t cap, uint8_t type, uint32_t xid, const uint8_t* mac, uint16_t secs,
                    uint32_t ciaddr, uint32_t req_ip, uint32_t server_id, bool broadcast) {
    if (cap < MIN_MSG) return 0;
    memset(p, 0, MIN_MSG);
    p[0] = 1; p[1] = 1; p[2] = 6;               // BOOTREQUEST, Ethernet, hlen
    wr32(p + 4, xid);
    wr16(p + 8, secs);
    wr16(p + 10, broadcast ? 0x8000 : 0);
    wr32(p + 12, ciaddr);
    memcpy(p + 28, mac, 6);
    wr32(p + FIXED, MAGIC);
    size_t i = FIXED + 4;
    auto opt = [&](uint8_t code, const uint8_t* v, uint8_t len) { p[i] = code; p[i + 1] = len; memcpy(p + i + 2, v, len); i += 2u + len; };
    uint8_t t = type;
    opt(OPT_MSG_TYPE, &t, 1);
    uint8_t cid[7] = {1, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]};
    opt(OPT_CLIENT_ID, cid, 7);
    uint8_t mx[2]; wr16(mx, 1500);
    opt(OPT_MAX_SIZE, mx, 2);
    uint8_t b[4];
    if (req_ip)    { wr32(b, req_ip); opt(OPT_REQ_IP, b, 4); }
    if (server_id) { wr32(b, server_id); opt(OPT_SERVER_ID, b, 4); }
    if (type == DISCOVER || type == REQUEST) {
        static constexpr uint8_t params[] = {OPT_MASK, OPT_ROUTER, OPT_DNS, 15 /*dominio*/, OPT_LEASE, OPT_T1, OPT_T2};
        opt(OPT_PARAMS, params, sizeof(params));
        static constexpr uint8_t host[] = {'g', 'i', 'r', 'a', 'o', 's'};
        opt(OPT_HOSTNAME, host, sizeof(host));
    }
    p[i++] = OPT_END;
    return i < MIN_MSG ? MIN_MSG : i;
}

} // namespace net::dhcp

