// GiraLink L1 — passo 0: raizes TLS do sistema + cadeia real.
//
// 1. net/roots.hpp (gerado por tools/gen_roots.py): COUNT > 0, todas as
//    raizes lidas por x509::parse e autoassinaturas SHA-2 conferidas.
// 2. Cadeia ao vivo de api.github.com (DERs versionados em
//    tests/fixtures/giralink-chain/ — H9: nada de /tmp efemero —, com
//    fallback para /tmp/giralink-chain/ e para $GIRALINK_CHAIN_DIR,
//    buscados com `openssl s_client -proxy ... -showcerts`): valida contra
//    roots::ALL via x509::validate com now = time(nullptr).
//    LIMITE HONESTO: neste sandbox o egress MITMiza o TLS (emissor "Hatch
//    Sandbox Egress CA") e essa CA ESTA no bundle do sistema — ou seja,
//    aqui nunca se ve a cadeia REAL do GitHub (DigiCert); a validacao da
//    cadeia real so e possivel fora do sandbox ([5558] / CI). O check
//    prova o caminho completo (folha -> intermediario -> raiz do bundle)
//    com uma cadeia ao vivo. Sem os arquivos, FAIL (sem skip silencioso).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/roots.hpp"
#include "../net/x509.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[64u << 20];

static bool read_file(const char* path, uint8_t* buf, size_t cap, size_t& len) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    len = fread(buf, 1, cap, f);
    fclose(f);
    return len > 0;
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    // 1. Raizes do sistema.
    printf("roots::COUNT = %d\n", net::roots::COUNT);
    CHECK(net::roots::COUNT > 0, "roots: COUNT > 0");
    int parsed = 0, selfok = 0, selftry = 0;
    for (int i = 0; i < net::roots::COUNT; ++i) {
        net::x509::Cert c;
        if (!net::x509::parse(net::roots::ALL[i].der, net::roots::ALL[i].len, c)) {
            printf("  raiz %d nao lida\n", i);
            continue;
        }
        ++parsed;
        if (c.sig_alg != net::x509::Sig::NONE) {
            ++selftry;
            if (net::x509::signed_by(c, c)) ++selfok;
            else printf("  raiz %s: autoassinatura nao confere\n", c.cn);
        }
    }
    printf("  raizes do sistema: %d lidas, %d/%d autoassinaturas conferidas\n", parsed, selfok, selftry);
    CHECK(parsed == net::roots::COUNT, "roots: todas as raizes lidas por x509::parse");
    CHECK(selftry > 90 && selfok == selftry, "roots: autoassinaturas SHA-2 conferidas (RSA ate 4096, P-256, P-384)");

    // 2. Cadeia real de api.github.com (folha primeiro).
    static uint8_t der[8][8192];
    static size_t der_len[8];
    int nchain = 0;
    const char* dirs[3] = {"tests/fixtures/giralink-chain", "/tmp/giralink-chain", getenv("GIRALINK_CHAIN_DIR")};
    const char* used_dir = nullptr;
    for (int d = 0; d < 3 && !used_dir; ++d) {
        if (!dirs[d] || !dirs[d][0]) continue;
        for (int i = 0; i < 8; ++i) {
            char path[256];
            snprintf(path, sizeof(path), "%s/chain-%d.der", dirs[d], i + 1);
            size_t len = 0;
            if (!read_file(path, der[i], sizeof(der[i]), len)) break;
            der_len[i] = len;
            ++nchain;
        }
        if (nchain >= 1) used_dir = dirs[d];
    }
    printf("cadeia api.github.com: %d certificado(s) em %s\n", nchain, used_dir ? used_dir : "(nenhum)");
    CHECK(nchain >= 1, "cadeia: ao menos a folha presente (sem skip silencioso)");
    if (nchain < 1) {
        printf("RESULT: FAIL (%d checks, %d fails)\n", g_checks, g_fails);
        return 1;
    }
    net::x509::Cert leaf;
    CHECK(net::x509::parse(der[0], der_len[0], leaf), "cadeia: folha lida por x509::parse");
    printf("  folha: CN=%s\n", leaf.cn);
    CHECK(net::x509::host_matches(leaf, "api.github.com"), "cadeia: folha pertence a api.github.com");

    int64_t now = static_cast<int64_t>(time(nullptr));
    printf("  now = %lld\n", (long long)now);
    net::x509::Der chain[8];
    for (int i = 0; i < nchain; ++i) { chain[i].p = der[i]; chain[i].n = der_len[i]; }
    // MITM do sandbox: o emissor da folha e a CA do proprio sandbox
    // (intermediaria autoassinada "Hatch Sandbox Egress CA"). Cert nao
    // expoe issuer_cn, entao o CN do 2o certificado da cadeia decide.
    bool mitm = false;
    if (nchain >= 2) {
        net::x509::Cert inter;
        if (net::x509::parse(der[1], der_len[1], inter)) {
            printf("  intermediaria: CN=%s\n", inter.cn);
            mitm = strstr(inter.cn, "Hatch Sandbox Egress CA") != nullptr;
        }
    }
    const char* err = net::x509::validate(chain, nchain, "api.github.com", now,
                                          net::roots::ALL, net::roots::COUNT);
    if (mitm) {
        // Sandbox MITMiza o TLS com a propria CA ("Hatch Sandbox Egress
        // CA"), que ESTA no bundle do sistema (/etc/ssl/certs/...) e por
        // isso em roots::ALL (raiz 116) — o validador aceita a cadeia, e
        // esta certo: o SO confia no proxy. Ou seja, aqui nunca se ve a
        // cadeia REAL do GitHub (DigiCert); a validacao da cadeia real
        // continua pendente fora do sandbox ([5558] / CI). O que este
        // check prova: o validador + as raizes funcionam de ponta a ponta
        // com uma cadeia ao vivo (folha -> intermediario -> raiz do bundle).
        printf("NOTA: cadeia do sandbox (MITM) — emissor=Hatch Sandbox Egress CA, presente em roots::ALL; cadeia real do GitHub pendente fora do sandbox\n");
        if (err) printf("  validate() recusou com: %s\n", err);
        CHECK(err == nullptr, "cadeia ao vivo (sandbox MITM, CA no bundle) valida contra roots::ALL");
    } else {
        if (err) printf("  validate() recusou com: %s\n", err);
        CHECK(err == nullptr, "cadeia real api.github.com valida contra roots::ALL");
    }

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
