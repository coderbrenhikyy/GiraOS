// Teste de WPA3-SAE (H2E, P-256): vetores gerados por Python independente
// (tests/wpa3_sae_gen.py), fluxo completo nos dois lados e casos negativos.
// Build: g++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -I. -o wpa3_sae_test tests/wpa3_sae_test.cpp
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "../kernel/crypto/cmac.hpp"
#include "../net/wpa3_sae.hpp"
#include "wpa3_sae_vectors.hpp"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { if (cond) { ++g_pass; } else { ++g_fail; std::printf("  FAIL: %s\n", msg); } } while (0)

static size_t unhex(const char* s, uint8_t* out, size_t cap) {
    size_t n = std::strlen(s) / 2;
    if (n > cap) n = cap;
    for (size_t i = 0; i < n; ++i) {
        auto v = [](char c) -> uint8_t { return static_cast<uint8_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10); };
        out[i] = static_cast<uint8_t>(v(s[2 * i]) << 4 | v(s[2 * i + 1]));
    }
    return n;
}

static bool hex_eq(const uint8_t* a, const char* hex, size_t n) {
    uint8_t b[128];
    size_t m = unhex(hex, b, sizeof(b));
    return m == n && std::memcmp(a, b, n) == 0;
}

static bool rnd_from(const uint8_t* seed, void* ctx, uint8_t* out, size_t n) {
    (void)ctx;
    // Fonte deterministica para o caminho make_commit (nao e aleatoria de verdade).
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(seed[i % 32] + i * 7 + 1);
    return true;
}

static bool fill_cb(void* ctx, uint8_t* out, size_t n) { return rnd_from(static_cast<const uint8_t*>(ctx), nullptr, out, n); }

int main() {
    std::printf("== WPA3-SAE (H2E P-256) ==\n");
    uint8_t ssid[64], pw[64], pwe_x[32], pwe_y[32];
    std::memcpy(ssid, sae_vec::SSID, std::strlen(sae_vec::SSID));   // SSID e senha sao texto ASCII
    size_t sl = std::strlen(sae_vec::SSID);
    std::memcpy(pw, sae_vec::PASSWORD, std::strlen(sae_vec::PASSWORD));
    size_t pl = std::strlen(sae_vec::PASSWORD);
    uint8_t ap[6], sta[6];
    unhex(sae_vec::PTK_AA, ap, 6); unhex(sae_vec::PTK_SPA, sta, 6);

    // 1) PWE contra o vetor Python
    crypto::Curve curve;
    CHECK(curve.p256(), "curva P-256 carregada");
    crypto::Jac pwe;
    CHECK(wpa3::h2e_pwe(curve, ssid, sl, pw, pl, sta, ap, pwe), "H2E gera PWE");
    crypto::ec_to_affine(curve, pwe, pwe_x, pwe_y, 32);
    CHECK(hex_eq(pwe_x, sae_vec::PWE_X, 32), "PWE.x bate com a referencia Python");
    CHECK(hex_eq(pwe_y, sae_vec::PWE_Y, 32), "PWE.y bate com a referencia Python");
    {
        uint8_t pub[65] = {0x04};
        std::memcpy(pub + 1, pwe_x, 32);
        std::memcpy(pub + 33, pwe_y, 32);
        crypto::Jac chk;
        CHECK(crypto::ec_load_point(curve, pub, 65, chk), "PWE esta na curva P-256");
    }

    // 2) Commit com rand/mask fixos, lado A e B
    uint8_t ra[32], ma[32], rb[32], mb[32];
    unhex(sae_vec::RAND_A, ra, 32); unhex(sae_vec::MASK_A, ma, 32);
    unhex(sae_vec::RAND_B, rb, 32); unhex(sae_vec::MASK_B, mb, 32);

    wpa3::SaeSession A, B;
    CHECK(A.begin(ssid, sl, pw, pl, sta, ap), "A.begin");
    CHECK(B.begin(ssid, sl, pw, pl, ap, sta), "B.begin");
    uint8_t sA[32], eA[64], sB[32], eB[64];
    CHECK(A.make_commit_fixed(ra, ma, sA, eA), "A commit");
    CHECK(B.make_commit_fixed(rb, mb, sB, eB), "B commit");
    CHECK(hex_eq(sA, sae_vec::SCALAR_A, 32), "scalar do commit A bate com Python");
    CHECK(hex_eq(eA, sae_vec::ELEM_A, 64), "elemento do commit A bate com Python");
    CHECK(hex_eq(sB, sae_vec::SCALAR_B, 32), "scalar do commit B bate com Python");
    CHECK(hex_eq(eB, sae_vec::ELEM_B, 64), "elemento do commit B bate com Python");

    // 3) Troca: K simetrico, KCK e PMK batem com a referencia nos dois lados
    CHECK(A.process_peer_commit(sB, eB), "A processa commit de B");
    CHECK(B.process_peer_commit(sA, eA), "B processa commit de A");
    CHECK(A.ready() && B.ready(), "ambos prontos");
    CHECK(std::memcmp(A.pmk(), B.pmk(), 32) == 0, "PMK igual nos dois lados");
    CHECK(std::memcmp(A.kck(), B.kck(), 32) == 0, "KCK igual nos dois lados");
    CHECK(hex_eq(A.pmk(), sae_vec::PMK, 32), "PMK bate com a referencia Python");
    CHECK(hex_eq(A.kck(), sae_vec::KCK, 32), "KCK bate com a referencia Python");
    uint8_t pmk_ok[32];   // guarda o PMK correto: A e reprocessado mais abaixo (senha errada)
    std::memcpy(pmk_ok, A.pmk(), 32);

    // 4) Confirm: A envia com sc=1 (vetor), B verifica
    uint16_t scA = A.next_send_confirm();
    CHECK(scA == 1, "contador de confirm comeca em 1");
    uint8_t cA[32];
    CHECK(A.make_confirm(scA, cA), "A gera confirm");
    CHECK(hex_eq(cA, sae_vec::CONFIRM_A_SC1, 32), "confirm de A bate com a referencia Python");
    CHECK(B.verify_peer_confirm(scA, cA), "B verifica o confirm de A");

    // 5) Negativos
    uint8_t bad[32];
    std::memcpy(bad, cA, 32);
    bad[5] ^= 0x01;
    CHECK(!B.verify_peer_confirm(scA, bad), "confirm adulterado e rejeitado");
    CHECK(!B.verify_peer_confirm(static_cast<uint16_t>(scA + 1), cA), "sc diferente e rejeitado");

    wpa3::SaeSession Wrong;   // senha errada: o par nao consegue confirmar
    CHECK(Wrong.begin(ssid, sl, reinterpret_cast<const uint8_t*>("senha-errada-999"), 16, ap, sta), "begin com senha errada");
    uint8_t sW[32], eW[64];
    CHECK(Wrong.make_commit_fixed(rb, mb, sW, eW), "commit com senha errada");
    CHECK(A.process_peer_commit(sW, eW), "A aceita commit bem formado (senha errada so aparece no confirm)");
    CHECK(std::memcmp(A.pmk(), B.pmk(), 32) != 0, "PMK difere com senha errada (o confirm falha)");

    wpa3::SaeSession Bad;
    CHECK(Bad.begin(ssid, sl, pw, pl, sta, ap), "begin para teste de elemento");
    uint8_t sX[32], eX[64];
    Bad.make_commit_fixed(rb, mb, sX, eX);
    eX[63] ^= 0x01;   // y fora da curva
    wpa3::SaeSession C;
    C.begin(ssid, sl, pw, pl, sta, ap);
    uint8_t sC[32], eC[64];
    C.make_commit_fixed(ra, ma, sC, eC);
    CHECK(!C.process_peer_commit(sX, eX), "elemento fora da curva e rejeitado");

    CHECK(!C.process_peer_commit(sA, eC), "reflexao (commit proprio) e rejeitada");

    uint8_t zero32[32] = {};
    CHECK(!C.process_peer_commit(zero32, eB), "escalar zero e rejeitado");
    uint8_t big[32];
    std::memset(big, 0xFF, 32);
    CHECK(!C.process_peer_commit(big, eB), "escalar >= n e rejeitado");

    CHECK(!wpa3::SaeSession().begin(ssid, sl, reinterpret_cast<const uint8_t*>("curta"), 5, sta, ap), "senha < 8 e rejeitada");

    // 6) make_commit com fonte injetada: produz commit valido, que o par aceita
    wpa3::SaeSession D;
    D.begin(ssid, sl, pw, pl, sta, ap);
    uint8_t sD[32], eD[64];
    wpa3::SaeRandSource rs{fill_cb, const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(ra))};
    CHECK(D.make_commit(rs, sD, eD), "make_commit com fonte injetada");
    CHECK(B.process_peer_commit(sD, eD), "par aceita commit de make_commit");

    // 7) PTK-SHA256 (4-way com AKM SAE) bate com a referencia
    {
        uint8_t aa[6], spa[6], an[32], sn[32], data[76], ptk[48];
        unhex(sae_vec::PTK_AA, aa, 6); unhex(sae_vec::PTK_SPA, spa, 6);
        unhex(sae_vec::PTK_ANONCE, an, 32); unhex(sae_vec::PTK_SNONCE, sn, 32);
        // min(AA,SPA) || max(AA,SPA) || min(AN,SN) || max(AN,SN)
        bool aa_lt = std::memcmp(aa, spa, 6) < 0;
        std::memcpy(data, aa_lt ? aa : spa, 6);
        std::memcpy(data + 6, aa_lt ? spa : aa, 6);
        bool an_lt = std::memcmp(an, sn, 32) < 0;
        std::memcpy(data + 12, an_lt ? an : sn, 32);
        std::memcpy(data + 44, an_lt ? sn : an, 32);
        static const char lbl[] = "Pairwise key expansion";
        crypto::sha256_prf(pmk_ok, 32, lbl, sizeof(lbl) - 1, data, 76, ptk, 48);
        CHECK(hex_eq(ptk, sae_vec::PTK, 48), "PTK-SHA256 bate com a referencia Python");
    }

    // 8) AES-CMAC (RFC 4493 e vetores do gerador Python)
    {
        uint8_t key[16];
        unhex(sae_vec::CMAC_KEY, key, 16);
        const char* msgs[5] = {sae_vec::CMAC_MSG_0, sae_vec::CMAC_MSG_1, sae_vec::CMAC_MSG_2, sae_vec::CMAC_MSG_3, sae_vec::CMAC_MSG_4};
        const char* tags[5] = {sae_vec::CMAC_TAG_0, sae_vec::CMAC_TAG_1, sae_vec::CMAC_TAG_2, sae_vec::CMAC_TAG_3, sae_vec::CMAC_TAG_4};
        for (int i = 0; i < 5; ++i) {
            uint8_t m[64], tag[16];
            size_t ml = unhex(msgs[i], m, sizeof(m));
            crypto::aes_cmac128(key, m, ml, tag);
            char name[48];
            std::snprintf(name, sizeof(name), "AES-CMAC caso %d (%zu bytes) bate com a referencia", i, ml);
            CHECK(hex_eq(tag, tags[i], 16), name);
        }
    }

    std::printf("RESULTADO: PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
