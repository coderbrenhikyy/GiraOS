// GiraLink L1 — passo 10: pilula de status + kill switch no Goose.
//
// pill_text() em todos os estados (tempos relativos, nunca hora
// absoluta), link_state_str, transicoes do kill switch no agente
// (OFF + flag, religar por toque local) e a existencia de
// Hit::STATUS_GIRALINK (o clique na pilula).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/agent.hpp"
#include "../net/giralink/status.hpp"
#include "../ui/widgets.hpp"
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
    bool start_get(const char* /*path*/, const char* /*if_none_match*/) override { return false; }
    bool start_put(const char* /*path*/, const char* /*body*/, size_t /*body_len*/) override { return false; }
    void poll() override {}
    bool done() const override { return true; }
    int finish(char* /*body*/, size_t /*cap*/, size_t& body_len, char* /*etag_out*/, size_t /*etag_cap*/,
               char* /*ra*/, size_t /*ra_cap*/) override { body_len = 0; return -1; }
    bool busy() const override { return false; }
};

static const uint64_t T0 = 1796706000000ULL;  // 2026-12-08 05:00:00 UTC, em ms

static void pill(const giralink::AgentStatus& st, uint64_t now, char* out, size_t cap) {
    giralink::pill_text(st, now, out, cap);
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));
    char out[256];

    // ---- link_state_str: todos os estados ------------------------------
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::OFF), "desligado"), "str: OFF");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::NO_NET), "sem rede"), "str: NO_NET");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::NO_DHCP), "sem rede (sem DHCP)"), "str: NO_DHCP");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::UNPAIRED), "aguardando pareamento"), "str: UNPAIRED");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::PAIRED), "pareado"), "str: PAIRED");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::POLLING), "conectado"), "str: POLLING");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::BACKOFF), "sem rede"), "str: BACKOFF");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::SESSION_EXPIRED), "sessao expirada"), "str: SESSION_EXPIRED");
    CHECK(kstd::streq(giralink::link_state_str(giralink::LinkState::DENIED), "acesso negado"), "str: DENIED");

    // ---- pill_text por estado -------------------------------------------
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::OFF;
        st.enabled = false;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: desligado"), "pill: OFF = \"GiraLink: desligado\"");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::NO_NET;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: sem rede"), "pill: NO_NET");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::NO_DHCP;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: sem rede (sem DHCP)"), "pill: NO_DHCP");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::UNPAIRED;
        st.code_active = true;
        st.pairing_code = 482913;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: aguardando pareamento - codigo 482 913"), "pill: UNPAIRED com codigo \"482 913\"");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::UNPAIRED;
        st.code_active = false;
        st.pairing_code = 482913;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: aguardando pareamento"), "pill: UNPAIRED sem codigo ativo nao mostra o codigo");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::PAIRED;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: pareado"), "pill: PAIRED");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::POLLING;
        st.last_sync_ms = T0 - 3000;
        st.session_expires_ms = T0 + (7ULL * 60 + 58) * 60000;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: conectado - ultima sync ha 3 s - sessao expira em 7 h 58 min"),
              "pill: POLLING com sync ha 3 s e sessao em 7 h 58 min");
        // Nunca hora absoluta nem epoch em claro.
        CHECK(strstr(out, "05:00") == nullptr && strstr(out, "1796706") == nullptr,
              "pill: sem hora absoluta nem epoch");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::POLLING;
        st.last_sync_ms = T0 - 45000;
        st.session_expires_ms = T0 + 45 * 60000;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: conectado - ultima sync ha 45 s - sessao expira em 45 min"),
              "pill: POLLING com sessao < 1 h (\"45 min\", sem \"h\")");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::BACKOFF;
        st.backoff_wait_s = 8;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: sem rede - tentando de novo em 8 s"), "pill: BACKOFF com espera de 8 s");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::SESSION_EXPIRED;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: sessao expirada"), "pill: SESSION_EXPIRED");
    }
    {
        giralink::AgentStatus st;
        st.state = giralink::LinkState::DENIED;
        pill(st, T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: acesso negado"), "pill: DENIED");
    }
    {
        // A pilula nunca expoe o device_id nem segredos (o status nao os tem).
        giralink::AgentStatus st;
        st.state = giralink::LinkState::POLLING;
        kstd::strcpy_safe(st.device_id, "gira-5558-01", sizeof(st.device_id));
        st.last_sync_ms = T0 - 1000;
        pill(st, T0, out, sizeof(out));
        CHECK(strstr(out, "gira-5558-01") == nullptr, "pill: device_id nao aparece na pilula");
    }

    // ---- Hit::STATUS_GIRALINK existe e e distinto -----------------------
    CHECK(Hit::STATUS_GIRALINK != Hit::STATUS_NET && Hit::STATUS_GIRALINK != Hit::STATUS_CLOCK &&
          Hit::STATUS_GIRALINK != Hit::NONE,
          "hit: STATUS_GIRALINK existe e e distinto (clique na pilula)");

    // ---- Kill switch no agente (transicoes de estado) --------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        const char repo[] = "coderbrenhikyy/gira-link-test";
        store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");
        CHECK(agent.init(), "kill: init ok");
        CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "kill: comeca UNPAIRED");
        CHECK(agent.status().enabled, "kill: enabled=true no inicio");
        agent.kill_switch();
        CHECK(agent.status().state == giralink::LinkState::OFF, "kill: estado OFF apos kill_switch");
        CHECK(!agent.status().enabled && !agent.enabled(), "kill: enabled=false apos kill_switch");
        CHECK(store.exists("/gira/link_off"), "kill: flag /gira/link_off persistido");
        pill(agent.status(), T0, out, sizeof(out));
        CHECK(kstd::streq(out, "GiraLink: desligado"), "kill: pilula mostra desligado apos kill");
        clock.now = T0;
        agent.step();
        CHECK(agent.status().state == giralink::LinkState::OFF, "kill: step() com agente morto fica OFF");
        // Religar so por toque local: flag apagado, volta a UNPAIRED.
        agent.set_enabled(true);
        CHECK(agent.status().enabled && agent.enabled(), "religar: enabled=true");
        CHECK(!store.exists("/gira/link_off"), "religar: flag apagado");
        CHECK(agent.status().state == giralink::LinkState::UNPAIRED, "religar: volta a UNPAIRED");
        pill(agent.status(), T0, out, sizeof(out));
        CHECK(strstr(out, "aguardando pareamento") != nullptr, "religar: pilula volta a aguardando pareamento");
    }

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
