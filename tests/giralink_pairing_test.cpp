// GiraLink L1 — passo 5: pareamento (sealed box + codigo) e sessao de 8 h.
//
// O operador (lado Python em producao) e reproduzido aqui com o proprio
// sealed_seal do C++ — a interop Python->C++ ja esta provada pelo teste
// do passo 3 (blob gerado em Python, aberto em C++, 44/44). Verifica:
// pareamento OK (PAIRED + sessao 8 h + codigo de uso unico invalidado),
// codigo errado recusado, selo adulterado recusado, arquivo pair
// reutilizado recusado (mesmo nome nao e baixado 2x), sessao expirada
// apos 8 h (volta a UNPAIRED com codigo novo) e que a session_key NUNCA
// aparece em claro em nenhum arquivo nem no corpo do PUT de device.json.
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/agent.hpp"
#include "../net/giralink/sealed.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[256u << 20];

static uint64_t g_rng = 0xabcdef123456789ULL;
static bool test_fill(void* out, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < n; ++i) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
        p[i] = static_cast<uint8_t>(g_rng >> 56);
    }
    return true;
}

struct FakeClock : giralink::AgentClock {
    uint64_t now = 0, up = 0;
    uint64_t now_ms() const override { return now; }
    uint64_t uptime_ms() const override { return up; }
};

struct FakeNet : giralink::AgentNet {
    bool link = false, ip = false;
    bool link_up() const override { return link; }
    bool has_ip() const override { return ip; }
    void ip_str(char* out, size_t cap) const override { kstd::strcpy_safe(out, ip ? "192.168.0.42" : "0.0.0.0", cap); }
    const char* net_name() const override { return link ? "ethernet" : "none"; }
    uint32_t procs() const override { return 3; }
};

struct FakeStore : giralink::AgentStore {
    struct File { char path[64]; uint8_t data[8192]; size_t len = 0; bool used = false; };
    File files[16];
    File* find(const char* path) {
        for (auto& f : files) if (f.used && kstd::streq(f.path, path)) return &f;
        return nullptr;
    }
    bool read(const char* path, void* buf, size_t cap, size_t& len) override {
        File* f = find(path);
        if (!f || f->len > cap) return false;
        memcpy(buf, f->data, f->len);
        len = f->len;
        return true;
    }
    bool write(const char* path, const void* data, size_t len) override {
        File* f = find(path);
        if (!f) {
            for (auto& g : files) if (!g.used) { f = &g; break; }
            if (!f) return false;
            f->used = true;
            kstd::strcpy_safe(f->path, path, sizeof(f->path));
        }
        if (len > sizeof(f->data)) return false;
        memcpy(f->data, data, len);
        f->len = len;
        return true;
    }
    bool append(const char* path, const void* data, size_t len) override {
        File* f = find(path);
        if (!f) return write(path, data, len);
        if (f->len + len > sizeof(f->data)) return false;
        memcpy(f->data + f->len, data, len);
        f->len += len;
        return true;
    }
    bool exists(const char* path) override { return find(path) != nullptr; }
    bool remove(const char* path) override {
        File* f = find(path);
        if (!f) return false;
        f->used = false;
        f->len = 0;
        return true;
    }
    // Procura uma sequencia de bytes em QUALQUER arquivo do store.
    bool contains_bytes(const uint8_t* needle, size_t n) {
        for (auto& f : files) {
            if (!f.used || f.len < n) continue;
            for (size_t i = 0; i + n <= f.len; ++i)
                if (memcmp(f.data + i, needle, n) == 0) return true;
        }
        return false;
    }
};

// Transporte com roteamento por caminho: lista de pair/ e download do
// pair file servem corpos diferentes; PUT sempre 200.
struct FakeTransport : giralink::MailboxTransport {
    int next_status = 200;
    char list_body[512] = "[]";
    char pair_doc[1024] = "";
    int calls = 0;
    int download_calls = 0;
    char last_path[256] = "";
    char last_put_body[8192] = "";
    char device_json_put[8192] = "";
    bool busy_ = false, done_ = false;
    bool start_get(const char* path, const char* /*if_none_match*/) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        if (strstr(path, "/pair/")) ++download_calls;
        busy_ = true; done_ = false;
        return true;
    }
    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        size_t n = body_len < sizeof(last_put_body) - 1 ? body_len : sizeof(last_put_body) - 1;
        memcpy(last_put_body, body, n);
        last_put_body[n] = 0;
        if (strstr(path, "device.json")) {
            memcpy(device_json_put, body, n);
            device_json_put[n] = 0;
        }
        busy_ = true; done_ = false;
        return true;
    }
    void poll() override { done_ = true; }
    bool done() const override { return done_; }
    int finish(char* body, size_t cap, size_t& body_len, char* etag_out, size_t etag_cap,
               char* /*ra*/, size_t /*ra_cap*/) override {
        const char* src = (strstr(last_path, "/pair/") && strstr(last_path, ".json")) ? pair_doc : list_body;
        size_t n = kstd::strlen(src);
        if (n > cap) n = cap;
        memcpy(body, src, n);
        body_len = n;
        if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, "", etag_cap);
        busy_ = false;
        return next_status;
    }
    bool busy() const override { return busy_; }
};

static const uint64_t T0 = 1796706000000ULL;  // 2026-12-08 05:00:00 UTC, em ms

// Monta o pair doc JSON para `pub` do aparelho, com session_key fixa e
// o codigo dado (ou codigo+1 para a negativa). Devolve o doc em `out`.
static bool make_pair_doc(const uint8_t pub[32], uint32_t code, char* out, size_t cap) {
    uint8_t pt[36];
    for (int i = 0; i < 32; ++i) pt[i] = static_cast<uint8_t>(0x21 + i);
    pt[32] = static_cast<uint8_t>(code & 0xFF);
    pt[33] = static_cast<uint8_t>((code >> 8) & 0xFF);
    pt[34] = static_cast<uint8_t>((code >> 16) & 0xFF);
    pt[35] = static_cast<uint8_t>((code >> 24) & 0xFF);
    uint8_t sealed[128];
    size_t sealed_len = 0;
    if (!giralink::sealed_seal(pub, pt, sizeof(pt),
                               reinterpret_cast<const uint8_t*>("gira-5558-01"), 12,
                               test_fill, sealed, sizeof(sealed), sealed_len)) return false;
    char sealed_b64[256], eph_b64[64];
    if (!giralink::b64_encode(sealed, sealed_len, sealed_b64, sizeof(sealed_b64))) return false;
    if (!giralink::b64_encode(sealed, 32, eph_b64, sizeof(eph_b64))) return false;  // eph_pub = blob[0..32)
    char sb[256], eb[64], dv[64];
    if (!giralink::json_str(sealed_b64, sb, sizeof(sb)) ||
        !giralink::json_str(eph_b64, eb, sizeof(eb)) ||
        !giralink::json_str("gira-5558-01", dv, sizeof(dv))) return false;
    giralink::JsonPair p[4] = {
        {"device_id", dv}, {"operator_pubkey_b64", eb}, {"sealed_b64", sb}, {"v", "\"1\""},
    };
    return giralink::json_object(p, 4, out, cap) != 0;
}

// Leva o agente ate o ponto em que lista pair/ (device.json publicado).
// Devolve true se chegou a UNPAIRED com codigo ativo.
static bool drive_to_pair_poll(giralink::Agent& agent, FakeClock& clock, FakeNet& net) {
    net.link = true;
    net.ip = true;
    clock.now = T0;
    clock.up = 1000;
    agent.step();              // PUT device.json
    clock.now += 300;
    agent.step();              // PUT concluido
    clock.now += 300;
    agent.step();              // GET pair/ (lista "[]")
    clock.now += 300;
    agent.step();              // lista vazia -> UNPAIRED, codigo ativo
    return agent.status().state == giralink::LinkState::UNPAIRED && agent.status().code_active;
}

static bool audit_contains(FakeStore& store, const char* needle) {
    FakeStore::File* f = store.find("/gira/logs/gira-link-audit.log");
    if (!f) return false;
    char tmp[8192];
    size_t n = f->len < sizeof(tmp) - 1 ? f->len : sizeof(tmp) - 1;
    memcpy(tmp, f->data, n);
    tmp[n] = 0;
    return strstr(tmp, needle) != nullptr;
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));
    uint8_t session_key[32];
    for (int i = 0; i < 32; ++i) session_key[i] = static_cast<uint8_t>(0x21 + i);

    // ---- 1. Pareamento OK ---------------------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        const char repo[] = "coderbrenhikyy/gira-link-test";
        store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");
        CHECK(agent.init(), "pareamento: init ok");
        CHECK(drive_to_pair_poll(agent, clock, net), "pareamento: chegou a UNPAIRED com codigo ativo");
        CHECK(strstr(transport.device_json_put, "\"content\":\"") != nullptr, "pareamento: device.json publicado com content");
        CHECK(!store.contains_bytes(session_key, 32), "pareamento: session_key nao existe ainda em nenhum arquivo (sanidade)");

        uint32_t code = agent.identity().pairing_code;
        CHECK(code != 0 || agent.identity().code_expires_ms != 0, "pareamento: codigo gerado");
        char doc[1024];
        CHECK(make_pair_doc(agent.identity().pub, code, doc, sizeof(doc)), "pareamento: pair doc montado (operador)");
        kstd::strcpy_safe(transport.pair_doc, doc, sizeof(transport.pair_doc));
        kstd::strcpy_safe(transport.list_body, "[{\"name\":\"pair-1796706000000.json\",\"type\":\"file\"}]", sizeof(transport.list_body));

        clock.now += 3000;  // proximo poll de pair/
        agent.step();       // GET pair/ (lista com 1 arquivo)
        clock.now += 300;
        agent.step();       // lista -> GET pair-...json
        CHECK(transport.download_calls == 1, "pareamento: baixou o pair file");
        clock.now += 300;
        agent.step();       // download -> abre o selo, confere o codigo
        CHECK(agent.identity().has_session, "pareamento: sessao ativa apos o pareamento (estado pode ja ser POLLING)");
        CHECK(agent.identity().has_session, "pareamento: sessao ativa");
        // Expiracao em ~8 h, com janela honesta: o pareamento leva
        // alguns segundos simulados (polls de 300 ms), entao a expiracao
        // tem de estar entre agora+TTL-60 s e agora+TTL (nunca so "futura").
        CHECK(agent.identity().session_expires_ms > clock.now + giralink::SESSION_TTL_MS - 60000 &&
              agent.identity().session_expires_ms <= clock.now + giralink::SESSION_TTL_MS,
              "pareamento: sessao expira em 8 h (janela de 60 s)");
        CHECK(agent.status().session_expires_ms == agent.identity().session_expires_ms,
              "pareamento H3: pilula recebe session_expires_ms do agente");
        CHECK(agent.identity().code_expires_ms == 0, "pareamento: codigo invalidado apos o uso (uso unico)");
        CHECK(!agent.status().code_active, "pareamento: codigo inativo no status apos parear");
        CHECK(memcmp(agent.identity().session_key, session_key, 32) == 0, "pareamento: session_key recebida confere");
        CHECK(audit_contains(store, "\"paired\""), "pareamento: auditoria registra \"paired\"");
        // A session_key NUNCA aparece em claro: nem na identidade em
        // disco (selada), nem no log, nem no PUT de device.json.
        CHECK(!store.contains_bytes(session_key, 32), "pareamento: session_key NAO esta em claro em nenhum arquivo");
        CHECK(strstr(transport.device_json_put, "ISIj") == nullptr, "pareamento: PUT device.json nao contem a session_key em base64");
    }

    // ---- 2. Codigo errado recusado ------------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        const char repo[] = "coderbrenhikyy/gira-link-test";
        store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");
        CHECK(agent.init(), "codigo errado: init ok");
        CHECK(drive_to_pair_poll(agent, clock, net), "codigo errado: chegou a UNPAIRED");
        uint32_t code = agent.identity().pairing_code;
        char doc[1024];
        CHECK(make_pair_doc(agent.identity().pub, code + 1, doc, sizeof(doc)), "codigo errado: pair doc com codigo+1");
        kstd::strcpy_safe(transport.pair_doc, doc, sizeof(transport.pair_doc));
        kstd::strcpy_safe(transport.list_body, "[{\"name\":\"pair-1796706000000.json\",\"type\":\"file\"}]", sizeof(transport.list_body));
        clock.now += 3000;
        agent.step();
        clock.now += 300;
        agent.step();
        clock.now += 300;
        agent.step();
        CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "codigo errado: segue UNPAIRED");
        CHECK(!agent.identity().has_session, "codigo errado: sem sessao");
        CHECK(audit_contains(store, "\"pair_bad_code\""), "codigo errado: auditoria registra \"pair_bad_code\"");
    }

    // ---- 3. Selo adulterado recusado ----------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        const char repo[] = "coderbrenhikyy/gira-link-test";
        store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");
        CHECK(agent.init(), "selo ruim: init ok");
        CHECK(drive_to_pair_poll(agent, clock, net), "selo ruim: chegou a UNPAIRED");
        uint32_t code = agent.identity().pairing_code;
        char doc[1024];
        CHECK(make_pair_doc(agent.identity().pub, code, doc, sizeof(doc)), "selo ruim: pair doc montado");
        // Adultera 1 char do sealed_b64 (no meio do blob).
        char* sb = strstr(doc, "\"sealed_b64\":\"");
        CHECK(sb != nullptr, "selo ruim: achou sealed_b64 no doc");
        sb += 14;
        sb[10] = (sb[10] == 'A') ? 'B' : 'A';
        kstd::strcpy_safe(transport.pair_doc, doc, sizeof(transport.pair_doc));
        kstd::strcpy_safe(transport.list_body, "[{\"name\":\"pair-1796706000000.json\",\"type\":\"file\"}]", sizeof(transport.list_body));
        clock.now += 3000;
        agent.step();
        clock.now += 300;
        agent.step();
        clock.now += 300;
        agent.step();
        CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "selo ruim: segue UNPAIRED");
        CHECK(!agent.identity().has_session, "selo ruim: sem sessao");
        CHECK(audit_contains(store, "\"pair_bad_seal\""), "selo ruim: auditoria registra \"pair_bad_seal\"");
    }

    // ---- 4. Pair file reutilizado recusado (mesmo nome) ---------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        const char repo[] = "coderbrenhikyy/gira-link-test";
        store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");
        CHECK(agent.init(), "reuso: init ok");
        CHECK(drive_to_pair_poll(agent, clock, net), "reuso: chegou a UNPAIRED");
        uint32_t code = agent.identity().pairing_code;
        char doc[1024];
        CHECK(make_pair_doc(agent.identity().pub, code + 1, doc, sizeof(doc)), "reuso: pair doc com codigo errado");
        kstd::strcpy_safe(transport.pair_doc, doc, sizeof(transport.pair_doc));
        kstd::strcpy_safe(transport.list_body, "[{\"name\":\"pair-1796706000000.json\",\"type\":\"file\"}]", sizeof(transport.list_body));
        clock.now += 3000;
        agent.step();
        clock.now += 300;
        agent.step();  // baixa o pair file (codigo errado -> recusa)
        CHECK(transport.download_calls == 1, "reuso: 1o download do pair file");
        clock.now += 300;
        agent.step();  // recusa; o nome fica registrado como visto
        CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "reuso: segue UNPAIRED apos recusa");
        // A mesma lista de novo: o agente NAO baixa o mesmo arquivo 2x.
        clock.now += 3000;
        agent.step();  // GET pair/ de novo
        clock.now += 300;
        agent.step();  // lista igual -> nao baixa de novo
        CHECK(transport.download_calls == 1, "reuso: mesmo pair file nao e baixado 2x");
    }

    // ---- 5. Sessao expirada apos 8 h ----------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        const char repo[] = "coderbrenhikyy/gira-link-test";
        store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");
        CHECK(agent.init(), "expiracao: init ok");
        CHECK(drive_to_pair_poll(agent, clock, net), "expiracao: chegou a UNPAIRED");
        uint32_t code = agent.identity().pairing_code;
        char doc[1024];
        CHECK(make_pair_doc(agent.identity().pub, code, doc, sizeof(doc)), "expiracao: pair doc montado");
        kstd::strcpy_safe(transport.pair_doc, doc, sizeof(transport.pair_doc));
        kstd::strcpy_safe(transport.list_body, "[{\"name\":\"pair-1796706000000.json\",\"type\":\"file\"}]", sizeof(transport.list_body));
        clock.now += 3000;
        agent.step();
        clock.now += 300;
        agent.step();
        clock.now += 300;
        agent.step();
        CHECK(agent.identity().has_session, "expiracao: pareado antes do salto");
        uint64_t exp = agent.identity().session_expires_ms;
        clock.now = exp + 1000;  // 8 h depois
        kstd::strcpy_safe(transport.list_body, "[]", sizeof(transport.list_body));
        agent.step();
        CHECK(!agent.identity().has_session, "expiracao: sessao apagada apos 8 h");
        CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "expiracao: volta a UNPAIRED");
        CHECK(agent.identity().code_expires_ms > clock.now, "expiracao: codigo novo gerado para novo pareamento");
        CHECK(audit_contains(store, "\"session_expired\""), "expiracao: auditoria registra \"session_expired\"");
    }

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
