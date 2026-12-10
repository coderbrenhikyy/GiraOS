// tests/wps_test.cpp — WPS (Wi-Fi Simple Config 2.0), lado ENROLLEE (net/wps.hpp).
//
// O QUE ESTE TESTE PROVA (tudo em host, sem hardware, sem AP):
//  (a) checksum do PIN: 12345670 valido, 12345678 invalido;
//  (e) DH grupo 5: g^x mod p e g^xy mod p batem com pow() do Python (stdlib);
//      o primo de 1536 bits passa no teste de Fermat base 2 (o Miller-Rabin completo
//      e a conferencia contra RFC 3526 e hostap foram feitos em Python, fora deste arquivo);
//  -   KDF, PSK parcial, E-Hash, KWA e Authenticator batem com vetores gerados por
//      kat_wps.py (hashlib/hmac). AES-128 bate com FIPS-197 C.1 e NIST SP 800-38A F.2.1
//      (valores tambem conferidos com openssl);
//  (b) o fluxo PIN e o fluxo PBC completam M1..M8 (e DONE) contra um Registrar SIMULADO
//      que roda aqui dentro com as MESMAS primitivas de net/wps.hpp; a credencial recebida
//      e igual a enviada;
//  (c) Encrypted Settings com cifra adulterada, KWA adulterado e Authenticator adulterado
//      sao rejeitados, com o erro esperado;
//  (d) PIN errado faz o fluxo FALHAR (nunca sucesso).
//
// O QUE NAO PROVA: interoperabilidade com AP/roteador real. A verificacao e de
// CONSISTENCIA INTERNA e CRUZAMENTO COM PYTHON. Um registrar real pode discordar de
// detalhes nao cobertos pelos vetores (NAO VALIDADO).
//
// Compilar: g++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -I/home/user/GiraOS -o <scratchpad>/wps/wps_test tests/wps_test.cpp
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "kernel/crypto/aes.hpp"
#include "kernel/crypto/bignum.hpp"
#include "kernel/crypto/sha2.hpp"
#include "net/wps.hpp"
#include "tests/wps_registrar_sim.hpp"

namespace {
using namespace wps_sim;

// ---------------------------------------------------------------- contagem e saida
int g_pass = 0;
int g_fail = 0;

void check(bool ok, const char* what, int line) {
    if (ok) ++g_pass; else ++g_fail;
    std::printf("%s  %s  [tests/wps_test.cpp:%d]\n", ok ? "PASS" : "FAIL", what, line);
}
#define CHECK(cond) check(static_cast<bool>(cond), #cond, __LINE__)

// ---------------------------------------------------------------- utilitarios
int nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool from_hex(const char* hex, uint8_t* out, size_t n) {
    if (std::strlen(hex) != 2 * n) return false;
    for (size_t i = 0; i < n; ++i) {
        int hi = nib(hex[2 * i]);
        int lo = nib(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

// Compara n bytes com uma string hex de referencia (vetor do Python).
bool eq_hex(const uint8_t* b, size_t n, const char* hex) {
    uint8_t ref[256];
    if (n > sizeof ref || !from_hex(hex, ref, n)) return false;
    return std::memcmp(b, ref, n) == 0;
}


wps::Identity make_identity() {
    wps::Identity id{};
    from_hex("00112233445566778899AABBCCDDEEFF", id.uuid_e, 16);
    from_hex("02AABBCCDDEE", id.mac, 6);
    id.config_methods = 0x0188;   // Display | PushButton | Keypad
    id.auth_flags = 0x0022;       // WPA-PSK | WPA2-PSK
    id.encr_flags = 0x000C;       // TKIP | AES
    return id;
}


// ---------------------------------------------------------------- vetores de referencia (Python)
static const char kX_HEX[] = "0123456789ABCDEF0FEDCBA987654321DEADBEEF12345678";  // priv enrollee (24 bytes)
static const char kY_HEX[] = "FEDCBA9876543210A1B2C3D4E5F60718293A4B5C6D7E8F90";  // priv registrar (24 bytes)
// --- gerado por kat_wps.py (stdlib hashlib/hmac/pow) ---
// p (1536 bits) bit_length = 1536
static const char kPubE[] = 
    "609d400060131095dec640ea610ab06b95d30ab317323e11931b8204ade9770ad6aa25a91ed47309e3c52c3b3cfe60dc91d6125eddc4485d2a207e2036a18dcbd310f1ee0b53d05a807645231c37eeea1dbe707ddcc7573ba2c44deb58ba3b6049706dc11851315cd5583f5e0a018c4450994b355e1a02d59dd677a68b59e372abe5208c6b042550969fd4a8dec2a2f304d6dcbc0ccc9dcc22de3552b930e2939e33ef59a5224e59572cbad995fe8d0a53aa73514a6215f8ffbb42526889f5c6";
static const char kPubR[] = 
    "7e5e76d2d2c8fa043752c6ad4daa0a5d5832691e228ea60ebbcda84c8007b00071c70e3c2c901964c36d11078d50346a4ab007140b8ab7dad71a986dec163d3418afc1fe8211d2d38eaf25998e64981a5f1124157c7bb575f28eb3ce31ae8b98cea663f54cfe70ef0d0efa510ffe105f78cf0dfbad4fbb92b6603b2fb656fbc923b3262a4f16e315527f8ba5cf636dd294681b03f9a95a961918dca9299a96d9c6dc83567448782e7796c3ddc34800366d4bc72239ec42992699b6fdc069e4b8";
static const char kShared[] = 
    "5060387488049c84307deebeda7ce69ad698ac1b58ac4e51ea02192d244f090f2b33efaca5ebe0e078b0269be8a0f1d82b758900e5af84c0abee2fd621cb324cb8538d3f41394a8eef185dbd55a9dee33eec5a514df6c3b57f8d3c4c908abcd278776071e9d40a36b2b9dee006f6204c3bcefb428b33d338b62a1ae9a84dcfdf65a244c656cc551ba29c27373010923ea7fbccbcc9a30b318592a0b390df2a170e698e1bf1accb0860506addb7bdb28993a1efc65ae83ba2bee7728946e5dc29";
static const char kAuthKey[] = 
    "dc1bfffeb85e20360ca17c5dec5b01a8923b9ba7f3fe89d9ea825afb1bbedaf5";
static const char kKwk[] = 
    "3b1624f60f1d6db325c50be9c87db3fb";
static const char kEmsk[] = 
    "e5f1d0683e570cd35582533d5acde339307db27e63c9281e761e2b2bfbbbbed5";
static const char kPsk1[] = 
    "3da3f3d3bb34d74ac6f46f3ce84f1969";
static const char kPsk2[] = 
    "ab1865149d5328a5aac9d6eff8bb453b";
static const char kEHash1[] = 
    "d38d7988791b3d3242163e96c5f0c70db9c9ffbcd0cc57a0a3b5763f9afe45c7";
static const char kEHash2[] = 
    "4b1b3183528fc3a1421e1b1a68db4c3287057ea44a802c35ec2c34fb1dc2b559";
static const char kKwa[] = 
    "67aa464ffc63dbd3";
static const char kAuth[] = 
    "832c7f1d465c9b79";
// entradas (hex)
// x = 0123456789abcdef0fedcba987654321deadbeef12345678
// y = fedcba9876543210a1b2c3d4e5f60718293a4b5c6d7e8f90
// n1 = 000102030405060708090a0b0c0d0e0f  n2 = f0e1d2c3b4a5968778695a4b3c2d1e0f  mac = 02aabbccddee
// es1 = 303132333435363738393a3b3c3d3e3f  es2 = 404142434445464748494a4b4c4d4e4f
// check: p mod 2^64 = 0xffffffffffffffff


// ---------------------------------------------------------------- execucao do fluxo
// Dirige o enrollee contra o registrar: M1 -> M2 -> M3 -> M4 -> M5 -> M6 -> M7 -> M8 -> DONE.
// Devolve false no primeiro passo que falhar (o erro fica em e.error()).
bool run_flow(bool pbc, const char* e_pin, Registrar& r, wps::Enrollee& e) {
    wps::Identity id = make_identity();
    uint8_t m[wps::kMaxMsg];
    uint8_t out[wps::kMaxMsg];
    size_t ml = 0;
    size_t ol = 0;
    bool started = pbc ? e.start_pbc(id, m, ml) : e.start_pin(id, e_pin, m, ml);
    if (!started) return false;
    if (!r.on_m1(m, ml, out, ol)) return false;     // M2
    if (!e.handle(out, ol, m, ml)) return false;    // -> M3
    if (!r.on_m3(m, ml, out, ol)) return false;     // M4
    if (!e.handle(out, ol, m, ml)) return false;    // -> M5
    if (!r.on_m5(m, ml, out, ol)) return false;     // M6
    if (!e.handle(out, ol, m, ml)) return false;    // -> M7
    if (!r.on_m7(m, ml, out, ol)) return false;     // M8
    if (!e.handle(out, ol, m, ml)) return false;    // -> DONE
    if (!r.on_done(m, ml)) return false;
    return e.state() == wps::State::Done;
}

// ---------------------------------------------------------------- (a) checksum do PIN
void test_pin_checksum() {
    std::printf("-- (a) checksum do PIN\n");
    CHECK(wps::pin_valid("12345670"));
    CHECK(!wps::pin_valid("12345678"));
    CHECK(wps::pin_valid("12345687"));
    CHECK(!wps::pin_valid("12345680"));
    CHECK(wps::pin_checksum("1234567") == 0);
    CHECK(wps::pin_checksum("1234568") == 7);
    CHECK(!wps::pin_valid("1234567"));     // tamanho errado
    CHECK(!wps::pin_valid("1234567x"));    // nao-digito
    CHECK(wps::pin_checksum("1234567x") == -1);
}

// ---------------------------------------------------------------- (e) DH grupo 5 e primo
void test_dh_and_prime() {
    std::printf("-- (e) DH grupo 5 (1536 bits, g=2) e primo\n");
    uint8_t x[24], y[24];
    from_hex(kX_HEX, x, 24);
    from_hex(kY_HEX, y, 24);

    uint8_t pub[192];
    CHECK(wps::dh_public(x, 24, pub) && eq_hex(pub, 192, kPubE));
    CHECK(wps::dh_public(y, 24, pub) && eq_hex(pub, 192, kPubR));

    uint8_t pkr[192], pke[192], sh[192];
    from_hex(kPubR, pkr, 192);
    from_hex(kPubE, pke, 192);
    CHECK(wps::dh_shared(x, 24, pkr, sh) && eq_hex(sh, 192, kShared));
    CHECK(wps::dh_shared(y, 24, pke, sh) && eq_hex(sh, 192, kShared));

    // validacao do valor publico do par: 0, 1 e p-1 sao rejeitados; 2 e aceito.
    uint8_t bad[192] = {};
    CHECK(!wps::dh_shared(x, 24, bad, sh));
    bad[191] = 1;
    CHECK(!wps::dh_shared(x, 24, bad, sh));
    uint8_t p[192];
    CHECK(wps::dh_prime(p));
    uint8_t pm1[192];
    std::memcpy(pm1, p, 192);
    pm1[191] = static_cast<uint8_t>(pm1[191] - 1);   // p-1 (p termina em FF)
    CHECK(!wps::dh_shared(x, 24, pm1, sh));
    uint8_t two[192] = {};
    two[191] = 2;
    CHECK(wps::dh_shared(x, 24, two, sh));

    // primo: 2^(p-1) == 1 mod p (Fermat base 2). Miller-Rabin completo em Python.
    crypto::Mont mt;
    CHECK(mt.init(p, 192));
    uint32_t base[crypto::BN_MAX] = {2};
    uint32_t bm[crypto::BN_MAX], e[crypto::BN_MAX], rm[crypto::BN_MAX], res[crypto::BN_MAX];
    mt.to(bm, base);
    crypto::bn_from_be(e, mt.n, pm1, 192);
    mt.pow(rm, bm, e, crypto::bn_bits(e, mt.n));
    mt.from(res, rm);
    uint32_t one[crypto::BN_MAX] = {1};
    CHECK(crypto::bn_cmp(res, one, mt.n) == 0);
}

// ---------------------------------------------------------------- AES-128 / CBC (primitivas)
void test_aes_and_cbc() {
    std::printf("-- AES-128 (FIPS-197 C.1, NIST SP 800-38A F.2.1)\n");
    uint8_t key[16], pt[16], ct[16];
    from_hex("000102030405060708090a0b0c0d0e0f", key, 16);
    from_hex("00112233445566778899aabbccddeeff", pt, 16);
    crypto::Aes a;
    CHECK(a.set_key(key, 16));
    a.encrypt(pt, ct);
    CHECK(eq_hex(ct, 16, "69c4e0d86a7b0430d8cdb78070b4c55a"));
    // caminho de software (usado fora de x86 com AES-NI): cifra e decifra
    uint8_t ct_sw[16], pt_sw[16];
    a.encrypt_sw(pt, ct_sw);
    CHECK(eq_hex(ct_sw, 16, "69c4e0d86a7b0430d8cdb78070b4c55a"));
    crypto::AesCbcDecryptor dsw;
    CHECK(dsw.set_key(key, 16));
    dsw.block_sw(ct, pt_sw);
    CHECK(std::memcmp(pt_sw, pt, 16) == 0);

    // CBC: bloco 1 de F.2.1. encrypt_padded = IV || CBC(texto || PKCS#7); o 1o bloco cifrado fica em [16,32).
    uint8_t k2[16], iv[16], in1[16], outb[64];
    from_hex("2b7e151628aed2a6abf7158809cf4f3c", k2, 16);
    from_hex("000102030405060708090a0b0c0d0e0f", iv, 16);
    from_hex("6bc1bee22e409f96e93d7e117393172a", in1, 16);
    size_t olen = 0;
    CHECK(wps::encrypt_padded(k2, iv, in1, 16, outb, sizeof outb, olen) && olen == 48);
    CHECK(eq_hex(outb + 16, 16, "7649abac8119b246cee98e9b12e9197d"));
}

// ---------------------------------------------------------------- derivacao (vetores Python)
void test_key_schedule_kat() {
    std::printf("-- KDF, PSK, E-Hash, KWA, Authenticator (vetores kat_wps.py)\n");
    uint8_t sh[192], n1[16], n2[16], mac[6];
    from_hex(kShared, sh, 192);
    from_hex("000102030405060708090A0B0C0D0E0F", n1, 16);
    from_hex("F0E1D2C3B4A5968778695A4B3C2D1E0F", n2, 16);
    from_hex("02AABBCCDDEE", mac, 6);

    wps::Keys k{};
    wps::derive_keys(sh, n1, mac, n2, k);
    CHECK(eq_hex(k.authkey, 32, kAuthKey));
    CHECK(eq_hex(k.kwk, 16, kKwk));
    CHECK(eq_hex(k.emsk, 32, kEmsk));

    uint8_t psk1[16], psk2[16];
    wps::psk_half(k.authkey, "1234", 4, psk1);
    wps::psk_half(k.authkey, "567", 3, psk2);
    CHECK(eq_hex(psk1, 16, kPsk1));
    CHECK(eq_hex(psk2, 16, kPsk2));

    uint8_t es1[16], es2[16], pke[192], pkr[192];
    from_hex("303132333435363738393A3B3C3D3E3F", es1, 16);
    from_hex("404142434445464748494A4B4C4D4E4F", es2, 16);
    from_hex(kPubE, pke, 192);
    from_hex(kPubR, pkr, 192);
    uint8_t eh[32];
    wps::hash_secret(k.authkey, es1, psk1, pke, pkr, eh);
    CHECK(eq_hex(eh, 32, kEHash1));
    wps::hash_secret(k.authkey, es2, psk2, pke, pkr, eh);
    CHECK(eq_hex(eh, 32, kEHash2));

    // KWA sobre o TLV E-SNonce1 (0x1016, len 16) = 10 16 00 10 || es1
    uint8_t tlv[20] = {0x10, 0x16, 0x00, 0x10};
    std::memcpy(tlv + 4, es1, 16);
    uint8_t kwa[8];
    wps::hmac8(k.authkey, tlv, sizeof tlv, nullptr, 0, kwa);
    CHECK(eq_hex(kwa, 8, kKwa));

    // Authenticator sobre prev || cur
    uint8_t prev[10] = {0x10, 0x4A, 0x00, 0x01, 0x10, 0x10, 0x22, 0x00, 0x01, 0x05};
    uint8_t cur[25] = {0x10, 0x39, 0x00, 0x10};
    std::memcpy(cur + 4, n2, 16);
    uint8_t cur_tail[5] = {0x10, 0x22, 0x00, 0x01, 0x07};
    std::memcpy(cur + 20, cur_tail, 5);
    uint8_t auth[8];
    wps::hmac8(k.authkey, prev, sizeof prev, cur, sizeof cur, auth);
    CHECK(eq_hex(auth, 8, kAuth));
}

// ---------------------------------------------------------------- Encrypted Settings (primitivas)
void test_settings_primitives() {
    std::printf("-- Encrypted Settings: ida-e-volta, KWA, cifra e formato\n");
    uint8_t kwk[16], ak[32], es1[16];
    from_hex(kKwk, kwk, 16);
    from_hex(kAuthKey, ak, 32);
    from_hex("303132333435363738393A3B3C3D3E3F", es1, 16);

    uint8_t plain[20] = {0x10, 0x16, 0x00, 0x10};
    std::memcpy(plain + 4, es1, 16);
    uint8_t iv[16];
    std::memset(iv, 0x55, 16);
    uint8_t enc[128], back[128];
    size_t enc_len = 0, back_len = 0;
    CHECK(wps::encrypt_settings(kwk, ak, iv, plain, sizeof plain, enc, sizeof enc, enc_len));
    CHECK(enc_len == 64);   // IV(16) + (20 + KWA 12 -> pad a 48)
    CHECK(wps::decrypt_settings(kwk, ak, enc, enc_len, back, sizeof back, back_len) == wps::Err::None);
    CHECK(back_len == sizeof plain && std::memcmp(back, plain, sizeof plain) == 0);

    // chave de autenticacao errada -> rejeita por KWA
    uint8_t ak2[32];
    std::memcpy(ak2, ak, 32);
    ak2[0] ^= 1;
    CHECK(wps::decrypt_settings(kwk, ak2, enc, enc_len, back, sizeof back, back_len) == wps::Err::KeyWrapAuth);

    // tamanho que nao e multiplo de 16 -> formato invalido
    CHECK(wps::decrypt_settings(kwk, ak, enc, enc_len - 1, back, sizeof back, back_len) == wps::Err::SettingsMalformed);

    // Authenticator: verify aceita o correto e rejeita 1 bit alterado.
    // msg = TLV(MsgType) || TLV(Authenticator, 8 bytes); M* = msg sem o Authenticator.
    uint8_t prev[4] = {1, 2, 3, 4};
    uint8_t msg[32];
    wps::Writer w(msg, sizeof msg);
    w.put_u8(wps::attr::MSG_TYPE, wps::mt::M2);
    uint8_t mac8[8];
    wps::hmac8(ak, prev, 4, msg, w.size(), mac8);
    w.put(wps::attr::AUTHENTICATOR, mac8, 8);
    CHECK(wps::verify_authenticator(ak, prev, 4, msg, w.size()));
    msg[w.size() - 1] ^= 0x01;
    CHECK(!wps::verify_authenticator(ak, prev, 4, msg, w.size()));
}

// ---------------------------------------------------------------- (b) fluxo PIN completo
void test_flow_pin() {
    std::printf("-- (b) fluxo PIN completo contra Registrar simulado\n");
    wps::Enrollee e;
    Rng erng = make_rng(0x10);
    e.set_rng(rng_fill, &erng);
    Registrar r;   // PIN 12345670
    bool ok = run_flow(false, "12345670", r, e);
    CHECK(ok);
    CHECK(r.dev_pw_id == 0x0001);
    CHECK(r.saw_ehash_in_m3);
    CHECK(e.error() == wps::Err::None);
    CHECK(e.done());
    CHECK(e.credential().present);
    wps::Credential sent = make_credential();
    CHECK(same_credential(e.credential(), sent));
    if (!same_credential(e.credential(), sent)) std::printf("      credencial recebida diferente da enviada\n");
    e.reset();
    CHECK(!e.credential().present);
}

// ---------------------------------------------------------------- (b) fluxo PBC completo
void test_flow_pbc() {
    std::printf("-- (b) fluxo PBC completo (Device Password ID 4, sem hashes)\n");
    wps::Enrollee e;
    Rng erng = make_rng(0x30);
    e.set_rng(rng_fill, &erng);
    Registrar r;
    bool ok = run_flow(true, nullptr, r, e);
    CHECK(ok);
    CHECK(r.dev_pw_id == 0x0004);
    CHECK(!r.saw_ehash_in_m3);
    CHECK(e.error() == wps::Err::None);
    CHECK(e.done());
    CHECK(same_credential(e.credential(), make_credential()));
}

// ---------------------------------------------------------------- (c) adulteracao
void test_tamper_settings_ciphertext() {
    std::printf("-- (c) Encrypted Settings (cifra) adulterado e rejeitado\n");
    wps::Enrollee e;
    Rng erng = make_rng(0x10);
    e.set_rng(rng_fill, &erng);
    Registrar r;
    r.tamper = 1;   // Authenticator recalculado; so a cifra esta errada
    CHECK(!run_flow(false, "12345670", r, e));
    CHECK(e.state() == wps::State::Failed);
    CHECK(e.error() == wps::Err::KeyWrapAuth || e.error() == wps::Err::SettingsMalformed);
    CHECK(!e.credential().present);
}

void test_tamper_key_wrap_auth() {
    std::printf("-- (c) Key Wrap Auth adulterado e rejeitado (Authenticator valido)\n");
    wps::Enrollee e;
    Rng erng = make_rng(0x10);
    e.set_rng(rng_fill, &erng);
    Registrar r;
    r.tamper = 2;
    CHECK(!run_flow(false, "12345670", r, e));
    CHECK(e.error() == wps::Err::KeyWrapAuth);
    CHECK(e.state() == wps::State::Failed);
    CHECK(!e.credential().present);
}

void test_tamper_m2_authenticator() {
    std::printf("-- (c) Authenticator de M2 adulterado e rejeitado\n");
    wps::Enrollee e;
    Rng erng = make_rng(0x10);
    e.set_rng(rng_fill, &erng);
    Registrar r;
    r.tamper = 3;
    CHECK(!run_flow(false, "12345670", r, e));
    CHECK(e.error() == wps::Err::AuthenticatorMismatch);
    CHECK(e.state() == wps::State::Failed);
}

// ---------------------------------------------------------------- (d) PIN errado
void test_wrong_pin_fails() {
    std::printf("-- (d) PIN errado faz o fluxo FALHAR\n");
    wps::Enrollee e;
    Rng erng = make_rng(0x10);
    e.set_rng(rng_fill, &erng);
    Registrar r;   // registrar tem 12345670
    // 76543210 tem checksum valido, mas e outro PIN
    CHECK(wps::pin_valid("76543210"));
    CHECK(!run_flow(false, "76543210", r, e));
    CHECK(e.error() == wps::Err::HashMismatch);
    CHECK(e.state() == wps::State::Failed);
    CHECK(!e.done());
    CHECK(!e.credential().present);
}

void test_pin_checksum_rejected_at_start() {
    std::printf("-- PIN com checksum invalido e recusado no inicio\n");
    wps::Enrollee e;
    Rng erng = make_rng(0x10);
    e.set_rng(rng_fill, &erng);
    wps::Identity id = make_identity();
    uint8_t m[wps::kMaxMsg];
    size_t ml = 0;
    CHECK(!e.start_pin(id, "12345678", m, ml));
    CHECK(e.error() == wps::Err::BadPin);
}

// ---------------------------------------------------------------- ordem e NACK
void test_out_of_order_and_nack() {
    std::printf("-- mensagem fora de ordem e WSC_NACK\n");
    wps::Identity id = make_identity();
    uint8_t m[wps::kMaxMsg];
    size_t ml = 0;
    uint8_t m4[16] = {0x10, 0x4A, 0x00, 0x01, 0x10, 0x10, 0x22, 0x00, 0x01, 0x08};

    wps::Enrollee e1;
    Rng erng1 = make_rng(0x10);
    e1.set_rng(rng_fill, &erng1);
    CHECK(e1.start_pin(id, "12345670", m, ml));
    CHECK(!e1.handle(m4, 10, m, ml));          // M4 chegou esperando M2
    CHECK(e1.error() == wps::Err::UnexpectedMsg);

    wps::Enrollee e2;
    Rng erng2 = make_rng(0x11);
    e2.set_rng(rng_fill, &erng2);
    CHECK(e2.start_pin(id, "12345670", m, ml));
    uint8_t nack[16] = {0x10, 0x4A, 0x00, 0x01, 0x10, 0x10, 0x22, 0x00, 0x01, 0x0E};
    CHECK(!e2.handle(nack, 10, m, ml));
    CHECK(e2.error() == wps::Err::Nacked);
}

}  // namespace

int main() {
    test_pin_checksum();
    test_dh_and_prime();
    test_aes_and_cbc();
    test_key_schedule_kat();
    test_settings_primitives();
    test_flow_pin();
    test_flow_pbc();
    test_tamper_settings_ciphertext();
    test_tamper_key_wrap_auth();
    test_tamper_m2_authenticator();
    test_wrong_pin_fails();
    test_pin_checksum_rejected_at_start();
    test_out_of_order_and_nack();
    std::printf("PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
