// GiraLink L1 — passo 2: identidade (device_key + X25519 + codigo + selagem).
//
// Verifica: duas identidades sao unicas, save/load preserva tudo (incl.
// sessao), disco NUNCA contem priv/session_key em claro (device_key em
// claro e R6, documentado — assert explicito), vault errado / blob
// adulterado / pub divergente recusam o load, codigo de 6 digitos expira
// em 10 min, 000000 e codigo valido, format_code, clear_session apaga.
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/identity.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[64u << 20];
static uint64_t g_rng = 0xabcdef123456789ULL;
static bool test_fill(void* out, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < n; ++i) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
        p[i] = static_cast<uint8_t>(g_rng >> 56);
    }
    return true;
}
static bool fail_fill(void*, size_t) { return false; }

static bool contains_bytes(const uint8_t* hay, size_t hn, const uint8_t* needle, size_t nn) {
    if (nn == 0 || nn > hn) return false;
    for (size_t i = 0; i + nn <= hn; ++i) if (memcmp(hay + i, needle, nn) == 0) return true;
    return false;
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    giralink::Identity a, b;
    CHECK(giralink::identity_generate(test_fill, "gira-5558-01", a), "identidade A gerada");
    CHECK(giralink::identity_generate(test_fill, "gira-5558-01", b), "identidade B gerada");
    CHECK(memcmp(a.device_key, b.device_key, 32) != 0, "device_key unicas por identidade");
    CHECK(memcmp(a.priv, b.priv, 32) != 0, "priv unicas por identidade");
    CHECK(memcmp(a.pub, b.pub, 32) != 0, "pub unicas por identidade");
    CHECK(!giralink::identity_generate(fail_fill, "gira-5558-01", b), "entropia fraca recusa gerar identidade");
    uint8_t expect_pub[32];
    crypto::x25519_base(expect_pub, a.priv);
    CHECK(memcmp(expect_pub, a.pub, 32) == 0, "pub == X25519(priv, base)");

    // Sessao para o round-trip.
    memcpy(a.session_key, "0123456789abcdef0123456789abcdef", 32);
    a.session_expires_ms = 1796706000000ULL + 8ULL * 3600 * 1000;
    a.has_session = true;
    a.paired = true;
    giralink::IdentityDisk disk;
    CHECK(giralink::identity_save(a, test_fill, disk), "identity_save ok");
    CHECK(disk.magic == giralink::IdentityDisk::MAGIC && disk.version == 1, "disco: MAGIC+versao");
    // R6: device_key EM CLARO no arquivo (documentado); priv/sessao seladas.
    CHECK(contains_bytes(reinterpret_cast<const uint8_t*>(&disk), sizeof(disk), a.device_key, 32),
          "R6: device_key em claro no arquivo (esperado, documentado)");
    CHECK(!contains_bytes(reinterpret_cast<const uint8_t*>(&disk), sizeof(disk), a.priv, 32),
          "segredo: priv NAO aparece em claro no arquivo");
    CHECK(!contains_bytes(reinterpret_cast<const uint8_t*>(&disk), sizeof(disk), a.session_key, 32),
          "segredo: session_key NAO aparece em claro no arquivo");
    giralink::Identity a2;
    CHECK(giralink::identity_load(disk, a2), "identity_load ok");
    CHECK(memcmp(a2.device_key, a.device_key, 32) == 0, "load: device_key preservada");
    CHECK(memcmp(a2.priv, a.priv, 32) == 0, "load: priv preservada");
    CHECK(memcmp(a2.pub, a.pub, 32) == 0, "load: pub preservada");
    // F9 (DECISAO, L1-CORRECOES): a sessao NAO sobrevive ao reboot — o
    // load descarta a sessao persistida (PROTOCOL.md 7 / mailbox.md 7).
    // Identidade (device_key/priv/pub) e preservada; a sessao, nao.
    CHECK(!a2.has_session && !a2.paired && a2.session_expires_ms == 0,
          "load F9: sessao descartada no reboot (sem has_session/paired)");
    {
        uint8_t zero[32] = {};
        CHECK(memcmp(a2.session_key, zero, 32) == 0, "load F9: session_key zerada apos o load");
    }

    // Adulteracoes recusam o load.
    giralink::IdentityDisk bad = disk;
    bad.device_key[0] ^= 0xFF;  // vault errado: nada abre
    giralink::Identity tmp;
    CHECK(!giralink::identity_load(bad, tmp), "load: device_key adulterada -> recusa");
    bad = disk;
    bad.sealed_priv.ciphertext[0] ^= 0x01;
    CHECK(!giralink::identity_load(bad, tmp), "load: priv selada adulterada -> recusa");
    bad = disk;
    bad.sealed_session.ciphertext[5] ^= 0x01;
    // F9: o blob da sessao e ignorado no load — adulteracao nele nao impede
    // o load (a sessao seria descartada de qualquer forma).
    CHECK(giralink::identity_load(bad, tmp), "load F9: sessao selada adulterada nao impede o load");
    bad = disk;
    bad.pub[0] ^= 0x01;  // pub nao bate com a priv
    CHECK(!giralink::identity_load(bad, tmp), "load: pub divergente da priv -> recusa");
    bad = disk;
    bad.magic = 0xDEADBEEFu;
    CHECK(!giralink::identity_load(bad, tmp), "load: MAGIC errado -> recusa");

    // Codigo de 6 digitos: 10 min, uso unico por expiracao, 000000 valido.
    giralink::Identity c;
    CHECK(giralink::identity_generate(test_fill, "gira-5558-01", c), "identidade C gerada");
    const uint64_t now = 1796706000000ULL;
    CHECK(giralink::identity_new_code(test_fill, now, c), "codigo gerado");
    CHECK(c.code_expires_ms == now + giralink::PAIRING_CODE_TTL_MS, "codigo: TTL de 10 min");
    CHECK(giralink::identity_code_valid(c, now + 9 * 60 * 1000), "codigo: valido aos 9 min");
    CHECK(giralink::identity_code_matches(c, c.pairing_code, now + 9 * 60 * 1000), "codigo: confere aos 9 min");
    CHECK(!giralink::identity_code_matches(c, (c.pairing_code + 1) % 1000000, now), "codigo: outro codigo nao confere");
    CHECK(!giralink::identity_code_valid(c, now + 10 * 60 * 1000), "codigo: expirado aos 10 min");
    CHECK(!giralink::identity_code_matches(c, c.pairing_code, now + 11 * 60 * 1000), "codigo: expirado nao confere");
    // 000000 e um codigo valido (nao e "sem codigo").
    c.pairing_code = 0;
    c.code_expires_ms = now + 600000;
    CHECK(giralink::identity_code_matches(c, 0, now), "codigo: 000000 e valido");
    CHECK(!giralink::identity_code_matches(c, 1, now), "codigo: 000000 nao confere com 000001");
    char out[8];
    giralink::format_code(482913, out, false);
    CHECK(strcmp(out, "482913") == 0, "format_code: 482913");
    giralink::format_code(482913, out, true);
    CHECK(strcmp(out, "482 913") == 0, "format_code: 482 913 (com espaco)");
    giralink::format_code(5, out, false);
    CHECK(strcmp(out, "000005") == 0, "format_code: 5 -> 000005");

    // Sessao: validade e clear (na identidade em memoria `a`, que ainda
    // tem sessao — `a2` veio do load e ja nao tem, por F9).
    CHECK(giralink::identity_session_valid(a, now), "sessao: valida antes de expirar");
    CHECK(!giralink::identity_session_valid(a, a.session_expires_ms + 1), "sessao: invalida apos expirar");
    giralink::identity_clear_session(a);
    CHECK(!a.has_session && !a.paired && a.session_expires_ms == 0, "clear_session: flags zerados");
    uint8_t zero[32] = {};
    CHECK(memcmp(a.session_key, zero, 32) == 0, "clear_session: chave apagada da memoria");

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
