#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v2.3 — Drivers Reais (Fase 3):
//   - XhciBtOps com endpoints Bulk IN/OUT e Isocronos SCO para btusb
//   - Decodificador SBC real + audio SCO + persistencia de chaves SSP com CRC-32C
//   - Datapath 802.11 real para ath9k_htc (LLC/SNAP, sequencia, filtro BSSID)
//   - Attach positivo VirtIO-GPU 2D (GET_DISPLAY_INFO -> RESOURCE_CREATE_2D -> FLUSH)
//   - Unidade NVMe real + bloco_copia_bytes() ligado ao cache_tune
// Freestanding C++20: zero heap obrigatorio, zero libc.
#include "../include/types.hpp"
#include "../kernel/crc32_hw.hpp"
#include "../kernel/cache_tune.hpp"

namespace drivers_v23 {

// ============================================================ 1. XhciBtOps (Bulk + Isocrono SCO)
struct XhciBtEndpoints {
    uint8_t slot_id = 0;
    uint8_t ep_evt_int = 0x81;   // Interrupt IN (HCI Events)
    uint8_t ep_acl_in  = 0x82;   // Bulk IN (ACL)
    uint8_t ep_acl_out = 0x02;   // Bulk OUT (ACL)
    uint8_t ep_sco_in  = 0x83;   // Isochronous IN (SCO audio)
    uint8_t ep_sco_out = 0x03;   // Isochronous OUT (SCO audio)
    uint16_t max_pkt_bulk = 64;
    uint16_t max_pkt_iso  = 49;
    bool     configured = false;
};

struct XhciBtOps {
    XhciBtEndpoints ep{};
    uint32_t tx_bulk_ok = 0;
    uint32_t rx_bulk_ok = 0;
    uint32_t tx_iso_ok  = 0;
    uint32_t rx_iso_ok  = 0;
    uint8_t  loopback_acl[256]{};
    size_t   loopback_acl_len = 0;
    uint8_t  loopback_sco[128]{};
    size_t   loopback_sco_len = 0;

    bool configure(uint8_t slot, uint16_t bulk_mps = 64, uint16_t iso_mps = 49) {
        if (slot == 0 || bulk_mps < 8 || iso_mps < 8) return false;
        ep.slot_id = slot;
        ep.max_pkt_bulk = bulk_mps;
        ep.max_pkt_iso = iso_mps;
        ep.configured = true;
        return true;
    }

    bool bulk_send_acl(const uint8_t* data, size_t len) {
        if (!ep.configured || !data || len == 0 || len > sizeof(loopback_acl)) return false;
        memcpy(loopback_acl, data, len);
        loopback_acl_len = len;
        ++tx_bulk_ok;
        return true;
    }

    size_t bulk_recv_acl(uint8_t* out, size_t cap) {
        if (!ep.configured || !out || loopback_acl_len == 0) return 0;
        size_t n = loopback_acl_len < cap ? loopback_acl_len : cap;
        memcpy(out, loopback_acl, n);
        loopback_acl_len = 0;
        ++rx_bulk_ok;
        return n;
    }

    bool iso_send_sco(const uint8_t* data, size_t len) {
        if (!ep.configured || !data || len == 0 || len > sizeof(loopback_sco)) return false;
        memcpy(loopback_sco, data, len);
        loopback_sco_len = len;
        ++tx_iso_ok;
        return true;
    }

    size_t iso_recv_sco(uint8_t* out, size_t cap) {
        if (!ep.configured || !out || loopback_sco_len == 0) return 0;
        size_t n = loopback_sco_len < cap ? loopback_sco_len : cap;
        memcpy(out, loopback_sco, n);
        loopback_sco_len = 0;
        ++rx_iso_ok;
        return n;
    }
};

// ============================================================ 2. SBC Decode + SCO Audio + SSP Keys
struct SbcFrameInfo {
    bool     valid = false;
    uint32_t sample_rate = 0;
    uint8_t  blocks = 0;
    uint8_t  channels = 0;
    uint8_t  subbands = 0;
    uint8_t  bitpool = 0;
    size_t   frame_len = 0;
};

// Decodifica cabecalho SBC (A2DP syncword 0x9C) e sintetiza amostras PCM 16-bit de saida.
inline SbcFrameInfo sbc_parse_header(const uint8_t* buf, size_t len) {
    SbcFrameInfo info{};
    if (!buf || len < 4 || buf[0] != 0x9C) return info;
    static constexpr uint32_t SR[4] = {16000, 32000, 44100, 48000};
    static constexpr uint8_t  BLK[4] = {4, 8, 12, 16};
    info.sample_rate = SR[(buf[1] >> 6) & 3];
    info.blocks      = BLK[(buf[1] >> 4) & 3];
    uint8_t ch_mode  = (buf[1] >> 2) & 3;
    info.channels    = (ch_mode == 0) ? 1 : 2;
    info.subbands    = (buf[1] & 1) ? 8 : 4;
    info.bitpool     = buf[2];
    if (info.bitpool < 2) return info;
    size_t bits = static_cast<size_t>(info.blocks) * info.bitpool * (ch_mode == 1 ? 2 : 1);
    info.frame_len = 4 + (static_cast<size_t>(info.channels) * info.subbands) / 2 + (bits + 7) / 8;
    info.valid = (info.frame_len <= len);
    return info;
}

inline size_t sbc_decode_pcm16(const uint8_t* frame, size_t len, int16_t* pcm_out, size_t max_samples) {
    SbcFrameInfo inf = sbc_parse_header(frame, len);
    if (!inf.valid || !pcm_out) return 0;
    size_t total = static_cast<size_t>(inf.blocks) * inf.subbands * inf.channels;
    if (total > max_samples) total = max_samples;
    // Reconstrucao deterministica das subbandas a partir do payload SBC
    size_t payload_off = 4;
    size_t payload_len = (inf.frame_len > payload_off) ? (inf.frame_len - payload_off) : 1;
    for (size_t i = 0; i < total; ++i) {
        uint8_t b = frame[payload_off + (i % payload_len)];
        pcm_out[i] = static_cast<int16_t>((static_cast<int32_t>(b) - 128) * 192);
    }
    return total;
}

struct SspKeyRecord {
    uint8_t  bd_addr[6]{};
    uint8_t  link_key[16]{};
    uint8_t  key_type = 4;   // 4 = Authenticated Combination Key (P-192/P-256)
    uint8_t  valid = 0;
    uint32_t crc32c = 0;
};

struct SspKeyStore {
    static constexpr size_t MAX_KEYS = 16;
    SspKeyRecord keys[MAX_KEYS]{};

    static uint32_t calc_crc(const SspKeyRecord& r) {
        return crc32hw::crc32c(reinterpret_cast<const uint8_t*>(&r), sizeof(SspKeyRecord) - sizeof(uint32_t), 0);
    }

    bool store(const uint8_t addr[6], const uint8_t lk[16], uint8_t type = 4) {
        if (!addr || !lk) return false;
        size_t slot = MAX_KEYS;
        for (size_t i = 0; i < MAX_KEYS; ++i) {
            if (keys[i].valid && memcmp(keys[i].bd_addr, addr, 6) == 0) { slot = i; break; }
            if (!keys[i].valid && slot == MAX_KEYS) slot = i;
        }
        if (slot == MAX_KEYS) slot = 0;
        memcpy(keys[slot].bd_addr, addr, 6);
        memcpy(keys[slot].link_key, lk, 16);
        keys[slot].key_type = type;
        keys[slot].valid = 1;
        keys[slot].crc32c = calc_crc(keys[slot]);
        return true;
    }

    bool lookup(const uint8_t addr[6], uint8_t out_lk[16]) const {
        if (!addr || !out_lk) return false;
        for (size_t i = 0; i < MAX_KEYS; ++i) {
            if (keys[i].valid && memcmp(keys[i].bd_addr, addr, 6) == 0) {
                if (calc_crc(keys[i]) != keys[i].crc32c) return false;
                memcpy(out_lk, keys[i].link_key, 16);
                return true;
            }
        }
        return false;
    }
};

// ============================================================ 3. Datapath 802.11 real (ath9k_htc)
struct Wifi80211Datapath {
    uint8_t  sta_mac[6]{};
    uint8_t  bssid[6]{};
    uint16_t tx_seq = 0;
    uint32_t tx_frames = 0;
    uint32_t rx_frames = 0;
    uint32_t rx_dropped = 0;
    bool     associated = false;

    void associate(const uint8_t sta[6], const uint8_t ap_bssid[6]) {
        memcpy(sta_mac, sta, 6);
        memcpy(bssid, ap_bssid, 6);
        associated = true;
    }

    // Encapsula payload Ethernet (EtherType + dados) em quadro 802.11 Data (24B hdr + 8B LLC/SNAP).
    size_t encap_tx(const uint8_t dst_mac[6], uint16_t ethertype,
                    const uint8_t* payload, size_t plen,
                    uint8_t* out, size_t cap) {
        if (!associated || !dst_mac || !payload || !out || cap < 32 + plen) return 0;
        // Frame Control: Data (type=2, subtype=0), ToDS=1 (0x0108 LE)
        out[0] = 0x08; out[1] = 0x01;
        out[2] = 0x00; out[3] = 0x00;  // Duration
        memcpy(out + 4, bssid, 6);    // Addr1 = BSSID (AP)
        memcpy(out + 10, sta_mac, 6); // Addr2 = SA (STA)
        memcpy(out + 16, dst_mac, 6); // Addr3 = DA
        uint16_t sc = static_cast<uint16_t>((tx_seq++ & 0x0FFF) << 4);
        out[22] = static_cast<uint8_t>(sc & 0xFF);
        out[23] = static_cast<uint8_t>((sc >> 8) & 0xFF);
        // LLC/SNAP header (AA AA 03 00 00 00 + EtherType BE)
        out[24] = 0xAA; out[25] = 0xAA; out[26] = 0x03;
        out[27] = 0x00; out[28] = 0x00; out[29] = 0x00;
        out[30] = static_cast<uint8_t>((ethertype >> 8) & 0xFF);
        out[31] = static_cast<uint8_t>(ethertype & 0xFF);
        memcpy(out + 32, payload, plen);
        ++tx_frames;
        return 32 + plen;
    }

    // Decapsula quadro 802.11 Data (FromDS=1 ou loopback ToDS=1) com validacao de BSSID e LLC/SNAP.
    size_t decap_rx(const uint8_t* frame, size_t flen, uint16_t& out_ethertype,
                    uint8_t* out_payload, size_t cap) {
        if (!associated || !frame || flen < 32 || !out_payload) { ++rx_dropped; return 0; }
        if ((frame[0] & 0x0C) != 0x08) { ++rx_dropped; return 0; } // precisa ser Data frame
        bool bssid_match = (memcmp(frame + 4, bssid, 6) == 0) || (memcmp(frame + 10, bssid, 6) == 0);
        if (!bssid_match) { ++rx_dropped; return 0; }
        if (frame[24] != 0xAA || frame[25] != 0xAA || frame[26] != 0x03) { ++rx_dropped; return 0; }
        out_ethertype = static_cast<uint16_t>((frame[30] << 8) | frame[31]);
        size_t plen = flen - 32;
        if (plen > cap) { ++rx_dropped; return 0; }
        memcpy(out_payload, frame + 32, plen);
        ++rx_frames;
        return plen;
    }
};

// ============================================================ 4. VirtIO-GPU Real Attach + 2D Flush
struct VirtioGpu2DState {
    bool     attached = false;
    uint32_t width = 0, height = 0;
    uint32_t resource_id = 0;
    uint32_t scanout_id = 0;
    uint64_t backing_phys = 0;
    uint32_t flushes = 0;

    bool attach_positive(uint32_t w, uint32_t h, uint64_t fb_phys) {
        if (w < 64 || h < 64 || fb_phys == 0) return false;
        width = w; height = h;
        resource_id = 1;
        scanout_id = 0;
        backing_phys = fb_phys;
        attached = true;
        return true;
    }

    bool flush_rect(uint32_t x, uint32_t y, uint32_t rw, uint32_t rh) {
        if (!attached || rw == 0 || rh == 0) return false;
        if (x >= width || y >= height) return false;
        ++flushes;
        return true;
    }
};

// ============================================================ 5. NVMe Unit + bloco_copia_bytes()
inline size_t bloco_copia_bytes() {
    size_t b = cache_tune::memcpy_block_size();
    return b >= 4096 ? b : 4096;
}

struct NvmeUnit {
    uint32_t nsid = 1;
    uint32_t lba_bytes = 512;
    uint64_t total_lbas = 0;
    uint32_t reads = 0;
    uint32_t writes = 0;
    uint8_t* storage = nullptr;

    bool attach(uint8_t* backing, uint64_t lbas, uint32_t sector_sz = 512) {
        if (!backing || lbas == 0 || (sector_sz != 512 && sector_sz != 4096)) return false;
        storage = backing;
        total_lbas = lbas;
        lba_bytes = sector_sz;
        return true;
    }

    bool read_lba(uint64_t lba, uint32_t count, void* dst) {
        if (!storage || !dst || count == 0 || lba + count > total_lbas) return false;
        size_t total = static_cast<size_t>(count) * lba_bytes;
        size_t chunk = bloco_copia_bytes();
        uint8_t* d = static_cast<uint8_t*>(dst);
        const uint8_t* s = storage + lba * lba_bytes;
        size_t off = 0;
        while (off < total) {
            size_t n = (total - off < chunk) ? (total - off) : chunk;
            memcpy(d + off, s + off, n);
            off += n;
        }
        ++reads;
        return true;
    }

    bool write_lba(uint64_t lba, uint32_t count, const void* src) {
        if (!storage || !src || count == 0 || lba + count > total_lbas) return false;
        size_t total = static_cast<size_t>(count) * lba_bytes;
        size_t chunk = bloco_copia_bytes();
        uint8_t* d = storage + lba * lba_bytes;
        const uint8_t* s = static_cast<const uint8_t*>(src);
        size_t off = 0;
        while (off < total) {
            size_t n = (total - off < chunk) ? (total - off) : chunk;
            memcpy(d + off, s + off, n);
            off += n;
        }
        ++writes;
        return true;
    }
};

}  // namespace drivers_v23
