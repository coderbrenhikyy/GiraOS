// GiraLink L1 — passo 1: maquina de estados do agente + backoff.
//
// Fakes em memoria (relogio, rede, store, transporte). Nada de rede real.
// Verifica: init (UNPAIRED + codigo ativo), guarda R3 (sem relogio nao
// tenta nada), NO_NET/NO_DHCP com backoff 1/2/4/8/16/32/60 s, publicacao
// de device.json + poll de pair/, reset do contador apos sucesso, kill
// switch (OFF + flag /gira/link_off) e religar (flag apagado).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/agent.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[256u << 20];

// Entropia deterministica (xorshift64) — testes reproduziveis.
static uint64_t g_rng = 0x123456789abcdefULL;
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
    struct File { char path[64]; uint8_t data[4096]; size_t len = 0; bool used = false; };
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
};

struct FakeTransport : giralink::MailboxTransport {
    int next_status = 200;
    char next_body[8192] = "[]";
    char next_etag[64] = "";
    int calls = 0;
    char last_path[256] = "";
    char last_method[8] = "";
    char last_put_body[8192] = "";
    bool busy_ = false, done_ = false;
    bool start_get(const char* path, const char* /*if_none_match*/) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        kstd::strcpy_safe(last_method, "GET", sizeof(last_method));
        busy_ = true; done_ = false;
        return true;
    }
    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        kstd::strcpy_safe(last_method, "PUT", sizeof(last_method));
        size_t n = body_len < sizeof(last_put_body) - 1 ? body_len : sizeof(last_put_body) - 1;
        memcpy(last_put_body, body, n);
        last_put_body[n] = 0;
        busy_ = true; done_ = false;
        return true;
    }
    void poll() override { done_ = true; }
    bool done() const override { return done_; }
    int finish(char* body, size_t cap, size_t& body_len, char* etag_out, size_t etag_cap,
               char* /*ra*/, size_t /*ra_cap*/) override {
        size_t n = kstd::strlen(next_body);
        if (n > cap) n = cap;
        memcpy(body, next_body, n);
        body_len = n;
        if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, next_etag, etag_cap);
        busy_ = false;
        return next_status;
    }
    bool busy() const override { return busy_; }
};

static const uint64_t T0 = 1796706000000ULL;  // 2026-12-08 05:00:00 UTC, em ms

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    // backoff exponencial (autostart_spec.md 3): 1/2/4/8/16/32/60 s, teto 60.
    CHECK(giralink::detail::backoff_delay_s(0) == 1, "backoff: falha 0 -> 1 s");
    CHECK(giralink::detail::backoff_delay_s(1) == 2, "backoff: falha 1 -> 2 s");
    CHECK(giralink::detail::backoff_delay_s(2) == 4, "backoff: falha 2 -> 4 s");
    CHECK(giralink::detail::backoff_delay_s(3) == 8, "backoff: falha 3 -> 8 s");
    CHECK(giralink::detail::backoff_delay_s(4) == 16, "backoff: falha 4 -> 16 s");
    CHECK(giralink::detail::backoff_delay_s(5) == 32, "backoff: falha 5 -> 32 s");
    CHECK(giralink::detail::backoff_delay_s(6) == 60, "backoff: falha 6 -> 60 s");
    CHECK(giralink::detail::backoff_delay_s(9) == 60, "backoff: teto de 60 s");

    FakeClock clock;
    FakeNet net;
    FakeStore store;
    FakeTransport transport;
    // Repo configurado (o instalador grava /gira/mailbox_repo.txt).
    {
        const char repo[] = "coderbrenhikyy/gira-link-test";
        size_t len = 0;
        CHECK(store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1), "setup: /gira/mailbox_repo.txt gravado");
        CHECK(store.read("/gira/mailbox_repo.txt", (void*)repo, 0, len) == false, "setup: read com cap 0 falha (sanidade do fake)");
    }
    giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");

    // R3: sem relogio valido, nada de rede.
    clock.now = 1000;  // 1970 — antes de 2020
    CHECK(agent.init(), "init: identidade gerada + salva");
    CHECK(agent.repo_configured(), "init: repo configurado");
    CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "init: estado UNPAIRED");
    CHECK(agent.identity().code_expires_ms == 0, "init: codigo so e gerado no 1o poll (nao no init)");
    agent.step();
    CHECK(agent.status().state == giralink::LinkState::BACKOFF, "R3: sem relogio -> BACKOFF");
    CHECK(transport.calls == 0, "R3: nenhuma tentativa de rede sem relogio");

    // Sem link: NO_NET, backoff 1 s. (next_tick era 1000+5000; T0 passa dele.)
    clock.now = T0;
    clock.up = 1000;
    agent.step();
    CHECK(agent.status().state == giralink::LinkState::NO_NET, "rede: sem link -> NO_NET");
    CHECK(agent.status().backoff_wait_s == 1, "rede: 1a falha -> backoff 1 s");

    // Link sem IP: NO_DHCP, backoff 2 s (contador nao zerou).
    // next_tick era T0+1000; T0+1500 passa dele.
    net.link = true;
    clock.now = T0 + 1500;
    agent.step();
    CHECK(agent.status().state == giralink::LinkState::NO_DHCP, "rede: link sem IP -> NO_DHCP");
    CHECK(agent.status().backoff_wait_s == 2, "rede: 2a falha -> backoff 2 s");

    // Link + IP: gera o codigo e publica device.json, depois lista pair/.
    // next_tick era T0+1500+2000; T0+4000 passa dele.
    net.ip = true;
    clock.now = T0 + 4000;
    int calls0 = transport.calls;
    agent.step();
    // F1: antes do PUT, o agente busca o sha de device.json (GET lista).
    CHECK(transport.calls == calls0 + 1, "pareamento: GET lista (busca sha) iniciado");
    CHECK(strstr(transport.last_path, "devices/gira-5558-01") != nullptr, "pareamento: GET lista do diretorio do dispositivo");
    CHECK(giralink::identity_code_valid(agent.identity(), clock.now), "pareamento: codigo gerado no 1o poll");
    CHECK(agent.status().code_active, "pareamento: codigo ativo no status");
    clock.now += 300;
    agent.step();  // lista -> PUT device.json (com sha, aqui "")
    CHECK(strstr(transport.last_path, "device.json") != nullptr, "pareamento: PUT no caminho device.json");
    CHECK(strstr(transport.last_put_body, "\"content\":\"") != nullptr, "pareamento: PUT com content base64 (API contents)");
    clock.now += 300;
    agent.step();  // conclui o upload
    CHECK(agent.status().backoff_wait_s == 0, "rede: sucesso zera o backoff");
    clock.now += 300;
    agent.step();  // lista pair/
    CHECK(strstr(transport.last_path, "/pair") != nullptr, "pareamento: GET pair/ apos publicar device.json");
    clock.now += 300;
    agent.step();  // lista vazia "[]"
    CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "pareamento: sem pair file, segue UNPAIRED");
    CHECK(agent.status().code_active, "pareamento: codigo segue ativo sem pair file");

    // Falha de novo apos sucesso: backoff volta a 1 s (contador zerado).
    net.link = false;
    clock.now += 3000;
    agent.step();
    CHECK(agent.status().state == giralink::LinkState::NO_NET, "rede: sem link de novo -> NO_NET");
    CHECK(agent.status().backoff_wait_s == 1, "rede: apos sucesso, 1a falha -> backoff 1 s de novo");

    // Kill switch: OFF + flag persistido + sessao apagada (nao havia sessao).
    agent.kill_switch();
    CHECK(!agent.enabled(), "kill: enabled=false");
    CHECK(agent.status().state == giralink::LinkState::OFF, "kill: estado OFF");
    CHECK(!agent.status().enabled, "kill: status.enabled=false");
    CHECK(store.exists("/gira/link_off"), "kill: flag /gira/link_off persistido");
    CHECK(!agent.identity().has_session, "kill: sem sessao ativa");
    clock.now += 1000;
    agent.step();
    CHECK(agent.status().state == giralink::LinkState::OFF, "kill: step() com agente morto fica OFF");

    // Religar por toque local: flag apagado, volta a UNPAIRED.
    agent.set_enabled(true);
    CHECK(agent.enabled() && agent.status().enabled, "religar: enabled=true");
    CHECK(!store.exists("/gira/link_off"), "religar: flag /gira/link_off apagado");
    net.link = true;
    clock.now += 1000;
    agent.step();
    CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "religar: volta a UNPAIRED");

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
