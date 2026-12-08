// GiraLink L1 — passo 3: sealed box X25519 + HMAC-SHA256 + JSON canonico.
//
// Interop com o lado Python (work/gira-link/l1_sealedbox.py): o vetor
// fixo abaixo foi gerado pelo Python (priv 01..20, eph A1..C0, nonce
// 11..1c, pt = session_key[32] || codigo 123456 LE, aad "gira-5558-01").
// Se C++ e Python divergirem em 1 byte (HKDF, GCM, canonico), o vetor e
// a assinatura falham — e o teste falha. Tambem: round-trip, tag
// adulterada, eph_pub zero, priv errada, entropia falha, e os vetores de
// assinatura de job/resultado (mesma origem Python).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/json_min.hpp"
#include "../net/giralink/sealed.hpp"
#include "../net/giralink/sig.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[64u << 20];
static uint64_t g_rng = 0x987654321fedcbaULL;
static bool test_fill(void* out, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < n; ++i) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
        p[i] = static_cast<uint8_t>(g_rng >> 56);
    }
    return true;
}
static bool fail_fill(void*, size_t) { return false; }

static bool hex2bin(const char* hex, uint8_t* out, size_t cap) {
    size_t n = strlen(hex);
    if (n % 2 || n / 2 > cap) return false;
    return giralink::hex_decode(hex, n, out, cap);
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    // --- vetor fixo Python (l1_sealedbox.sealed_seal_with) ---
    uint8_t priv[32], blob[256], pt[64];
    CHECK(hex2bin("0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20", priv, sizeof(priv)), "vetor: priv decodificada");
    CHECK(hex2bin("ad438bfae31f6c093d61d4339255ea798092c9fadd07b97827f4b0ae9dee7c1c1112131415161718191a1b1c4d8ceffb1f3a89493a1823617fc1c5ccfc64cec427da1a19798338646607bdaec4e8385f26075d393ab6cad4c8e0be196dc5f306", blob, sizeof(blob)), "vetor: blob decodificado");
    CHECK(hex2bin("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f40e20100", pt, sizeof(pt)), "vetor: pt decodificado");
    uint8_t pub[32];
    crypto::x25519_base(pub, priv);
    uint8_t expect_pub[32];
    CHECK(hex2bin("07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7c", expect_pub, sizeof(expect_pub)), "vetor: pub decodificada");
    CHECK(memcmp(pub, expect_pub, 32) == 0, "vetor: X25519 C++ == X25519 Python (pub)");
    uint8_t opened[64];
    size_t opened_len = 0;
    CHECK(giralink::sealed_open(priv, blob, 96, reinterpret_cast<const uint8_t*>("gira-5558-01"), 12, opened, sizeof(opened), opened_len),
          "vetor: sealed_open do blob Python ok");
    CHECK(opened_len == 36 && memcmp(opened, pt, 36) == 0, "vetor: plaintext == session_key || codigo 123456 LE");
    // AAD errada recusa.
    CHECK(!giralink::sealed_open(priv, blob, 96, reinterpret_cast<const uint8_t*>("gira-5558-02"), 12, opened, sizeof(opened), opened_len),
          "vetor: AAD errada recusa");

    // --- round-trip C++ ---
    uint8_t priv_b[32], pub_b[32];
    for (int i = 0; i < 32; ++i) priv_b[i] = static_cast<uint8_t>(i + 41);
    crypto::x25519_base(pub_b, priv_b);
    const char* msg = "sessao de teste 0123456789";
    uint8_t sealed[256];
    size_t sealed_len = 0;
    CHECK(giralink::sealed_seal(pub_b, reinterpret_cast<const uint8_t*>(msg), strlen(msg),
                                reinterpret_cast<const uint8_t*>("gira-5558-01"), 12,
                                test_fill, sealed, sizeof(sealed), sealed_len),
          "round-trip: sealed_seal ok");
    CHECK(sealed_len == strlen(msg) + giralink::SEALED_OVERHEAD, "round-trip: tamanho = pt + 60");
    uint8_t back[128];
    size_t back_len = 0;
    CHECK(giralink::sealed_open(priv_b, sealed, sealed_len,
                                reinterpret_cast<const uint8_t*>("gira-5558-01"), 12,
                                back, sizeof(back), back_len),
          "round-trip: sealed_open ok");
    CHECK(back_len == strlen(msg) && memcmp(back, msg, back_len) == 0, "round-trip: plaintext identico");

    // --- negativas ---
    uint8_t tampered[256];
    memcpy(tampered, sealed, sealed_len);
    tampered[sealed_len - 1] ^= 0x01;  // tag
    CHECK(!giralink::sealed_open(priv_b, tampered, sealed_len, reinterpret_cast<const uint8_t*>("gira-5558-01"), 12, back, sizeof(back), back_len),
          "negativa: tag adulterada recusa");
    memcpy(tampered, sealed, sealed_len);
    tampered[0] ^= 0x01;  // eph_pub
    CHECK(!giralink::sealed_open(priv_b, tampered, sealed_len, reinterpret_cast<const uint8_t*>("gira-5558-01"), 12, back, sizeof(back), back_len),
          "negativa: eph_pub adulterada recusa");
    memset(tampered, 0, 32);  // eph_pub zero
    memcpy(tampered + 32, sealed + 32, sealed_len - 32);
    CHECK(!giralink::sealed_open(priv_b, tampered, sealed_len, reinterpret_cast<const uint8_t*>("gira-5558-01"), 12, back, sizeof(back), back_len),
          "negativa: eph_pub zero recusa");
    uint8_t zero_pub[32] = {};
    CHECK(!giralink::sealed_seal(zero_pub, reinterpret_cast<const uint8_t*>(msg), strlen(msg), nullptr, 0, test_fill, sealed, sizeof(sealed), sealed_len),
          "negativa: pub zero recusa selar");
    uint8_t wrong_priv[32];
    for (int i = 0; i < 32; ++i) wrong_priv[i] = static_cast<uint8_t>(i + 91);
    CHECK(giralink::sealed_seal(pub_b, reinterpret_cast<const uint8_t*>(msg), strlen(msg), nullptr, 0, test_fill, sealed, sizeof(sealed), sealed_len),
          "setup: novo selo para priv errada");
    CHECK(!giralink::sealed_open(wrong_priv, sealed, sealed_len, nullptr, 0, back, sizeof(back), back_len),
          "negativa: priv errada recusa");
    CHECK(!giralink::sealed_seal(pub_b, reinterpret_cast<const uint8_t*>(msg), strlen(msg), nullptr, 0, fail_fill, sealed, sizeof(sealed), sealed_len),
          "negativa: entropia falha recusa selar");

    // --- vetores HMAC (Python: l1_sealedbox.sign_job / sign_result) ---
    uint8_t sk[32];
    for (int i = 0; i < 32; ++i) sk[i] = static_cast<uint8_t>(0x21 + i);
    const char* args = "{\"lines\":50,\"path\":\"/gira/logs/gira-link-audit.log\"}";
    char sha[65];
    giralink::args_sha256_hex(args, sha);
    CHECK(strcmp(sha, "176307e84ef5d0dc865414103bb294a246a189ed2e2fc0ab890fa65285d9fec7") == 0,
          "vetor: sha256 dos args == Python");
    char sig[65];
    giralink::sign_job(sk, "1.0", "job", "job-abcdef01", "7", "gira-5558-01", "log.read", args, sha, sig);
    CHECK(strcmp(sig, "8991ce6c865c39ca6470fc3b0ddd2f79992b3128dd2770bd9efed3e4e6c8b90d") == 0,
          "vetor: sig do job == Python");
    CHECK(giralink::hmac_hex_equal(sig, "8991CE6C865C39CA6470FC3B0DDD2F79992B3128DD2770BD9EFED3E4E6C8B90D"),
          "hmac_hex_equal: compara decodificado (maiuscula ok)");
    CHECK(!giralink::hmac_hex_equal(sig, "8991ce6c865c39ca6470fc3b0ddd2f79992b3128dd2770bd9efed3e4e6c8b90e"),
          "hmac_hex_equal: 1 nibble diferente recusa");
    CHECK(!giralink::hmac_hex_equal(sig, "zz91ce6c865c39ca6470fc3b0ddd2f79992b3128dd2770bd9efed3e4e6c8b90d"),
          "hmac_hex_equal: hex invalido recusa");
    const char* data = "{\"ok\":true,\"uptime_ms\":123456}";
    char rsig[65];
    giralink::sign_result(sk, "1.0", "result", "job-abcdef01", "7", "gira-5558-01", "true", "null", data, rsig);
    CHECK(strcmp(rsig, "24ea26dbfeee61966f8dd4dba9678313496b504d4ec96c31d250a3234b5c2de0") == 0,
          "vetor: sig do resultado == Python");

    // --- JSON canonico + base64 + hex ---
    char aval[64];
    CHECK(giralink::json_str("\"x\\y\n\"", aval, sizeof(aval)) != 0, "canonico: string renderiza com escapes");
    giralink::JsonPair p[3] = {{"b", "2"}, {"a", aval}, {"c", "true"}};
    char obj[128];
    CHECK(giralink::json_object(p, 3, obj, sizeof(obj)) != 0, "canonico: objeto renderiza");
    CHECK(strcmp(obj, "{\"a\":\"\\\"x\\\\y\\n\\\"\",\"b\":2,\"c\":true}") == 0, "canonico: chaves ordenadas + escapes");
    char esc[64];
    CHECK(giralink::json_str("a\x01" "b", esc, sizeof(esc)) != 0, "canonico: escape \\u0001");
    CHECK(strcmp(esc, "\"a\\u0001b\"") == 0, "canonico: \\u0001 em hex minusculo");
    char num[32];
    CHECK(giralink::json_num_u64(1796706000000ULL, num, sizeof(num)) && strcmp(num, "1796706000000") == 0, "canonico: u64");
    CHECK(giralink::json_num_i64(-42, num, sizeof(num)) && strcmp(num, "-42") == 0, "canonico: i64 negativo");
    uint8_t raw[256];
    for (int i = 0; i < 256; ++i) raw[i] = static_cast<uint8_t>(i);
    char b64[512];
    CHECK(giralink::b64_encode(raw, 256, b64, sizeof(b64)) != 0, "b64: 256 bytes codificam");
    uint8_t dec[256];
    CHECK(giralink::b64_decode(b64, strlen(b64), dec, sizeof(dec)) == 256 && memcmp(dec, raw, 256) == 0,
          "b64: round-trip 0..255");
    CHECK(giralink::b64_decode("TWFu", 4, dec, sizeof(dec)) == 3 && memcmp(dec, "Man", 3) == 0, "b64: TWFu -> Man");
    CHECK(giralink::b64_decode("AB=C", 4, dec, sizeof(dec)) == 0, "b64: padding mal posicionado recusa");
    CHECK(giralink::b64_decode("AB C", 4, dec, sizeof(dec)) == 0, "b64: espaco recusa");
    CHECK(giralink::b64_decode("AB", 2, dec, sizeof(dec)) == 0, "b64: tamanho nao multiplo de 4 recusa");
    CHECK(giralink::b64_decode("AB==", 4, dec, sizeof(dec)) == 0, "b64: bits nao-zero no padding recusa");
    CHECK(giralink::b64_decode("AA==", 4, dec, sizeof(dec)) == 1 && dec[0] == 0, "b64: AA== -> 1 byte zero");
    char hx[65];
    CHECK(giralink::hex_encode(raw, 32, hx, sizeof(hx)) == 64, "hex: encode 32 bytes");
    uint8_t hxback[32];
    CHECK(giralink::hex_decode(hx, 64, hxback, sizeof(hxback)) && memcmp(hxback, raw, 32) == 0, "hex: round-trip");
    CHECK(!giralink::hex_decode("abc", 3, hxback, sizeof(hxback)), "hex: tamanho impar recusa");
    CHECK(!giralink::hex_decode("zz", 2, hxback, sizeof(hxback)), "hex: digito invalido recusa");

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
