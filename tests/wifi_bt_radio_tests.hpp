#ifndef WIFI_BT_RADIO_TESTS_HPP
#define WIFI_BT_RADIO_TESTS_HPP
// GiraOS Elite v4.4 — Testes do radio Wi-Fi QCA9565 (frente Wi-Fi/Bluetooth).
//
// O que e testado aqui (host only, sem hardware fisico nem QEMU):
//   - varredura passiva: so entram na lista redes cujos beacons/probe
//     responses o radio realmente ouviu (nunca rede inventada);
//   - associacao + 4-Way Handshake WPA2-PSK real (wpa2::FourWayHandshake)
//     contra um AP simulado que verifica o MIC da Msg 2 e da Msg 4;
//   - senha errada falha com WRONG_PASSWORD e sem vazar a senha no erro;
//   - rede aberta (OK_OPEN), rede oculta (probe dirigido), WPA3 recusado;
//   - DHCP de verdade sobre o link Wi-Fi (DISCOVER/OFFER/REQUEST/ACK com
//     CCMP/GTK nos dois sentidos) pelo cliente DHCP minimo do proprio
//     driver (dhcp_poll, com as primitivas net::dhcp::build/parse); o
//     driver NAO inclui net::Stack (ver o comentario em
//     net/wifi_qca95xx_pcie.hpp sobre o cliente DHCP minimo).
//   - CCMP adulterado (MIC ou replay) e descartado antes da pilha;
//   - redes salvas em RAM + reconnect_auto + modo aviao + radio on/off.
//
// O AP simulado (FakeAp) implementa wifi_qca95xx::RadioTransport e age
// como um AP 802.11 de verdade no que importa para estes testes: responde
// Authentication/Association/Probe, verifica MIC de M2/M4 com a PTK
// derivada da senha CORRETA, envia M1/M3 (GTK com AES Key Wrap) e atende
// DHCP. Nao ha RF real: os quadros trafegam pelo transporte em memoria.
//
// Compilacao standalone (sem Makefile):
//   g++ -std=c++20 -fsanitize=address,undefined -Wall -Wextra -Werror -I.
//       -x c++ tests/wifi_bt_radio_tests.hpp -o /tmp/wifi_bt_radio_tests
//       && /tmp/wifi_bt_radio_tests

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "net/wifi_qca95xx_pcie.hpp"
#include "net/wifi_ath9k_htc.hpp"
#include "net/wifi_saved.hpp"
#include "net/wpa2.hpp"
#include "net/dhcp.hpp"
#include "net/proto.hpp"

// Stubs de HAL para o host (mesmo padrao de tests/entropy_policy_test.cpp):
// sem RNG de hardware (como qemu64 sem virtio-rng) e ticks deterministicos.
namespace hal {
inline size_t entropy(uint8_t*, size_t) { return 0; }
inline uint64_t read_ticks() {
    static uint64_t t = 1000;
    t += 137;
    return t;
}
} // namespace hal

namespace wifi_radio_tests {

int g_run = 0, g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    ++g_run; \
    if (cond) { ++g_pass; std::printf("[ok] %s\n", msg); } \
    else { ++g_fail; std::printf("[FALHOU] %s\n", msg); } \
} while (0)

// ------------------------------------------------------------------ MMIO/RNG
struct MockMmio {
    uint32_t irq_enable = 0xFFFFFFFFu;
    uint32_t writes = 0;
    static uint32_t rd(void*, uint32_t) { return 0; }
    static void wr(void* ctx, uint32_t reg, uint32_t val) {
        auto* m = static_cast<MockMmio*>(ctx);
        ++m->writes;
        if (reg == wifi_qca95xx::REG_IRQ_ENABLE) m->irq_enable = val;
    }
};

struct TestRng {
    // RNG deterministico de teste: devolve true (a fonte real devolve false
    // quando falha, e o driver recusa em vez de usar zeros).
    static bool fill(void*, uint8_t* buf, size_t len) {
        for (size_t i = 0; i < len; ++i) buf[i] = static_cast<uint8_t>(0xA0u + ((i * 7u) & 0xFFu));
        return true;
    }
};

// RNG que devolve zeros (falha silenciosa da fonte, se nao fosse o bool).
struct ZeroRng {
    static bool fill(void*, uint8_t* buf, size_t len) {
        for (size_t i = 0; i < len; ++i) buf[i] = 0;
        return true;
    }
};

// RNG que falha de verdade.
struct FailingRng {
    static bool fill(void*, uint8_t*, size_t) { return false; }
};

// RNG com contador: cada byte devolve o contador (para provar que o XID do
// DHCP vem do RNG e muda a cada transacao).
struct CountingRng {
    uint32_t next = 0;
    static bool fill(void* ctx, uint8_t* buf, size_t len) {
        auto* self = static_cast<CountingRng*>(ctx);
        for (size_t i = 0; i < len; ++i) buf[i] = static_cast<uint8_t>((self->next++) & 0xFFu);
        return true;
    }
};

// ------------------------------------------------------------------ beacons
// sec: 0 = aberta, 1 = WPA2-PSK, 2 = WPA3-SAE (so SAE), 3 = WPA legado.
inline size_t build_beacon(uint8_t* out, size_t cap, const char* ssid, const uint8_t bssid[6],
                           uint8_t channel, int sec) {
    const size_t slen = std::strlen(ssid);
    if (slen > 32 || cap < 60 + slen) return 0;
    out[0] = 0x80; out[1] = 0x00; // mgmt, beacon
    out[2] = 0x00; out[3] = 0x00;
    std::memset(out + 4, 0xFF, 6); // addr1 = broadcast
    std::memcpy(out + 10, bssid, 6);
    std::memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    std::memset(out + 24, 0, 8);  // timestamp
    out[32] = 0x64; out[33] = 0x00; // beacon interval 100 TU
    out[34] = 0x01; out[35] = 0x00; // caps: ESS
    size_t o = 36;
    out[o++] = 0x00; out[o++] = static_cast<uint8_t>(slen); // SSID IE
    std::memcpy(out + o, ssid, slen); o += slen;
    out[o++] = 0x03; out[o++] = 0x01; out[o++] = channel; // DS Parameter Set
    if (sec == 1 || sec == 2) {
        // RSN IE (20 bytes): v1, grupo CCMP, 1x pairwise CCMP, 1x AKM PSK(02)/SAE(08).
        out[o++] = 48; out[o++] = 20;
        out[o++] = 0x01; out[o++] = 0x00;
        out[o++] = 0x00; out[o++] = 0x0F; out[o++] = 0xAC; out[o++] = 0x04;
        out[o++] = 0x01; out[o++] = 0x00;
        out[o++] = 0x00; out[o++] = 0x0F; out[o++] = 0xAC; out[o++] = 0x04;
        out[o++] = 0x01; out[o++] = 0x00;
        out[o++] = 0x00; out[o++] = 0x0F; out[o++] = 0xAC;
        out[o++] = (sec == 1) ? 0x02 : 0x08;
        out[o++] = 0x00; out[o++] = 0x00; // RSN Capabilities (2 bytes: total do IE = 20)
    } else if (sec == 3) {
        out[o++] = 221; out[o++] = 6; // WPA legado (OUI Microsoft, tipo 1)
        out[o++] = 0x00; out[o++] = 0x50; out[o++] = 0xF2; out[o++] = 0x01;
        out[o++] = 0x01; out[o++] = 0x00;
    }
    return o;
}

// Quadro de dados FromDS (AP -> STA) + LLC/SNAP, sem criptografia.
inline size_t build_fromds_data(const uint8_t sta[6], const uint8_t bssid[6],
                                uint16_t ethertype, const uint8_t* payload, size_t plen,
                                uint8_t* out, size_t cap) {
    if (cap < 32 + plen) return 0;
    out[0] = 0x08; out[1] = 0x02; // data, FromDS
    out[2] = 0x00; out[3] = 0x00;
    std::memcpy(out + 4, sta, 6);
    std::memcpy(out + 10, bssid, 6);
    std::memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    static const uint8_t kLlcSnap[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
    std::memcpy(out + 24, kLlcSnap, 6);
    out[30] = static_cast<uint8_t>(ethertype >> 8);
    out[31] = static_cast<uint8_t>(ethertype & 0xFFu);
    if (plen) std::memcpy(out + 32, payload, plen);
    return 32 + plen;
}

// Beacon com o IE do SSID em bytes exatos (para SSID vazio, com NUL ou com
// byte de controle — o build_beacon normal usa strlen e nao os expressa).
inline size_t build_beacon_raw_ssid(uint8_t* out, size_t cap, const uint8_t* ssid_bytes,
                                    size_t ssid_len, const uint8_t bssid[6],
                                    uint8_t channel, int sec) {
    if (ssid_len > 32 || cap < 60 + ssid_len) return 0;
    out[0] = 0x80; out[1] = 0x00; // mgmt, beacon
    out[2] = 0x00; out[3] = 0x00;
    std::memset(out + 4, 0xFF, 6);
    std::memcpy(out + 10, bssid, 6);
    std::memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    std::memset(out + 24, 0, 8);
    out[32] = 0x64; out[33] = 0x00;
    out[34] = 0x01; out[35] = 0x00;
    size_t o = 36;
    out[o++] = 0x00; out[o++] = static_cast<uint8_t>(ssid_len); // SSID IE
    if (ssid_len) { std::memcpy(out + o, ssid_bytes, ssid_len); o += ssid_len; }
    out[o++] = 0x03; out[o++] = 0x01; out[o++] = channel;
    if (sec == 1) {
        out[o++] = 48; out[o++] = 20;
        out[o++] = 0x01; out[o++] = 0x00;
        out[o++] = 0x00; out[o++] = 0x0F; out[o++] = 0xAC; out[o++] = 0x04;
        out[o++] = 0x01; out[o++] = 0x00;
        out[o++] = 0x00; out[o++] = 0x0F; out[o++] = 0xAC; out[o++] = 0x04;
        out[o++] = 0x01; out[o++] = 0x00;
        out[o++] = 0x00; out[o++] = 0x0F; out[o++] = 0xAC;
        out[o++] = 0x02;
        out[o++] = 0x00; out[o++] = 0x00;
    }
    return o;
}

// Quadro de gerenciamento deauth (subtype 12) ou disassoc (subtype 10).
inline size_t build_mgmt_deauth(uint8_t subtype, const uint8_t dst[6], const uint8_t bssid[6],
                                uint16_t reason, uint8_t* out, size_t cap) {
    if (cap < 26) return 0;
    out[0] = static_cast<uint8_t>(subtype << 4); out[1] = 0x00;
    out[2] = 0x00; out[3] = 0x00;
    std::memcpy(out + 4, dst, 6);
    std::memcpy(out + 10, bssid, 6);
    std::memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    out[24] = static_cast<uint8_t>(reason & 0xFFu);
    out[25] = static_cast<uint8_t>((reason >> 8) & 0xFFu);
    return 26;
}

// Entropia deterministica de teste para o cofre (nao e segredo: so alimenta
// o nonce do GCM e o sal nos testes).
inline bool vault_test_random(void*, uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(0x5Au + ((i * 13u) & 0xFFu));
    return true;
}

// ------------------------------------------------------------------ FakeAp
// AP 802.11 simulado (transporte em memoria). Senha CORRETA do AP em
// `passphrase`; o teste usa outra senha quando quer o caso "senha errada".
struct FakeAp {
    char ssid[33] = "Casa-5G";
    char passphrase[65] = "senha-teste-123";
    bool open = false;
    uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
    uint8_t sta_mac[6] = {};
    uint8_t anonce[32] = {};
    uint8_t gtk[16] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                       0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};
    uint8_t pmk[32] = {};
    wpa2::Ptk ptk{};
    bool has_ptk = false;
    uint8_t snonce[32] = {};
    bool handshake_done = false;
    bool m2_mic_ok = false;
    bool m4_mic_ok = false;
    int m2_seen = 0, m4_seen = 0;
    int dhcp_discover_seen = 0, dhcp_request_seen = 0;
    int deauth_seen = 0;
    uint64_t tx_pn_ptk = 1, rx_pn_ptk = 0, tx_pn_gtk = 1, rx_pn_gtk = 0; // PN CCMP comeca em 1
    // Observaveis de seguranca para os testes: drops por replay, PN do
    // primeiro quadro de cada direcao, replay de M2/M4, XID do DISCOVER.
    uint64_t replay_dropped = 0;
    uint64_t first_group_pn = 0, first_unicast_pn = 0;
    bool first_group_seen = false, first_unicast_seen = false;
    uint32_t last_discover_xid = 0;
    uint64_t m1_replay = 1, m3_replay = 2; // contadores de replay do AP (monotonicos)
    uint8_t last_m2[128] = {};
    size_t last_m2_len = 0;
    uint8_t last_m4[128] = {};
    size_t last_m4_len = 0;
    uint64_t last_m2_replay = 0, last_m4_replay = 0;
    int m3_sent = 0, m4_accepted = 0;

    uint32_t server_ip = net::ipv4(192, 168, 1, 1);
    uint32_t offered_ip = net::ipv4(192, 168, 1, 100);
    uint32_t mask = net::ipv4(255, 255, 255, 0);

    uint8_t rx_queue[8][1600] = {};
    size_t rx_lens[8] = {};
    int rx_head = 0, rx_tail = 0, rx_n = 0;
    uint8_t last_group[1600] = {};
    size_t last_group_len = 0;

    void configure(const char* s, const char* pass, bool is_open, const uint8_t b[6]) {
        std::strncpy(ssid, s, sizeof(ssid) - 1);
        std::strncpy(passphrase, pass ? pass : "", sizeof(passphrase) - 1);
        open = is_open;
        std::memcpy(bssid, b, 6);
        for (int i = 0; i < 32; ++i) anonce[i] = static_cast<uint8_t>(0xC0 + i);
    }

    wifi_qca95xx::RadioTransport transport() {
        wifi_qca95xx::RadioTransport t{};
        t.ctx = this;
        t.tx_frame = &tx_fn;
        t.rx_frame = &rx_fn;
        return t;
    }
    static bool tx_fn(void* ctx, const uint8_t* frame, size_t len) {
        static_cast<FakeAp*>(ctx)->on_tx(frame, len);
        return true;
    }
    static size_t rx_fn(void* ctx, uint8_t* buf, size_t cap, int8_t* rssi) {
        auto* ap = static_cast<FakeAp*>(ctx);
        if (ap->rx_n == 0) return 0;
        const size_t n = ap->rx_lens[ap->rx_head];
        if (n > cap) return 0;
        std::memcpy(buf, ap->rx_queue[ap->rx_head], n);
        if (rssi) *rssi = -45;
        ap->rx_head = (ap->rx_head + 1) & 7;
        --ap->rx_n;
        return n;
    }

    void enqueue(const uint8_t* frame, size_t len) {
        if (rx_n >= 8 || len > sizeof(rx_queue[0])) return;
        std::memcpy(rx_queue[rx_tail], frame, len);
        rx_lens[rx_tail] = len;
        rx_tail = (rx_tail + 1) & 7;
        ++rx_n;
    }

    static bool verify_mic(const wpa2::Ptk& p, const uint8_t* frame, size_t len) {
        if (len < 99) return false;
        uint8_t copy[512];
        if (len > sizeof(copy)) return false;
        std::memcpy(copy, frame, len);
        std::memset(copy + 81, 0, 16);
        uint8_t mic[20];
        wpa2::hmac_sha1(p.kck, 16, copy, len, mic);
        return std::memcmp(mic, frame + 81, 16) == 0;
    }

    void drop_queued() { rx_head = rx_tail = rx_n = 0; } // descarta quadros pendentes no AP

    static void wr64be(uint8_t* p, uint64_t v) {
        for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (56 - 8 * i));
    }
    static uint64_t rd64be(const uint8_t* p) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
        return v;
    }

    // Enfileira uma M1 de rekey com replay maior que o do handshake inicial
    // (o AP incrementa o contador a cada M1; a M3 correspondente usa
    // m3_replay = m1_replay + 1). O driver deve re-fazer o 4-Way com ela.
    void prime_rekey_m1() {
        m1_replay += 2;
        m3_replay = m1_replay + 1;
        uint8_t m1[99];
        build_m1(m1);
        enqueue_eapol(m1, 99);
    }

    void build_m1(uint8_t* out) { // 99 bytes
        std::memset(out, 0, 99);
        out[0] = 0x02; out[1] = 0x03;
        net::wr16(out + 2, 95);
        out[4] = 0x02;
        net::wr16(out + 5, 0x008A); // Pairwise | ACK | HMAC-SHA1
        net::wr16(out + 7, 16);
        wr64be(out + 9, m1_replay);
        std::memcpy(out + 17, anonce, 32);
        net::wr16(out + 97, 0);
    }

    void build_m3(uint8_t* out, size_t& out_len) { // 131 bytes
        std::memset(out, 0, 131);
        out[0] = 0x02; out[1] = 0x03;
        net::wr16(out + 2, 127);
        out[4] = 0x02;
        net::wr16(out + 5, 0x13CA); // Pairwise|Install|ACK|MIC|Secure|EncData
        net::wr16(out + 7, 16);
        wr64be(out + 9, m3_replay);
        std::memcpy(out + 17, anonce, 32);
        uint8_t kde[24] = {0xDD, 0x16, 0x00, 0x0F, 0xAC, 0x01, 0x01, 0x00};
        std::memcpy(kde + 8, gtk, 16);
        uint8_t wrapped[32];
        wpa2::aes_key_wrap(ptk.kek, kde, 24, wrapped);
        net::wr16(out + 97, 32);
        std::memcpy(out + 99, wrapped, 32);
        uint8_t copy[131];
        std::memcpy(copy, out, 131);
        std::memset(copy + 81, 0, 16);
        uint8_t mic[20];
        wpa2::hmac_sha1(ptk.kck, 16, copy, 131, mic);
        std::memcpy(out + 81, mic, 16);
        out_len = 131;
    }

    void enqueue_eapol(const uint8_t* eapol, size_t len) {
        uint8_t f[600];
        const size_t n = build_fromds_data(sta_mac, bssid, 0x888E, eapol, len, f, sizeof(f));
        if (n) enqueue(f, n);
    }

    void on_m2(const uint8_t* eapol, size_t len) {
        ++m2_seen;
        if (len < 99) return;
        // Replay de M2: contador menor ou igual ao ultimo aceito e rejeitado
        // (retransmissao de M2 nao gera outra M3). Guarda a M2 para o teste
        // de replay.
        const uint64_t rep = rd64be(eapol + 9);
        if (len <= sizeof(last_m2)) { std::memcpy(last_m2, eapol, len); last_m2_len = len; }
        if (rep <= last_m2_replay) return;
        last_m2_replay = rep;
        std::memcpy(snonce, eapol + 17, 32);
        wpa2::derive_pmk(passphrase, ssid, pmk);
        wpa2::derive_ptk(pmk, bssid, sta_mac, anonce, snonce, ptk);
        has_ptk = true;
        if (!verify_mic(ptk, eapol, len)) return; // senha errada: AP descarta, sem M3
        m2_mic_ok = true;
        uint8_t m3[131];
        size_t m3_len = 0;
        build_m3(m3, m3_len);
        ++m3_sent;
        enqueue_eapol(m3, m3_len);
    }

    void on_m4(const uint8_t* eapol, size_t len) {
        ++m4_seen;
        if (!has_ptk || len < 99) return;
        const uint64_t rep = rd64be(eapol + 9);
        if (len <= sizeof(last_m4)) { std::memcpy(last_m4, eapol, len); last_m4_len = len; }
        if (rep <= last_m4_replay) return; // replay de M4 rejeitado
        last_m4_replay = rep;
        if (!verify_mic(ptk, eapol, len)) return;
        m4_mic_ok = true;
        handshake_done = true;
        ++m4_accepted;
        // Nova PTK instalada: o AP zera o estado de replay (espelha o
        // reset de PN do driver no rekey).
        rx_pn_ptk = 0;
        rx_pn_gtk = 0;
    }

    // Resposta DHCP (OFFER=2 / ACK=5) para o xid/chaddr do pedido.
    static size_t build_dhcp_reply(uint8_t* out, size_t cap, uint8_t type, uint32_t xid,
                                   const uint8_t chaddr[6], uint32_t yiaddr, uint32_t server_ip,
                                   uint32_t mask, uint32_t dns_ip) {
        if (cap < 300) return 0;
        std::memset(out, 0, 300);
        out[0] = 2; out[1] = 1; out[2] = 6; out[3] = 0; // BOOTREPLY, Ethernet
        net::wr32(out + 4, xid);
        net::wr16(out + 10, 0x8000);
        net::wr32(out + 16, yiaddr);
        net::wr32(out + 20, server_ip);
        std::memcpy(out + 28, chaddr, 6);
        net::wr32(out + 236, net::dhcp::MAGIC);
        size_t i = 240;
        out[i++] = 53; out[i++] = 1; out[i++] = type;
        out[i++] = 54; out[i++] = 4; net::wr32(out + i, server_ip); i += 4;
        out[i++] = 51; out[i++] = 4; net::wr32(out + i, 3600); i += 4;
        out[i++] = 1; out[i++] = 4; net::wr32(out + i, mask); i += 4;
        out[i++] = 3; out[i++] = 4; net::wr32(out + i, server_ip); i += 4;
        out[i++] = 6; out[i++] = 4; net::wr32(out + i, dns_ip); i += 4;
        out[i++] = 255;
        return 300;
    }

    // Ethernet(14) + IPv4(20) + UDP(8) + payload, com checksums corretos.
    static size_t build_udp_ip(uint8_t* out, size_t cap, const uint8_t eth_dst[6],
                               const uint8_t eth_src[6], uint32_t src_ip, uint32_t dst_ip,
                               uint16_t sport, uint16_t dport, const uint8_t* payload, size_t plen) {
        if (cap < 42 + plen) return 0;
        std::memcpy(out, eth_dst, 6);
        std::memcpy(out + 6, eth_src, 6);
        out[12] = 0x08; out[13] = 0x00;
        uint8_t* ip = out + 14;
        ip[0] = 0x45; ip[1] = 0;
        net::wr16(ip + 2, static_cast<uint16_t>(20 + 8 + plen));
        net::wr16(ip + 4, 0x0001);
        net::wr16(ip + 6, 0);
        ip[8] = 64; ip[9] = 17;
        net::wr16(ip + 10, 0);
        net::wr32(ip + 12, src_ip);
        net::wr32(ip + 16, dst_ip);
        net::wr16(ip + 10, net::checksum(ip, 20));
        uint8_t* udp = ip + 20;
        net::wr16(udp, sport);
        net::wr16(udp + 2, dport);
        net::wr16(udp + 4, static_cast<uint16_t>(8 + plen));
        net::wr16(udp + 6, 0);
        if (plen) std::memcpy(udp + 8, payload, plen);
        net::wr16(udp + 6, net::udp_checksum(src_ip, dst_ip, udp, 8 + plen));
        return 42 + plen;
    }

    void send_dhcp_reply(uint8_t type, uint32_t xid, const uint8_t chaddr[6]) {
        uint8_t dhcp[300];
        build_dhcp_reply(dhcp, sizeof(dhcp), type, xid, chaddr, offered_ip, server_ip, mask, server_ip);
        static const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        uint8_t pkt[512];
        const size_t pkt_len = build_udp_ip(pkt, sizeof(pkt), kBcast, bssid, server_ip,
                                            0xFFFFFFFFu, 67, 68, dhcp, 300);
        if (open || !has_ptk) {
            uint8_t f[600];
            const size_t n = build_fromds_data(kBcast, bssid, 0x0800, pkt + 14, pkt_len - 14, f, sizeof(f));
            if (n) enqueue(f, n);
            return;
        }
        // Resposta em broadcast L3: quadro de grupo 802.11 cifrado com a GTK.
        uint8_t hdr[32] = {}; // 32 (ver comentario no driver: -Warray-bounds)
        hdr[0] = 0x08; hdr[1] = 0x42; // data, FromDS, Protected
        std::memcpy(hdr + 4, kBcast, 6);
        std::memcpy(hdr + 10, bssid, 6);
        std::memcpy(hdr + 16, bssid, 6);
        uint8_t plain[600];
        static const uint8_t kLlcSnap6[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
        std::memcpy(plain, kLlcSnap6, 6);
        plain[6] = 0x08; plain[7] = 0x00;
        const size_t plain_len = 8 + (pkt_len - 14);
        std::memcpy(plain + 8, pkt + 14, pkt_len - 14);
        uint8_t aad[30];
        size_t aad_len = 0;
        if (!wpa2::Ccmp::build_aad(hdr, 24, aad, aad_len)) return;
        uint8_t nonce[13];
        const uint64_t pn = tx_pn_gtk++;
        wpa2::Ccmp::build_nonce(0, bssid, pn, nonce);
        uint8_t sealed[620];
        if (!wpa2::Ccmp::seal(gtk, nonce, aad, aad_len, plain, plain_len, sealed)) return;
        uint8_t f[700];
        std::memcpy(f, hdr, 24);
        for (int i = 0; i < 6; ++i) f[24 + i] = static_cast<uint8_t>(pn >> (8 * i));
        f[30] = 0x21; f[31] = 0x00; // ExtIV + KeyID 1 (GTK)
        std::memcpy(f + 32, sealed, plain_len + 8);
        const size_t n = 32 + plain_len + 8;
        std::memcpy(last_group, f, n);
        last_group_len = n;
        enqueue(f, n);
    }

    void on_ip_packet(const uint8_t* ip, size_t len) {
        if (len < 28 || (ip[0] >> 4) != 4 || ip[9] != 17) return; // so IPv4/UDP
        const size_t ihl = static_cast<size_t>(ip[0] & 0xF) * 4;
        if (len < ihl + 8) return;
        const uint8_t* udp = ip + ihl;
        if (net::rd16(udp + 2) != 67 || net::rd16(udp) != 68) return; // so DHCP
        const uint8_t* dhcp = udp + 8;
        const size_t dhcp_len = len - ihl - 8;
        if (dhcp_len < 240 || dhcp[0] != 1) return;
        const uint32_t xid = net::rd32(dhcp + 4);
        uint8_t type = 0;
        size_t i = 240;
        while (i + 2 <= dhcp_len) {
            const uint8_t code = dhcp[i];
            if (code == 0) { ++i; continue; }
            if (code == 255) break;
            const uint8_t olen = dhcp[i + 1];
            if (i + 2 + olen > dhcp_len) break;
            if (code == 53 && olen == 1) type = dhcp[i + 2];
            i += 2 + olen;
        }
        if (type == 1) { ++dhcp_discover_seen; last_discover_xid = xid; send_dhcp_reply(2, xid, dhcp + 28); }
        else if (type == 3) { ++dhcp_request_seen; send_dhcp_reply(5, xid, dhcp + 28); }
    }

    // Decifra (CCMP) ou extrai (texto claro) o conteudo LLC/SNAP de um
    // quadro de dados ToDS. Devolve false quando nao e dado valido.
    bool decrypt_data(const uint8_t* f, size_t n, const uint8_t** plain_out, size_t* plain_len,
                      uint8_t* plain_buf) {
        if ((f[1] & 0x40u) != 0) { // Protected: CCMP
            if (n < 40) return false;
            uint64_t pn = 0;
            for (int i = 0; i < 6; ++i) pn |= static_cast<uint64_t>(f[24 + i]) << (8 * i);
            const bool group = (f[16] & 0x01u) != 0; // addr3 multicast
            // PN do primeiro quadro de cada direcao (para provar que o PN
            // comeca em 1): registrado antes da checagem de replay, para
            // que a mutacao tx_pn=0 seja observavel.
            if (group) {
                if (!first_group_seen) { first_group_pn = pn; first_group_seen = true; }
            } else {
                if (!first_unicast_seen) { first_unicast_pn = pn; first_unicast_seen = true; }
            }
            const uint8_t* key = nullptr;
            uint64_t* last = nullptr;
            if (group) { key = gtk; last = &rx_pn_gtk; }
            else {
                if (!has_ptk) return false;
                key = ptk.tk; last = &rx_pn_ptk;
            }
            if (pn <= *last) { ++replay_dropped; return false; } // replay
            uint8_t aad[30];
            size_t aad_len = 0;
            if (!wpa2::Ccmp::build_aad(f, 24, aad, aad_len)) return false;
            uint8_t nonce[13];
            wpa2::Ccmp::build_nonce(0, f + 10, pn, nonce);
            const size_t clen = n - 32;
            if (clen < 8 || clen - 8 > 1500) return false;
            if (!wpa2::Ccmp::open(key, nonce, aad, aad_len, f + 32, clen, plain_buf)) return false;
            *plain_out = plain_buf;
            *plain_len = clen - 8;
            *last = pn;
            return true;
        }
        if (n < 32) return false;
        std::memcpy(plain_buf, f + 24, n - 24);
        *plain_out = plain_buf;
        *plain_len = n - 24;
        return true;
    }

    void on_tx(const uint8_t* f, size_t n) {
        if (!f || n < 24) return;
        const uint8_t type = static_cast<uint8_t>((f[0] >> 2) & 0x03);
        if (type == 0) { // gerenciamento
            const uint8_t subtype = static_cast<uint8_t>((f[0] >> 4) & 0x0F);
            if (subtype == 11) { // Authentication (open system)
                if (std::memcmp(f + 4, bssid, 6) != 0) return;
                std::memcpy(sta_mac, f + 10, 6);
                uint8_t out[30] = {};
                out[0] = 0xB0; out[1] = 0x00;
                std::memcpy(out + 4, sta_mac, 6);
                std::memcpy(out + 10, bssid, 6);
                std::memcpy(out + 16, bssid, 6);
                out[26] = 0x02; // seq 2
                enqueue(out, 30);
                return;
            }
            if (subtype == 0) { // Association Request
                if (std::memcmp(f + 4, bssid, 6) != 0) return;
                // O SSID pedido tem que ser o deste AP (rede oculta inclusive).
                if (n < 30 || f[28] != 0x00) return;
                const uint8_t slen = f[29];
                if (n < 30u + slen || slen != std::strlen(ssid) ||
                    std::memcmp(f + 30, ssid, slen) != 0)
                    return;
                std::memcpy(sta_mac, f + 10, 6);
                // Nova associacao: zera contadores de PN, replay de EAPOL e o handshake.
                tx_pn_ptk = 1; rx_pn_ptk = 0; tx_pn_gtk = 1; rx_pn_gtk = 0;
                last_m2_replay = 0; last_m4_replay = 0;
                has_ptk = false; handshake_done = false;
                m2_mic_ok = false; m4_mic_ok = false;
                uint8_t out[30] = {};
                out[0] = 0x10; out[1] = 0x00; // assoc response
                std::memcpy(out + 4, sta_mac, 6);
                std::memcpy(out + 10, bssid, 6);
                std::memcpy(out + 16, bssid, 6);
                out[24] = 0x01; // caps
                out[28] = 0x01; // AID 1
                enqueue(out, 30);
                if (!open) {
                    uint8_t m1[99];
                    build_m1(m1);
                    enqueue_eapol(m1, 99);
                }
                return;
            }
            if (subtype == 4) { // Probe Request
                if (n < 26 || f[24] != 0x00) return;
                const uint8_t slen = f[25];
                if (n < 26u + slen || slen != std::strlen(ssid) ||
                    std::memcmp(f + 26, ssid, slen) != 0)
                    return;
                uint8_t out[256];
                const size_t on = build_beacon(out, sizeof(out), ssid, bssid, 6, open ? 0 : 1);
                if (on == 0) return;
                out[0] = 0x50; // probe response (subtype 5)
                enqueue(out, on);
                return;
            }
            if (subtype == 12) { ++deauth_seen; return; } // Deauthentication
            return;
        }
        if (type == 2) { // dados ToDS
            uint8_t plain_buf[1600];
            const uint8_t* plain = nullptr;
            size_t plain_len = 0;
            if (!decrypt_data(f, n, &plain, &plain_len, plain_buf)) return;
            if (plain_len < 8) return;
            static const uint8_t kLlcSnap6[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
            if (std::memcmp(plain, kLlcSnap6, 6) != 0) return;
            const uint16_t ethertype = static_cast<uint16_t>((plain[6] << 8) | plain[7]);
            if (ethertype == 0x888E) { // EAPOL
                const uint8_t* eapol = plain + 8;
                const size_t elen = plain_len - 8;
                if (elen < 99 || eapol[1] != 0x03 || eapol[4] != 0x02) return;
                const uint16_t ki = net::rd16(eapol + 5);
                if (ki == 0x010A) on_m2(eapol, elen);
                else if (ki == 0x030A) on_m4(eapol, elen);
                return;
            }
            if (ethertype == 0x0800) on_ip_packet(plain + 8, plain_len - 8);
            return;
        }
    }
};

// ------------------------------------------------------------------ harness
struct Harness {
    wifi_qca95xx::Qca95xxPcieDriver drv;
    MockMmio mmio;
    FakeAp ap;
    uint8_t mac[6] = {0x9C, 0xD2, 0x1E, 0x55, 0x58, 0x01};

    bool setup(const char* ap_ssid = "Casa-5G", const char* ap_pass = "senha-teste-123",
               bool ap_open = false, const uint8_t* ap_bssid = nullptr, bool with_rng = true) {
        const uint8_t def_bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
        ap.configure(ap_ssid, ap_pass, ap_open, ap_bssid ? ap_bssid : def_bssid);
        wifi_qca95xx::MmioOps ops{&mmio, MockMmio::rd, MockMmio::wr};
        if (!drv.init(0x168C, 0x0036, ops, mac)) return false;
        drv.bind_transport(ap.transport());
        if (with_rng) {
            wifi_qca95xx::RngOps r{nullptr, TestRng::fill};
            drv.bind_rng(r);
        }
        drv.set_radio_enabled(true);
        return true;
    }

    // Como setup(), mas com um RNG entregue pelo teste (CountingRng para o
    // XID, ZeroRng/FailingRng para falha de RNG).
    bool setup_rng(const char* ap_ssid, const char* ap_pass, bool ap_open,
                   const uint8_t* ap_bssid, wifi_qca95xx::RngOps rng) {
        const uint8_t def_bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
        ap.configure(ap_ssid, ap_pass, ap_open, ap_bssid ? ap_bssid : def_bssid);
        wifi_qca95xx::MmioOps ops{&mmio, MockMmio::rd, MockMmio::wr};
        if (!drv.init(0x168C, 0x0036, ops, mac)) return false;
        drv.bind_transport(ap.transport());
        drv.bind_rng(rng);
        drv.set_radio_enabled(true);
        return true;
    }

    void inject_beacon(const char* ssid, const uint8_t bssid[6], int sec, int8_t rssi) {
        uint8_t f[256];
        const size_t n = build_beacon(f, sizeof(f), ssid, bssid, 6, sec);
        if (n) drv.on_rx_frame(f, n, rssi);
    }
};

// ------------------------------------------------------------------ testes
void test_init_radio() {
    std::printf("-- init / radio on-off --\n");
    Harness h;
    CHECK(h.setup(), "init QCA9565 ok");
    CHECK(h.mmio.writes == 5, "MMIO: 4 escritas no init + 1 ao ligar o radio");
    CHECK(h.mmio.irq_enable == 1, "IRQ ligada com o radio (mascara 0x1)");
    CHECK(h.drv.radio_enabled(), "radio ligado");
    CHECK(!h.drv.connected() && h.drv.scan_count() == 0, "sem redes antes de ouvir beacons");
    CHECK(!h.drv.wpa2_active(), "WPA2 inativo antes da conexao");
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::IDLE, "estado inicial IDLE");
    h.drv.set_radio_enabled(false);
    CHECK(h.mmio.irq_enable == 0 && !h.drv.radio_enabled(), "radio off desliga IRQ");
    CHECK(!h.drv.start_scan(1000), "start_scan recusa com radio off");
}

void test_no_fake_networks() {
    std::printf("-- sem rede inventada --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    const uint8_t bssid[6] = {0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33};
    CHECK(!h.drv.feed_scan_result("Rede-Falsa", bssid, -30, 6, wifi_qca95xx::Security::WPA2_PSK),
          "feed_scan_result recusa injecao por campos prontos");
    CHECK(h.drv.scan_count() == 0, "nenhuma rede inventada");
    const uint8_t lixo[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    CHECK(!h.drv.on_rx_frame(lixo, sizeof(lixo), -50), "quadro lixo recusado");
    CHECK(h.drv.scan_count() == 0, "quadro lixo nao cria rede");
    uint8_t f[256];
    const size_t n = build_beacon(f, sizeof(f), "Casa-5G", h.ap.bssid, 6, 1);
    CHECK(n > 36, "beacon de teste valido (> 36 bytes)");
    CHECK(!h.drv.on_rx_frame(f, 30, -42), "beacon truncado recusado");
    CHECK(h.drv.scan_count() == 0, "beacon truncado nao cria rede");
    CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect sem varredura recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NETWORK_NOT_FOUND,
          "motivo: rede nao encontrada");
}

void test_scan() {
    std::printf("-- varredura por beacons --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    CHECK(h.drv.start_scan(1000), "start_scan com radio ligado");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    const uint8_t bssid2[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
    h.inject_beacon("GiraOS-Aberta", bssid2, 0, -61);
    const uint8_t bssid3[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x03};
    h.inject_beacon("Vizinho-WPA3", bssid3, 2, -70);
    CHECK(h.drv.scan_count() == 3, "scan: 3 redes ouvidas");
    const auto* list = h.drv.scan_list();
    CHECK(kstd::streq(list[0].ssid, "Casa-5G") &&
              list[0].security == wifi_qca95xx::Security::WPA2_PSK &&
              list[0].rssi_dbm == -42 && list[0].channel == 6,
          "rede 1: Casa-5G WPA2 -42 dBm ch6");
    CHECK(kstd::streq(list[1].ssid, "GiraOS-Aberta") &&
              list[1].security == wifi_qca95xx::Security::OPEN,
          "rede 2: GiraOS-Aberta aberta");
    CHECK(kstd::streq(list[2].ssid, "Vizinho-WPA3") &&
              list[2].security == wifi_qca95xx::Security::WPA3_SAE,
          "rede 3: WPA3-SAE detectado pelo AKM do RSN");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -38);
    CHECK(h.drv.scan_count() == 3 && h.drv.scan_list()[0].rssi_dbm == -38,
          "re-beacon atualiza RSSI sem duplicar");
    h.drv.set_radio_enabled(false);
    CHECK(h.drv.scan_count() == 0, "radio off limpa a varredura");
}

void test_connect_wpa2_dhcp() {
    std::printf("-- connect WPA2 + DHCP --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect WPA2 ok");
    CHECK(h.drv.connected(), "conectado");
    CHECK(h.drv.wpa2_active(), "WPA2 ativo apos handshake");
    CHECK(kstd::streq(h.drv.active_ssid(), "Casa-5G"), "SSID ativo = Casa-5G");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP DHCP 192.168.1.100");
    CHECK(h.drv.netmask() == net::ipv4(255, 255, 255, 0), "mascara /24");
    CHECK(h.drv.gateway() == net::ipv4(192, 168, 1, 1), "gateway 192.168.1.1");
    CHECK(h.drv.dns_server() == net::ipv4(192, 168, 1, 1), "DNS 192.168.1.1");
    CHECK(h.ap.handshake_done && h.ap.m2_mic_ok && h.ap.m4_mic_ok,
          "AP: M2/M4 com MIC valido (handshake real)");
    CHECK(h.ap.dhcp_discover_seen == 1 && h.ap.dhcp_request_seen == 1,
          "AP: DISCOVER+REQUEST recebidos via CCMP/GTK");
    CHECK(h.drv.saved_count() == 1, "perfil salvo em RAM apos conectar");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::OK, "resultado OK");
    CHECK(h.drv.scan_list()[0].connected, "rede marcada como conectada na varredura");
}

void test_wrong_password() {
    std::printf("-- senha errada --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(!h.drv.connect("Casa-5G", "senha-errada-123", false, 1000), "senha errada recusa");
    CHECK(!h.drv.connected() && h.drv.ip() == 0, "sem conexao e sem IP");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::WRONG_PASSWORD,
          "motivo: senha incorreta");
    CHECK(!h.ap.m2_mic_ok, "AP descartou M2 com MIC invalido (nao enviou M3)");
    CHECK(std::strstr(h.drv.last_error(), "senha-errada-123") == nullptr,
          "senha fora do log de erro");
    CHECK(std::strstr(h.drv.last_error(), "senha") != nullptr, "erro menciona senha");
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::FAILED, "estado FAILED");
}

void test_short_password_no_rng_no_transport() {
    std::printf("-- senha curta / sem RNG / sem transporte --\n");
    {
        Harness h;
        CHECK(h.setup(), "setup");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "curta", false, 1000), "senha curta recusa");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::INVALID_PASSWORD,
              "motivo: senha invalida (< 8)");
    }
    {
        Harness h;
        CHECK(h.setup("Casa-5G", "senha-teste-123", false, nullptr, false), "setup sem RNG");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "sem RNG recusa WPA2");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NO_RANDOM,
              "motivo: sem fonte de aleatoriedade");
    }
    {
        wifi_qca95xx::Qca95xxPcieDriver d;
        MockMmio mmio;
        wifi_qca95xx::MmioOps ops{&mmio, MockMmio::rd, MockMmio::wr};
        const uint8_t mac[6] = {0x9C, 0xD2, 0x1E, 0x55, 0x58, 0x01};
        CHECK(d.init(0x168C, 0x0036, ops, mac), "init p/ teste sem transporte");
        wifi_qca95xx::RngOps r{nullptr, TestRng::fill};
        d.bind_rng(r);
        d.set_radio_enabled(true);
        const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
        uint8_t f[256];
        const size_t n = build_beacon(f, sizeof(f), "Casa-5G", bssid, 6, 1);
        CHECK(d.on_rx_frame(f, n, -42), "beacon ouvido sem transporte");
        CHECK(!d.connect("Casa-5G", "senha-teste-123", false, 1000), "sem transporte recusa");
        CHECK(d.connect_result() == wifi_qca95xx::ConnectResult::NO_TRANSPORT,
              "motivo: sem transporte de radio");
    }
}

void test_open_network() {
    std::printf("-- rede aberta --\n");
    Harness h;
    const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
    CHECK(h.setup("GiraOS-Aberta", "", true, bssid), "setup AP aberto");
    h.inject_beacon("GiraOS-Aberta", bssid, 0, -61);
    CHECK(h.drv.connect("GiraOS-Aberta", nullptr, false, 1000), "connect rede aberta ok");
    CHECK(h.drv.connected() && !h.drv.wpa2_active(), "conectado em rede aberta, WPA2 inativo");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP DHCP em rede aberta");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::OK_OPEN,
          "resultado OK_OPEN (aviso p/ UI)");
}

void test_hidden_network() {
    std::printf("-- rede oculta --\n");
    Harness h;
    const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x05};
    CHECK(h.setup("Rede-Oculta", "senha-teste-123", false, bssid), "setup AP oculto");
    CHECK(h.drv.scan_count() == 0, "rede oculta nao aparece sem probe");
    CHECK(h.drv.connect_hidden("Rede-Oculta", "senha-teste-123", false, 1000),
          "connect rede oculta ok");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100),
          "oculta: conectado com DHCP");
    CHECK(h.drv.scan_count() == 1, "probe response alimentou a varredura");
}

void test_wpa3_refused() {
    std::printf("-- WPA3 recusado --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x03};
    h.inject_beacon("Vizinho-WPA3", bssid, 2, -70);
    CHECK(!h.drv.connect("Vizinho-WPA3", "senha-teste-123", false, 1000), "WPA3 recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::WPA3_UNSUPPORTED,
          "motivo: WPA3-SAE nao suportado");
}

void test_reconnect_auto() {
    std::printf("-- reconnect_auto + disconnect limpo --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com save");
    CHECK(h.drv.saved_count() == 1, "perfil salvo");
    CHECK(h.ap.deauth_seen == 0, "sem deauth antes do disconnect");
    h.drv.disconnect();
    CHECK(!h.drv.connected() && h.drv.ip() == 0, "disconnect limpo (sem IP)");
    CHECK(h.ap.deauth_seen == 1, "deauth enviado ao desconectar");
    CHECK(h.drv.reconnect_auto(5000), "reconnect_auto ok");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100),
          "reconectado com DHCP sem passar a senha de novo");
    CHECK(h.drv.forget_network("Casa-5G", 9000), "forget_network ok");
    CHECK(h.drv.saved_count() == 0, "perfil esquecido");
    CHECK(!h.drv.reconnect_auto(10000), "reconnect_auto falha sem perfil salvo");
}

void test_airplane_mode() {
    std::printf("-- modo aviao --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect p/ modo aviao");
    h.drv.set_airplane_mode(true);
    CHECK(!h.drv.radio_enabled() && !h.drv.connected() && h.drv.scan_count() == 0,
          "aviao: radio off, sem conexao, sem scan");
    CHECK(h.drv.airplane_mode(), "modo aviao ativo");
    CHECK(!h.drv.reconnect_auto(5000), "reconnect_auto recusa em modo aviao");
    // A assercao antiga era tautologica (NONE || !connected). A forte: uma
    // tentativa explicita de connect em modo aviao falha com AIRPLANE_MODE
    // e nao deixa conexao nem IP para tras.
    CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 6000),
          "connect em modo aviao recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::AIRPLANE_MODE,
          "motivo: modo aviao ativo (nao NONE generico)");
    CHECK(!h.drv.connected() && h.drv.ip() == 0 && h.drv.connect_state() == wifi_qca95xx::ConnState::FAILED,
          "aviao: sem conexao, sem IP, estado FAILED apos a tentativa");
    CHECK(!h.drv.reconnect_auto(7000) && !h.drv.connected(),
          "reconnect_auto em modo aviao continua recusando");
    h.drv.set_airplane_mode(false);
    CHECK(h.drv.radio_enabled() && !h.drv.airplane_mode(), "aviao off restaura o radio");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.reconnect_auto(8000), "reconecta apos modo aviao");
}

void test_ccmp_tamper() {
    std::printf("-- CCMP adulterado --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ teste CCMP");
    CHECK(h.ap.last_group_len > 0, "AP enviou quadro de grupo (OFFER/ACK)");
    const uint64_t rx_before = h.drv.rx_frames();
    uint8_t tampered[1600];
    std::memcpy(tampered, h.ap.last_group, h.ap.last_group_len);
    tampered[24] = static_cast<uint8_t>(h.ap.last_group[24] + 1); // PN novo (passa o replay)
    tampered[40] ^= 0xFF; // adultera 1 byte do texto cifrado
    CHECK(!h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50),
          "quadro CCMP adulterado recusado (MIC)");
    h.drv.poll(20000);
    CHECK(h.drv.rx_frames() == rx_before,
          "quadro adulterado nao chegou a pilha");
    CHECK(h.drv.rx_dropped() >= 1, "quadro adulterado contado como descartado");
    CHECK(h.drv.connected(), "conexao intacta apos adulteracao");
}

void test_async_api() {
    std::printf("-- API assincrona (connect_start + poll) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
              wifi_qca95xx::ConnectResult::STARTED,
          "connect_start inicia");
    uint32_t t = 1000;
    bool ok = false;
    for (int i = 0; i < 100; ++i) {
        const auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) { ok = true; break; }
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100),
          "async: poll() ate CONNECTED com DHCP");
}

// ---------------------------------------------------------------------------
// C1 P0-1: dados em claro recusados em rede WPA2+CCMP, mesmo do proprio
// BSSID; EAPOL em claro so em HANDSHAKE e so do BSSID associado.
// ---------------------------------------------------------------------------
void test_plain_data_rejected_wpa2() {
    std::printf("-- dados em claro recusados em WPA2 (C1 P0-1) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect WPA2 p/ dados em claro");
    CHECK(h.drv.wpa2_active(), "WPA2 ativo");

    // ARP em claro de um BSSID atacante (nunca associado): recusado.
    static const uint8_t kArp[28] = {0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01,
                                     0x02, 0x00, 0x00, 0x00, 0x00, 0x99, 192, 168, 1, 1,
                                     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 192, 168, 1, 100};
    static const uint8_t kEvil[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    uint8_t f[256];
    size_t n = build_fromds_data(h.mac, kEvil, 0x0806, kArp, sizeof(kArp), f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "ARP em claro de BSSID atacante recusado (WPA2)");
    uint8_t out[1600];
    CHECK(h.drv.recv(out, sizeof(out)) == 0, "nada do atacante chegou a pilha");
    // ARP em claro do proprio BSSID (AP falsificado): tambem recusado — WPA2
    // exige CCMP, mesmo que a origem seja o BSSID associado.
    n = build_fromds_data(h.mac, h.ap.bssid, 0x0806, kArp, sizeof(kArp), f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "ARP em claro do BSSID recusado em WPA2");
    CHECK(h.drv.recv(out, sizeof(out)) == 0, "nada em claro chegou a pilha");
    CHECK(h.drv.rx_dropped() >= 2, "quadros em claro contados como descartados");
    CHECK(h.drv.connected(), "conexao WPA2 intacta apos dados em claro");
    // O que continua funcionando: EAPOL em claro do BSSID associado em
    // HANDSHAKE (rekey iniciado pelo AP) e dados CCMP do AP (test_ccmp).
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP mantido");
}

// ---------------------------------------------------------------------------
// C1 P1-2 + C1 P1-8: EAPOL lixo (origem errada, 0xAA, M1 com replay 0 ou
// ANonce zero) nao mata o handshake — descartar-e-continuar com contador.
// ---------------------------------------------------------------------------
void test_eapol_junk_survives() {
    std::printf("-- EAPOL lixo nao mata o handshake (C1 P1-2/P1-8) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    // 1) EAPOL de BSSID errado (atacante): nem entra na fila do driver.
    static const uint8_t kEvil[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    static const uint8_t kJunk[99] = {0xAA};
    uint8_t f[512];
    size_t n = build_fromds_data(h.mac, kEvil, 0x888E, kJunk, sizeof(kJunk), f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "EAPOL de BSSID errado recusado");
    CHECK(h.drv.eapol_junk() == 1, "lixo de origem errada contado no driver");
    // 2) EAPOL lixo (0xAA) do BSSID certo: entra na fila, descartado la dentro.
    n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, kJunk, sizeof(kJunk), f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "EAPOL lixo do AP entra na fila");
    // 3) M1 forjada com replay 0 e 4) M1 forjada com ANonce zero.
    uint8_t m1r[99];
    h.ap.build_m1(m1r);
    std::memset(m1r + 9, 0, 8);  // replay counter = 0
    n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, m1r, 99, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "M1 com replay 0 entra na fila");
    uint8_t m1z[99];
    h.ap.build_m1(m1z);
    std::memset(m1z + 17, 0, 32);  // ANonce = 0
    n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, m1z, 99, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "M1 com ANonce zero entra na fila");
    // Bombeia: a M1 legitima vem depois do lixo na fila e completa.
    uint32_t t = 1000;
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "handshake completa apesar do lixo EAPOL");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos handshake com lixo");
    CHECK(h.drv.assoc_eapol_junk_for_test() >= 3,
          "Associator descartou 0xAA + M1 replay 0 + M1 ANonce 0");
    CHECK(h.drv.eapol_junk() == 1, "driver: so 1 lixo de origem errada");
}

// ---------------------------------------------------------------------------
// C1 P1-2: M3 forjada com MIC invalido nao mata o handshake — o Associator
// recupera com a M1 guardada e processa a M3 legitima em seguida.
// ---------------------------------------------------------------------------
void test_forged_m3_recovery() {
    std::printf("-- M3 forjada (MIC invalido) nao mata o handshake (C1 P1-2) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    // Bombeia ate a M2 ser enviada (M1 legitima ja guardada no Associator).
    uint32_t t = 1000;
    while (t < 10000 && h.ap.m2_seen == 0) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.m2_seen == 1, "M2 enviada");
    CHECK(h.ap.m3_sent == 1, "M3 legitima ja esta na fila do AP");
    // Injeta uma M3 forjada (MIC adulterado, mesmo replay/ANonce) ANTES da
    // legitima chegar ao driver: ela entra primeiro na fila EAPOL.
    uint8_t m3[131];
    size_t m3_len = 0;
    h.ap.build_m3(m3, m3_len);
    CHECK(m3_len == 131, "M3 forjada construida");
    m3[81] ^= 0xFF;  // adultera o MIC (bytes 81..96)
    uint8_t f[512];
    const size_t n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, m3, m3_len, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "M3 forjada entra na fila antes da legitima");
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "handshake sobrevive a M3 forjada");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos M3 forjada");
    CHECK(h.drv.assoc_eapol_junk_for_test() >= 1, "M3 forjada contada como lixo");
    CHECK(h.ap.m2_seen == 1, "recuperacao nao reenvia M2 (a M3 legitima vem em seguida)");
}

// ---------------------------------------------------------------------------
// C1 P0-2: downgrade WPA2->OPEN por beacon falsificado e TOCTOU entre
// connect_start e begin_association.
// ---------------------------------------------------------------------------
void test_downgrade_blocked() {
    std::printf("-- downgrade WPA2->OPEN por beacon falso bloqueado (C1 P0-2) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect WPA2 com save");
    CHECK(h.drv.saved_count() == 1, "perfil salvo");
    // Beacon falsificado: mesmo SSID+BSSID, sem RSN, RSSI mais forte.
    h.inject_beacon("Casa-5G", h.ap.bssid, 0, -30);
    CHECK(h.drv.scan_list()[0].security == wifi_qca95xx::Security::WPA2_PSK,
          "beacon OPEN nao rebaixa rede WPA2 salva");
    h.drv.disconnect();
    // Sem senha, a rede salva WPA2 recusa (nao conecta em claro).
    CHECK(!h.drv.connect("Casa-5G", nullptr, false, 5000), "sem senha, rede salva WPA2 recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::INVALID_PASSWORD,
          "motivo: senha necessaria");
    CHECK(!h.drv.connected(), "sem conexao em claro");
    // Com a senha correta, conecta em WPA2 apesar do beacon falso.
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 6000), "com senha, conecta apesar do beacon falso");
    CHECK(h.drv.wpa2_active(), "WPA2 ativo (nao OK_OPEN)");

    // TOCTOU: o beacon falso chega ENTRE connect_start e o fim do poll.
    // A decisao de seguranca e um snapshot de connect_start: nao muda.
    Harness h2;
    CHECK(h2.setup(), "setup h2");
    h2.inject_beacon("Casa-5G", h2.ap.bssid, 1, -42);
    CHECK(h2.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start h2");
    h2.inject_beacon("Casa-5G", h2.ap.bssid, 0, -30);  // falso, sem RSN
    uint32_t t = 1000;
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h2.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h2.drv.wpa2_active(), "snapshot: beacon falso no meio nao vira OK_OPEN");
    CHECK(h2.drv.connect_result() == wifi_qca95xx::ConnectResult::OK, "resultado OK (WPA2), nao OK_OPEN");
    CHECK(h2.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos TOCTOU");
}

void test_detect_ready() {
    std::printf("-- deteccao QCA9565 --\n");
    wifidet::Device d{};
    CHECK(wifidet::scan_pci_one(0x168C, 0x0036, 0x02, 0x80, 0, 0, 0, d) &&
              d.state == wifidet::State::READY,
          "detect: QCA9565 READY (driver de radio existe)");
    CHECK(wifidet::check_radio(d, false) == wifidet::State::NO_RADIO,
          "detect: READY sem driver ligado vira NO_RADIO");
}

// ---------------------------------------------------------------------------
// C1 P2-12 + C2 P2-5: SSID vazio, com NUL ou com byte de controle e rejeitado
// no parse; SSID valido de 32 bytes entra na varredura.
// ---------------------------------------------------------------------------
void test_ssid_validation() {
    std::printf("-- SSID vazio/NUL/controle rejeitado; 32 bytes aceito (C1 P2-12) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    uint8_t f[256];
    // Beacon de rede oculta (SSID vazio): ouvido, mas nao entra na varredura
    // (o SSID real so chega por probe response).
    size_t n = build_beacon_raw_ssid(f, sizeof(f), nullptr, 0, h.ap.bssid, 6, 1);
    CHECK(n > 0, "beacon de SSID vazio construido");
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 0, "SSID vazio nao entra na varredura");
    // SSID com NUL embutido.
    const uint8_t ssid_nul[5] = {'A', 0x00, 'B', 'C', 'D'};
    n = build_beacon_raw_ssid(f, sizeof(f), ssid_nul, 5, h.ap.bssid, 6, 1);
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 0, "SSID com NUL nao entra na varredura");
    // SSID com byte de controle.
    const uint8_t ssid_ctl[4] = {'A', 0x01, 'B', 'C'};
    n = build_beacon_raw_ssid(f, sizeof(f), ssid_ctl, 4, h.ap.bssid, 6, 1);
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 0, "SSID com byte de controle nao entra na varredura");
    // SSID valido de 32 bytes entra (BSSID distinto para nao misturar).
    const char ssid32[] = "0123456789ABCDEF0123456789ABCDEF";
    static const uint8_t kB32[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0B};
    n = build_beacon_raw_ssid(f, sizeof(f), reinterpret_cast<const uint8_t*>(ssid32), 32,
                              kB32, 6, 1);
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 1, "SSID de 32 bytes entra na varredura");
    CHECK(std::strcmp(h.drv.scan_list()[0].ssid, ssid32) == 0, "SSID de 32 bytes intacto");
}

// C2 P2-5: conectar com SSID de 32 caracteres funciona; de 33 e recusado.
void test_ssid_32_bytes() {
    std::printf("-- SSID de 32 bytes conecta; 33 e recusado (C2 P2-5) --\n");
    Harness h;
    const char ssid32[] = "0123456789ABCDEF0123456789ABCDEF";
    CHECK(h.setup(ssid32, "senha-teste-123", false, nullptr), "setup AP com SSID de 32 bytes");
    h.inject_beacon(ssid32, h.ap.bssid, 1, -42);
    CHECK(h.drv.connect(ssid32, "senha-teste-123", false, 1000), "connect com SSID de 32 bytes");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100), "SSID 32: conectado com DHCP");
    char ssid33[34];
    std::memset(ssid33, 'A', 33);
    ssid33[33] = '\0';
    CHECK(!h.drv.connect(ssid33, "senha-teste-123", false, 5000), "SSID de 33 bytes recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NETWORK_NOT_FOUND,
          "motivo: SSID invalido");
    CHECK(h.drv.connected(), "SSID 33 nao desconectou a rede de 32 bytes");
}

// ---------------------------------------------------------------------------
// C2 P0-1: o PN do primeiro quadro transmitido e 1 (PTK unicast e GTK) e o
// AP nao registra nenhum drop por replay. A mutacao tx_pn=0 DEVE falhar
// esta suíte (first_*_pn == 0 e replay_dropped == 1).
// ---------------------------------------------------------------------------
void test_pn_first_frame() {
    std::printf("-- PN do primeiro quadro e 1, zero drops por replay (C2 P0-1) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ PN");
    CHECK(h.ap.first_group_seen, "AP viu quadro de grupo (DISCOVER)");
    CHECK(h.ap.first_group_pn == 1, "PN do primeiro quadro de grupo (GTK) e 1");
    CHECK(h.ap.replay_dropped == 0, "nenhum drop por replay no AP (PN inicial valido)");
    // Quadro unicast cifrado com a PTK (via Nic::send).
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "envio unicast via PTK");
    CHECK(h.ap.first_unicast_seen, "AP viu quadro unicast");
    CHECK(h.ap.first_unicast_pn == 1, "PN do primeiro quadro unicast (PTK) e 1");
    CHECK(h.ap.replay_dropped == 0, "nenhum drop por replay no unicast");
}

// ---------------------------------------------------------------------------
// C1 P1-4: XID do DHCP vem do RNG (CountingRng: SNonce consome 32 bytes,
// o primeiro XID e 0x20212223) e OFFER em claro com o XID certo e IP
// diferente e recusado em WPA2 — o IP final e o do OFFER cifrado.
// ---------------------------------------------------------------------------
void test_dhcp_origin_and_xid() {
    std::printf("-- XID do RNG + OFFER em claro recusado em WPA2 (C1 P1-4) --\n");
    Harness h;
    CountingRng crng;
    wifi_qca95xx::RngOps r{&crng, CountingRng::fill};
    CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com CountingRng");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    uint32_t t = 1000;
    while (t < 20000 &&
           !(h.drv.connect_state() == wifi_qca95xx::ConnState::DHCP && h.ap.dhcp_discover_seen == 1)) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.dhcp_discover_seen == 1, "DISCOVER enviado");
    // SNonce consumiu os bytes 0..31 do RNG; o XID usa os bytes 32..35.
    CHECK(h.ap.last_discover_xid == 0x20212223u, "XID do DISCOVER vem do RNG (0x20212223)");
    // OFFER em claro (DHCP) com o XID certo e IP diferente: recusado em WPA2.
    uint8_t dhcp[300];
    FakeAp::build_dhcp_reply(dhcp, sizeof(dhcp), 2, h.ap.last_discover_xid, h.mac,
                             net::ipv4(192, 168, 1, 200), h.ap.server_ip, h.ap.mask,
                             h.ap.server_ip);
    uint8_t pkt[512];
    static const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const size_t pkt_len = FakeAp::build_udp_ip(pkt, sizeof(pkt), kBcast, h.ap.bssid,
                                                h.ap.server_ip, 0xFFFFFFFFu, 67, 68, dhcp, 300);
    uint8_t f[600];
    const size_t n = build_fromds_data(kBcast, h.ap.bssid, 0x0800, pkt + 14, pkt_len - 14, f, sizeof(f));
    CHECK(n > 0, "OFFER em claro construido");
    CHECK(!h.drv.on_rx_frame(f, n, -50), "OFFER em claro recusado em WPA2 (tem PTK)");
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "conecta apesar do OFFER em claro");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP e o do OFFER cifrado, nao o do claro");
}

// C1 P1-4 + C2 P2-5: OFFER com XID errado nao gera REQUEST; o driver
// retransmite o DISCOVER e conecta com o OFFER legitimo.
void test_dhcp_wrong_xid() {
    std::printf("-- OFFER com XID errado ignorado (C1 P1-4/C2 P2-5) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    uint32_t t = 1000;
    while (t < 20000 && h.ap.dhcp_discover_seen == 0) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.dhcp_discover_seen == 1, "DISCOVER enviado");
    // O OFFER legitimo esta na fila do AP; descarta e injeta um com XID errado.
    h.ap.drop_queued();
    h.ap.send_dhcp_reply(2, 0xDEADBEEFu, h.mac);
    h.drv.poll(t);
    t += 100;
    CHECK(h.ap.dhcp_request_seen == 0, "OFFER com XID errado nao gera REQUEST");
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::DHCP, "segue em DHCP apos XID errado");
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "retransmite DISCOVER e conecta");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos XID errado");
}

// C2 P2-5: NAK reinicia o DHCP com DISCOVER novo (XID novo) e conecta.
void test_dhcp_nak() {
    std::printf("-- NAK reinicia o DHCP com XID novo (C2 P2-5) --\n");
    Harness h;
    CountingRng crng;
    wifi_qca95xx::RngOps r{&crng, CountingRng::fill};
    CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com CountingRng");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    uint32_t t = 1000;
    while (t < 20000 && h.ap.dhcp_request_seen == 0) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.dhcp_request_seen == 1, "REQUEST enviado");
    const uint32_t xid1 = h.ap.last_discover_xid;
    // O ACK legitimo esta na fila do AP; descarta e injeta NAK com o XID certo.
    h.ap.drop_queued();
    h.ap.send_dhcp_reply(6, xid1, h.mac);
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "NAK reinicia o DHCP e conecta");
    CHECK(h.ap.dhcp_discover_seen == 2, "segundo DISCOVER apos o NAK");
    CHECK(h.ap.last_discover_xid != xid1, "novo XID apos o NAK");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos NAK");
}

// ---------------------------------------------------------------------------
// C1 P1-7: PMK/PTK/GTK zeradas em todos os caminhos de falha de connect() e
// apos disconnect().
// ---------------------------------------------------------------------------
void test_pmk_zeroed_on_failure() {
    std::printf("-- PMK zerada em falha e em disconnect (C1 P1-7) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(!h.drv.connect("Casa-5G", "senha-errada-123", false, 1000), "senha errada recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::WRONG_PASSWORD, "motivo: senha incorreta");
    CHECK(h.drv.assoc_secrets_zeroed_for_test(), "PMK/PTK/GTK zeradas apos falha de connect");
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 5000), "connect ok");
    CHECK(!h.drv.assoc_secrets_zeroed_for_test(), "segredos presentes durante a conexao");
    h.drv.disconnect();
    CHECK(h.drv.assoc_secrets_zeroed_for_test(), "PMK/PTK/GTK zeradas apos disconnect");
    CHECK(!h.drv.connected(), "desconectado");
}

// ---------------------------------------------------------------------------
// C1 P1-8: RNG que devolve zeros (SNonce zero) e RNG que falha (fill=false)
// recusam com NO_RANDOM — a falha de aleatoriedade e visivel, nao silenciosa.
// ---------------------------------------------------------------------------
void test_rng_failures_visible() {
    std::printf("-- falha de RNG e visivel (NO_RANDOM) (C1 P1-8) --\n");
    {
        Harness h;
        ZeroRng zrng;
        wifi_qca95xx::RngOps r{&zrng, ZeroRng::fill};
        CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com ZeroRng");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "SNonce zero recusa");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NO_RANDOM,
              "motivo: sem aleatoriedade (SNonce zero)");
        CHECK(!h.drv.connected(), "sem conexao com SNonce zero");
    }
    {
        Harness h;
        FailingRng frng;
        wifi_qca95xx::RngOps r{&frng, FailingRng::fill};
        CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com FailingRng");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "RNG com falha recusa");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NO_RANDOM,
              "motivo: sem aleatoriedade (falha do RNG)");
        CHECK(!h.drv.connected(), "sem conexao com RNG falhando");
    }
}

// ---------------------------------------------------------------------------
// C1 P2-11: deauth/disassoc legitimo desconecta; forjado (BSSID errado) e
// ignorado.
// ---------------------------------------------------------------------------
void test_deauth_disassoc() {
    std::printf("-- deauth/disassoc legitimo desconecta, forjado e ignorado (C1 P2-11) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ deauth");
    uint8_t f[26];
    size_t n = build_mgmt_deauth(12, h.mac, h.ap.bssid, 7, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "deauth do AP ouvido");
    CHECK(!h.drv.connected() && h.drv.connect_state() == wifi_qca95xx::ConnState::IDLE,
          "deauth legitimo desconecta");
    CHECK(h.drv.ip() == 0, "IP zerado apos deauth");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::AP_REFUSED,
          "motivo: AP recusou (expulsao)");
    // Reconecta; deauth de BSSID estranho (atacante) e ignorado.
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 5000), "reconecta apos deauth");
    static const uint8_t kEvil[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    n = build_mgmt_deauth(12, h.mac, kEvil, 7, f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "deauth de BSSID estranho ignorado");
    CHECK(h.drv.connected(), "segue conectado apos deauth forjado");
    // Disassoc do BSSID associado desconecta.
    n = build_mgmt_deauth(10, h.mac, h.ap.bssid, 8, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "disassoc do AP ouvido");
    CHECK(!h.drv.connected() && h.drv.ip() == 0, "disassoc legitimo desconecta");
}

// ---------------------------------------------------------------------------
// C1 P2-11: duas falhas seguidas de MIC em grupo disparam o rekey (4-Way de
// novo); o IP e mantido e os PNs resetam.
// ---------------------------------------------------------------------------
void test_group_rekey() {
    std::printf("-- rekey de GTK apos 2 falhas de MIC em grupo (C1 P2-11) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ rekey");
    CHECK(h.ap.last_group_len > 0, "AP enviou quadro de grupo");
    uint8_t tampered[1600];
    std::memcpy(tampered, h.ap.last_group, h.ap.last_group_len);
    tampered[24] = static_cast<uint8_t>(h.ap.last_group[24] + 1);  // PN + 1
    tampered[40] ^= 0xFF;                                          // adultera o ciphertext
    CHECK(!h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50), "1a falha de MIC em grupo");
    CHECK(h.drv.group_mic_failures() == 1, "1 falha contada, sem rekey ainda");
    CHECK(!h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50), "2a falha de MIC em grupo");
    CHECK(h.drv.group_mic_failures() == 2, "2 falhas contadas");
    uint32_t t = 20000;
    h.drv.poll(t);  // CONNECTED -> start_rekey
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::HANDSHAKE, "rekey iniciado (HANDSHAKE)");
    h.ap.prime_rekey_m1();
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "rekey conclui e volta a CONNECTED");
    CHECK(h.drv.rekey_count() == 1, "1 rekey concluido");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP mantido apos rekey (sem DHCP novo)");
    CHECK(h.ap.m2_seen == 2, "M2 do rekey enviada");
    // As chaves novas funcionam: unicast com PN resetado, sem drop por replay.
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "unicast apos rekey");
    CHECK(h.ap.replay_dropped == 0, "sem drop por replay apos rekey");
}

// C1 P2-11: se o AP nunca envia a M1 do rekey, o prazo de 5 s aborta e o
// driver volta a CONNECTED com as chaves ANTIGAS (sem desconectar).
void test_rekey_abort_keeps_keys() {
    std::printf("-- rekey sem M1 aborta e mantem as chaves antigas (C1 P2-11) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ aborto de rekey");
    uint8_t tampered[1600];
    std::memcpy(tampered, h.ap.last_group, h.ap.last_group_len);
    tampered[24] = static_cast<uint8_t>(h.ap.last_group[24] + 1);
    tampered[40] ^= 0xFF;
    h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50);
    h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50);
    CHECK(h.drv.group_mic_failures() == 2, "2 falhas de MIC em grupo");
    uint32_t t = 20000;
    h.drv.poll(t);  // start_rekey, prazo de 5 s
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::HANDSHAKE, "rekey iniciado");
    bool back = false;
    for (int i = 0; i < 100; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) {
            back = true;
            break;
        }
        t += 100;
    }
    CHECK(back && h.drv.connected(), "rekey abortado volta a CONNECTED com as chaves antigas");
    CHECK(h.drv.rekey_count() == 0, "nenhum rekey concluido");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP mantido apos aborto");
    // As chaves antigas seguem validas: unicast com a PTK antiga e aceito.
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "unicast com chaves antigas apos aborto");
    CHECK(h.ap.replay_dropped == 0, "sem drop por replay apos aborto");
}

// ---------------------------------------------------------------------------
// C1 P2-13: PN CCMP perto do wrap recusa transmitir e forca o rekey antes
// de qualquer reuso de nonce.
// ---------------------------------------------------------------------------
void test_pn_wrap_forces_rekey() {
    std::printf("-- PN perto do wrap recusa transmitir e forca rekey (C1 P2-13) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ PN");
    const uint64_t near_wrap = wifi_qca95xx::Qca95xxPcieDriver::kPnRekeyAt;
    h.drv.set_tx_pn_for_test(near_wrap - 1, near_wrap - 1);
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "quadro com PN limite-1 transmitido");
    CHECK(!h.drv.send(eth, sizeof(eth)), "quadro no limite do PN recusado (sem reuso de nonce)");
    CHECK(h.drv.tx_pn_ptk_for_test() == near_wrap, "PN nao avancou alem do limite");
    uint32_t t = 20000;
    h.drv.poll(t);  // CONNECTED -> pn_exhausted_ -> start_rekey
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::HANDSHAKE, "rekey forcado pelo PN");
    h.ap.prime_rekey_m1();
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "rekey por PN conclui");
    CHECK(h.drv.rekey_count() == 1, "1 rekey por PN");
    CHECK(h.drv.tx_pn_ptk_for_test() == 1, "PN zerado apos rekey");
    CHECK(h.drv.send(eth, sizeof(eth)), "transmissao volta apos rekey");
    CHECK(h.ap.replay_dropped == 0, "sem drop por replay apos rekey por PN");
}

// ---------------------------------------------------------------------------
// C2 P2-5: replay de M2 e de M4 e rejeitado pelo AP (nenhuma M3 nova,
// nenhuma aceitacao nova).
// ---------------------------------------------------------------------------
void test_eapol_replay_m2_m4() {
    std::printf("-- replay de M2/M4 rejeitado pelo AP (C2 P2-5) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ replay de M2/M4");
    CHECK(h.ap.last_m2_len == 99 && h.ap.last_m4_len == 99, "M2/M4 guardadas pelo AP");
    const int m3_before = h.ap.m3_sent;
    h.ap.on_m2(h.ap.last_m2, h.ap.last_m2_len);
    CHECK(h.ap.m3_sent == m3_before, "M2 repetida nao gera outra M3");
    const int m4_before = h.ap.m4_accepted;
    h.ap.on_m4(h.ap.last_m4, h.ap.last_m4_len);
    CHECK(h.ap.m4_accepted == m4_before, "M4 repetida nao e aceita de novo");
    CHECK(h.ap.handshake_done, "handshake segue estabelecido");
    CHECK(h.drv.connected(), "driver segue conectado");
}

// ---------------------------------------------------------------------------
// P1-1 (lado driver): o cofre e ligado de verdade — connect(save=true)
// persiste cifrado; um driver novo (reboot simulado) reconecta pelo cofre
// sem a senha em RAM; cofre trancado cai para RAM sem afirmar persistencia.
// ---------------------------------------------------------------------------
void test_vault_wiring() {
    std::printf("-- cofre ligado de verdade (P1-1) --\n");
    persist::SilentPersistStore pstore;
    pstore.mount_rw();
    wifi_saved::WifiSavedStore vault1;
    vault1.bind(wifi_saved::backend_for(&pstore));
    vault1.set_entropy(&vault_test_random, nullptr);
    CHECK(vault1.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock");
    {
        Harness h;
        CHECK(h.setup(), "setup");
        h.drv.set_saved_store(&vault1);
        CHECK(h.drv.has_saved_store(), "driver com cofre ligado");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com save e cofre");
        CHECK(vault1.contains("Casa-5G"), "cofre: rede persistida cifrada");
        CHECK(h.drv.saved_in_vault("Casa-5G"), "driver: rede marcada como persistida");
        char pass[64]{};
        const size_t n = vault1.reveal("Casa-5G", pass, sizeof(pass));
        CHECK(n == 15 && std::memcmp(pass, "senha-teste-123", 15) == 0, "cofre: reveal devolve a senha");
        crypto::secure_zero(pass, sizeof(pass));
        // A senha NAO fica em RAM: o perfil em RAM tem passphrase vazia.
        CHECK(h.drv.saved_count() == 1, "perfil em RAM existe (sem senha)");
        CHECK(h.drv.saved_list()[0].passphrase[0] == 0, "RAM sem senha em claro (so no cofre)");
        CHECK(h.drv.saved_list()[0].in_vault, "perfil marcado in_vault");
        h.drv.disconnect();
    }
    // Reboot simulado: driver novo, cofre novo no MESMO backend (disco).
    wifi_saved::WifiSavedStore vault2;
    vault2.bind(wifi_saved::backend_for(&pstore));
    vault2.set_entropy(&vault_test_random, nullptr);
    CHECK(vault2.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock apos reboot");
    CHECK(vault2.contains("Casa-5G"), "cofre: rede sobrevive ao reboot");
    {
        Harness h;
        CHECK(h.setup(), "setup apos reboot");
        h.drv.set_saved_store(&vault2);
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        // reconnect_auto sem nunca passar a senha: vem do cofre.
        CHECK(h.drv.reconnect_auto(5000), "reconnect_auto pelo cofre apos reboot");
        CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100), "reconectado com DHCP pelo cofre");
        // Esquecer remove do cofre tambem.
        CHECK(h.drv.forget_network("Casa-5G", 9000), "forget_network com cofre");
        CHECK(!vault2.contains("Casa-5G"), "cofre: rede esquecida");
        CHECK(h.drv.saved_count() == 0, "RAM: perfil esquecido");
    }
    // Cofre ligado mas trancado: save cai para RAM (sem afirmar persistencia).
    {
        wifi_saved::WifiSavedStore vault3;
        vault3.bind(wifi_saved::backend_for(&pstore));
        vault3.set_entropy(&vault_test_random, nullptr);
        // Sem unlock: trancado.
        Harness h;
        CHECK(h.setup(), "setup com cofre trancado");
        h.drv.set_saved_store(&vault3);
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com cofre trancado");
        CHECK(!vault3.contains("Casa-5G"), "cofre trancado: nada persistido");
        CHECK(h.drv.saved_list()[0].passphrase[0] != 0, "cofre trancado: perfil em RAM (fallback)");
        CHECK(!h.drv.saved_in_vault("Casa-5G"), "cofre trancado: nao afirma persistencia");
    }
}

// P1-1: perfil salvo em RAM migra para o cofre quando ele e ligado destravado.
void test_vault_migration() {
    std::printf("-- perfil em RAM migra para o cofre ao ligar (P1-1) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com save em RAM (sem cofre)");
    CHECK(h.drv.saved_list()[0].passphrase[0] != 0, "RAM com senha antes do cofre");
    CHECK(!h.drv.saved_in_vault("Casa-5G"), "sem cofre: nada persistido");
    persist::SilentPersistStore pstore;
    pstore.mount_rw();
    wifi_saved::WifiSavedStore vault;
    vault.bind(wifi_saved::backend_for(&pstore));
    vault.set_entropy(&vault_test_random, nullptr);
    CHECK(vault.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock");
    h.drv.set_saved_store(&vault);
    CHECK(vault.contains("Casa-5G"), "migracao: rede no cofre");
    CHECK(h.drv.saved_list()[0].passphrase[0] == 0, "migracao: senha fora da RAM");
    CHECK(h.drv.saved_list()[0].in_vault, "migracao: perfil marcado in_vault");
    char pass[64]{};
    const size_t n = vault.reveal("Casa-5G", pass, sizeof(pass));
    CHECK(n == 15 && std::memcmp(pass, "senha-teste-123", 15) == 0, "migracao: senha intacta no cofre");
    crypto::secure_zero(pass, sizeof(pass));
}

// Integracao (login + flyout): a lista de redes salvas e reconstruida a
// partir do cofre destravado apos o reboot (sync_saved_from_vault); a
// senha continua so no cofre e a entrada sincronizada conecta por reveal.
void test_vault_sync_saved_list() {
    std::printf("-- sync da lista de salvas a partir do cofre (integracao) --\n");
    persist::SilentPersistStore pstore;
    pstore.mount_rw();
    wifi_saved::WifiSavedStore vault1;
    vault1.bind(wifi_saved::backend_for(&pstore));
    vault1.set_entropy(&vault_test_random, nullptr);
    CHECK(vault1.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock");
    CHECK(vault1.save("Casa-5G", "senha-teste-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0xFF, 1000), "cofre: save Casa-5G");
    CHECK(vault1.save("Rede-Oculta", "senha-oculta-123", wifi_qca95xx::Security::WPA2_PSK, true, true, 0xFF, 1000), "cofre: save oculta");
    CHECK(vault1.save("So-Manual", "senha-manual-123", wifi_qca95xx::Security::WPA2_PSK, false, false, 0xFF, 1000), "cofre: save sem auto-connect");
    // Reboot simulado: driver novo, cofre novo no mesmo backend (disco).
    wifi_saved::WifiSavedStore vault2;
    vault2.bind(wifi_saved::backend_for(&pstore));
    vault2.set_entropy(&vault_test_random, nullptr);
    CHECK(vault2.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock apos reboot");
    {
        Harness h;
        CHECK(h.setup(), "setup apos reboot");
        h.drv.set_saved_store(&vault2);
        CHECK(h.drv.saved_count() == 0, "antes do sync: lista vazia apos reboot");
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 3, "sync: 3 salvas na lista apos reboot");
        const wifi_qca95xx::SavedProfile* casa = nullptr;
        const wifi_qca95xx::SavedProfile* oculta = nullptr;
        const wifi_qca95xx::SavedProfile* manual = nullptr;
        for (size_t i = 0; i < wifi_qca95xx::Qca95xxPcieDriver::MAX_SAVED; ++i) {
            const auto& sp = h.drv.saved_list()[i];
            if (!sp.used) continue;
            CHECK(sp.in_vault, "sync: entrada marcada in_vault");
            CHECK(sp.passphrase[0] == 0, "sync: senha nao em RAM");
            if (kstd::streq(sp.ssid, "Casa-5G")) casa = &sp;
            if (kstd::streq(sp.ssid, "Rede-Oculta")) oculta = &sp;
            if (kstd::streq(sp.ssid, "So-Manual")) manual = &sp;
        }
        CHECK(casa && oculta && manual, "sync: as 3 redes presentes");
        CHECK(oculta && oculta->hidden, "sync: oculta preserva hidden");
        CHECK(casa && !casa->hidden, "sync: visivel nao marcada oculta");
        CHECK(manual && !manual->auto_connect, "sync: sem auto-connect preservado");
        // Entrada sincronizada conecta sem a senha em RAM (reveal do cofre).
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(h.drv.connect("Casa-5G", "", false, 1000), "sync: conecta pela entrada do cofre");
        CHECK(h.drv.connected(), "sync: conectado apos reveal");
        h.drv.disconnect();
        // Poda: esquecida no cofre some da lista no proximo sync.
        CHECK(vault2.forget("So-Manual", 9000), "cofre: forget So-Manual");
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 2, "sync: poda remove esquecida");
        bool manual_gone = true;
        for (size_t i = 0; i < wifi_qca95xx::Qca95xxPcieDriver::MAX_SAVED; ++i)
            if (h.drv.saved_list()[i].used && kstd::streq(h.drv.saved_list()[i].ssid, "So-Manual")) manual_gone = false;
        CHECK(manual_gone, "sync: So-Manual fora da lista");
        // Sync idempotente: segunda chamada nao duplica nem rebaixa as
        // entradas do cofre para RAM (senha continua fora da RAM).
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 2, "sync: idempotente");
        for (size_t i = 0; i < wifi_qca95xx::Qca95xxPcieDriver::MAX_SAVED; ++i) {
            const auto& sp = h.drv.saved_list()[i];
            if (!sp.used) continue;
            CHECK(sp.in_vault, "sync: entrada segue in_vault apos 2o sync");
            CHECK(sp.passphrase[0] == 0, "sync: senha segue fora da RAM apos 2o sync");
        }
    }
    // Cofre trancado: sync nao faz nada (fail-closed).
    {
        wifi_saved::WifiSavedStore vault3;
        vault3.bind(wifi_saved::backend_for(&pstore));
        vault3.set_entropy(&vault_test_random, nullptr);
        Harness h;
        CHECK(h.setup(), "setup com cofre trancado");
        h.drv.set_saved_store(&vault3);
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 0, "sync: cofre trancado nao lista nada");
    }
}

// C2 P2-5: reconnect_auto com perfil oculto (fora da varredura) conecta por
// probe dirigido.
void test_reconnect_auto_hidden() {
    std::printf("-- reconnect_auto com perfil oculto (C2 P2-5) --\n");
    Harness h;
    static const uint8_t kB[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x05};
    CHECK(h.setup("Rede-Oculta", "senha-teste-123", false, kB), "setup AP oculto");
    CHECK(h.drv.connect_hidden("Rede-Oculta", "senha-teste-123", true, 1000),
          "connect oculta com save");
    CHECK(h.drv.saved_count() == 1, "perfil oculto salvo");
    CHECK(h.drv.saved_list()[0].hidden, "perfil marcado oculto");
    // Simula reboot do radio: limpa a varredura (a rede some do scan).
    h.drv.set_radio_enabled(false);
    CHECK(h.drv.scan_count() == 0, "radio off limpa a varredura");
    h.drv.set_radio_enabled(true);
    // reconnect_auto: passo 2 (rede fora da varredura -> probe dirigido).
    CHECK(h.drv.reconnect_auto(5000), "reconnect_auto com perfil oculto");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100), "oculta reconectada por probe");
}

int run_all() {
    test_init_radio();
    test_no_fake_networks();
    test_scan();
    test_connect_wpa2_dhcp();
    test_wrong_password();
    test_short_password_no_rng_no_transport();
    test_open_network();
    test_hidden_network();
    test_wpa3_refused();
    test_reconnect_auto();
    test_airplane_mode();
    test_ccmp_tamper();
    test_async_api();
    test_detect_ready();
    // Correcao dos achados dos 2 criticos (C1/C2) + cofre (P1-1):
    test_plain_data_rejected_wpa2();
    test_eapol_junk_survives();
    test_forged_m3_recovery();
    test_downgrade_blocked();
    test_ssid_validation();
    test_ssid_32_bytes();
    test_pn_first_frame();
    test_dhcp_origin_and_xid();
    test_dhcp_wrong_xid();
    test_dhcp_nak();
    test_pmk_zeroed_on_failure();
    test_rng_failures_visible();
    test_deauth_disassoc();
    test_group_rekey();
    test_rekey_abort_keeps_keys();
    test_pn_wrap_forces_rekey();
    test_eapol_replay_m2_m4();
    test_vault_wiring();
    test_vault_migration();
    test_vault_sync_saved_list();
    test_reconnect_auto_hidden();
    std::printf("TOTAL: %d verificacoes, %d ok, %d falhas\n", g_run, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

} // namespace wifi_radio_tests

#ifndef WIFI_BT_RADIO_TESTS_NO_MAIN
int main() {
    std::printf("GiraOS Wi-Fi QCA9565 — testes do radio (host only)\n");
    return wifi_radio_tests::run_all();
}
#endif

#endif // WIFI_BT_RADIO_TESTS_HPP
