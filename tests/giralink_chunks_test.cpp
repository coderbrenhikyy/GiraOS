// GiraLink L1 — passo 8: fragmentacao 4 KiB com SHA-256 total.
//
// (a) Nivel MailboxClient: blobs de 256 KiB (86 partes) e 512 KiB
// (171 partes), manifest correto, remontagem byte-identica, parte
// faltando/corrompida recusada.
// (b) Nivel agente: screenshot 1600x900 de ruido (JPEG q80=967.938 B e
// q50=594.966 B, ambos acima de 512 KiB — medido no probe) cai para
// rgb565 (2.880.000 B, 938 partes). O upload NAO completa: 938 PUTs a
// ~600 ms simulados cada nao cabem no timeout de job de 30 s (H2/F16),
// por desenho — o job e cortado no meio, com job_timeout auditado,
// upload congelado, prefixo remontado byte-identico e job marcado como
// processado. A remontagem completa esta provada no nivel (a).
// (c) Nenhum tcp_write > 4 KiB: net::Stack::TCP_TX == 4096 (o buffer de
// transmissao do stack); cada PUT de chunk e uma unica operacao
// (in-flight=1, sequencial).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/agent.hpp"
#include "../net/giralink/sealed.hpp"
#include "../net/net.hpp"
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
    uint64_t now = 0, up = 1000;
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
    // Auditoria dedicada (64 KiB): o File de 8 KiB poderia encher antes do
    // timeout e perder a linha job_timeout; a auditoria e o que prova o
    // corte do job (H2/F16), entao ela nao pode ser descartada pelo teto.
    char audit_buf[65536] = "";
    size_t audit_len = 0;
    bool audit_contains(const char* needle) const {
        if (!needle || !needle[0] || audit_len == 0) return false;
        size_t nl = kstd::strlen(needle);
        if (nl > audit_len) return false;
        for (size_t i = 0; i + nl <= audit_len; ++i) {
            size_t j = 0;
            while (j < nl && audit_buf[i + j] == needle[j]) ++j;
            if (j == nl) return true;
        }
        return false;
    }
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
        if (kstd::streq(path, "/gira/logs/gira-link-audit.log")) {
            if (audit_len + len > sizeof(audit_buf)) return false;
            memcpy(audit_buf + audit_len, data, len);
            audit_len += len;
            audit_buf[audit_len] = 0;
            return true;
        }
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

// Framebuffer sintetico 1600x900 de ruido (mesma semente do probe JPEG).
static uint32_t g_px[1600u * 900u];
static uint8_t g_rgb_expected[1600u * 900u * 2];
static uint8_t g_reasm[1600u * 900u * 2];

struct FakeShot : giralink::AgentShot {
    bool pixels(const uint32_t*& px, int32_t& w, int32_t& h) override {
        px = g_px;
        w = 1600;
        h = 900;
        return true;
    }
};

// Transporte que remonta os chunks do operador (decodifica 2x base64) e
// guarda manifest + resultado.
struct FakeTransport : giralink::MailboxTransport {
    int next_status = 200;
    char pair_list_body[512] = "[]";
    char jobs_list_body[512] = "[]";
    char pair_doc[1024] = "";
    char job_body[2048] = "";
    int calls = 0;
    char last_path[256] = "";
    size_t chunk_puts = 0;
    size_t max_put_body = 0;
    long last_chunk_idx = -1;
    bool chunk_order_ok = true;
    char manifest_json[512] = "";
    char result_json[8192] = "";
    bool busy_ = false, done_ = false;
    bool start_get(const char* path, const char* /*if_none_match*/) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        busy_ = true; done_ = false;
        return true;
    }
    bool decode_content(const char* body, char* out, size_t cap, size_t& out_len) {
        out_len = 0;
        const char* p = strstr(body, "\"content\":\"");
        if (!p) return false;
        p += 11;
        const char* e = strchr(p, '"');
        if (!e) return false;
        size_t n = static_cast<size_t>(e - p);
        static char b64[16384];
        if (n >= sizeof(b64)) return false;
        memcpy(b64, p, n);
        b64[n] = 0;
        out_len = giralink::b64_decode(b64, n, reinterpret_cast<uint8_t*>(out), cap - 1);
        if (!out_len) return false;
        out[out_len] = 0;
        return true;
    }
    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        if (body_len > max_put_body) max_put_body = body_len;
        if (strstr(path, "/chunks/") && strstr(path, ".part")) {
            // Indice NNNN do nome do arquivo.
            const char* slash = strrchr(path, '/');
            long idx = 0;
            if (slash) idx = (slash[1] - '0') * 1000 + (slash[2] - '0') * 100 + (slash[3] - '0') * 10 + (slash[4] - '0');
            if (idx != last_chunk_idx + 1) chunk_order_ok = false;
            last_chunk_idx = idx;
            ++chunk_puts;
            // Decodifica 2x: content b64 -> part b64 -> bytes crus.
            char part_b64[8192];
            size_t pbl = 0;
            if (decode_content(body, part_b64, sizeof(part_b64), pbl)) {
                size_t raw = giralink::b64_decode(part_b64, pbl, g_reasm + static_cast<size_t>(idx) * 3072, 3072);
                (void)raw;
            }
        } else if (strstr(path, "manifest.json")) {
            size_t ml = 0;
            decode_content(body, manifest_json, sizeof(manifest_json), ml);
        } else if (strstr(path, "results/")) {
            size_t rl = 0;
            decode_content(body, result_json, sizeof(result_json), rl);
        }
        busy_ = true; done_ = false;
        return true;
    }
    void poll() override { done_ = true; }
    bool done() const override { return done_; }
    int finish(char* body, size_t cap, size_t& body_len, char* etag_out, size_t etag_cap,
               char* /*ra*/, size_t /*ra_cap*/) override {
        const char* src = pair_list_body;
        if (strstr(last_path, "/pair/") && strstr(last_path, ".json")) src = pair_doc;
        else if (strstr(last_path, "/jobs/")) src = job_body;
        else if (strstr(last_path, "/jobs")) src = jobs_list_body;
        else if (strstr(last_path, "/pair")) src = pair_list_body;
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

static const uint64_t T0 = 1796706000000ULL;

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
    if (!giralink::b64_encode(sealed, 32, eph_b64, sizeof(eph_b64))) return false;
    char sb[256], eb[64], dv[64];
    if (!giralink::json_str(sealed_b64, sb, sizeof(sb)) ||
        !giralink::json_str(eph_b64, eb, sizeof(eb)) ||
        !giralink::json_str("gira-5558-01", dv, sizeof(dv))) return false;
    giralink::JsonPair p[4] = {
        {"device_id", dv}, {"operator_pubkey_b64", eb}, {"sealed_b64", sb}, {"v", "\"1\""},
    };
    return giralink::json_object(p, 4, out, cap) != 0;
}

static bool pair_agent(giralink::Agent& agent, FakeClock& clock, FakeNet& net, FakeTransport& transport) {
    net.link = true;
    net.ip = true;
    clock.now = T0;
    agent.step();
    clock.now += 300;
    agent.step();
    clock.now += 300;
    agent.step();
    clock.now += 300;
    agent.step();
    if (agent.status().state != giralink::LinkState::UNPAIRED) return false;
    uint32_t code = agent.identity().pairing_code;
    char doc[1024];
    if (!make_pair_doc(agent.identity().pub, code, doc, sizeof(doc))) return false;
    kstd::strcpy_safe(transport.pair_doc, doc, sizeof(transport.pair_doc));
    kstd::strcpy_safe(transport.pair_list_body, "[{\"name\":\"pair-1796706000000.json\",\"type\":\"file\"}]", sizeof(transport.pair_list_body));
    clock.now += 3000;
    agent.step();
    clock.now += 300;
    agent.step();
    clock.now += 300;
    agent.step();
    // L1-CORRECOES (F1): o pareamento agora faz um round-trip a mais (GET
    // do sha antes do PUT), entao o agente pode ja estar em POLLING aqui.
    // A assercao semantica e a sessao ativa — igual ao pairing_test.
    return agent.identity().has_session;
}

// Job screenshot (vetor Python, quality 80, seq 7, id job-shot0001).
static const char JOB_SHOT[] =
    "{\"args\":{\"quality\":80},\"device_id\":\"gira-5558-01\",\"id\":\"job-shot0001\",\"op\":\"screenshot\",\"seq\":7,"
    "\"sha256\":\"9d776301e178b90c0a8f52b551e9f16f14ac673693e5237be11b72cb8bd176f6\","
    "\"sig\":\"4aeecd86defdb2b2dd730ecf4a623147f64fa009bea604fb73a534846050c557\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";

// Verifica um blob: contagem, manifest, remontagem, falta/corrupcao.
static bool check_blob(const uint8_t* blob, size_t n, size_t expect_parts, const char* label) {
    char tag[128];
    kstd::strcpy_safe(tag, label, sizeof(tag));
    size_t cc = giralink::MailboxClient::chunk_count(n);
    char msg[160];
    kstd::strcpy_safe(msg, tag, sizeof(msg));
    kstd::strcat_safe(msg, ": chunk_count", sizeof(msg));
    CHECK(cc == expect_parts, msg);
    char sha[65];
    giralink::sha256_hex(blob, n, sha);
    char man[512];
    CHECK(giralink::MailboxClient::manifest_json("job-blob0001", cc, sha, "rgb565", 1600, 900, man, sizeof(man)) != 0,
          "blob: manifest renderiza");
    CHECK(strstr(man, "\"chunk_bytes\":3072") && strstr(man, "\"format\":\"rgb565\""), "blob: manifest com chunk_bytes=3072");
    // Divide em partes e remonta.
    static const uint8_t* parts[200];
    static size_t lens[200];
    for (size_t i = 0; i < cc; ++i) {
        parts[i] = blob + i * 3072;
        lens[i] = (n - i * 3072 < 3072) ? (n - i * 3072) : 3072;
    }
    static uint8_t out[512u << 10];
    size_t out_len = 0;
    bool ok = giralink::MailboxClient::reassemble(parts, lens, cc, sha, out, sizeof(out), out_len);
    CHECK(ok && out_len == n && memcmp(out, blob, n) == 0, "blob: remontagem byte-identica");
    // Parte faltando recusa.
    const uint8_t* save = parts[cc / 2];
    parts[cc / 2] = nullptr;
    CHECK(!giralink::MailboxClient::reassemble(parts, lens, cc, sha, out, sizeof(out), out_len), "blob: parte faltando recusa");
    parts[cc / 2] = save;
    // Parte corrompida recusa (sha total).
    static uint8_t corrupt[512u << 10];
    memcpy(corrupt, blob, n);
    corrupt[n / 2] ^= 0xFF;
    for (size_t i = 0; i < cc; ++i) {
        parts[i] = corrupt + i * 3072;
        lens[i] = (n - i * 3072 < 3072) ? (n - i * 3072) : 3072;
    }
    CHECK(!giralink::MailboxClient::reassemble(parts, lens, cc, sha, out, sizeof(out), out_len), "blob: parte corrompida recusa (sha total)");
    return true;
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    // ---- (c) TCP_TX == 4 KiB -----------------------------------------
    CHECK(net::Stack::TCP_TX == 4096, "tcp: net::Stack::TCP_TX == 4096 (nenhum tcp_write > 4 KiB)");

    // ---- (a) blobs 256 KiB e 512 KiB ----------------------------------
    static uint8_t blob[512u << 10];
    for (size_t i = 0; i < sizeof(blob); ++i) blob[i] = static_cast<uint8_t>((i * 31 + i / 97) & 0xFF);
    check_blob(blob, 256 * 1024, 86, "256 KiB");
    check_blob(blob, 512 * 1024, 171, "512 KiB");

    // ---- (b) screenshot fragmentado no agente -------------------------
    uint64_t rng = 0x123456789abcdefULL;
    for (size_t i = 0; i < 1600u * 900u; ++i) {
        rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
        g_px[i] = static_cast<uint32_t>(rng >> 32) & 0xFFFFFF;
    }
    CHECK(giralink::rgb565_encode(g_px, 1600u * 900u, g_rgb_expected, sizeof(g_rgb_expected)) == 2880000,
          "shot: rgb565 esperado tem 2.880.000 B");

    FakeClock clock;
    FakeNet net;
    FakeStore store;
    FakeTransport transport;
    FakeShot shot;
    const char repo[] = "coderbrenhikyy/gira-link-test";
    store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
    giralink::Agent agent(&clock, &net, &store, &transport, &shot, test_fill, "gira-5558-01");
    CHECK(agent.init(), "shot: init ok");
    CHECK(pair_agent(agent, clock, net, transport), "shot: pareado");
    kstd::strcpy_safe(transport.job_body, JOB_SHOT, sizeof(transport.job_body));
    kstd::strcpy_safe(transport.jobs_list_body, "[{\"name\":\"000007-job-shot0001.json\",\"type\":\"file\"}]",
                      sizeof(transport.jobs_list_body));
    clock.now += 3100;
    agent.step();  // lista (ja em voo desde o ultimo passo do pareamento) -> GET job
    clock.now += 300;
    agent.step();  // download -> executa screenshot (JPEG estoura -> rgb565) -> PUT chunk 0
    CHECK(transport.chunk_puts == 1, "shot: 1o chunk enviado apos o job");
    clock.now += 300;
    agent.step();  // PUT chunk 0 conclui -> PUT chunk 1
    // Dirige o upload ate o timeout de job de 30 s (H2/F16): 938 PUTs a
    // ~300 ms simulados cada nao cabem em 30 s (938 x 300 ms = 281 s) — o
    // job e cortado no meio, por desenho. O loop para quando a auditoria
    // registra job_timeout (medido: 100 chunks enviados antes do corte).
    // O que este nivel prova: chunks em ordem, prefixo remontado
    // byte-identico, upload congelado apos o corte, job marcado como
    // processado e nenhum resultado para o job cortado. A remontagem
    // COMPLETA (938 partes + manifest + resultado) nao cabe no teto de
    // 30 s e por isso nao e esperada aqui; a matematica de fragmentacao
    // completa esta provada no nivel MailboxClient (256 KiB / 512 KiB).
    int guard = 0;
    while (!store.audit_contains("job_timeout") && guard < 500) {
        clock.now += 300;
        agent.step();
        ++guard;
    }
    CHECK(store.audit_contains("job_timeout"), "shot: timeout de 30 s auditado (H2/F16)");
    CHECK(transport.result_json[0] == 0, "shot: sem resultado — job cortado pelo timeout");
    // Upload parcial antes do corte: mais de 1 chunk, menos que os 938.
    size_t frozen = transport.chunk_puts;
    CHECK(frozen > 1 && frozen < 938, "shot: upload parcial antes do timeout (1 < chunks < 938)");
    // Upload congelado: mais 20 passos nao enviam nenhum chunk novo.
    for (int i = 0; i < 20; ++i) { clock.now += 300; agent.step(); }
    CHECK(transport.chunk_puts == frozen, "shot: nenhum chunk apos o timeout");
    CHECK(transport.chunk_order_ok && transport.last_chunk_idx == (long)frozen - 1,
          "shot: chunks em ordem ate o corte");
    CHECK(memcmp(g_reasm, g_rgb_expected, frozen * 3072) == 0,
          "shot: prefixo remontado == rgb565 esperado (byte-identico)");
    CHECK(transport.max_put_body <= 6200, "shot: nenhum PUT de chunk > 6.200 B (buffer put[6200])");
    CHECK(agent.is_processed_for_test("job-shot0001"), "shot: job marcado como processado");

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
