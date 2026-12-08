// Rodada 2 — Onda 3 (R2-W3): Vetores criptograficos oficiais (NIST FIPS 180-4, RFC 8439,
// RFC 6070 PBKDF2-HMAC-SHA256) + revogacao X.509 OneCRL (GIRA-36).
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "../kernel/crypto/sha2.hpp"
#include "../kernel/crypto/chacha.hpp"
#include "../kernel/crypto/pbkdf2.hpp"
#include "../net/x509.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) ++g_pass;
    else { ++g_fail; std::fprintf(stderr, "FAIL: %s\n", msg); }
}

bool hex_eq(const uint8_t* got, size_t n, const char* expected_hex) {
    static const char H[] = "0123456789abcdef";
    if (std::strlen(expected_hex) != n * 2) return false;
    for (size_t i = 0; i < n; ++i) {
        if (H[got[i] >> 4] != expected_hex[i * 2] || H[got[i] & 0xF] != expected_hex[i * 2 + 1]) {
            return false;
        }
    }
    return true;
}

void test_nist_fips_180_4_sha256() {
    uint8_t out[32]{};
    // Vector 1: ""
    crypto::Sha256::hash("", 0, out);
    check(hex_eq(out, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"),
          "NIST FIPS 180-4 SHA-256 empty string");

    // Vector 2: "abc"
    crypto::Sha256::hash("abc", 3, out);
    check(hex_eq(out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "NIST FIPS 180-4 SHA-256 'abc'");

    // Vector 3: 448-bit message
    const char* m3 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    crypto::Sha256::hash(m3, std::strlen(m3), out);
    check(hex_eq(out, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"),
          "NIST FIPS 180-4 SHA-256 2-block message");
}

void test_rfc8439_chacha20_poly1305() {
    // RFC 8439 Section 2.8.2 AEAD Test Vector
    const uint8_t key[32] = {
        0x80,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x8b,0x8c,0x8d,0x8e,0x8f,
        0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0x9b,0x9c,0x9d,0x9e,0x9f
    };
    const uint8_t nonce[12] = {
        0x07,0x00,0x00,0x00,0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47
    };
    const uint8_t aad[12] = {
        0x50,0x51,0x52,0x53,0xc0,0xc1,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7
    };
    const char* pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    const size_t pt_len = std::strlen(pt); // 114 bytes

    const char* exp_ct_hex =
        "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
        "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
        "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
        "3ff4def08e4b7a9de576d26586cec64b6116";
    const char* exp_tag_hex = "1ae10b594f09e26a7e902ecbd0600691";

    uint8_t sealed[114 + 16]{};
    crypto::ChaChaPoly::seal(key, nonce, aad, sizeof(aad),
                             reinterpret_cast<const uint8_t*>(pt), pt_len, sealed);
    check(hex_eq(sealed, pt_len, exp_ct_hex), "RFC 8439 s2.8.2 ChaCha20-Poly1305 ciphertext exact match");
    check(hex_eq(sealed + pt_len, 16, exp_tag_hex), "RFC 8439 s2.8.2 ChaCha20-Poly1305 tag exact match");

    uint8_t opened[114]{};
    check(crypto::ChaChaPoly::open(key, nonce, aad, sizeof(aad), sealed, sizeof(sealed), opened),
          "RFC 8439 ChaCha20-Poly1305 open succeeds");
    check(std::memcmp(opened, pt, pt_len) == 0, "RFC 8439 decrypted plaintext matches");

    // Tamper 1 bit in ciphertext -> must fail closed
    sealed[5] ^= 0x01;
    check(!crypto::ChaChaPoly::open(key, nonce, aad, sizeof(aad), sealed, sizeof(sealed), opened),
          "RFC 8439 ChaCha20-Poly1305 rejects 1-bit ciphertext tamper");
}

void test_pbkdf2_hmac_sha256_vectors() {
    uint8_t dk[32]{};
    // Standard PBKDF2-HMAC-SHA256 vector (password="password", salt="salt", c=1, dkLen=32)
    pbkdf2::sha256("password", 8, "salt", 4, 1, dk, 32);
    check(hex_eq(dk, 32, "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"),
          "PBKDF2-HMAC-SHA256 vector c=1");

    // c=2
    pbkdf2::sha256("password", 8, "salt", 4, 2, dk, 32);
    check(hex_eq(dk, 32, "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"),
          "PBKDF2-HMAC-SHA256 vector c=2");

    // c=4096
    pbkdf2::sha256("password", 8, "salt", 4, 4096, dk, 32);
    check(hex_eq(dk, 32, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"),
          "PBKDF2-HMAC-SHA256 vector c=4096");
}

void test_gira36_x509_onecrl_revocation() {
    // [GIRA-36] Verifica rejeicao imediata de certificado folha e intermediario presentes na OneCRL
    auto& rl = net::x509::revocation_denylist();
    rl.clear();
    const uint8_t fake_leaf[]  = {0x30, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    const uint8_t fake_inter[] = {0x30, 0x06, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};

    check(!rl.is_revoked_der(fake_leaf, sizeof(fake_leaf)), "Leaf not revoked initially");
    check(rl.add_der(fake_leaf, sizeof(fake_leaf)), "OneCRL add_der(leaf) succeeds");
    check(rl.is_revoked_der(fake_leaf, sizeof(fake_leaf)), "Leaf detected as revoked in OneCRL");

    net::x509::Der chain[2] = {{fake_leaf, sizeof(fake_leaf)}, {fake_inter, sizeof(fake_inter)}};
    const char* err = net::x509::validate(chain, 2, "example.com", 1700000000, nullptr, 0);
    check(err != nullptr && std::strcmp(err, "certificate_revoked") == 0,
          "GIRA-36: validate() rejects revoked leaf with 'certificate_revoked'");

    // Agora testa revogacao de intermediario
    rl.clear();
    check(rl.add_der(fake_inter, sizeof(fake_inter)), "OneCRL add_der(inter) succeeds");
    const char* err2 = net::x509::validate(chain, 2, "example.com", 1700000000, nullptr, 0);
    check(err2 != nullptr && std::strcmp(err2, "certificate_revoked") == 0,
          "GIRA-36: validate() rejects revoked intermediate with 'certificate_revoked'");

    rl.clear();
}

} // namespace

int main() {
    test_nist_fips_180_4_sha256();
    test_rfc8439_chacha20_poly1305();
    test_pbkdf2_hmac_sha256_vectors();
    test_gira36_x509_onecrl_revocation();
    std::printf("[GiraOS R2-W3 Crypto Vectors + GIRA-36 OneCRL] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
