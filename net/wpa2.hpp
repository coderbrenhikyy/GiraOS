#pragma once
// GiraOS Elite v2.0 — Motor criptografico WPA2-PSK (IEEE 802.11i) e carregador de firmware.
// Implementa em C++20 freestanding (zero dependencias externas):
//   - SHA-1 (FIPS 180-4) e HMAC-SHA1 (RFC 2104)
//   - PBKDF2-HMAC-SHA1 (RFC 2898 / 802.11i: 4096 iteracoes -> PMK de 32 bytes)
//   - PRF-384 (IEEE 802.11i §11.6.1.2 -> PTK de 48 bytes: KCK[16] || KEK[16] || TK[16])
//   - AES-128 Key Wrap / Unwrap (RFC 3394, para extrair GTK na Mensagem 3)
//   - CCMP-AES-128 (IEEE 802.11i / RFC 3610: cifragem autenticada com MIC de 8 bytes)
//   - Maquina de estados do 4-Way Handshake EAPOL-Key (Msg 1 -> Msg 2 -> Msg 3 -> Msg 4)
//   - Carregador de firmware em /disco/firmware/<arquivo> com verificacao SHA-256.

#include "../include/types.hpp"
#include "../kernel/crypto/aes.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/crypto/cmac.hpp"
#include "../kernel/crypto/prf_sha256.hpp"
#include "../kernel/vfs.hpp"

namespace wpa2 {

// ------------------------------------------------------------------ SHA-1 (FIPS 180-4)
struct Sha1 {
    static constexpr size_t HASH_LEN = 20;
    static constexpr size_t BLOCK_LEN = 64;

    uint32_t h[5];
    uint8_t  buf[64];
    size_t   blen;
    uint64_t total;

    static inline uint32_t rol32(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }
    static inline uint32_t rd32be(const uint8_t* p) {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
               (static_cast<uint32_t>(p[2]) << 8)  |  p[3];
    }
    static inline void wr32be(uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v >> 24); p[1] = static_cast<uint8_t>(v >> 16);
        p[2] = static_cast<uint8_t>(v >> 8);  p[3] = static_cast<uint8_t>(v);
    }

    void init() {
        h[0] = 0x67452301u; h[1] = 0xEFCDAB89u; h[2] = 0x98BADCFEu;
        h[3] = 0x10325476u; h[4] = 0xC3D2E1F0u;
        blen = 0; total = 0;
    }

    void compress(const uint8_t blk[64]) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) w[i] = rd32be(blk + 4 * i);
        for (int i = 16; i < 80; ++i) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;             k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = b ^ c ^ d;             k = 0xCA62C1D6u; }
            uint32_t t = rol32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol32(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
        crypto::wipe(w, sizeof(w));
    }

    void update(const uint8_t* data, size_t len) {
        total += len;
        size_t i = 0;
        if (blen > 0) {
            size_t take = (64 - blen < len) ? (64 - blen) : len;
            memcpy(buf + blen, data, take);
            blen += take; i += take;
            if (blen == 64) { compress(buf); blen = 0; }
        }
        while (i + 64 <= len) { compress(data + i); i += 64; }
        if (i < len) { blen = len - i; memcpy(buf, data + i, blen); }
    }

    void final(uint8_t out[20]) {
        uint64_t bits = total * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (blen != 56) update(&zero, 1);
        uint8_t lb[8];
        for (int i = 0; i < 8; ++i) lb[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        update(lb, 8);
        for (int i = 0; i < 5; ++i) wr32be(out + 4 * i, h[i]);
        crypto::wipe(buf, sizeof(buf));
    }

    static void hash(const uint8_t* data, size_t len, uint8_t out[20]) {
        Sha1 s; s.init(); s.update(data, len); s.final(out);
    }
};

// ------------------------------------------------------------------ HMAC-SHA1 (RFC 2104)
inline void hmac_sha1(const uint8_t* key, size_t klen, const uint8_t* msg, size_t mlen, uint8_t out[20]) {
    uint8_t k0[64] = {};
    if (klen > 64) Sha1::hash(key, klen, k0);
    else memcpy(k0, key, klen);
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) { ipad[i] = static_cast<uint8_t>(k0[i] ^ 0x36u); opad[i] = static_cast<uint8_t>(k0[i] ^ 0x5Cu); }
    uint8_t inner[20];
    Sha1 s;
    s.init(); s.update(ipad, 64); s.update(msg, mlen); s.final(inner);
    s.init(); s.update(opad, 64); s.update(inner, 20); s.final(out);
    crypto::wipe(k0, sizeof(k0)); crypto::wipe(ipad, sizeof(ipad)); crypto::wipe(opad, sizeof(opad)); crypto::wipe(inner, sizeof(inner));
}

// ------------------------------------------------------------------ PBKDF2-HMAC-SHA1 (RFC 2898 / WPA2-PSK)
// WPA2-PSK usa 4096 iteracoes com passphrase + SSID -> PMK de 32 bytes.
inline void pbkdf2_sha1(const uint8_t* pass, size_t plen, const uint8_t* salt, size_t slen,
                        uint32_t iterations, uint8_t* dk, size_t dklen) {
    uint8_t salt_blk[128];
    size_t s_use = slen <= 120 ? slen : 120;
    memcpy(salt_blk, salt, s_use);
    uint32_t blocks = static_cast<uint32_t>((dklen + 19) / 20);
    for (uint32_t b = 1; b <= blocks; ++b) {
        salt_blk[s_use + 0] = static_cast<uint8_t>(b >> 24);
        salt_blk[s_use + 1] = static_cast<uint8_t>(b >> 16);
        salt_blk[s_use + 2] = static_cast<uint8_t>(b >> 8);
        salt_blk[s_use + 3] = static_cast<uint8_t>(b);
        uint8_t u[20], t[20];
        hmac_sha1(pass, plen, salt_blk, s_use + 4, u);
        memcpy(t, u, 20);
        for (uint32_t it = 1; it < iterations; ++it) {
            hmac_sha1(pass, plen, u, 20, u);
            for (int j = 0; j < 20; ++j) t[j] ^= u[j];
        }
        size_t off = static_cast<size_t>(b - 1) * 20;
        size_t cp = (dklen - off < 20) ? (dklen - off) : 20;
        memcpy(dk + off, t, cp);
        crypto::wipe(u, sizeof(u)); crypto::wipe(t, sizeof(t));
    }
    crypto::wipe(salt_blk, sizeof(salt_blk));
}

inline void derive_pmk(const char* passphrase, const char* ssid, uint8_t pmk[32]) {
    pbkdf2_sha1(reinterpret_cast<const uint8_t*>(passphrase), kstd::strlen(passphrase),
                reinterpret_cast<const uint8_t*>(ssid), kstd::strlen(ssid), 4096, pmk, 32);
}

// ------------------------------------------------------------------ PRF-384 (IEEE 802.11i §11.6.1.2)
// PTK (48 bytes) = KCK[0..15] || KEK[16..31] || TK[32..47]
struct Ptk {
    uint8_t kck[16];
    uint8_t kek[16];
    uint8_t tk[16];
};

inline void derive_ptk(const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6],
                       const uint8_t anonce[32], const uint8_t snonce[32], Ptk& out) {
    static const char label[] = "Pairwise key expansion"; // 22 bytes + NUL
    uint8_t data[76];
    // min(AA, SPA) || max(AA, SPA) || min(ANonce, SNonce) || max(ANonce, SNonce)
    bool aa_lt = memcmp(aa, spa, 6) < 0;
    memcpy(data + 0,  aa_lt ? aa : spa, 6);
    memcpy(data + 6,  aa_lt ? spa : aa, 6);
    bool an_lt = memcmp(anonce, snonce, 32) < 0;
    memcpy(data + 12, an_lt ? anonce : snonce, 32);
    memcpy(data + 44, an_lt ? snonce : anonce, 32);

    uint8_t msg[22 + 1 + 76 + 1];
    memcpy(msg, label, 22);
    msg[22] = 0x00;
    memcpy(msg + 23, data, 76);

    uint8_t raw[60];
    for (uint8_t i = 0; i < 3; ++i) {
        msg[99] = i;
        hmac_sha1(pmk, 32, msg, 100, raw + 20 * i);
    }
    memcpy(out.kck, raw + 0,  16);
    memcpy(out.kek, raw + 16, 16);
    memcpy(out.tk,  raw + 32, 16);
    crypto::wipe(raw, sizeof(raw));
    crypto::wipe(msg, sizeof(msg));
}

// PTK do 4-way com AKM SAE (WPA3): KDF-SHA256 de 384 bits (KCK 16 | KEK 16 | TK 16).
inline void derive_ptk_sha256(const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6],
                              const uint8_t anonce[32], const uint8_t snonce[32], Ptk& out) {
    static const char label[] = "Pairwise key expansion";
    uint8_t data[76];
    bool aa_lt = memcmp(aa, spa, 6) < 0;
    memcpy(data + 0,  aa_lt ? aa : spa, 6);
    memcpy(data + 6,  aa_lt ? spa : aa, 6);
    bool an_lt = memcmp(anonce, snonce, 32) < 0;
    memcpy(data + 12, an_lt ? anonce : snonce, 32);
    memcpy(data + 44, an_lt ? snonce : anonce, 32);
    uint8_t raw[48];
    crypto::sha256_prf(pmk, 32, label, sizeof(label) - 1, data, sizeof(data), raw, sizeof(raw));
    memcpy(out.kck, raw + 0,  16);
    memcpy(out.kek, raw + 16, 16);
    memcpy(out.tk,  raw + 32, 16);
    crypto::wipe(raw, sizeof(raw));
    crypto::wipe(data, sizeof(data));
}

// ------------------------------------------------------------------ AES-128 Key Wrap / Unwrap (RFC 3394)
inline bool aes_key_wrap(const uint8_t kek[16], const uint8_t* pt, size_t n_bytes, uint8_t* out) {
    if (n_bytes < 16 || (n_bytes % 8) != 0) return false;
    size_t n = n_bytes / 8;
    crypto::Aes aes;
    if (!aes.set_key(kek, 16)) return false;
    uint8_t A[8] = {0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6};
    memcpy(out + 8, pt, n_bytes);
    uint8_t B[16], inb[16];
    for (uint64_t j = 0; j < 6; ++j) {
        for (size_t i = 1; i <= n; ++i) {
            memcpy(inb, A, 8);
            memcpy(inb + 8, out + 8 * i, 8);
            aes.encrypt(inb, B);
            uint64_t t = n * j + i;
            for (int k = 0; k < 8; ++k) A[k] = static_cast<uint8_t>(B[k] ^ static_cast<uint8_t>(t >> (56 - 8 * k)));
            memcpy(out + 8 * i, B + 8, 8);
        }
    }
    memcpy(out, A, 8);
    crypto::wipe(&aes, sizeof(aes)); crypto::wipe(B, sizeof(B)); crypto::wipe(inb, sizeof(inb));
    return true;
}

inline bool aes_key_unwrap(const uint8_t kek[16], const uint8_t* ct, size_t ct_bytes, uint8_t* out) {
    if (ct_bytes < 24 || (ct_bytes % 8) != 0) return false;
    size_t n = (ct_bytes / 8) - 1;
    crypto::Aes aes;
    if (!aes.set_key(kek, 16)) return false;
    uint8_t A[8];
    memcpy(A, ct, 8);
    memcpy(out, ct + 8, n * 8);
    uint8_t B[16], inb[16];
    for (int j = 5; j >= 0; --j) {
        for (size_t i = n; i >= 1; --i) {
            uint64_t t = n * static_cast<uint64_t>(j) + i;
            for (int k = 0; k < 8; ++k) inb[k] = static_cast<uint8_t>(A[k] ^ static_cast<uint8_t>(t >> (56 - 8 * k)));
            memcpy(inb + 8, out + 8 * (i - 1), 8);
            aes.decrypt(inb, B);
            memcpy(A, B, 8);
            memcpy(out + 8 * (i - 1), B + 8, 8);
        }
    }
    static const uint8_t iv[8] = {0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6};
    bool ok = crypto::ct_equal(A, iv, 8);
    if (!ok) crypto::wipe(out, n * 8);
    crypto::wipe(&aes, sizeof(aes)); crypto::wipe(B, sizeof(B)); crypto::wipe(inb, sizeof(inb));
    return ok;
}

// ------------------------------------------------------------------ CCMP-AES-128 (IEEE 802.11i / RFC 3610)
// Nonce de 13 bytes (L=2, M=8), AAD arbitrario (tipicamente 22..30 bytes do cabecalho 802.11), MIC de 8 bytes.
struct Ccmp {
    static constexpr size_t MIC_LEN = 8;
    static constexpr size_t NONCE_LEN = 13;

    // Constroi o AAD de 22..30 bytes a partir do cabecalho MAC 802.11 (IEEE 802.11i §8.3.3.3.2).
    static bool build_aad(const uint8_t* hdr, size_t hdr_len, uint8_t aad[30], size_t& aad_len) {
        if (!hdr || hdr_len < 24) return false;
        uint8_t fc0 = hdr[0], fc1 = hdr[1];
        uint8_t ftype = static_cast<uint8_t>((fc0 >> 2) & 0x03u);
        uint8_t fsub  = static_cast<uint8_t>((fc0 >> 4) & 0x0Fu);
        bool to_ds   = (fc1 & 0x01u) != 0;
        bool from_ds = (fc1 & 0x02u) != 0;
        bool has_a4  = to_ds && from_ds;
        bool has_qos = (ftype == 2) && ((fsub & 0x08u) != 0);
        size_t need = 24 + (has_a4 ? 6 : 0) + (has_qos ? 2 : 0);
        if (hdr_len < need) return false;
        // Mascara FC: zera subtipo bits 4..6 em quadros de dados; zera Retry/PwrMgt/MoreData e forca Protected=1
        aad[0] = (ftype == 2) ? static_cast<uint8_t>(fc0 & 0x8Fu) : fc0;
        aad[1] = static_cast<uint8_t>((fc1 & 0xC7u) | 0x40u);
        memcpy(aad + 2, hdr + 4, 18); // A1, A2, A3
        // Sequence Control: mantem apenas fragment number (bits 0..3)
        aad[20] = static_cast<uint8_t>(hdr[22] & 0x0Fu);
        aad[21] = 0x00;
        size_t pos = 22;
        size_t hpos = 24;
        if (has_a4) { memcpy(aad + pos, hdr + hpos, 6); pos += 6; hpos += 6; }
        if (has_qos) { aad[pos++] = static_cast<uint8_t>(hdr[hpos] & 0x0Fu); aad[pos++] = 0x00; }
        aad_len = pos;
        return true;
    }

    static void build_nonce(uint8_t priority, const uint8_t a2[6], uint64_t pn, uint8_t nonce[13]) {
        nonce[0] = static_cast<uint8_t>(priority & 0x0Fu);
        memcpy(nonce + 1, a2, 6);
        nonce[7]  = static_cast<uint8_t>(pn >> 40);
        nonce[8]  = static_cast<uint8_t>(pn >> 32);
        nonce[9]  = static_cast<uint8_t>(pn >> 24);
        nonce[10] = static_cast<uint8_t>(pn >> 16);
        nonce[11] = static_cast<uint8_t>(pn >> 8);
        nonce[12] = static_cast<uint8_t>(pn);
    }

    static void cbc_mac(const crypto::Aes& aes, const uint8_t nonce[13],
                        const uint8_t* aad, size_t alen, const uint8_t* pt, size_t plen, uint8_t mac[8]) {
        uint8_t b0[16] = {};
        // Flags: Adata (bit 6) | ((M-2)/2 << 3) | (L-1)  => M=8 -> 3<<3=0x18, L=2 -> 1
        b0[0] = static_cast<uint8_t>((alen ? 0x40u : 0x00u) | 0x18u | 0x01u);
        memcpy(b0 + 1, nonce, 13);
        b0[14] = static_cast<uint8_t>((plen >> 8) & 0xFFu);
        b0[15] = static_cast<uint8_t>(plen & 0xFFu);
        uint8_t x[16];
        aes.encrypt(b0, x);

        if (alen > 0) {
            uint8_t blk[16] = {};
            blk[0] = static_cast<uint8_t>((alen >> 8) & 0xFFu);
            blk[1] = static_cast<uint8_t>(alen & 0xFFu);
            size_t pos = 0;
            size_t first = alen < 14 ? alen : 14;
            memcpy(blk + 2, aad, first);
            pos += first;
            for (int i = 0; i < 16; ++i) x[i] ^= blk[i];
            aes.encrypt(x, x);
            while (pos < alen) {
                memset(blk, 0, 16);
                size_t take = (alen - pos < 16) ? (alen - pos) : 16;
                memcpy(blk, aad + pos, take);
                pos += take;
                for (int i = 0; i < 16; ++i) x[i] ^= blk[i];
                aes.encrypt(x, x);
            }
        }
        size_t pos = 0;
        while (pos < plen) {
            uint8_t blk[16] = {};
            size_t take = (plen - pos < 16) ? (plen - pos) : 16;
            memcpy(blk, pt + pos, take);
            pos += take;
            for (int i = 0; i < 16; ++i) x[i] ^= blk[i];
            aes.encrypt(x, x);
        }
        memcpy(mac, x, 8);
        crypto::wipe(x, sizeof(x));
    }

    static void ctr_crypt(const crypto::Aes& aes, const uint8_t nonce[13],
                          const uint8_t* in, uint8_t* out, size_t n, uint8_t s0[16]) {
        uint8_t a[16] = {};
        a[0] = 0x01; // L-1 = 1
        memcpy(a + 1, nonce, 13);
        a[14] = 0; a[15] = 0;
        aes.encrypt(a, s0);
        uint16_t ctr = 1;
        size_t off = 0;
        while (off < n) {
            a[14] = static_cast<uint8_t>(ctr >> 8);
            a[15] = static_cast<uint8_t>(ctr & 0xFFu);
            ++ctr;
            uint8_t ks[16];
            aes.encrypt(a, ks);
            size_t take = (n - off < 16) ? (n - off) : 16;
            for (size_t i = 0; i < take; ++i) out[off + i] = static_cast<uint8_t>(in[off + i] ^ ks[i]);
            off += take;
        }
    }

    static bool seal(const uint8_t tk[16], const uint8_t nonce[13],
                     const uint8_t* aad, size_t alen, const uint8_t* pt, size_t plen, uint8_t* out) {
        if (plen > 65535 || alen > 65279) return false;
        crypto::Aes aes;
        if (!aes.set_key(tk, 16)) return false;
        uint8_t mac[8], s0[16];
        cbc_mac(aes, nonce, aad, alen, pt, plen, mac);
        ctr_crypt(aes, nonce, pt, out, plen, s0);
        for (int i = 0; i < 8; ++i) out[plen + i] = static_cast<uint8_t>(mac[i] ^ s0[i]);
        crypto::wipe(&aes, sizeof(aes)); crypto::wipe(mac, sizeof(mac)); crypto::wipe(s0, sizeof(s0));
        return true;
    }

    static bool open(const uint8_t tk[16], const uint8_t nonce[13],
                     const uint8_t* aad, size_t alen, const uint8_t* in, size_t inlen, uint8_t* out) {
        if (inlen < MIC_LEN || inlen - MIC_LEN > 65535 || alen > 65279) return false;
        crypto::Aes aes;
        if (!aes.set_key(tk, 16)) return false;
        size_t plen = inlen - MIC_LEN;
        uint8_t s0[16], mac[8], tag[8];
        ctr_crypt(aes, nonce, in, out, plen, s0);
        cbc_mac(aes, nonce, aad, alen, out, plen, mac);
        for (int i = 0; i < 8; ++i) tag[i] = static_cast<uint8_t>(in[plen + i] ^ s0[i]);
        bool ok = crypto::ct_equal(mac, tag, 8);
        if (!ok) crypto::wipe(out, plen);
        crypto::wipe(&aes, sizeof(aes)); crypto::wipe(mac, sizeof(mac)); crypto::wipe(s0, sizeof(s0));
        return ok;
    }
};

// ------------------------------------------------------------------ 4-Way Handshake EAPOL-Key (IEEE 802.11i)
// Cabecalho EAPOL (4 B) + EAPOL-Key (95 B) = 99 bytes + Key Data.
enum class HandshakeState : uint8_t { IDLE, WAIT_M1, WAIT_M3, ESTABLISHED, FAILED };

class FourWayHandshake {
public:
    static constexpr size_t EAPOL_KEY_HDR = 99;
    static constexpr uint16_t KI_DESC_VER_HMAC_SHA1 = 2; // WPA2 AES/CCMP -> HMAC-SHA1-128 + AES Key Wrap
    static constexpr uint16_t KI_DESC_VER_AES_CMAC  = 3; // WPA3-SAE (AKM 8) -> AES-128-CMAC + AES Key Wrap
    static constexpr uint16_t KI_PAIRWISE = 1u << 3;
    static constexpr uint16_t KI_INSTALL  = 1u << 6;
    static constexpr uint16_t KI_ACK      = 1u << 7;
    static constexpr uint16_t KI_MIC      = 1u << 8;
    static constexpr uint16_t KI_SECURE   = 1u << 9;
    static constexpr uint16_t KI_ENC_DATA = 1u << 12;

    // sae = true: AKM SAE (WPA3). PTK por KDF-SHA256, MIC por AES-CMAC, descritor versao 3.
    void init(const uint8_t pmk[32], const uint8_t sta_mac[6], const uint8_t ap_mac[6], const uint8_t snonce[32],
              bool sae = false) {
        sae_ = sae;
        memcpy(pmk_, pmk, 32);
        memcpy(spa_, sta_mac, 6);
        memcpy(aa_,  ap_mac, 6);
        memcpy(snonce_, snonce, 32);
        memset(anonce_, 0, 32);
        memset(&ptk_, 0, sizeof(ptk_));
        memset(gtk_, 0, 16);
        gtk_len_ = 0;
        last_replay_ = 0;
        state_ = HandshakeState::WAIT_M1;
    }

    // Processa EAPOL-Key Mensagem 1 e gera Mensagem 2 (com RSN IE + MIC).
    bool process_msg1(const uint8_t* m1, size_t m1_len, const uint8_t* rsn_ie, size_t rsn_len,
                      uint8_t* m2_out, size_t m2_cap, size_t& m2_len) {
        if (state_ != HandshakeState::WAIT_M1 || m1_len < EAPOL_KEY_HDR) return false;
        if (m1[1] != 0x03 || m1[4] != 0x02) return false; // EAPOL-Key + RSN descriptor
        // [SEGURANCA-v2.2 2026-12-06] S-09: rsn_len e escrito em 16 bits
        // (wr16, m2_out+97) e copiado para m2_out+99. Um RSN IE com mais de
        // 65535 bytes seria truncado no campo de tamanho (o receptor leria
        // um tamanho menor que o conteudo real) e estouraria m2_cap. O campo
        // "Key Data Length" do EAPOL-Key tem 16 bits por construcao (IEEE
        // 802.11i), logo rsn_len > 65535 nao e representavel: rejeitar.
        // Contrato documentado: o chamador deve entregar um RSN IE valido
        // (na pratica <= 257 bytes: 1 byte de ID + 1 de tamanho + ate 255
        // de conteudo); qualquer valor acima de 65535 e erro do chamador.
        if (rsn_len > 65535) return false;
        if (rsn_len > 0 && !rsn_ie) return false;
        uint16_t ki = rd16(m1 + 5);
        if (!(ki & KI_PAIRWISE) || !(ki & KI_ACK) || (ki & KI_MIC)) return false;

        last_replay_ = rd64(m1 + 9);
        memcpy(anonce_, m1 + 17, 32);
        if (sae_) derive_ptk_sha256(pmk_, aa_, spa_, anonce_, snonce_, ptk_);
        else      derive_ptk(pmk_, aa_, spa_, anonce_, snonce_, ptk_);

        size_t total = EAPOL_KEY_HDR + rsn_len;
        if (total > m2_cap) return false;
        memset(m2_out, 0, total);
        m2_out[0] = m1[0]; // protocolo 802.1X
        m2_out[1] = 0x03;  // EAPOL-Key
        wr16(m2_out + 2, static_cast<uint16_t>(total - 4));
        m2_out[4] = 0x02;  // RSN Key Descriptor
        wr16(m2_out + 5, static_cast<uint16_t>(kdesc_ver() | KI_PAIRWISE | KI_MIC));
        wr16(m2_out + 7, 16); // Key Length (AES-128)
        wr64(m2_out + 9, last_replay_);
        memcpy(m2_out + 17, snonce_, 32);
        wr16(m2_out + 97, static_cast<uint16_t>(rsn_len));
        if (rsn_len > 0) memcpy(m2_out + 99, rsn_ie, rsn_len);

        uint8_t mic[20];
        compute_mic(m2_out, total, mic);
        memcpy(m2_out + 81, mic, 16);
        crypto::wipe(mic, sizeof(mic));
        m2_len = total;
        state_ = HandshakeState::WAIT_M3;
        return true;
    }

    // Processa EAPOL-Key Mensagem 3, verifica MIC, desencapsula GTK (RFC 3394) e gera Mensagem 4.
    bool process_msg3(const uint8_t* m3, size_t m3_len, uint8_t* m4_out, size_t m4_cap, size_t& m4_len) {
        if (state_ != HandshakeState::WAIT_M3 || m3_len < EAPOL_KEY_HDR || m4_cap < EAPOL_KEY_HDR) return false;
        if (m3[1] != 0x03 || m3[4] != 0x02) return false;
        uint16_t ki = rd16(m3 + 5);
        // SAE: so descritor 3 (AES-CMAC); evita rebaixar o algoritmo do MIC. WPA2 mantem o
        // comportamento anterior (nao exige a versao; o MIC e sempre HMAC-SHA1).
        if (sae_ && (ki & 0x7u) != KI_DESC_VER_AES_CMAC) return false;
        if (!(ki & KI_PAIRWISE) || !(ki & KI_ACK) || !(ki & KI_MIC) || !(ki & KI_INSTALL) || !(ki & KI_SECURE)) return false;
        uint64_t replay = rd64(m3 + 9);
        if (replay <= last_replay_) return false;
        if (!crypto::ct_equal(m3 + 17, anonce_, 32)) return false;

        // Verifica MIC em tempo constante sobre copia com campo MIC zerado
        uint8_t copy[512];
        if (m3_len > sizeof(copy)) return false;
        memcpy(copy, m3, m3_len);
        memset(copy + 81, 0, 16);
        uint8_t calc[20];
        compute_mic(copy, m3_len, calc);
        bool mic_ok = crypto::ct_equal(calc, m3 + 81, 16);
        crypto::wipe(calc, sizeof(calc));
        if (!mic_ok) { state_ = HandshakeState::FAILED; return false; }

        // Desencapsula Key Data (se criptografado) e procura KDE do GTK (DD len 00-0F-AC 01)
        uint16_t kd_len = rd16(m3 + 97);
        if (EAPOL_KEY_HDR + kd_len > m3_len) { state_ = HandshakeState::FAILED; return false; }
        if ((ki & KI_ENC_DATA) && kd_len >= 24) {
            uint8_t unwrapped[256];
            if (static_cast<size_t>(kd_len - 8) > sizeof(unwrapped)) { state_ = HandshakeState::FAILED; return false; }
            if (!aes_key_unwrap(ptk_.kek, m3 + EAPOL_KEY_HDR, kd_len, unwrapped)) {
                state_ = HandshakeState::FAILED; return false;
            }
            size_t ulen = kd_len - 8;
            for (size_t i = 0; i + 8 <= ulen; ) {
                if (unwrapped[i] == 0xDD) {
                    uint8_t elen = unwrapped[i + 1];
                    if (i + 2 + elen <= ulen && elen >= 6 &&
                        unwrapped[i + 2] == 0x00 && unwrapped[i + 3] == 0x0F && unwrapped[i + 4] == 0xAC && unwrapped[i + 5] == 0x01) {
                        size_t gl = elen - 6; // apos OUI(3)+Type(1)+KeyID(1)+Res(1)
                        if (gl >= 16) {
                            memcpy(gtk_, unwrapped + i + 8, 16);
                            gtk_len_ = 16;
                            break;
                        }
                    }
                    i += 2 + elen;
                } else {
                    ++i;
                }
            }
            crypto::wipe(unwrapped, sizeof(unwrapped));
        }

        // Constroi Mensagem 4
        last_replay_ = replay;
        memset(m4_out, 0, EAPOL_KEY_HDR);
        m4_out[0] = m3[0];
        m4_out[1] = 0x03;
        wr16(m4_out + 2, static_cast<uint16_t>(EAPOL_KEY_HDR - 4));
        m4_out[4] = 0x02;
        wr16(m4_out + 5, static_cast<uint16_t>(kdesc_ver() | KI_PAIRWISE | KI_MIC | KI_SECURE));
        wr64(m4_out + 9, replay);
        uint8_t mic4[20];
        compute_mic(m4_out, EAPOL_KEY_HDR, mic4);
        memcpy(m4_out + 81, mic4, 16);
        crypto::wipe(mic4, sizeof(mic4));
        m4_len = EAPOL_KEY_HDR;
        state_ = HandshakeState::ESTABLISHED;
        return true;
    }

    HandshakeState state() const { return state_; }
    const Ptk&     ptk() const { return ptk_; }
    const uint8_t* gtk() const { return gtk_; }
    size_t         gtk_len() const { return gtk_len_; }

private:
    static inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
    static inline void wr16(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v >> 8); p[1] = static_cast<uint8_t>(v); }
    static inline uint64_t rd64(const uint8_t* p) {
        uint64_t v = 0; for (int i = 0; i < 8; ++i) v = (v << 8) | p[i]; return v;
    }
    static inline void wr64(uint8_t* p, uint64_t v) {
        for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (56 - 8 * i));
    }

    uint8_t pmk_[32] = {}, spa_[6] = {}, aa_[6] = {}, snonce_[32] = {}, anonce_[32] = {};
    bool sae_ = false;

    uint16_t kdesc_ver() const { return sae_ ? KI_DESC_VER_AES_CMAC : KI_DESC_VER_HMAC_SHA1; }
    // MIC do EAPOL-Key: 16 bytes em out[0..16). HMAC-SHA1 truncado (WPA2) ou AES-CMAC (SAE).
    void compute_mic(const uint8_t* buf, size_t len, uint8_t out[20]) const {
        if (sae_) crypto::aes_cmac128(ptk_.kck, buf, len, out);
        else      hmac_sha1(ptk_.kck, 16, buf, len, out);
    }
    Ptk ptk_{};
    uint8_t gtk_[16] = {};
    size_t gtk_len_ = 0;
    uint64_t last_replay_ = 0;
    HandshakeState state_ = HandshakeState::IDLE;
};

// ------------------------------------------------------------------ Carregador de firmware Wi-Fi/BT
// Procura /disco/firmware/<nome> (ou /firmware/<nome>) no OmniFS e devolve bytes + SHA-256.
inline bool load_firmware(OmniFS& fs, const char* filename, kbuf& out, uint8_t sha256_out[32]) {
    if (!filename || !*filename) return false;
    // Bloqueia path traversal e caracteres inseguros (equivalente a fwverify::valid_name)
    for (const char* p = filename; *p; ++p) {
        if (*p == '/' || *p == '\\' || (*p == '.' && p[1] == '.')) return false;
    }
    char path[160] = "/disco/firmware/";
    kstd::strcat_safe(path, filename, sizeof(path));
    int nd = fs.resolve(path, OmniFS::ROOT);
    if (nd < 0) {
        kstd::strcpy_safe(path, "/firmware/", sizeof(path));
        kstd::strcat_safe(path, filename, sizeof(path));
        nd = fs.resolve(path, OmniFS::ROOT);
    }
    if (nd < 0) return false;
    const auto& fn = fs.node(nd);
    if (fn.is_dir || fn.size_bytes == 0) return false;
    out.clear();
    if (!out.append(fn.content, fn.size_bytes)) return false;
    if (sha256_out) crypto::Sha256::hash(reinterpret_cast<const uint8_t*>(out.data), out.size, sha256_out);
    return true;
}

} // namespace wpa2

