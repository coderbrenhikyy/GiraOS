#pragma once
// tests/wps_registrar_sim.hpp - Registrar SIMULADO do WPS (lado registrar/AP).
//
// Usado pelo teste do enrollee (tests/wps_test.cpp) e pelo AP falso do radio
// (tests/fake_ap.hpp) para fechar o fluxo EAP-WSC. Usa as MESMAS primitivas de
// net/wps.hpp, por isso NAO e prova de interoperabilidade: e consistencia interna.

#include <cstdint>
#include <cstring>

#include "../kernel/crypto/aes.hpp"
#include "../kernel/crypto/bignum.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../net/wps.hpp"

namespace wps_sim {

// RNG deterministico de TESTE (SHA-256 em contador). Nao e o gerador do kernel
// (crypto::Rng depende de hal::entropy e nao linka no host).
struct Rng {
    uint8_t seed[32];
    uint32_t ctr;
};

inline Rng make_rng(uint8_t tag) {
    Rng r{};
    for (int i = 0; i < 32; ++i) r.seed[i] = static_cast<uint8_t>(tag + 7 * i);
    return r;
}

inline bool rng_fill(void* ctx, uint8_t* out, size_t n) {
    Rng* r = static_cast<Rng*>(ctx);
    size_t off = 0;
    while (off < n) {
        uint8_t in[36];
        uint8_t blk[32];
        std::memcpy(in, r->seed, 32);
        in[32] = static_cast<uint8_t>(r->ctr >> 24);
        in[33] = static_cast<uint8_t>(r->ctr >> 16);
        in[34] = static_cast<uint8_t>(r->ctr >> 8);
        in[35] = static_cast<uint8_t>(r->ctr);
        ++r->ctr;
        crypto::Sha256::hash(in, sizeof in, blk);
        size_t take = (n - off < 32) ? (n - off) : 32;
        std::memcpy(out + off, blk, take);
        off += take;
    }
    return true;
}

// Atributo presente, unico e com tamanho esperado.
inline bool need(const uint8_t* b, size_t n, uint16_t t, size_t len, const uint8_t*& v) {
    size_t l = 0;
    return wps::tlv_find(b, n, t, v, l) == wps::Find::Found && l == len;
}

inline wps::Credential make_credential() {
    wps::Credential c{};
    const char ssid[] = "GiraTeste";
    const char key[] = "correct horse battery staple";
    std::memcpy(c.ssid, ssid, sizeof ssid - 1);
    c.ssid_len = sizeof ssid - 1;
    std::memcpy(c.net_key, key, sizeof key - 1);
    c.net_key_len = sizeof key - 1;
    c.auth_type = 0x0020;   // WPA2-PSK
    c.encr_type = 0x0008;   // AES
    c.net_index = 1;
    c.present = true;
    return c;
}

// Encoda o atributo Credential (0x100E) com os sub-atributos do WSC.
inline size_t encode_credential(const wps::Credential& c, uint8_t* out, size_t cap) {
    uint8_t inner[160];
    wps::Writer w(inner, sizeof inner);
    w.put_u8(wps::attr::NETWORK_INDEX, c.net_index);
    w.put(wps::attr::SSID, c.ssid, c.ssid_len);
    w.put_u16(wps::attr::AUTH_TYPE, c.auth_type);
    w.put_u16(wps::attr::ENCR_TYPE, c.encr_type);
    w.put(wps::attr::NETWORK_KEY, c.net_key, c.net_key_len);
    wps::Writer o(out, cap);
    o.put(wps::attr::CREDENTIAL, inner, w.size());
    return o.ok() ? o.size() : 0;
}

inline bool same_credential(const wps::Credential& a, const wps::Credential& b) {
    return a.present && b.present && a.ssid_len == b.ssid_len && a.net_key_len == b.net_key_len &&
           a.auth_type == b.auth_type && a.encr_type == b.encr_type && a.net_index == b.net_index &&
           std::memcmp(a.ssid, b.ssid, a.ssid_len) == 0 && std::memcmp(a.net_key, b.net_key, a.net_key_len) == 0;
}

// ---------------------------------------------------------------- Registrar simulado
// Lado Registrar (M2, M4, M6, M8) com as MESMAS primitivas de net/wps.hpp.
// Nao e um registrar real: fecha o fluxo e checa consistencia interna.
struct Registrar {
    const char* pin = "12345670";   // 8 digitos com checksum (ignorado em PBC)
    int tamper = 0;                 // 1: cifra de M8; 2: KWA de M8; 3: Authenticator de M2
    Rng rng = make_rng(0x80);
    wps::Credential cred = make_credential();

    uint8_t last[wps::kMaxMsg] = {};   // M_prev: mensagem anterior (entrada ou saida)
    size_t last_len = 0;
    uint8_t nonce_e[16] = {};
    uint8_t nonce_r[16] = {};
    uint8_t mac_e[6] = {};
    uint8_t uuid_r[16] = {};
    uint8_t pke[192] = {};
    uint8_t pkr[192] = {};
    uint8_t priv[192] = {};
    uint8_t ehash1[32] = {};
    uint8_t ehash2[32] = {};
    uint8_t psk1[16] = {};
    uint8_t psk2[16] = {};
    uint8_t rs1[16] = {};
    uint8_t rs2[16] = {};
    wps::Keys keys{};
    uint16_t dev_pw_id = 0;
    bool pbc = false;
    bool saw_ehash_in_m3 = false;

    // Grava a mensagem de saida (ja com Authenticator) e a guarda como M_prev.
    bool emit(const wps::Writer& w, uint8_t* out, size_t& olen) {
        if (!w.ok() || w.size() > wps::kMaxMsg) return false;
        std::memcpy(out, w.data(), w.size());
        olen = w.size();
        std::memcpy(last, out, olen);
        last_len = olen;
        return true;
    }

    bool open(const uint8_t* in, size_t n, uint8_t expect_type) const {
        if (!wps::tlv_wellformed(in, n)) return false;
        const uint8_t* v = nullptr;
        return need(in, n, wps::attr::MSG_TYPE, 1, v) && v[0] == expect_type;
    }

    // M1 (E -> R): guarda nonce/chave/MAC do enrollee; monta M2 com Authenticator sobre M1 || M2*.
    bool on_m1(const uint8_t* in, size_t n, uint8_t* out, size_t& olen) {
        olen = 0;
        if (n == 0 || n > wps::kMaxMsg || !open(in, n, wps::mt::M1)) return false;
        std::memcpy(last, in, n);
        last_len = n;
        const uint8_t* v = nullptr;
        if (!need(in, n, wps::attr::MAC_ADDR, 6, v)) return false;
        std::memcpy(mac_e, v, 6);
        if (!need(in, n, wps::attr::ENROLLEE_NONCE, 16, v)) return false;
        std::memcpy(nonce_e, v, 16);
        if (!need(in, n, wps::attr::PUBLIC_KEY, 192, v)) return false;
        std::memcpy(pke, v, 192);
        if (!need(in, n, wps::attr::DEV_PASSWORD_ID, 2, v)) return false;
        dev_pw_id = wps::get_u16(v);
        pbc = (dev_pw_id == 0x0004);

        rng_fill(&rng, nonce_r, 16);
        rng_fill(&rng, uuid_r, 16);
        rng_fill(&rng, priv, 192);
        if (!wps::dh_public(priv, 192, pkr)) return false;
        uint8_t shared[192];
        if (!wps::dh_shared(priv, 192, pke, shared)) return false;
        wps::derive_keys(shared, nonce_e, mac_e, nonce_r, keys);
        crypto::secure_zero(shared, sizeof shared);
        if (!pbc) {
            wps::psk_half(keys.authkey, pin, 4, psk1);      // metade 1: 4 digitos
            wps::psk_half(keys.authkey, pin + 4, 3, psk2);  // metade 2: 3 digitos (sem checksum)
        }

        wps::Writer w(out, wps::kMaxMsg);
        w.put_u8(wps::attr::VERSION, 0x10);
        w.put_u8(wps::attr::MSG_TYPE, wps::mt::M2);
        w.put(wps::attr::ENROLLEE_NONCE, nonce_e, 16);
        w.put(wps::attr::REGISTRAR_NONCE, nonce_r, 16);
        w.put(wps::attr::UUID_R, uuid_r, 16);
        w.put(wps::attr::PUBLIC_KEY, pkr, 192);
        w.put_u16(wps::attr::AUTH_TYPE_FLAGS, 0x0022);
        w.put_u16(wps::attr::ENCR_TYPE_FLAGS, 0x000C);
        w.put_u16(wps::attr::CONFIG_METHODS, 0x0188);
        w.put_u8(wps::attr::RESPONSE_TYPE, 0x02);
        w.put_u16(wps::attr::DEV_PASSWORD_ID, dev_pw_id);
        uint8_t auth[8];
        wps::hmac8(keys.authkey, last, last_len, w.data(), w.size(), auth);
        if (tamper == 3) auth[0] ^= 0x01;   // adulteracao: Authenticator de M2 errado
        w.put(wps::attr::AUTHENTICATOR, auth, 8);
        return emit(w, out, olen);
    }

    // M3 (E -> R): confere Authenticator (prev = M2); monta M4 com R-Hash1/2 (PIN) e R-SNonce1.
    bool on_m3(const uint8_t* in, size_t n, uint8_t* out, size_t& olen) {
        olen = 0;
        if (!open(in, n, wps::mt::M3)) return false;
        const uint8_t* v = nullptr;
        if (!need(in, n, wps::attr::REGISTRAR_NONCE, 16, v) || std::memcmp(v, nonce_r, 16) != 0) return false;
        if (!wps::verify_authenticator(keys.authkey, last, last_len, in, n)) return false;
        std::memcpy(last, in, n);
        last_len = n;
        size_t vl = 0;
        saw_ehash_in_m3 = (wps::tlv_find(in, n, wps::attr::E_HASH1, v, vl) == wps::Find::Found);
        if (!pbc) {
            if (!need(in, n, wps::attr::E_HASH1, 32, v)) return false;
            std::memcpy(ehash1, v, 32);
            if (!need(in, n, wps::attr::E_HASH2, 32, v)) return false;
            std::memcpy(ehash2, v, 32);
        }
        rng_fill(&rng, rs1, 16);
        rng_fill(&rng, rs2, 16);

        wps::Writer w(out, wps::kMaxMsg);
        w.put_u8(wps::attr::VERSION, 0x10);
        w.put_u8(wps::attr::MSG_TYPE, wps::mt::M4);
        w.put(wps::attr::ENROLLEE_NONCE, nonce_e, 16);
        if (!pbc) {
            uint8_t rh1[32], rh2[32];
            wps::hash_secret(keys.authkey, rs1, psk1, pke, pkr, rh1);
            wps::hash_secret(keys.authkey, rs2, psk2, pke, pkr, rh2);
            w.put(wps::attr::R_HASH1, rh1, 32);
            w.put(wps::attr::R_HASH2, rh2, 32);
        }
        uint8_t plain[64];
        wps::Writer pw(plain, sizeof plain);
        pw.put(wps::attr::R_SNONCE1, rs1, 16);
        uint8_t iv[16], enc[128];
        rng_fill(&rng, iv, 16);
        size_t enc_len = 0;
        if (!wps::encrypt_settings(keys.kwk, keys.authkey, iv, plain, pw.size(), enc, sizeof enc, enc_len)) return false;
        w.put(wps::attr::ENCR_SETTINGS, enc, enc_len);
        uint8_t auth[8];
        wps::hmac8(keys.authkey, last, last_len, w.data(), w.size(), auth);
        w.put(wps::attr::AUTHENTICATOR, auth, 8);
        return emit(w, out, olen);
    }

    // M5 (E -> R): confere Authenticator (prev = M4), decifra E-SNonce1 e confere E-Hash1 (PIN).
    bool on_m5(const uint8_t* in, size_t n, uint8_t* out, size_t& olen) {
        olen = 0;
        if (!open(in, n, wps::mt::M5)) return false;
        const uint8_t* v = nullptr;
        if (!need(in, n, wps::attr::REGISTRAR_NONCE, 16, v) || std::memcmp(v, nonce_r, 16) != 0) return false;
        if (!wps::verify_authenticator(keys.authkey, last, last_len, in, n)) return false;
        std::memcpy(last, in, n);
        last_len = n;
        size_t enc_len = 0;
        if (wps::tlv_find(in, n, wps::attr::ENCR_SETTINGS, v, enc_len) != wps::Find::Found) return false;
        uint8_t plain[128];
        size_t plen = 0;
        if (wps::decrypt_settings(keys.kwk, keys.authkey, v, enc_len, plain, sizeof plain, plen) != wps::Err::None) return false;
        if (!need(plain, plen, wps::attr::E_SNONCE1, 16, v)) return false;
        if (!pbc) {
            uint8_t eh[32];
            wps::hash_secret(keys.authkey, v, psk1, pke, pkr, eh);   // E-Hash1 = HMAC(E-S1 || PSK1 || PKE || PKR)
            if (std::memcmp(eh, ehash1, 32) != 0) return false;
        }
        wps::Writer w(out, wps::kMaxMsg);
        w.put_u8(wps::attr::VERSION, 0x10);
        w.put_u8(wps::attr::MSG_TYPE, wps::mt::M6);
        w.put(wps::attr::ENROLLEE_NONCE, nonce_e, 16);
        uint8_t plain6[64];
        wps::Writer pw(plain6, sizeof plain6);
        pw.put(wps::attr::R_SNONCE2, rs2, 16);
        uint8_t iv[16], enc[128];
        rng_fill(&rng, iv, 16);
        if (!wps::encrypt_settings(keys.kwk, keys.authkey, iv, plain6, pw.size(), enc, sizeof enc, enc_len)) return false;
        w.put(wps::attr::ENCR_SETTINGS, enc, enc_len);
        uint8_t auth[8];
        wps::hmac8(keys.authkey, last, last_len, w.data(), w.size(), auth);
        w.put(wps::attr::AUTHENTICATOR, auth, 8);
        return emit(w, out, olen);
    }

    // M7 (E -> R): confere Authenticator (prev = M6), decifra E-SNonce2, confere E-Hash2 (PIN);
    // monta M8 com a credencial cifrada.
    bool on_m7(const uint8_t* in, size_t n, uint8_t* out, size_t& olen) {
        olen = 0;
        if (!open(in, n, wps::mt::M7)) return false;
        const uint8_t* v = nullptr;
        if (!need(in, n, wps::attr::REGISTRAR_NONCE, 16, v) || std::memcmp(v, nonce_r, 16) != 0) return false;
        if (!wps::verify_authenticator(keys.authkey, last, last_len, in, n)) return false;
        std::memcpy(last, in, n);
        last_len = n;
        size_t enc_len = 0;
        if (wps::tlv_find(in, n, wps::attr::ENCR_SETTINGS, v, enc_len) != wps::Find::Found) return false;
        uint8_t plain[128];
        size_t plen = 0;
        if (wps::decrypt_settings(keys.kwk, keys.authkey, v, enc_len, plain, sizeof plain, plen) != wps::Err::None) return false;
        if (!need(plain, plen, wps::attr::E_SNONCE2, 16, v)) return false;
        if (!pbc) {
            uint8_t eh[32];
            wps::hash_secret(keys.authkey, v, psk2, pke, pkr, eh);
            if (std::memcmp(eh, ehash2, 32) != 0) return false;
        }

        // Credencial em texto claro = TLV Credential; KWA = HMAC(AuthKey, texto claro)[0..8).
        uint8_t cred_tlv[200];
        size_t cred_len = encode_credential(cred, cred_tlv, sizeof cred_tlv);
        if (cred_len == 0) return false;
        uint8_t iv[16], enc[256];
        rng_fill(&rng, iv, 16);
        size_t out_enc = 0;
        if (tamper == 2) {
            // KWA errado: texto claro || KWA adulterado, cifrado sem recalcular o KWA certo.
            uint8_t kwa[8];
            wps::hmac8(keys.authkey, cred_tlv, cred_len, nullptr, 0, kwa);
            kwa[0] ^= 0xFF;
            uint8_t body2[256];
            wps::Writer b2(body2, sizeof body2);
            b2.raw(cred_tlv, cred_len);                       // TLV Credential inteiro
            b2.put(wps::attr::KEY_WRAP_AUTH, kwa, 8);
            if (!wps::encrypt_padded(keys.kwk, iv, b2.data(), b2.size(), enc, sizeof enc, out_enc)) return false;
        } else {
            if (!wps::encrypt_settings(keys.kwk, keys.authkey, iv, cred_tlv, cred_len, enc, sizeof enc, out_enc)) return false;
            if (tamper == 1) enc[20] ^= 0x01;   // cifra adulterada (Authenticator recalculado abaixo)
        }

        wps::Writer w(out, wps::kMaxMsg);
        w.put_u8(wps::attr::VERSION, 0x10);
        w.put_u8(wps::attr::MSG_TYPE, wps::mt::M8);
        w.put(wps::attr::ENROLLEE_NONCE, nonce_e, 16);
        w.put(wps::attr::ENCR_SETTINGS, enc, out_enc);
        uint8_t auth[8];
        wps::hmac8(keys.authkey, last, last_len, w.data(), w.size(), auth);
        w.put(wps::attr::AUTHENTICATOR, auth, 8);
        return emit(w, out, olen);
    }

    // DONE (E -> R): confere nonces.
    bool on_done(const uint8_t* in, size_t n) const {
        if (!open(in, n, wps::mt::DONE)) return false;
        const uint8_t* v = nullptr;
        if (!need(in, n, wps::attr::ENROLLEE_NONCE, 16, v) || std::memcmp(v, nonce_e, 16) != 0) return false;
        if (!need(in, n, wps::attr::REGISTRAR_NONCE, 16, v) || std::memcmp(v, nonce_r, 16) != 0) return false;
        return true;
    }
};

} // namespace wps_sim
