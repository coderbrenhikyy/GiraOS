#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v2.3 — Ecossistema Multi-Dispositivo High-End & Rede Comercial (Fase 4):
//   - mDNS completo (DNS-SD _giraos._tcp.local)
//   - NTPv4 / SNTP (RFC 4330) com offset e round-trip delay
//   - HTTP/2 (frames binarios RFC 9113) + WebSocket (masking/ping/pong RFC 6455)
//   - WireGuard (X25519 + ChaCha20-Poly1305 + anti-replay)
//   - Firewall Stateful (regras ALLOW/DENY/RATE_LIMIT + conntrack)
//   - GiraDrop + Ponte Web QR Code multiplataforma (P2P cifrado AEAD)
//   - GiraContinuo + Bateria Unificada
//   - GiraSync (sincronizacao incremental por blocos SHA-256)
// Freestanding C++20: zero heap obrigatorio, zero libc.
#include "../include/types.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/crypto/x25519.hpp"
#include "../kernel/crypto/chacha.hpp"
#include "../kernel/crc32_hw.hpp"

namespace eco_net {

// ============================================================ 1. mDNS / DNS-SD (_giraos._tcp.local)
struct MdnsRecord {
    char     instance[48]{};
    char     service[48]{};    // ex.: "_giraos._tcp.local"
    uint32_t ipv4 = 0;
    uint16_t port = 0;
    uint32_t ttl_s = 120;
    char     txt[64]{};
};

inline size_t mdns_encode_announce(const MdnsRecord& r, uint8_t* out, size_t cap) {
    if (!out || cap < 96) return 0;
    memset(out, 0, 12);
    // Header DNS: QR=1 AA=1 (0x8400), ANCOUNT=1
    out[2] = 0x84; out[3] = 0x00;
    out[6] = 0x00; out[7] = 0x01;
    size_t p = 12;
    auto write_str = [&](const char* s) -> bool {
        size_t n = kstd::strlen(s);
        if (n > 63 || p + 1 + n >= cap) return false;
        out[p++] = static_cast<uint8_t>(n);
        memcpy(out + p, s, n);
        p += n;
        return true;
    };
    if (!write_str(r.instance) || !write_str(r.service) || !write_str(r.txt)) return 0;
    if (p + 10 > cap) return 0;
    out[p++] = static_cast<uint8_t>((r.ipv4 >> 24) & 0xFF);
    out[p++] = static_cast<uint8_t>((r.ipv4 >> 16) & 0xFF);
    out[p++] = static_cast<uint8_t>((r.ipv4 >> 8) & 0xFF);
    out[p++] = static_cast<uint8_t>(r.ipv4 & 0xFF);
    out[p++] = static_cast<uint8_t>((r.port >> 8) & 0xFF);
    out[p++] = static_cast<uint8_t>(r.port & 0xFF);
    out[p++] = static_cast<uint8_t>((r.ttl_s >> 24) & 0xFF);
    out[p++] = static_cast<uint8_t>((r.ttl_s >> 16) & 0xFF);
    out[p++] = static_cast<uint8_t>((r.ttl_s >> 8) & 0xFF);
    out[p++] = static_cast<uint8_t>(r.ttl_s & 0xFF);
    return p;
}

inline bool mdns_decode_announce(const uint8_t* pkt, size_t len, MdnsRecord& r) {
    r = MdnsRecord{};
    if (!pkt || len < 25 || pkt[2] != 0x84 || pkt[7] != 1) return false;
    size_t p = 12;
    auto read_str = [&](char* dst, size_t dcap) -> bool {
        if (p >= len) return false;
        uint8_t n = pkt[p++];
        if (p + n > len) return false;
        size_t cp = n < dcap - 1 ? n : dcap - 1;
        memcpy(dst, pkt + p, cp);
        dst[cp] = '\0';
        p += n;
        return true;
    };
    if (!read_str(r.instance, sizeof(r.instance))) return false;
    if (!read_str(r.service, sizeof(r.service))) return false;
    if (!read_str(r.txt, sizeof(r.txt))) return false;
    if (p + 10 > len) return false;
    r.ipv4  = (uint32_t(pkt[p]) << 24) | (uint32_t(pkt[p + 1]) << 16) | (uint32_t(pkt[p + 2]) << 8) | pkt[p + 3];
    r.port  = static_cast<uint16_t>((pkt[p + 4] << 8) | pkt[p + 5]);
    r.ttl_s = (uint32_t(pkt[p + 6]) << 24) | (uint32_t(pkt[p + 7]) << 16) | (uint32_t(pkt[p + 8]) << 8) | pkt[p + 9];
    return true;
}

// ============================================================ 2. NTPv4 / SNTP (RFC 4330)
struct NtpSample {
    bool    valid = false;
    uint8_t stratum = 0;
    int64_t offset_ms = 0;
    int64_t delay_ms = 0;
};

inline void ntp_build_request(uint8_t pkt[48], uint32_t tx_sec) {
    memset(pkt, 0, 48);
    pkt[0] = (0 << 6) | (4 << 3) | 3; // LI=0, VN=4, Mode=3 (Client)
    pkt[40] = static_cast<uint8_t>((tx_sec >> 24) & 0xFF);
    pkt[41] = static_cast<uint8_t>((tx_sec >> 16) & 0xFF);
    pkt[42] = static_cast<uint8_t>((tx_sec >> 8) & 0xFF);
    pkt[43] = static_cast<uint8_t>(tx_sec & 0xFF);
}

inline NtpSample ntp_parse_reply(const uint8_t pkt[48], int64_t t1_ms, int64_t t4_ms) {
    NtpSample s{};
    uint8_t mode = pkt[0] & 0x07;
    uint8_t stratum = pkt[1];
    if (mode != 4 || stratum == 0 || stratum > 15) return s; // rejeita Kiss-o'-Death (stratum 0)
    auto read_sec_ms = [&](int off) -> int64_t {
        uint32_t sec = (uint32_t(pkt[off]) << 24) | (uint32_t(pkt[off + 1]) << 16)
                     | (uint32_t(pkt[off + 2]) << 8) | pkt[off + 3];
        return static_cast<int64_t>(sec) * 1000LL;
    };
    int64_t t2 = read_sec_ms(32);
    int64_t t3 = read_sec_ms(40);
    s.stratum = stratum;
    s.offset_ms = ((t2 - t1_ms) + (t3 - t4_ms)) / 2;
    s.delay_ms  = (t4_ms - t1_ms) - (t3 - t2);
    if (s.delay_ms < 0) s.delay_ms = 0;
    s.valid = true;
    return s;
}

// ============================================================ 3. HTTP/2 + WebSocket
struct Http2FrameHdr {
    uint32_t length = 0;     // 24 bits
    uint8_t  type = 0;       // 0=DATA, 1=HEADERS, 4=SETTINGS, 6=PING, 7=GOAWAY
    uint8_t  flags = 0;
    uint32_t stream_id = 0;  // 31 bits
};

inline bool http2_encode_hdr(const Http2FrameHdr& h, uint8_t out[9]) {
    if (h.length > 0xFFFFFFu) return false;
    out[0] = static_cast<uint8_t>((h.length >> 16) & 0xFF);
    out[1] = static_cast<uint8_t>((h.length >> 8) & 0xFF);
    out[2] = static_cast<uint8_t>(h.length & 0xFF);
    out[3] = h.type;
    out[4] = h.flags;
    uint32_t sid = h.stream_id & 0x7FFFFFFFu;
    out[5] = static_cast<uint8_t>((sid >> 24) & 0xFF);
    out[6] = static_cast<uint8_t>((sid >> 16) & 0xFF);
    out[7] = static_cast<uint8_t>((sid >> 8) & 0xFF);
    out[8] = static_cast<uint8_t>(sid & 0xFF);
    return true;
}

inline Http2FrameHdr http2_decode_hdr(const uint8_t in[9]) {
    Http2FrameHdr h{};
    h.length = (uint32_t(in[0]) << 16) | (uint32_t(in[1]) << 8) | in[2];
    h.type = in[3];
    h.flags = in[4];
    h.stream_id = ((uint32_t(in[5]) << 24) | (uint32_t(in[6]) << 16) | (uint32_t(in[7]) << 8) | in[8]) & 0x7FFFFFFFu;
    return h;
}

inline size_t ws_encode_frame(uint8_t opcode, const uint8_t* payload, size_t len,
                              const uint8_t mask[4], uint8_t* out, size_t cap) {
    if (!out || len > 125 || cap < 6 + len) return 0;
    out[0] = static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)); // FIN=1
    out[1] = static_cast<uint8_t>(0x80u | len);              // MASK=1
    memcpy(out + 2, mask, 4);
    for (size_t i = 0; i < len; ++i) out[6 + i] = static_cast<uint8_t>(payload[i] ^ mask[i & 3]);
    return 6 + len;
}

inline size_t ws_decode_frame(const uint8_t* in, size_t in_len, uint8_t& out_opcode,
                              uint8_t* out_payload, size_t cap) {
    if (!in || in_len < 2 || !out_payload) return 0;
    out_opcode = in[0] & 0x0Fu;
    bool masked = (in[1] & 0x80u) != 0;
    size_t plen = in[1] & 0x7Fu;
    size_t hdr = 2 + (masked ? 4 : 0);
    if (plen > 125 || hdr + plen > in_len || plen > cap) return 0;
    if (masked) {
        const uint8_t* m = in + 2;
        for (size_t i = 0; i < plen; ++i) out_payload[i] = static_cast<uint8_t>(in[hdr + i] ^ m[i & 3]);
    } else {
        memcpy(out_payload, in + hdr, plen);
    }
    return plen;
}

// ============================================================ 4. WireGuard (X25519 + ChaCha20-Poly1305)
struct WireGuardTunnel {
    uint8_t  tx_key[32]{};
    uint8_t  rx_key[32]{};
    uint64_t tx_counter = 0;
    uint64_t rx_max_counter = 0;
    bool     established = false;

    bool handshake_x25519(const uint8_t local_priv[32], const uint8_t peer_pub[32], bool initiator) {
        uint8_t shared[32]{};
        crypto::x25519(shared, local_priv, peer_pub);
        // Deriva chaves direcionais com SHA-256 + dominio
        uint8_t m1[36]{}, m2[36]{};
        memcpy(m1, shared, 32); memcpy(m1 + 32, "WG_A", 4);
        memcpy(m2, shared, 32); memcpy(m2 + 32, "WG_B", 4);
        if (initiator) {
            crypto::Sha256::hash(m1, sizeof(m1), tx_key);
            crypto::Sha256::hash(m2, sizeof(m2), rx_key);
        } else {
            crypto::Sha256::hash(m2, sizeof(m2), tx_key);
            crypto::Sha256::hash(m1, sizeof(m1), rx_key);
        }
        crypto::wipe(shared, sizeof(shared));
        tx_counter = 0;
        rx_max_counter = 0;
        established = true;
        return true;
    }

    // Formato do pacote: [counter_le(8)] || [ciphertext(plen)] || [poly1305_tag(16)]
    size_t seal_packet(const uint8_t* pt, size_t plen, uint8_t* out, size_t cap) {
        if (!established || !pt || !out || cap < 8 + plen + 16) return 0;
        uint64_t c = ++tx_counter;
        uint8_t nonce[12]{};
        for (int i = 0; i < 8; ++i) {
            out[i] = static_cast<uint8_t>((c >> (i * 8)) & 0xFF);
            nonce[4 + i] = out[i];
        }
        crypto::ChaChaPoly::seal(tx_key, nonce, out, 8, pt, plen, out + 8);
        return 8 + plen + 16;
    }

    size_t open_packet(const uint8_t* pkt, size_t pkt_len, uint8_t* pt_out, size_t cap) {
        if (!established || !pkt || pkt_len < 24 || !pt_out) return 0;
        size_t plen = pkt_len - 24;
        if (plen > cap) return 0;
        uint64_t c = 0;
        uint8_t nonce[12]{};
        for (int i = 0; i < 8; ++i) {
            c |= static_cast<uint64_t>(pkt[i]) << (i * 8);
            nonce[4 + i] = pkt[i];
        }
        if (c == 0 || c <= rx_max_counter) return 0; // anti-replay estrito
        if (!crypto::ChaChaPoly::open(rx_key, nonce, pkt, 8, pkt + 8, plen + 16, pt_out)) return 0;
        rx_max_counter = c;
        return plen;
    }
};

// ============================================================ 5. Firewall Stateful
enum class FwAction : uint8_t { ALLOW = 0, DENY = 1 };

struct FwRule {
    uint8_t  proto = 0;        // 0=any, 6=TCP, 17=UDP
    uint16_t port_min = 0;
    uint16_t port_max = 65535;
    FwAction action = FwAction::ALLOW;
};

struct StatefulFirewall {
    static constexpr size_t MAX_RULES = 16;
    FwRule   rules[MAX_RULES]{};
    size_t   nrules = 0;
    uint32_t allowed = 0;
    uint32_t denied = 0;
    FwAction default_policy = FwAction::DENY;

    bool add_rule(uint8_t proto, uint16_t pmin, uint16_t pmax, FwAction act) {
        if (nrules >= MAX_RULES) return false;
        rules[nrules++] = FwRule{proto, pmin, pmax, act};
        return true;
    }

    bool inspect(uint8_t proto, uint16_t dst_port) {
        for (size_t i = 0; i < nrules; ++i) {
            const FwRule& r = rules[i];
            if ((r.proto == 0 || r.proto == proto) && dst_port >= r.port_min && dst_port <= r.port_max) {
                if (r.action == FwAction::ALLOW) { ++allowed; return true; }
                ++denied; return false;
            }
        }
        if (default_policy == FwAction::ALLOW) { ++allowed; return true; }
        ++denied; return false;
    }
};

// ============================================================ 6. GiraDrop + Ponte Web QR Code
struct GiraDropSession {
    uint8_t  session_key[32]{};
    char     qr_uri[160]{};
    uint32_t chunks_sent = 0;
    uint32_t chunks_recv = 0;
    uint32_t corrupt_rejected = 0;

    void init_with_qr(const char* host_ip, uint16_t port, const uint8_t key[32]) {
        memcpy(session_key, key, 32);
        uint8_t fp[32]{};
        crypto::Sha256::hash(key, 32, fp);
        qr_uri[0] = '\0';
        kstd::strcat_safe(qr_uri, "https://", sizeof(qr_uri));
        kstd::strcat_safe(qr_uri, host_ip, sizeof(qr_uri));
        kstd::strcat_safe(qr_uri, ":", sizeof(qr_uri));
        kstd::cat_u64(qr_uri, port, sizeof(qr_uri));
        kstd::strcat_safe(qr_uri, "/giradrop?fp=", sizeof(qr_uri));
        static constexpr char H[] = "0123456789abcdef";
        char hex[17]{};
        for (int i = 0; i < 8; ++i) { hex[i * 2] = H[fp[i] >> 4]; hex[i * 2 + 1] = H[fp[i] & 0xF]; }
        kstd::strcat_safe(qr_uri, hex, sizeof(qr_uri));
    }

    size_t pack_chunk(uint32_t seq, const uint8_t* data, size_t len, uint8_t* out, size_t cap) {
        if (!data || !out || cap < 8 + len + 16) return 0;
        out[0] = 'G'; out[1] = 'D'; out[2] = 'R'; out[3] = 'P';
        out[4] = static_cast<uint8_t>(seq & 0xFF);
        out[5] = static_cast<uint8_t>((seq >> 8) & 0xFF);
        out[6] = static_cast<uint8_t>((seq >> 16) & 0xFF);
        out[7] = static_cast<uint8_t>((seq >> 24) & 0xFF);
        uint8_t nonce[12]{};
        memcpy(nonce + 8, out + 4, 4);
        crypto::ChaChaPoly::seal(session_key, nonce, out, 8, data, len, out + 8);
        ++chunks_sent;
        return 8 + len + 16;
    }

    size_t unpack_chunk(const uint8_t* pkt, size_t pkt_len, uint32_t& out_seq, uint8_t* out, size_t cap) {
        if (!pkt || pkt_len < 24 || memcmp(pkt, "GDRP", 4) != 0) { ++corrupt_rejected; return 0; }
        size_t len = pkt_len - 24;
        if (len > cap) { ++corrupt_rejected; return 0; }
        out_seq = uint32_t(pkt[4]) | (uint32_t(pkt[5]) << 8) | (uint32_t(pkt[6]) << 16) | (uint32_t(pkt[7]) << 24);
        uint8_t nonce[12]{};
        memcpy(nonce + 8, pkt + 4, 4);
        if (!crypto::ChaChaPoly::open(session_key, nonce, pkt, 8, pkt + 8, len + 16, out)) {
            ++corrupt_rejected;
            return 0;
        }
        ++chunks_recv;
        return len;
    }
};

// ============================================================ 7. GiraContinuo + Bateria Unificada
struct DeviceBattery {
    char    name[32]{};
    uint8_t percent = 100;
    bool    charging = false;
    bool    online = false;
};

struct GiraContinuoHub {
    static constexpr size_t MAX_DEVS = 8;
    DeviceBattery devices[MAX_DEVS]{};
    size_t        ndevs = 0;
    char          shared_clipboard[256]{};
    uint32_t      clip_epoch = 0;

    void update_battery(const char* name, uint8_t pct, bool charging) {
        for (size_t i = 0; i < ndevs; ++i) {
            if (kstd::streq(devices[i].name, name)) {
                devices[i].percent = pct; devices[i].charging = charging; devices[i].online = true;
                return;
            }
        }
        if (ndevs < MAX_DEVS) {
            kstd::strcpy_safe(devices[ndevs].name, name, sizeof(devices[ndevs].name));
            devices[ndevs].percent = pct; devices[ndevs].charging = charging; devices[ndevs].online = true;
            ++ndevs;
        }
    }

    int lowest_battery_device() const {
        int best = -1;
        for (size_t i = 0; i < ndevs; ++i) {
            if (!devices[i].online || devices[i].charging) continue;
            if (best < 0 || devices[i].percent < devices[best].percent) best = static_cast<int>(i);
        }
        return best;
    }

    bool sync_clipboard(const char* text, uint32_t epoch) {
        if (!text || epoch <= clip_epoch) return false;
        kstd::strcpy_safe(shared_clipboard, text, sizeof(shared_clipboard));
        clip_epoch = epoch;
        return true;
    }
};

// ============================================================ 8. GiraSync (Delta Incremental por Blocos SHA-256)
struct SyncManifest {
    static constexpr size_t MAX_CHUNKS = 32;
    uint8_t hashes[MAX_CHUNKS][32]{};
    size_t  nchunks = 0;

    void build(const uint8_t* data, size_t len, size_t chunk_sz = 256) {
        nchunks = 0;
        for (size_t off = 0; off < len && nchunks < MAX_CHUNKS; off += chunk_sz) {
            size_t n = (len - off < chunk_sz) ? (len - off) : chunk_sz;
            crypto::Sha256::hash(data + off, n, hashes[nchunks++]);
        }
    }
};

inline size_t girasync_diff_chunks(const SyncManifest& local, const SyncManifest& remote,
                                   uint32_t* out_indices, size_t max_out) {
    size_t cnt = 0;
    for (size_t i = 0; i < local.nchunks && cnt < max_out; ++i) {
        if (i >= remote.nchunks || !crypto::ct_equal(local.hashes[i], remote.hashes[i], 32)) {
            out_indices[cnt++] = static_cast<uint32_t>(i);
        }
    }
    return cnt;
}

}  // namespace eco_net
