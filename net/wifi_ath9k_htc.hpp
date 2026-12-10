#pragma once
// [§4 GiraOS v2.4 — CONGELADO] v2.5: o xHCI ja faz bulk (pendrives, arch/usb_msc.hpp), mas este
// driver ainda nao esta ligado a ele (falta isocrono e a ligacao de endpoints de classe).
// NAO anunciar Bluetooth/Wi-Fi como funcionais ate T-31 implementar xHCI bulk/isoc real.
#define GIRAOS_FROZEN_MISSING_TRANSPORT 1
// GiraOS Elite v2.2 — Driver Wi-Fi: Atheros AR9271 via ath9k_htc (USB).
//
// ESCOLHA DA FAMILIA (justificativa completa em
// `DECISAO-WIFI-ATH9K-HTC.md`): UMA familia — ath9k_htc / AR9271
// (USB 0x0CF3:0x9271, 802.11n 2,4 GHz 1x1). Por que ela, e nao
// iwlwifi (Intel AX200/AX210) nem rtw88/mt76:
//   * firmware REDISTRIBUIVEL e de codigo aberto: o blob
//     `ath9k_htc/htc_9271-1.4.0.fw` vem do linux-firmware
//     (licencas LICENCE.atheros_firmware /
//     LICENCE.open-ath9k-htc-firmware; o firmware em si e aberto —
//     projeto open-ath9k-htc-firmware) e o driver Linux e 100%
//     aberto. O iwlwifi exige ucode proprietario grande, PCIe com
//     MSI-X e toda a maquinaria 802.11ax; o AR9271 e soft-MAC
//     (o host faz o MLME 802.11 — que o GiraOS ja tem em
//     `wifi_assoc.hpp`) sobre USB bulk, o transporte mais simples
//     que o xHCI do GiraOS pode vir a falar.
//   * o GiraOS ja conhece o chip: a tabela `wdb` tem o AR9271
//     (driver "ath9k_htc", firmware "ath9k_htc/htc_9271-1.4.0.fw").
//   * limite honesto: 802.11n 2,4 GHz 1x1 — nao e Wi-Fi 6. A troca
//     e deliberada: um driver pequeno e verificavel agora, em vez
//     de um driver 802.11ax que ninguem consegue validar aqui.
//
// O que existe aqui (esqueleto + firmware + deteccao):
//   * deteccao USB por VID:PID via `wdb` (0x0CF3:0x9271) e por
//     classe generica recusada (Wi-Fi USB nao tem classe padrao —
//     VID:PID desconhecido NAO e inventado como AR9271);
//   * carregamento de firmware com SHA-256 FIXADO via
//     `fwverify::verify` (manifesto): sem hash fixado, UNPINNED e
//     o driver recusa. O hash real do blob do linux-firmware NAO
//     vem embutido aqui — ninguem nesta frente mediu o blob; o
//     operador fixa o hash com `sha256sum` da copia confiavel e o
//     registra no manifesto de `/disco/firmware/` (ver
//     `DECISAO-WIFI-ATH9K-HTC.md` §4). Nos testes, o hash e fixado
//     a partir do blob falso, o que prova o fluxo sem inventar
//     o hash real;
//   * download do firmware em blocos de 512 bytes por controle EP0
//     (apos o download o dispositivo re-enumera — comportamento do
//     ath9k_htc — e o driver volta a DETECTED para a segunda fase);
//   * protocolo HTC (Host-Target Communication, `htc_hst.h` do
//     Linux): `htc_frame_hdr` de 8 bytes (endpoint, flags,
//     payload_len BE16, control[4]), mensagem Ready (credits,
//     credit_size, max_endpoints) e endpoints 0 (controle) / 1 (WMI);
//   * WMI (`wmi.h` do Linux): `wmi_cmd_hdr` (command_id BE16,
//     seq_no BE16), comandos ECHO 0x0001 / GET_FW_VERSION 0x0003 /
//     ATH_INIT 0x0006 / START_RECV 0x000C e eventos TGT_RDY 0x1001,
//     TXSTATUS 0x1007; todos os campos multi-byte em big-endian
//     (o alvo e Tensilica/MIPS);
//   * MLME 802.11 do host (soft-MAC): parse de beacon/probe
//     response (SSID, canal, RSN/WPA), montagem de Authentication
//     (open system) e Association Request, parse das respostas, e
//     quadros de dados EAPOL (LLC/SNAP EtherType 0x888E) para o
//     `wifiassoc::Associator` via `RadioBackend`.
//   * tag de TX USB 0x697e (ATH_USB_TX_STREAM_MODE_TAG, `hif_usb.c`)
//     prefixada aos quadros de dados no bulk OUT.
//
// O que NAO existe / NAO foi testado (ver relatorio): o datapath
// 802.11 real (TX/RX de RF, calibracao, tabelas de taxa, AMPDU,
// roaming, 802.11r/k/v), a remocao do cabecalho de status de RX
// (o layout exato do `ath9k_htc_rx_status` varia com o build do
// firmware — o RX aqui assume quadro 802.11 puro e esta marcado),
// e qualquer teste em hardware fisico ou QEMU. O `FakeHtcUsb` dos
// testes simula o comportamento documentado do firmware, nao o
// hardware.
//
// Freestanding: "../include/types.hpp", "../arch/wireless_db.hpp",
// "wifi_detect.hpp", "wifi_assoc.hpp" e "fw_verify.hpp".
#include "../include/types.hpp"
#include "../arch/wireless_db.hpp"
#include "wifi_detect.hpp"
#include "wifi_assoc.hpp"
#include "fw_verify.hpp"

namespace ath9khtc {

static constexpr uint16_t AR9271_VID = 0x0CF3;
static constexpr uint16_t AR9271_PID = 0x9271;
static constexpr const char* FIRMWARE_FILE = "ath9k_htc/htc_9271-1.4.0.fw";
static constexpr size_t FW_MAX_BYTES = 2u * 1024u * 1024u;  // teto do blob (o real tem ~50 KiB)
static constexpr size_t FW_CHUNK = 512;                    // blocos de download por EP0
static constexpr uint16_t USB_TX_STREAM_TAG = 0x697E;       // ATH_USB_TX_STREAM_MODE_TAG

// HTC (htc_hst.h): endpoints e flags.
static constexpr uint8_t HTC_EP_CONTROL = 0;
static constexpr uint8_t HTC_EP_WMI = 1;
static constexpr uint8_t HTC_EP_DATA = 2;  // endpoint de dados (htc.h: ENDPOINT2)
static constexpr uint8_t HTC_FLAGS_RECV_TRAILER = (1 << 1);
static constexpr uint16_t HTC_MSG_READY_ID = 0x0001;

// WMI (wmi.h): comandos e eventos verificados no fonte do Linux.
static constexpr uint16_t WMI_ECHO_CMDID = 0x0001;
static constexpr uint16_t WMI_GET_FW_VERSION_CMDID = 0x0003;
static constexpr uint16_t WMI_ATH_INIT_CMDID = 0x0006;
static constexpr uint16_t WMI_START_RECV_CMDID = 0x000C;
static constexpr uint16_t WMI_TGT_RDY_EVENTID = 0x1001;

enum class State : uint8_t {
    ABSENT = 0,
    DETECTED,       // chip identificado, firmware nao verificado
    FW_VERIFIED,    // SHA-256 confere, pronto para download
    FW_DOWNLOADED,  // blob enviado; aguardando re-enumeracao
    HTC_READY,      // mensagem Ready recebida (creditos validos)
    WMI_READY,      // ECHO + versao do firmware respondidos
    READY,          // TGT_RDY recebido: pode varrer/associar
    SCANNING,
    ASSOCIATING,
    ASSOCIATED,
    FAILED,
};

inline const char* state_name(State s) {
    switch (s) {
        case State::DETECTED: return "detectado (firmware pendente)";
        case State::FW_VERIFIED: return "firmware verificado";
        case State::FW_DOWNLOADED: return "firmware enviado (re-enumerando)";
        case State::HTC_READY: return "HTC pronto";
        case State::WMI_READY: return "WMI pronto";
        case State::READY: return "pronto";
        case State::SCANNING: return "varrendo";
        case State::ASSOCIATING: return "associando";
        case State::ASSOCIATED: return "associado";
        case State::FAILED: return "falhou";
        default: return "ausente";
    }
}

// ------------------------------------------------------------------ HTC/WMI
// Cabecalho HTC de 8 bytes (htc_hst.h, __packed): endpoint, flags,
// payload_len BE16, control[4] zerado no envio.
inline size_t build_htc_frame(uint8_t epid, const uint8_t* payload, uint16_t plen,
                              uint8_t* out, size_t cap) {
    if (!out || cap < static_cast<size_t>(8 + plen)) return 0;
    out[0] = epid;
    out[1] = 0;
    out[2] = static_cast<uint8_t>(plen >> 8);
    out[3] = static_cast<uint8_t>(plen & 0xFFu);
    out[4] = out[5] = out[6] = out[7] = 0;
    if (plen && payload) memcpy(out + 8, payload, plen);
    return static_cast<size_t>(8 + plen);
}
inline bool parse_htc_frame(const uint8_t* d, size_t n, uint8_t* epid_out,
                            const uint8_t** payload_out, uint16_t* plen_out) {
    if (!d || n < 8) return false;
    uint16_t plen = static_cast<uint16_t>((d[2] << 8) | d[3]);
    if (static_cast<size_t>(8 + plen) > n) return false;
    if (epid_out) *epid_out = d[0];
    if (payload_out) *payload_out = d + 8;
    if (plen_out) *plen_out = plen;
    return true;
}

// Mensagem Ready do alvo (endpoint 0): message_id BE16, credits BE16,
// credit_size BE16, max_endpoints, pad. Valida os creditos.
inline bool parse_htc_ready(const uint8_t* payload, uint16_t plen,
                            uint16_t* credits_out, uint16_t* credit_size_out,
                            uint8_t* max_ep_out) {
    if (!payload || plen < 8) return false;
    uint16_t msg_id = static_cast<uint16_t>((payload[0] << 8) | payload[1]);
    uint16_t credits = static_cast<uint16_t>((payload[2] << 8) | payload[3]);
    uint16_t csize = static_cast<uint16_t>((payload[4] << 8) | payload[5]);
    uint8_t max_ep = payload[6];
    if (msg_id != HTC_MSG_READY_ID) return false;
    if (credits == 0 || csize < 64 || max_ep < 2) return false;
    if (credits_out) *credits_out = credits;
    if (credit_size_out) *credit_size_out = csize;
    if (max_ep_out) *max_ep_out = max_ep;
    return true;
}

// Cabecalho WMI de 4 bytes (wmi.h, __packed): command_id BE16, seq BE16.
inline size_t build_wmi_cmd(uint16_t cmd_id, uint16_t seq, const uint8_t* params, uint16_t plen,
                            uint8_t* out, size_t cap) {
    if (!out || cap < static_cast<size_t>(4 + plen)) return 0;
    out[0] = static_cast<uint8_t>(cmd_id >> 8);
    out[1] = static_cast<uint8_t>(cmd_id & 0xFFu);
    out[2] = static_cast<uint8_t>(seq >> 8);
    out[3] = static_cast<uint8_t>(seq & 0xFFu);
    if (plen && params) memcpy(out + 4, params, plen);
    return static_cast<size_t>(4 + plen);
}

// ------------------------------------------------------------------ 802.11
// Parse de beacon / probe response. Devolve false quando nao e um
// quadro de gerenciamento valido. RSSI: o quadro nao carrega RSSI —
// `out.rssi_dbm` fica em -100 (desconhecido) ate o cabecalho de
// status de RX ser implementado; nunca se inventa um valor.
inline bool parse_mgmt_frame(const uint8_t* f, size_t n, wifiassoc::Network& out) {
    out = wifiassoc::Network{};
    if (!f || n < 36) return false;
    uint8_t type = static_cast<uint8_t>((f[0] >> 2) & 0x03);
    uint8_t subtype = static_cast<uint8_t>((f[0] >> 4) & 0x0F);
    if (type != 0) return false;  // so gerenciamento
    if (subtype != 8 && subtype != 5) return false;  // beacon / probe resp
    memcpy(out.bssid, f + 10, 6);  // addr2 = BSSID (no beacon)
    // IEs apos cabecalho (24) + fixos (12): timestamp 8, interval 2, caps 2.
    size_t i = 36;
    bool have_ssid = false;
    while (i + 2 <= n) {
        uint8_t id = f[i], len = f[i + 1];
        if (i + 2 + len > n) break;
        const uint8_t* v = f + i + 2;
        if (id == 0) {  // SSID
            if (len > 32) return false;
            memcpy(out.ssid, v, len);
            out.ssid[len] = 0;
            have_ssid = true;
        } else if (id == 3 && len >= 1) {  // DS Parameter Set: canal
            out.channel = v[0];
            out.band = (v[0] <= 14) ? 2 : 5;
        } else if (id == 48) {  // RSN: WPA2
            out.rsn = true;
        } else if (id == 221 && len >= 4 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xF2 && v[3] == 0x01) {
            out.wpa = true;  // WPA (vendor IE, OUI Microsoft, tipo 1)
        }
        i += 2 + len;
    }
    if (!have_ssid) return false;
    out.open = !out.rsn && !out.wpa;
    out.rssi_dbm = -100;  // desconhecido (ver cabecalho)
    return true;
}

// Authentication open system (seq 1): 24 (cabecalho) + 6 fixos.
inline size_t build_auth_frame(const uint8_t sta[6], const uint8_t bssid[6],
                               uint8_t* out, size_t cap) {
    if (!out || cap < 30) return 0;
    out[0] = 0xB0; out[1] = 0x00;  // mgmt, subtype 11 (auth), ToDS/FromDS 0
    out[2] = 0x00; out[3] = 0x00;  // duration
    memcpy(out + 4, bssid, 6);     // addr1 = destino (AP)
    memcpy(out + 10, sta, 6);      // addr2 = origem (STA)
    memcpy(out + 16, bssid, 6);    // addr3 = BSSID
    out[22] = 0x00; out[23] = 0x00;  // seq/ctl
    out[24] = 0x00; out[25] = 0x00;  // algoritmo: open system
    out[26] = 0x01; out[27] = 0x00;  // seq 1
    out[28] = 0x00; out[29] = 0x00;  // status 0
    return 30;
}

// Authentication com SAE (algoritmo 3). Commit: seq 1 (STA) e seq 2 (AP); confirm: seq 2.
// `body` vem depois do status: grupo+scalar+elemento (commit) ou sc+confirm (confirm).
inline size_t build_sae_auth_frame(const uint8_t sta[6], const uint8_t bssid[6], uint16_t seq,
                                   const uint8_t* body, size_t body_len, uint8_t* out, size_t cap) {
    if (!out || !sta || !bssid || (body_len && !body) || cap < 30 + body_len) return 0;
    out[0] = 0xB0; out[1] = 0x00;
    out[2] = 0x00; out[3] = 0x00;
    memcpy(out + 4, bssid, 6);
    memcpy(out + 10, sta, 6);
    memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    out[24] = 0x03; out[25] = 0x00;                                // algoritmo SAE
    out[26] = static_cast<uint8_t>(seq & 0xFFu); out[27] = static_cast<uint8_t>(seq >> 8);
    out[28] = 0x00; out[29] = 0x00;                                // status 0
    if (body_len) memcpy(out + 30, body, body_len);
    return 30 + body_len;
}

// IE RSN (id 48, 22 bytes): grupo CCMP, pairwise CCMP e AKM PSK (2) ou SAE (8).
// SAE exige PMF: MFPC|MFPR no campo de capacidades (0x00C0 em LE).
inline size_t build_rsn_ie(bool sae, uint8_t* out, size_t cap) {
    if (!out || cap < 22) return 0;
    static const uint8_t kHead[19] = {0x30, 0x14,                    // id 48, tamanho 20
                                      0x01, 0x00,                    // versao 1
                                      0x00, 0x0F, 0xAC, 0x04,        // grupo: CCMP
                                      0x01, 0x00,                    // 1 pairwise
                                      0x00, 0x0F, 0xAC, 0x04,        // pairwise: CCMP
                                      0x01, 0x00,                    // 1 AKM
                                      0x00, 0x0F, 0xAC};             // prefixo do AKM
    memcpy(out, kHead, sizeof(kHead));
    out[19] = sae ? 0x08 : 0x02;
    out[20] = sae ? 0xC0 : 0x00;
    out[21] = 0x00;
    return 22;
}

// Association Request com IE RSN opcional, depois de SSID e taxas.
inline size_t build_assoc_req_frame_rsn(const uint8_t sta[6], const uint8_t bssid[6], const char* ssid,
                                        const uint8_t* rsn, size_t rsn_len, uint8_t* out, size_t cap) {
    size_t slen = ssid ? kstd::strlen(ssid) : 0;
    if (slen > 32 || !out || (rsn_len && !rsn) || cap < 33 + slen + rsn_len) return 0;
    out[0] = 0x00; out[1] = 0x00;
    out[2] = 0x00; out[3] = 0x00;
    memcpy(out + 4, bssid, 6);
    memcpy(out + 10, sta, 6);
    memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    out[24] = 0x01; out[25] = 0x00;                                // caps: ESS
    out[26] = 0x0A; out[27] = 0x00;                                // listen interval 10
    size_t o = 28;
    out[o++] = 0x00; out[o++] = static_cast<uint8_t>(slen);        // SSID IE
    if (slen) { memcpy(out + o, ssid, slen); o += slen; }
    out[o++] = 0x01; out[o++] = 0x01; out[o++] = 0x82;             // taxas: 1 Mbps basica
    if (rsn_len) { memcpy(out + o, rsn, rsn_len); o += rsn_len; }
    return o;
}

// Association Request: 24 + 4 fixos + SSID IE + rates IE (1 Mbps).
inline size_t build_assoc_req_frame(const uint8_t sta[6], const uint8_t bssid[6],
                                    const char* ssid, uint8_t* out, size_t cap) {
    size_t slen = ssid ? kstd::strlen(ssid) : 0;
    if (slen > 32 || !out || cap < 33 + slen) return 0;
    out[0] = 0x00; out[1] = 0x00;  // mgmt, subtype 0 (assoc req)
    out[2] = 0x00; out[3] = 0x00;
    memcpy(out + 4, bssid, 6);
    memcpy(out + 10, sta, 6);
    memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    out[24] = 0x01; out[25] = 0x00;  // caps: ESS
    out[26] = 0x0A; out[27] = 0x00;  // listen interval 10
    size_t o = 28;
    out[o++] = 0x00; out[o++] = static_cast<uint8_t>(slen);  // SSID IE
    if (slen) { memcpy(out + o, ssid, slen); o += slen; }
    out[o++] = 0x01; out[o++] = 0x01; out[o++] = 0x82;  // rates: 1 Mbps basica
    return o;
}

// Quadro de dados EAPOL (ToDS=1): 802.11 data + LLC/SNAP + EAPOL.
inline size_t build_eapol_data_frame(const uint8_t sta[6], const uint8_t bssid[6],
                                     const uint8_t* eapol, size_t elen,
                                     uint8_t* out, size_t cap) {
    if (!out || cap < 32 + elen) return 0;
    out[0] = 0x08; out[1] = 0x01;  // data, ToDS=1
    out[2] = 0x00; out[3] = 0x00;
    memcpy(out + 4, bssid, 6);   // addr1 RA = BSSID
    memcpy(out + 10, sta, 6);    // addr2 TA = STA
    memcpy(out + 16, bssid, 6);  // addr3 DA = BSSID
    out[22] = 0x00; out[23] = 0x00;
    static const uint8_t kLlcSnap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
    memcpy(out + 24, kLlcSnap, 8);
    if (elen && eapol) memcpy(out + 32, eapol, elen);
    return 32 + elen;
}

// Extrai o payload EAPOL de um quadro de dados recebido (ToDS ou
// FromDS). Devolve false quando nao e EAPOL.
inline bool parse_eapol_data_frame(const uint8_t* f, size_t n,
                                   const uint8_t** eapol_out, size_t* elen_out) {
    if (!f || n < 32) return false;
    uint8_t type = static_cast<uint8_t>((f[0] >> 2) & 0x03);
    if (type != 2) return false;  // so dados
    static const uint8_t kLlcSnap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};
    if (memcmp(f + 24, kLlcSnap, 8) != 0) return false;
    if (eapol_out) *eapol_out = f + 32;
    if (elen_out) *elen_out = n - 32;
    return true;
}

// ------------------------------------------------------------------ USB IO
// Transporte USB do dongle. O driver xHCI real implementa estas 4
// operacoes quando ganhar bulk generico (ver `arch/btusb.hpp`,
// `XhciBtOps` — o mesmo padrao); o `FakeHtcUsb` dos testes tambem.
struct HtcUsbIo {
    void* ctx = nullptr;
    bool (*control_out)(void* ctx, const uint8_t* pkt, size_t len) = nullptr;  // EP0: firmware
    bool (*bulk_out)(void* ctx, const uint8_t* pkt, size_t len) = nullptr;     // HTC -> alvo
    bool (*bulk_in)(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) = nullptr;
    bool (*interrupt_in)(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) = nullptr;
};

// ------------------------------------------------------------------ driver
class Driver {
public:
    static constexpr int MAX_NETWORKS = 32;

    void bind(wifidet::Device* dev, HtcUsbIo* io) {
        dev_ = dev;
        io_ = io;
        reset();
    }
    void reset() {
        state_ = dev_ && dev_->present ? State::DETECTED : State::ABSENT;
        has_pinned_ = false;
        fw_len_ = 0;
        fw_major_ = fw_minor_ = 0;
        htc_credits_ = htc_credit_size_ = 0;
        wmi_seq_ = 0;
        n_networks_ = 0;
        selected_ = -1;
        assoc_bssid_set_ = false;
        has_sta_mac_ = false;
        last_error_[0] = 0;
    }
    State state() const { return state_; }
    const char* last_error() const { return last_error_; }
    bool ready() const { return state_ == State::READY || state_ == State::SCANNING || state_ == State::ASSOCIATING || state_ == State::ASSOCIATED; }
    int networks() const { return n_networks_; }
    const wifiassoc::Network& network(int i) const {
        static const wifiassoc::Network empty{};
        if (i < 0 || i >= n_networks_) return empty;
        return networks_[i];
    }
    uint16_t fw_major() const { return fw_major_; }
    uint16_t fw_minor() const { return fw_minor_; }
    size_t fw_len() const { return fw_len_; }

    // Deteccao por VID:PID via wdb. So aceita o AR9271 (driver
    // "ath9k_htc"); qualquer outro VID:PID devolve false sem inventar.
    static bool detect(uint16_t vid, uint16_t pid, wifidet::Device& out) {
        const wdb::Chip* c = wdb::lookup(true, vid, pid);
        if (!c || !kstd::streq(c->driver, "ath9k_htc")) { out = wifidet::Device{}; return false; }
        wifidet::from_chip(out, true, vid, pid, 0, 0, 0, c);
        return true;
    }

    // Fixa o SHA-256 do blob (vem do manifesto; ver cabecalho). Sem
    // isto, `load_firmware()` recusa com UNPINNED.
    void set_pinned_sha(const uint8_t sha256[32]) {
        if (!sha256) return;
        memcpy(pinned_sha_, sha256, 32);
        has_pinned_ = true;
    }
    bool has_pinned_sha() const { return has_pinned_; }

    // Verifica o firmware em /disco/firmware (ou /firmware) contra o
    // hash fixado. Em OK, o blob fica em `scratch` para o download.
    // `scratch_cap` e o tamanho do buffer oferecido; blob maior que
    // ele e TOO_BIG (nunca truncado) e maior que FW_MAX_BYTES tambem.
    fwverify::Reason load_firmware(const fwverify::Reader* reader, fwverify::HashFn hash_fn,
                                   uint8_t* scratch, size_t scratch_cap) {
        if (state_ != State::DETECTED) return fail_reason("firmware fora da fase de deteccao");
        if (!dev_ || !dev_->present) return fail_reason("sem dispositivo");
        fwverify::Pinned pin{};
        kstd::strcpy_safe(pin.name, FIRMWARE_FILE, sizeof(pin.name));
        pin.has_sha = has_pinned_;
        if (has_pinned_) memcpy(pin.sha256, pinned_sha_, 32);
        pin.max_bytes = static_cast<uint32_t>(FW_MAX_BYTES);
        fwverify::VerifyResult r = fwverify::verify(pin, reader, hash_fn, scratch, scratch_cap);
        if (r.reason != fwverify::Reason::OK) {
            kstd::strcpy_safe(last_error_, fwverify::reason_name(r.reason), sizeof(last_error_));
            state_ = State::FAILED;
            return r.reason;
        }
        fw_len_ = r.size_bytes;
        fw_blob_ = scratch;
        state_ = State::FW_VERIFIED;
        return fwverify::Reason::OK;
    }

    // Envia o blob verificado em blocos de 512 bytes por EP0. Apos o
    // ultimo bloco o dispositivo re-enumera com o firmware rodando:
    // o chamador deve chamar `reset()` e `bind()` de novo (o `dev_`
    // continua valido) e depois `pump()` ate HTC_READY.
    bool download_firmware() {
        if (state_ != State::FW_VERIFIED || !fw_blob_ || fw_len_ == 0) return fail("firmware nao verificado");
        if (!io_ || !io_->control_out) return fail("sem IO USB para download");
        size_t off = 0;
        while (off < fw_len_) {
            size_t chunk = fw_len_ - off < FW_CHUNK ? fw_len_ - off : FW_CHUNK;
            if (!io_->control_out(io_->ctx, fw_blob_ + off, chunk)) return fail("download de firmware falhou");
            off += chunk;
        }
        state_ = State::FW_DOWNLOADED;
        return true;
    }

    // Le UM quadro HTC pendente (bulk ou interrupcao) e despacha.
    // Devolve true quando processou um quadro; false quando nao ha
    // quadro (nao e erro) ou quando o quadro e invalido.
    bool pump() {
        if (!io_) return false;
        uint8_t buf[2048];
        size_t len = 0;
        bool got = false;
        if (io_->bulk_in && io_->bulk_in(io_->ctx, buf, sizeof(buf), &len)) got = true;
        else if (io_->interrupt_in && io_->interrupt_in(io_->ctx, buf, sizeof(buf), &len)) got = true;
        if (!got) return false;
        return on_htc_frame(buf, len);
    }

    // Um quadro HTC completo (8 + payload). Endpoint 0 = Ready;
    // endpoint 1 = eventos WMI; endpoint 2 = dados 802.11.
    bool on_htc_frame(const uint8_t* frame, size_t len) {
        uint8_t epid = 0;
        const uint8_t* payload = nullptr;
        uint16_t plen = 0;
        if (!parse_htc_frame(frame, len, &epid, &payload, &plen)) return fail("quadro HTC malformado");
        if (epid == HTC_EP_CONTROL) {
            uint16_t credits = 0, csize = 0;
            uint8_t max_ep = 0;
            if (!parse_htc_ready(payload, plen, &credits, &csize, &max_ep)) return fail("mensagem HTC Ready invalida");
            htc_credits_ = credits;
            htc_credit_size_ = csize;
            state_ = State::HTC_READY;
            return step_wmi_init();
        }
        if (epid == HTC_EP_WMI) return on_wmi_event(payload, plen);
        if (epid == HTC_EP_DATA) return on_data_frame(payload, plen);
        return fail("endpoint HTC desconhecido");
    }

    // Varredura: limpa a lista e passa a coletar beacons via pump().
    bool start_scan() {
        if (!ready()) return fail("Wi-Fi nao esta pronto para varrer");
        n_networks_ = 0;
        state_ = State::SCANNING;
        return true;
    }
    void stop_scan() {
        if (state_ == State::SCANNING) state_ = State::READY;
    }

    // Associa (open system): envia Authentication + Association
    // Request para o BSSID. A resposta chega via pump() e leva a
    // ASSOCIATED (ou FAILED). O handshake WPA2 depois usa o
    // `RadioBackend` (EAPOL por `send_eapol`/`recv_eapol`).
    bool associate(const uint8_t bssid[6], const char* ssid, const uint8_t sta_mac[6]) {
        if (!ready() && state_ != State::SCANNING) return fail("Wi-Fi nao esta pronto para associar");
        if (!bssid || !ssid || !sta_mac) return fail("parametros invalidos");
        memcpy(assoc_bssid_, bssid, 6);
        memcpy(sta_mac_, sta_mac, 6);
        has_sta_mac_ = true;
        assoc_bssid_set_ = true;
        uint8_t frame[128];
        size_t n = build_auth_frame(sta_mac, bssid, frame, sizeof(frame));
        if (!send_htc_data(frame, n)) return fail("falha ao enviar Authentication");
        n = build_assoc_req_frame(sta_mac, bssid, ssid, frame, sizeof(frame));
        if (!send_htc_data(frame, n)) return fail("falha ao enviar Association Request");
        state_ = State::ASSOCIATING;
        return true;
    }

    // MAC da estacao (para o `RadioBackend`): o coordenador injeta o
    // MAC do dispositivo (o mesmo passado a
    // `wifiassoc::Associator::set_identity`). Sem ele, `associate()`
    // via backend recusa — nunca se usa MAC zero em silencio.
    void set_sta_mac(const uint8_t mac[6]) {
        if (!mac) return;
        memcpy(sta_mac_, mac, 6);
        has_sta_mac_ = true;
    }
    bool has_sta_mac() const { return has_sta_mac_; }

    // Adaptador para `wifiassoc::Associator` (scan/EAPOL/associate).
    wifiassoc::RadioBackend backend() {
        wifiassoc::RadioBackend b{};
        b.ctx = this;
        b.scan = &scan_thunk;
        b.send_eapol = &send_eapol_thunk;
        b.recv_eapol = &recv_eapol_thunk;
        b.associate = &associate_thunk;
        return b;
    }

    // Quadros EAPOL recebidos (fila de 4, para o Associator).
    bool recv_eapol(uint8_t* buf, size_t cap, size_t* out_len) {
        if (eapol_n_ <= 0) return false;
        size_t n = eapol_lens_[0];
        if (n > cap) return false;
        memcpy(buf, eapol_queue_[0], n);
        if (out_len) *out_len = n;
        for (int i = 1; i < eapol_n_; ++i) {
            memcpy(eapol_queue_[i - 1], eapol_queue_[i], eapol_lens_[i]);
            eapol_lens_[i - 1] = eapol_lens_[i];
        }
        --eapol_n_;
        return true;
    }

private:
    fwverify::Reason fail_reason(const char* msg) {
        kstd::strcpy_safe(last_error_, msg, sizeof(last_error_));
        state_ = State::FAILED;
        return fwverify::Reason::READ_ERROR;
    }
    bool fail(const char* msg) {
        kstd::strcpy_safe(last_error_, msg, sizeof(last_error_));
        state_ = State::FAILED;
        return false;
    }
    bool send_htc(uint8_t epid, const uint8_t* payload, uint16_t plen) {
        if (!io_ || !io_->bulk_out) return false;
        uint8_t buf[2048];
        size_t n = build_htc_frame(epid, payload, plen, buf, sizeof(buf));
        if (n == 0) return false;
        return io_->bulk_out(io_->ctx, buf, n);
    }
    // Quadro de dados 802.11 no endpoint de dados, com a tag de TX.
    bool send_htc_data(const uint8_t* frame, size_t len) {
        if (!io_ || !io_->bulk_out) return false;
        uint8_t buf[2048];
        if (len + 2 + 8 > sizeof(buf)) return false;
        buf[0] = static_cast<uint8_t>(USB_TX_STREAM_TAG & 0xFFu);
        buf[1] = static_cast<uint8_t>(USB_TX_STREAM_TAG >> 8);
        size_t n = build_htc_frame(HTC_EP_DATA, frame, static_cast<uint16_t>(len), buf + 2, sizeof(buf) - 2);
        if (n == 0) return false;
        return io_->bulk_out(io_->ctx, buf, 2 + n);
    }
    bool wmi_cmd(uint16_t cmd_id, const uint8_t* params, uint16_t plen) {
        uint8_t wmi[256];
        size_t n = build_wmi_cmd(cmd_id, ++wmi_seq_, params, plen, wmi, sizeof(wmi));
        if (n == 0) return false;
        return send_htc(HTC_EP_WMI, wmi, static_cast<uint16_t>(n));
    }
    // Sequencia de inicializacao WMI apos o HTC Ready: ECHO, depois
    // GET_FW_VERSION; ATH_INIT e START_RECV vao apos a versao, e o
    // TGT_RDY fecha a sequencia (ver on_wmi_event).
    bool step_wmi_init() {
        if (state_ != State::HTC_READY) return false;
        uint8_t echo[4] = {'G', 'I', 'R', 'A'};
        if (!wmi_cmd(WMI_ECHO_CMDID, echo, 4)) return fail("falha ao enviar WMI ECHO");
        return true;
    }
    bool on_wmi_event(const uint8_t* payload, uint16_t plen) {
        if (!payload || plen < 4) return fail("evento WMI curto demais");
        uint16_t cmd_id = static_cast<uint16_t>((payload[0] << 8) | payload[1]);
        const uint8_t* params = payload + 4;
        uint16_t params_len = static_cast<uint16_t>(plen - 4);
        if (cmd_id == WMI_ECHO_CMDID) {
            if (!wmi_cmd(WMI_GET_FW_VERSION_CMDID, nullptr, 0)) return fail("falha ao pedir versao do firmware");
            state_ = State::WMI_READY;
            return true;
        }
        if (cmd_id == WMI_GET_FW_VERSION_CMDID) {
            if (params_len < 4) return fail("versao do firmware curta demais");
            fw_major_ = static_cast<uint16_t>((params[0] << 8) | params[1]);
            fw_minor_ = static_cast<uint16_t>((params[2] << 8) | params[3]);
            if (!wmi_cmd(WMI_ATH_INIT_CMDID, nullptr, 0)) return fail("falha ao enviar ATH_INIT");
            if (!wmi_cmd(WMI_START_RECV_CMDID, nullptr, 0)) return fail("falha ao enviar START_RECV");
            return true;
        }
        if (cmd_id == WMI_TGT_RDY_EVENTID) {
            state_ = State::READY;
            return true;
        }
        return true;  // evento WMI alheio (ex.: TXSTATUS): ignora
    }
    bool on_data_frame(const uint8_t* payload, size_t len) {
        if (!payload || len == 0) return false;
        // Beacon / probe response: coleta para a varredura.
        wifiassoc::Network net{};
        if (parse_mgmt_frame(payload, len, net)) {
            if (state_ == State::SCANNING) add_network(net);
            return true;
        }
        // Resposta de autenticacao/associacao (mgmt, subtype 11/1).
        // Status: auth -> offset 28 (algoritmo+seq+status); assoc ->
        // offset 26 (caps+status+AID).
        if (len >= 30 && ((payload[0] >> 2) & 0x03) == 0) {
            uint8_t subtype = static_cast<uint8_t>((payload[0] >> 4) & 0x0F);
            if (state_ == State::ASSOCIATING && (subtype == 11 || subtype == 1)) {
                size_t status_off = (subtype == 11) ? 28 : 26;
                if (len < status_off + 2) return fail("resposta de associacao curta demais");
                uint16_t status = static_cast<uint16_t>(payload[status_off] | (payload[status_off + 1] << 8));
                if (status != 0) return fail("AP recusou autenticacao/associacao");
                if (subtype == 1) state_ = State::ASSOCIATED;
                return true;
            }
        }
        // EAPOL: enfileira para o Associator.
        const uint8_t* eapol = nullptr;
        size_t elen = 0;
        if (parse_eapol_data_frame(payload, len, &eapol, &elen)) {
            if (eapol_n_ < 4 && elen <= 512) {
                memcpy(eapol_queue_[eapol_n_], eapol, elen);
                eapol_lens_[eapol_n_] = elen;
                ++eapol_n_;
            }
            return true;
        }
        return true;  // quadro de dados alheio: ignora
    }
    void add_network(const wifiassoc::Network& net) {
        for (int i = 0; i < n_networks_; ++i) {
            if (memcmp(networks_[i].bssid, net.bssid, 6) == 0) {
                networks_[i] = net;
                return;
            }
        }
        if (n_networks_ < MAX_NETWORKS) networks_[n_networks_++] = net;
    }

    static int scan_thunk(void* ctx, wifiassoc::Network* out, int cap) {
        Driver* self = static_cast<Driver*>(ctx);
        if (!out || cap <= 0) return 0;
        int n = cap < self->n_networks_ ? cap : self->n_networks_;
        for (int i = 0; i < n; ++i) out[i] = self->networks_[i];
        return n;
    }
    static bool send_eapol_thunk(void* ctx, const uint8_t* frame, size_t len) {
        Driver* self = static_cast<Driver*>(ctx);
        if (!self->assoc_bssid_set_ || len > 1024) return false;
        uint8_t buf[1100];
        size_t n = build_eapol_data_frame(self->sta_mac_, self->assoc_bssid_, frame, len, buf, sizeof(buf));
        if (n == 0) return false;
        return self->send_htc_data(buf, n);
    }
    static bool recv_eapol_thunk(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        Driver* self = static_cast<Driver*>(ctx);
        return self->recv_eapol(buf, cap, out_len);
    }
    static bool associate_thunk(void* ctx, const uint8_t bssid[6], uint8_t channel) {
        Driver* self = static_cast<Driver*>(ctx);
        (void)channel;  // o canal vem da rede selecionada; o alvo ja esta no canal do scan
        if (!self->has_sta_mac_) return false;
        const wifiassoc::Network* net = nullptr;
        for (int i = 0; i < self->n_networks_; ++i)
            if (memcmp(self->networks_[i].bssid, bssid, 6) == 0) { net = &self->networks_[i]; break; }
        if (!net) return false;
        return self->associate(bssid, net->ssid, self->sta_mac_);
    }

    wifidet::Device* dev_ = nullptr;
    HtcUsbIo* io_ = nullptr;
    State state_ = State::ABSENT;
    uint8_t pinned_sha_[32] = {};
    bool has_pinned_ = false;
    const uint8_t* fw_blob_ = nullptr;
    size_t fw_len_ = 0;
    uint16_t fw_major_ = 0, fw_minor_ = 0;
    uint16_t htc_credits_ = 0, htc_credit_size_ = 0;
    uint16_t wmi_seq_ = 0;
    wifiassoc::Network networks_[MAX_NETWORKS]{};
    int n_networks_ = 0;
    int selected_ = -1;
    uint8_t assoc_bssid_[6] = {};
    uint8_t sta_mac_[6] = {};
    bool assoc_bssid_set_ = false;
    bool has_sta_mac_ = false;
    uint8_t eapol_queue_[4][512] = {};
    size_t eapol_lens_[4] = {};
    int eapol_n_ = 0;
    char last_error_[96] = "";
};

// ------------------------------------------------------------------ fake USB
// Dongle AR9271 simulado (so para testes do host). Aceita o download
// do firmware, depois responde ao HTC Ready, ao WMI ECHO /
// GET_FW_VERSION (1.4) e ao TGT_RDY, e entrega beacons enfileirados
// pelo teste. Nenhum USB real e tocado.
struct FakeHtcUsb {
    uint32_t fw_bytes_received = 0;
    uint32_t control_calls = 0;
    uint8_t last_bulk_out[2048] = {};
    size_t last_bulk_out_len = 0;
    uint32_t bulk_out_count = 0;
    // Quadros HTC a entregar no bulk IN (enfileirados pelo teste ou
    // gerados aqui a partir dos comandos recebidos).
    uint8_t in_queue[8][512] = {};
    size_t in_lens[8] = {};
    int in_n = 0, in_next = 0;
    bool reenumerated = false;

    void enqueue_htc(const uint8_t* frame, size_t len) {
        if (in_n >= 8 || len > sizeof(in_queue[0])) return;
        memcpy(in_queue[in_n], frame, len);
        in_lens[in_n] = len;
        ++in_n;
    }
    // Gera as respostas automaticas do firmware: Ready + ECHO rsp +
    // versao 1.4 + TGT_RDY, na ordem em que o driver as espera.
    void prime_init_sequence() {
        uint8_t ready_payload[8] = {0x00, 0x01, 0x00, 0x10, 0x01, 0x00, 0x04, 0x00};
        uint8_t f[64];
        size_t n = build_htc_frame(HTC_EP_CONTROL, ready_payload, 8, f, sizeof(f));
        enqueue_htc(f, n);
        uint8_t echo_rsp[8] = {0x00, 0x01, 0x00, 0x01, 'G', 'I', 'R', 'A'};
        n = build_htc_frame(HTC_EP_WMI, echo_rsp, 8, f, sizeof(f));
        enqueue_htc(f, n);
        uint8_t ver_rsp[8] = {0x00, 0x03, 0x00, 0x01, 0x00, 0x01, 0x00, 0x04};
        n = build_htc_frame(HTC_EP_WMI, ver_rsp, 8, f, sizeof(f));
        enqueue_htc(f, n);
        uint8_t tgtrdy[4] = {0x10, 0x01, 0x00, 0x01};
        n = build_htc_frame(HTC_EP_WMI, tgtrdy, 4, f, sizeof(f));
        enqueue_htc(f, n);
    }

    static bool control_fn(void* ctx, const uint8_t* pkt, size_t len) {
        FakeHtcUsb* f = static_cast<FakeHtcUsb*>(ctx);
        if (!pkt) return false;
        f->fw_bytes_received += static_cast<uint32_t>(len);
        ++f->control_calls;
        return true;
    }
    static bool bulk_out_fn(void* ctx, const uint8_t* pkt, size_t len) {
        FakeHtcUsb* f = static_cast<FakeHtcUsb*>(ctx);
        if (!pkt || len > sizeof(f->last_bulk_out)) return false;
        memcpy(f->last_bulk_out, pkt, len);
        f->last_bulk_out_len = len;
        ++f->bulk_out_count;
        return true;
    }
    static bool bulk_in_fn(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        FakeHtcUsb* f = static_cast<FakeHtcUsb*>(ctx);
        if (f->in_next >= f->in_n) return false;
        size_t n = f->in_lens[f->in_next];
        if (n > cap) return false;
        memcpy(buf, f->in_queue[f->in_next], n);
        *out_len = n;
        f->in_next++;
        return true;
    }
    static bool interrupt_fn(void* /*ctx*/, uint8_t* /*buf*/, size_t /*cap*/, size_t* /*out_len*/) {
        return false;
    }
    HtcUsbIo io() {
        HtcUsbIo u{};
        u.ctx = this;
        u.control_out = &control_fn;
        u.bulk_out = &bulk_out_fn;
        u.bulk_in = &bulk_in_fn;
        u.interrupt_in = &interrupt_fn;
        return u;
    }
};

}  // namespace ath9khtc
