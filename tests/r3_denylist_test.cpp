// Rodada 3 — Bloco A (R3-A1 / GIRA-36): Pipeline assinado ECDSA P-256 de RevocationDenylist
// Testa: lista assinada valida, adulterada, expirada, rollback (seq antigo), truncada,
// ausente sob FAIL_CLOSED_STRICT, revogacao de raiz ancora, duplicatas e limite 64 entradas.
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../net/x509.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) ++g_pass;
    else { ++g_fail; std::fprintf(stderr, "FAIL: %s\n", msg); }
}

// Chave publica P-256 de teste (priv = 0x112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF00)
// Gerada deterministicamente via tools/gen_denylist.py (RFC 6979) — sera preenchida pelo gerador.
#include "r3_denylist_fixture.hpp"

void test_signed_denylist_lifecycle() {
    auto& dl = net::x509::revocation_denylist();
    dl.clear();
    dl.set_policy(net::x509::DenylistPolicy::FAIL_OPEN_WARN);

    // 1) Lista truncada / malformada
    net::x509::DenylistLoadErr err = net::x509::DenylistLoadErr::OK;
    const uint8_t tiny[8] = {'G','D','L','1', 1, 0, 0, 0};
    check(!dl.load_signed(tiny, sizeof(tiny), kTestPub65, 1796600000, &err) &&
          err == net::x509::DenylistLoadErr::MALFORMED,
          "Truncated denylist rejected as MALFORMED");

    // 2) Lista adulterada (1 bit invertido na assinatura)
    std::vector<uint8_t> bad_sig(kTestSignedBlobV2, kTestSignedBlobV2 + sizeof(kTestSignedBlobV2));
    bad_sig.back() ^= 0x01u;
    check(!dl.load_signed(bad_sig.data(), bad_sig.size(), kTestPub65, 1796600000, &err) &&
          err == net::x509::DenylistLoadErr::BAD_SIGNATURE,
          "Tampered signature rejected BEFORE loading entries");
    check(dl.count == 0, "No entries accepted after BAD_SIGNATURE");

    // 3) Lista expirada (now > not_after)
    check(!dl.load_signed(kTestSignedBlobV2, sizeof(kTestSignedBlobV2), kTestPub65, 1900000000, &err) &&
          err == net::x509::DenylistLoadErr::EXPIRED,
          "Expired denylist rejected as EXPIRED");

    // 4) Lista valida (seq=2)
    check(dl.load_signed(kTestSignedBlobV2, sizeof(kTestSignedBlobV2), kTestPub65, 1796600000, &err) &&
          err == net::x509::DenylistLoadErr::OK,
          "Valid ECDSA P-256 signed denylist (seq=2) accepted");
    check(dl.loaded && dl.seq == 2u && dl.count == 2u, "Denylist metadata (loaded=true, seq=2, count=2)");
    check(dl.is_revoked_der(kRevokedLeafDer, sizeof(kRevokedLeafDer)), "Revoked leaf present in loaded denylist");
    check(dl.is_revoked_der(kRevokedRootDer, sizeof(kRevokedRootDer)), "Revoked root present in loaded denylist");

    // 5) Anti-rollback: tentar carregar lista assinada mais antiga (seq=1 < current seq=2)
    check(!dl.load_signed(kTestSignedBlobV1, sizeof(kTestSignedBlobV1), kTestPub65, 1796600000, &err) &&
          err == net::x509::DenylistLoadErr::ROLLBACK,
          "Older signed denylist (seq=1) rejected as ROLLBACK");
    check(dl.seq == 2u, "Current seq preserved after rollback attempt");

    // 6) Validacao X.509 rejeita folha revogada
    net::x509::Der chain[1] = {{kRevokedLeafDer, sizeof(kRevokedLeafDer)}};
    const char* verr = net::x509::validate(chain, 1, "example.com", 1796600000, nullptr, 0);
    check(verr != nullptr && std::strcmp(verr, "certificate_revoked") == 0,
          "validate() rejects revoked leaf from signed denylist");

    // 7) Politica FAIL_CLOSED_STRICT quando lista ausente ou expirada
    dl.clear();
    dl.set_policy(net::x509::DenylistPolicy::FAIL_CLOSED_STRICT);
    const uint8_t benign[8] = {0x30, 0x06, 1, 2, 3, 4, 5, 6};
    net::x509::Der bchain[1] = {{benign, sizeof(benign)}};
    const char* ferr = net::x509::validate(bchain, 1, "example.com", 1796600000, nullptr, 0);
    check(ferr != nullptr && std::strcmp(ferr, "denylist_unavailable") == 0,
          "FAIL_CLOSED_STRICT blocks validate() when denylist is absent");

    // Carrega valida e testa expiracao em runtime sob FAIL_CLOSED_STRICT
    check(dl.load_signed(kTestSignedBlobV2, sizeof(kTestSignedBlobV2), kTestPub65, 1796600000, &err),
          "Reload valid denylist under FAIL_CLOSED_STRICT");
    const char* eerr = net::x509::validate(bchain, 1, "example.com", 1900000000, nullptr, 0);
    check(eerr != nullptr && std::strcmp(eerr, "denylist_expired") == 0,
          "FAIL_CLOSED_STRICT blocks validate() when denylist is expired");

    // 8) Capacidade (65 entradas) e duplicatas
    dl.clear();
    dl.set_policy(net::x509::DenylistPolicy::FAIL_OPEN_WARN);
    for (uint8_t i = 0; i < 64; ++i) {
        uint8_t h[32]{}; h[0] = i;
        check(dl.add_sha256(h), "add_sha256 within capacity");
    }
    uint8_t dup[32]{}; dup[0] = 5;
    check(dl.add_sha256(dup) && dl.count == 64u, "Duplicate hash is idempotent");
    uint8_t over[32]{}; over[0] = 99;
    check(!dl.add_sha256(over), "65th distinct hash rejected safely");
    dl.clear();
}

} // namespace

int main() {
    test_signed_denylist_lifecycle();
    std::printf("[GiraOS R3-A1 Signed RevocationDenylist Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
