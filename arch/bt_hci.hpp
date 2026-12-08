#pragma once
// GiraOS Elite v2.0 — Camada Bluetooth HCI sobre USB (Core Spec Vol 4 Part B) e parser SBC A2DP.
// Constroi comandos HCI padrao, interpreta eventos HCI (Command Complete, Inquiry Result, RSSI, EIR)
// e decodifica cabecalhos de quadros SBC (Bluetooth A2DP §12.9) em C++20 freestanding.

#include "../include/types.hpp"

namespace bt {

// Opcodes HCI padrao (OGF << 10 | OCF)
static constexpr uint16_t HCI_OP_INQUIRY             = 0x0401;
static constexpr uint16_t HCI_OP_INQUIRY_CANCEL      = 0x0402;
static constexpr uint16_t HCI_OP_RESET               = 0x0C03;
static constexpr uint16_t HCI_OP_WRITE_SCAN_ENABLE   = 0x0C1A;
static constexpr uint16_t HCI_OP_READ_LOCAL_VERSION  = 0x1001;
static constexpr uint16_t HCI_OP_READ_BD_ADDR        = 0x1009;

// Eventos HCI padrao
static constexpr uint8_t HCI_EVT_INQUIRY_COMPLETE    = 0x01;
static constexpr uint8_t HCI_EVT_INQUIRY_RESULT      = 0x02;
static constexpr uint8_t HCI_EVT_CMD_COMPLETE        = 0x0E;
static constexpr uint8_t HCI_EVT_CMD_STATUS          = 0x0F;
static constexpr uint8_t HCI_EVT_INQUIRY_RSSI        = 0x22;
static constexpr uint8_t HCI_EVT_EXT_INQUIRY_RESULT  = 0x2F;

struct Peer {
    uint8_t  addr[6] = {};
    uint32_t cod = 0;        // Class of Device (24 bits)
    int8_t   rssi = 0;
    bool     has_rssi = false;
    char     name[48] = "";
};

inline void format_bdaddr(const uint8_t a[6], char out[18]) {
    static const char hx[] = "0123456789ABCDEF";
    int p = 0;
    for (int i = 5; i >= 0; --i) {
        out[p++] = hx[a[i] >> 4];
        out[p++] = hx[a[i] & 0x0F];
        if (i > 0) out[p++] = ':';
    }
    out[p] = 0;
}

inline const char* cod_major_name(uint32_t cod) {
    uint8_t major = static_cast<uint8_t>((cod >> 8) & 0x1Fu);
    switch (major) {
        case 1: return "Computador";
        case 2: return "Telefone";
        case 3: return "Rede / AP";
        case 4: return "Áudio / Vídeo";
        case 5: return "Periférico (HID)";
        case 6: return "Imagem / Impressora";
        case 7: return "Vestível";
        default: return "Dispositivo BT";
    }
}

inline const char* hci_version_name(uint8_t ver) {
    switch (ver) {
        case 6:  return "4.0";
        case 7:  return "4.1";
        case 8:  return "4.2";
        case 9:  return "5.0";
        case 10: return "5.1";
        case 11: return "5.2";
        case 12: return "5.3";
        case 13: return "5.4";
        default: return "legado";
    }
}

class HciController {
public:
    static constexpr int MAX_PEERS = 16;

    void reset_state() {
        ready_ = false; scanning_ = false; has_addr_ = false;
        hci_ver_ = 0; manufacturer_ = 0; last_status_ = 0;
        last_complete_op_ = 0; last_was_complete_ = false;
        memset(bd_addr_, 0, 6);
        n_peers_ = 0;
    }

    // ---- Construtores de pacotes HCI Command (USB Control Endpoint 0)
    static size_t cmd_reset(uint8_t out[4]) { return build_cmd(HCI_OP_RESET, nullptr, 0, out); }
    static size_t cmd_read_local_version(uint8_t out[4]) { return build_cmd(HCI_OP_READ_LOCAL_VERSION, nullptr, 0, out); }
    static size_t cmd_read_bd_addr(uint8_t out[4]) { return build_cmd(HCI_OP_READ_BD_ADDR, nullptr, 0, out); }
    static size_t cmd_write_scan_enable(uint8_t mode, uint8_t out[5]) { return build_cmd(HCI_OP_WRITE_SCAN_ENABLE, &mode, 1, out); }
    static size_t cmd_inquiry(uint8_t duration_1280ms, uint8_t max_resp, uint8_t out[9]) {
        // GIAC LAP = 0x9E8B33 (little-endian: 33 8B 9E)
        uint8_t p[5] = {0x33, 0x8B, 0x9E, duration_1280ms, max_resp};
        return build_cmd(HCI_OP_INQUIRY, p, 5, out);
    }
    static size_t cmd_inquiry_cancel(uint8_t out[4]) { return build_cmd(HCI_OP_INQUIRY_CANCEL, nullptr, 0, out); }

    // ---- Parser de pacotes HCI Event (USB Interrupt Endpoint IN)
    bool feed_event(const uint8_t* pkt, size_t len) {
        if (!pkt || len < 2) return false;
        uint8_t evt = pkt[0];
        uint8_t plen = pkt[1];
        if (static_cast<size_t>(2 + plen) > len) return false;
        const uint8_t* p = pkt + 2;
        // [WIFI-BT 2026-12-08] O transporte casa comando <-> evento
        // (C1 P2-7): registra qual Complete chegou por ultimo.
        last_was_complete_ = false;
        last_complete_op_ = 0;

        if (evt == HCI_EVT_CMD_COMPLETE && plen >= 4) {
            uint16_t op = static_cast<uint16_t>(p[1] | (static_cast<uint16_t>(p[2]) << 8));
            uint8_t st = p[3];
            last_status_ = st;
            last_complete_op_ = op;
            last_was_complete_ = true;
            if (st != 0) return true;
            if (op == HCI_OP_RESET) {
                ready_ = true;
            } else if (op == HCI_OP_READ_LOCAL_VERSION && plen >= 12) {
                hci_ver_ = p[4];
                manufacturer_ = static_cast<uint16_t>(p[8] | (static_cast<uint16_t>(p[9]) << 8));
            } else if (op == HCI_OP_READ_BD_ADDR && plen >= 10) {
                memcpy(bd_addr_, p + 4, 6);
                has_addr_ = true;
            } else if (op == HCI_OP_INQUIRY_CANCEL) {
                scanning_ = false;
            }
            return true;
        }
        if (evt == HCI_EVT_CMD_STATUS && plen >= 4) {
            last_status_ = p[0];
            uint16_t op = static_cast<uint16_t>(p[2] | (static_cast<uint16_t>(p[3]) << 8));
            if (op == HCI_OP_INQUIRY && p[0] == 0) scanning_ = true;
            return true;
        }
        if (evt == HCI_EVT_INQUIRY_COMPLETE && plen >= 1) {
            last_status_ = p[0];
            scanning_ = false;
            return true;
        }
        if (evt == HCI_EVT_INQUIRY_RESULT && plen >= 1) {
            uint8_t n = p[0];
            size_t off = 1;
            for (uint8_t i = 0; i < n && off + 14 <= plen; ++i, off += 14) {
                uint32_t cod = p[off + 9] | (static_cast<uint32_t>(p[off + 10]) << 8) | (static_cast<uint32_t>(p[off + 11]) << 16);
                upsert_peer(p + off, cod, false, 0, nullptr);
            }
            return true;
        }
        if (evt == HCI_EVT_INQUIRY_RSSI && plen >= 1) {
            uint8_t n = p[0];
            size_t off = 1;
            for (uint8_t i = 0; i < n && off + 14 <= plen; ++i, off += 14) {
                uint32_t cod = p[off + 8] | (static_cast<uint32_t>(p[off + 9]) << 8) | (static_cast<uint32_t>(p[off + 10]) << 16);
                int8_t rssi = static_cast<int8_t>(p[off + 13]);
                upsert_peer(p + off, cod, true, rssi, nullptr);
            }
            return true;
        }
        if (evt == HCI_EVT_EXT_INQUIRY_RESULT && plen >= 15) {
            uint32_t cod = p[9] | (static_cast<uint32_t>(p[10]) << 8) | (static_cast<uint32_t>(p[11]) << 16);
            int8_t rssi = static_cast<int8_t>(p[14]);
            char name[48] = "";
            parse_eir_name(p + 15, plen - 15, name, sizeof(name));
            upsert_peer(p + 1, cod, true, rssi, name[0] ? name : nullptr);
            return true;
        }
        return false;
    }

    bool     ready() const { return ready_; }
    bool     scanning() const { return scanning_; }
    bool     has_bd_addr() const { return has_addr_; }
    const uint8_t* bd_addr() const { return bd_addr_; }
    uint8_t  hci_version() const { return hci_ver_; }
    uint16_t manufacturer() const { return manufacturer_; }
    uint8_t  last_status() const { return last_status_; }
    // [WIFI-BT 2026-12-08] Ultimo Command Complete visto (C1 P2-7):
    // opcode do comando que ele responde, ou 0 quando o ultimo evento
    // nao foi um Complete. O transporte so avanca quando o opcode casa
    // com o comando pendente.
    uint16_t last_complete_op() const { return last_complete_op_; }
    bool     last_was_complete() const { return last_was_complete_; }
    int      peer_count() const { return n_peers_; }
    const Peer& peer(int i) const {  // [S-04] indice sem limite -> sentinela vazia
        static const Peer empty{};
        if (i < 0 || i >= n_peers_) return empty;
        return peers_[i];
    }

private:
    static size_t build_cmd(uint16_t opcode, const uint8_t* params, uint8_t plen, uint8_t* out) {
        out[0] = static_cast<uint8_t>(opcode & 0xFFu);
        out[1] = static_cast<uint8_t>(opcode >> 8);
        out[2] = plen;
        if (plen > 0 && params) memcpy(out + 3, params, plen);
        return static_cast<size_t>(3 + plen);
    }

    static void parse_eir_name(const uint8_t* eir, size_t len, char* out, size_t cap) {
        size_t i = 0;
        while (i < len) {
            uint8_t flen = eir[i];
            if (flen == 0 || i + 1 + flen > len) break;
            uint8_t ftype = eir[i + 1];
            if (ftype == 0x09 || (ftype == 0x08 && !out[0])) { // Complete or Shortened Local Name
                size_t n = static_cast<size_t>(flen - 1);
                if (n >= cap) n = cap - 1;
                memcpy(out, eir + i + 2, n);
                out[n] = 0;
                if (ftype == 0x09) return;
            }
            i += 1 + flen;
        }
    }

    void upsert_peer(const uint8_t addr[6], uint32_t cod, bool has_rssi, int8_t rssi, const char* name) {
        for (int i = 0; i < n_peers_; ++i) {
            if (memcmp(peers_[i].addr, addr, 6) == 0) {
                peers_[i].cod = cod;
                if (has_rssi) { peers_[i].has_rssi = true; peers_[i].rssi = rssi; }
                if (name && *name) kstd::strcpy_safe(peers_[i].name, name, sizeof(peers_[i].name));
                return;
            }
        }
        if (n_peers_ >= MAX_PEERS) return;
        Peer& pr = peers_[n_peers_++];
        pr = Peer{};
        memcpy(pr.addr, addr, 6);
        pr.cod = cod; pr.has_rssi = has_rssi; pr.rssi = rssi;
        if (name && *name) kstd::strcpy_safe(pr.name, name, sizeof(pr.name));
    }

    bool ready_ = false, scanning_ = false, has_addr_ = false;
    uint8_t hci_ver_ = 0, last_status_ = 0;
    uint16_t manufacturer_ = 0;
    uint16_t last_complete_op_ = 0;
    bool last_was_complete_ = false;
    uint8_t bd_addr_[6] = {};
    Peer peers_[MAX_PEERS]{};
    int n_peers_ = 0;
};

// ------------------------------------------------------------------ Parser de cabecalho SBC (A2DP §12.9)
struct SbcHeader {
    uint32_t sample_rate = 0;
    uint8_t  blocks = 0;
    uint8_t  channels = 0;
    uint8_t  channel_mode = 0; // 0=Mono, 1=Dual, 2=Stereo, 3=Joint Stereo
    uint8_t  subbands = 0;     // 4 ou 8
    uint8_t  bitpool = 0;
    uint16_t frame_bytes = 0;
};

inline bool parse_sbc_header(const uint8_t* d, size_t n, SbcHeader& out) {
    if (!d || n < 4 || d[0] != 0x9Cu) return false;
    static const uint32_t RATES[4] = {16000, 32000, 44100, 48000};
    static const uint8_t  BLOCKS[4] = {4, 8, 12, 16};
    uint8_t b1 = d[1];
    out.sample_rate  = RATES[(b1 >> 6) & 3];
    out.blocks       = BLOCKS[(b1 >> 4) & 3];
    out.channel_mode = static_cast<uint8_t>((b1 >> 2) & 3);
    out.channels     = (out.channel_mode == 0) ? 1 : 2;
    out.subbands     = (b1 & 1) ? 8 : 4;
    out.bitpool      = d[2];
    if (out.bitpool < 2) return false;
    // Formula da especificacao A2DP §12.9
    uint32_t bits = 0;
    if (out.channel_mode == 0 || out.channel_mode == 1) {
        bits = static_cast<uint32_t>(out.blocks) * out.channels * out.bitpool;
    } else {
        uint32_t join = (out.channel_mode == 3) ? out.subbands : 0;
        bits = join + static_cast<uint32_t>(out.blocks) * out.bitpool;
    }
    uint32_t frame_len = 4 + (4 * out.subbands * out.channels) / 8 + (bits + 7) / 8;
    out.frame_bytes = static_cast<uint16_t>(frame_len);
    return true;
}


// CRC-8 do SBC (A2DP §12.9, polinomio x^8 + x^4 + x^3 + x^2 + 1 = 0x1D, inicial 0x0F).
inline uint8_t crc8_sbc(const uint8_t* data, size_t nbits) {
    uint8_t crc = 0x0F;
    for (size_t bit = 0; bit < nbits; ++bit) {
        uint8_t inb = static_cast<uint8_t>((data[bit >> 3] >> (7 - (bit & 7))) & 1u);
        uint8_t msb = static_cast<uint8_t>((crc >> 7) & 1u);
        crc = static_cast<uint8_t>(crc << 1);
        if (msb ^ inb) crc ^= 0x1Du;
    }
    return crc;
}

inline bool validate_sbc_crc(const uint8_t* frame, size_t len, SbcHeader* hdr_out = nullptr) {
    SbcHeader sh{};
    if (!parse_sbc_header(frame, len, sh)) return false;
    if (len < sh.frame_bytes) return false;
    // CRC cobre bytes 1..2 do cabecalho + (join bits se Joint Stereo) + scale factors (4 bits * ch * subbands)
    uint8_t buf[16] = {};
    buf[0] = frame[1];
    buf[1] = frame[2];
    size_t sf_bits = static_cast<size_t>(sh.channels) * sh.subbands * 4u + (sh.channel_mode == 3 ? sh.subbands : 0u);
    size_t sf_bytes = (sf_bits + 7u) / 8u;
    if (4u + sf_bytes > len || 2u + sf_bytes > sizeof(buf)) return false;
    memcpy(buf + 2, frame + 4, sf_bytes);
    uint8_t calc = crc8_sbc(buf, 16u + sf_bits);
    if (hdr_out) *hdr_out = sh;
    return calc == frame[3];
}

// Empacotamento HCI ACL Data (USB Bulk) + cabecalhos L2CAP e AVDTP (A2DP)
struct AclPacket {
    uint16_t handle = 0;    // 12 bits
    uint8_t  pb_flag = 0;   // 2 bits (0=first non-flush, 1=cont, 2=first auto-flush)
    uint8_t  bc_flag = 0;   // 2 bits
    uint16_t payload_len = 0;
    const uint8_t* payload = nullptr;
};

inline size_t build_acl_packet(uint16_t handle, uint8_t pb, uint8_t bc, const uint8_t* payload, uint16_t plen, uint8_t* out, size_t cap) {
    if (cap < static_cast<size_t>(4 + plen)) return 0;
    uint16_t h = static_cast<uint16_t>((handle & 0x0FFFu) | ((pb & 3u) << 12) | ((bc & 3u) << 14));
    out[0] = static_cast<uint8_t>(h & 0xFFu);
    out[1] = static_cast<uint8_t>(h >> 8);
    out[2] = static_cast<uint8_t>(plen & 0xFFu);
    out[3] = static_cast<uint8_t>(plen >> 8);
    if (plen && payload) memcpy(out + 4, payload, plen);
    return static_cast<size_t>(4 + plen);
}

inline bool parse_acl_packet(const uint8_t* d, size_t n, AclPacket& out) {
    if (!d || n < 4) return false;
    uint16_t h = static_cast<uint16_t>(d[0] | (static_cast<uint16_t>(d[1]) << 8));
    uint16_t pl = static_cast<uint16_t>(d[2] | (static_cast<uint16_t>(d[3]) << 8));
    if (static_cast<size_t>(4 + pl) > n) return false;
    out.handle = static_cast<uint16_t>(h & 0x0FFFu);
    out.pb_flag = static_cast<uint8_t>((h >> 12) & 3u);
    out.bc_flag = static_cast<uint8_t>((h >> 14) & 3u);
    out.payload_len = pl;
    out.payload = d + 4;
    return true;
}

struct L2capFrame {
    uint16_t length = 0;
    uint16_t cid = 0; // 0x0001 = signaling, >= 0x0040 = dynamic (ex.: AVDTP)
    const uint8_t* data = nullptr;
};

inline bool parse_l2cap(const uint8_t* d, size_t n, L2capFrame& out) {
    if (!d || n < 4) return false;
    uint16_t l = static_cast<uint16_t>(d[0] | (static_cast<uint16_t>(d[1]) << 8));
    uint16_t c = static_cast<uint16_t>(d[2] | (static_cast<uint16_t>(d[3]) << 8));
    if (static_cast<size_t>(4 + l) > n) return false;
    out.length = l; out.cid = c; out.data = d + 4;
    return true;
}

} // namespace bt

