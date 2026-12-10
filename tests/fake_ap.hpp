#pragma once
// GiraOS Elite v4.5 — AP Wi-Fi simulado (FakeAp) + construtores de quadros 802.11,
// extraidos de tests/wifi_bt_radio_tests.hpp para serem reutilizados pelo simulador
// do host (tests/a11y_wifi_bt_tests.hpp) sem os stubs de HAL daquele teste.
// Nao ha RF real: os quadros trafegam pelo transporte em memoria.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../net/wifi_qca95xx_pcie.hpp"
#include "../net/wpa2.hpp"
#include "../net/dhcp.hpp"
#include "../net/proto.hpp"
#include "../net/wps_eap.hpp"
#include "wps_registrar_sim.hpp"

namespace wifi_fake_ap {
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

    bool verify_mic(const wpa2::Ptk& p, const uint8_t* frame, size_t len) const {
        if (len < 99) return false;
        uint8_t copy[512];
        if (len > sizeof(copy)) return false;
        std::memcpy(copy, frame, len);
        std::memset(copy + 81, 0, 16);
        uint8_t mic[20];
        if (sae) crypto::aes_cmac128(p.kck, copy, len, mic);
        else wpa2::hmac_sha1(p.kck, 16, copy, len, mic);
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
        net::wr16(out + 5, sae ? 0x008B : 0x008A); // Pairwise | ACK | MIC (v3 CMAC; v2 HMAC-SHA1)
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
        net::wr16(out + 5, sae ? 0x13CB : 0x13CA); // Pairwise|Install|ACK|MIC|Secure|EncData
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
        if (sae) crypto::aes_cmac128(ptk.kck, copy, 131, mic);
        else wpa2::hmac_sha1(ptk.kck, 16, copy, 131, mic);
        std::memcpy(out + 81, mic, 16);
        out_len = 131;
    }

    // ---- WPA3-SAE (AP): espelho do driver. Commit e confirm seguem IEEE 802.11-2020
    // 12.4.8: commit = auth seq 1 e confirm = auth seq 2, nos dois sentidos.
    // Modo: configure_sae() antes de injetar quadros. Commit e confirm do AP usam
    // escalares fixos (teste deterministico).
    void configure_sae(const char* s, const char* pass, const uint8_t b[6]) {
        configure(s, pass, false, b);
        sae = true;
    }
    // Quadro de auth SAE do AP para a STA: receptor = STA (addr1), origem = BSSID (addr2).
    // Montado aqui de proposito (nao pelo builder do driver) para o teste nao herdar
    // um bug de enderecamento do lado que esta sendo testado.
    void sae_send(uint16_t seq, const uint8_t* body, size_t body_len, uint8_t status) {
        uint8_t out[160];
        if (body_len > sizeof(out) - 30) return;
        out[0] = 0xB0; out[1] = 0x00; out[2] = 0x00; out[3] = 0x00;
        std::memcpy(out + 4, sta_mac, 6);
        std::memcpy(out + 10, bssid, 6);
        std::memcpy(out + 16, bssid, 6);
        out[22] = 0x00; out[23] = 0x00;
        out[24] = 0x03; out[25] = 0x00;                                 // algoritmo SAE
        out[26] = static_cast<uint8_t>(seq & 0xFF); out[27] = static_cast<uint8_t>(seq >> 8);
        out[28] = status; out[29] = 0x00;
        if (body_len) std::memcpy(out + 30, body, body_len);
        enqueue(out, 30 + body_len);
    }
    void on_sae_auth(const uint8_t* f, size_t n) {
        const uint16_t seq = static_cast<uint16_t>(f[26] | (f[27] << 8));
        const size_t body = n - 30;
        std::memcpy(sta_mac, f + 10, 6);
        if (seq == 1 && body == 98) {
            if (f[30] != 19 || f[31] != 0) { sae_send(1, nullptr, 0, 77); return; }  // grupo nao suportado
            sae_commit_done = false;
            sae_auth_done = false;
            ap_sae.wipe();
            if (!ap_sae.begin(reinterpret_cast<const uint8_t*>(ssid), std::strlen(ssid),
                              reinterpret_cast<const uint8_t*>(passphrase), std::strlen(passphrase),
                              sta_mac, bssid)) return;
            uint8_t rand_ap[32], mask_ap[32];
            for (int i = 0; i < 32; ++i) {
                rand_ap[i] = static_cast<uint8_t>(0x5A ^ i);
                mask_ap[i] = static_cast<uint8_t>(0x3C + 7 * i);
            }
            uint8_t cs[32], ce[64], rb[98];
            if (!ap_sae.make_commit_fixed(rand_ap, mask_ap, cs, ce)) return;
            if (!ap_sae.process_peer_commit(f + 32, f + 64)) { sae_send(1, nullptr, 0, 1); return; }
            rb[0] = 19; rb[1] = 0;
            std::memcpy(rb + 2, cs, 32);
            std::memcpy(rb + 34, ce, 64);
            sae_send(1, rb, sizeof(rb), 0);     // commit do AP (seq 1)
            sae_commit_done = true;
            return;
        }
        if (seq == 2 && body == 34 && sae_commit_done) {
            const uint16_t psc = static_cast<uint16_t>(f[30] | (f[31] << 8));
            if (!ap_sae.verify_peer_confirm(psc, f + 32)) { sae_send(2, nullptr, 0, 1); return; }  // senha errada
            const uint16_t sc = ap_sae.next_send_confirm();
            uint8_t conf[32], cb[34];
            if (!ap_sae.make_confirm(sc, conf)) return;
            cb[0] = static_cast<uint8_t>(sc & 0xFF); cb[1] = static_cast<uint8_t>(sc >> 8);
            std::memcpy(cb + 2, conf, 32);
            sae_send(2, cb, sizeof(cb), 0);     // confirm do AP
            std::memcpy(sae_pmk, ap_sae.pmk(), 32);
            sae_auth_done = true;
        }
    }
    // ---- WPS (AP registrar simulado): EAP-WSC sobre 802.1X, depois WPA2 normal.
    // enable_wps(pin): PBC aceita qualquer PIN; no fluxo PIN o enrollee precisa usar o mesmo.
    void enable_wps(const char* pin) {
        wps_ap = true;
        wps_pin_cfg = pin;
    }
    void wps_eap_send(const uint8_t* eap, size_t n) { enqueue_eapol(eap, n); }
    void wps_begin() {
        wps_active = true;
        wps_done = false;
        wps_id = 1;
        wps_reg = wps_sim::Registrar();
        wps_reg.pin = wps_pin_cfg;
        wps::Credential& c = wps_reg.cred;
        c = wps::Credential{};
        c.ssid_len = static_cast<uint8_t>(std::strlen(ssid));
        std::memcpy(c.ssid, ssid, c.ssid_len);
        c.net_key_len = static_cast<uint8_t>(std::strlen(passphrase));
        std::memcpy(c.net_key, passphrase, c.net_key_len);
        c.auth_type = 0x0020; c.encr_type = 0x0008; c.present = true;
        uint8_t eap[64];
        const size_t n = wpseap::put_eapol_eap(wpseap::kEapRequest, wps_id++, true, wpseap::kEapTypeIdentity,
                                               nullptr, 0, eap, sizeof(eap));
        wps_eap_send(eap, n);
    }
    void wps_fail_send() {
        uint8_t eap[16];
        const size_t n = wpseap::put_eapol_eap(wpseap::kEapFailure, wps_id++, false, 0, nullptr, 0, eap, sizeof(eap));
        wps_eap_send(eap, n);
        wps_active = false;
        ++wps_failures;
    }
    void on_wps_eap(const uint8_t* eapol, size_t elen) {
        wpseap::EapView ev;
        if (!wpseap::parse_eap(eapol, elen, ev) || ev.code != wpseap::kEapResponse || !ev.has_type) return;
        uint8_t eap[1200];
        if (ev.type == wpseap::kEapTypeIdentity) {
            const size_t n = wpseap::build_wsc(wpseap::kEapRequest, wps_id++, wpseap::kOpStart, nullptr, 0, eap, sizeof(eap));
            wps_eap_send(eap, n);
            return;
        }
        wpseap::WscView w;
        if (!wpseap::parse_wsc(ev, w)) return;
        if (w.opcode == wpseap::kOpNack) { wps_fail_send(); return; }
        if (w.opcode == wpseap::kOpDone) {
            if (!wps_reg.on_done(w.msg, w.mlen)) { wps_fail_send(); return; }
            const size_t n = wpseap::put_eapol_eap(wpseap::kEapSuccess, wps_id++, false, 0, nullptr, 0, eap, sizeof(eap));
            wps_eap_send(eap, n);
            wps_active = false;
            wps_done = true;
            return;
        }
        if (w.opcode != wpseap::kOpMsg) return;
        uint8_t t = 0;
        if (!wpseap::wsc_message_type(w.msg, w.mlen, t)) return;
        if (t == wps::mt::M1 && wps_hold_m1 && elen <= sizeof(wps_held)) {   // PIN gerado no aparelho: espera o teste
            std::memcpy(wps_held, eapol, elen); wps_held_n = elen; return;
        }
        uint8_t out[wps::kMaxMsg];
        size_t ol = 0;
        bool ok = false;
        if (t == wps::mt::M1) ok = wps_reg.on_m1(w.msg, w.mlen, out, ol);
        else if (t == wps::mt::M3) ok = wps_reg.on_m3(w.msg, w.mlen, out, ol);
        else if (t == wps::mt::M5) ok = wps_reg.on_m5(w.msg, w.mlen, out, ol);
        else if (t == wps::mt::M7) ok = wps_reg.on_m7(w.msg, w.mlen, out, ol);
        if (!ok || ol == 0) { wps_fail_send(); return; }
        const size_t n = wpseap::build_wsc(wpseap::kEapRequest, wps_id++, wpseap::kOpMsg, out, ol, eap, sizeof(eap));
        wps_eap_send(eap, n);
    }
    bool wps_ap = false;              // AP aceita WPS (assoc sem RSN dispara o EAP)
    // PIN gerado pelo aparelho: o usuario so digita o PIN no roteador depois de ve-lo. hold_m1 segura o M1
    // (o Registrar deriva as chaves do PIN ao responder o M1) ate release_m1(pin).
    bool wps_hold_m1 = false;
    uint8_t wps_held[1200] = {};
    size_t wps_held_n = 0;
    void release_m1(const char* pin) {
        wps_pin_cfg = pin; wps_reg.pin = pin; wps_hold_m1 = false;
        if (!wps_held_n) return;
        uint8_t copy[1200]; const size_t n = wps_held_n; std::memcpy(copy, wps_held, n); wps_held_n = 0;
        on_wps_eap(copy, n);
    }
    bool wps_active = false;
    bool wps_done = false;            // registrar viu o WSC_Done e mandou EAP-Success
    int wps_failures = 0;
    uint8_t wps_id = 0;
    const char* wps_pin_cfg = "12345670";
    wps_sim::Registrar wps_reg;
    bool sae = false;                 // AP com AKM SAE (WPA3)
    bool sae_commit_done = false;
    bool sae_auth_done = false;
    uint8_t sae_pmk[32] = {};
    wpa3::SaeSession ap_sae;

    void enqueue_eapol(const uint8_t* eapol, size_t len) {
        uint8_t f[1300];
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
        if (sae) {
            std::memcpy(pmk, sae_pmk, 32);   // PMK do SAE (sem senha no 4-Way)
            wpa2::derive_ptk_sha256(pmk, bssid, sta_mac, anonce, snonce, ptk);
        } else {
            wpa2::derive_pmk(passphrase, ssid, pmk);
            wpa2::derive_ptk(pmk, bssid, sta_mac, anonce, snonce, ptk);
        }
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
            if (subtype == 11) { // Authentication (open system ou SAE, algoritmo 3)
                if (std::memcmp(f + 4, bssid, 6) != 0) return;
                if (n >= 30 && f[24] == 0x03 && sae) { on_sae_auth(f, n); return; }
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
                if (sae && !sae_auth_done) return;   // WPA3: assoc so depois do SAE confirmado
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
                bool has_rsn = false;
                for (size_t i = 30u + slen; i + 2 <= n; i += 2u + f[i + 1]) if (f[i] == 48) has_rsn = true;
                if (wps_ap && !has_rsn) { wps_begin(); return; }   // WPS: assoc 802.11 aberta
                wps_active = false;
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
                const size_t on = build_beacon(out, sizeof(out), ssid, bssid, 6, sae ? 2 : (open ? 0 : 1));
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
                if (wps_active && elen >= 4 && eapol[1] == wpseap::kEapolEapPacket) { on_wps_eap(eapol, elen); return; }
                if (elen < 99 || eapol[1] != 0x03 || eapol[4] != 0x02) return;
                const uint16_t ki = net::rd16(eapol + 5);
                if (ki == (sae ? 0x010B : 0x010A)) on_m2(eapol, elen);
                else if (ki == (sae ? 0x030B : 0x030A)) on_m4(eapol, elen);
                return;
            }
            if (ethertype == 0x0800) on_ip_packet(plain + 8, plain_len - 8);
            return;
        }
    }
};

// ------------------------------------------------------------------ harness
} // namespace wifi_fake_ap
