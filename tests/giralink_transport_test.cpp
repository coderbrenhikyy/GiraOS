// GiraLink L1 — teste do transporte real (H5).
//
// Instancia HttpMailboxTransport contra o servidor HTTP local do roteador
// virtual (Bench + Stack + file_route, porta 80 em 198.51.100.10) e prova
// com bytes reais de resposta:
//   - GET de lista e de arquivo (corpo integro, fim a fim);
//   - parse de Date: (valido, bissexto e invalido), ETag: e Retry-After:;
//   - listagem git/trees (?recursive=1);
//   - 304 (NOT_MODIFIED), 401 e 429;
//   - PUT: o roteador de teste nao serve PUT (400 real) — o limite fica
//     documentado; a semantica 422 create-vs-update e coberta pelo fake
//     em giralink_mailbox_test.cpp (o defeito F1 original);
//   - cancel() e wipe_pat() do transporte.
// Nenhuma rede real, nenhum segredo (o PAT usado e um valor falso).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../arch/host/hal_host.hpp"
#include "../arch/host/vnet_sim.hpp"
#include "../net/net.hpp"
#include "../net/giralink/http_transport.hpp"
#include "../net/giralink/mailbox_client.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[256u << 20];

uint64_t net_clock() { return host_now_us(); }

void net_run(net::Stack& s, uint64_t us, uint64_t step = 200) {
    uint64_t end = host_now_us() + us;
    while (host_now_us() < end) { host_advance_us(step); s.poll(host_now_us()); }
}
template <typename F>
bool net_until(net::Stack& s, F cond, uint64_t max_us, uint64_t step = 200) {
    uint64_t end = host_now_us() + max_us;
    while (!cond()) {
        if (host_now_us() >= end) return false;
        host_advance_us(step);
        s.poll(host_now_us());
    }
    return true;
}

// --- servidor HTTP local (file_route do roteador virtual) -----------------
static const char JOBS_JSON[] =
    "[{\"name\":\"000001-job-ping0001.json\",\"type\":\"file\",\"sha\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"},"
    "{\"name\":\"000002-job-ping0002.json\",\"type\":\"file\",\"sha\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\"}]";
static const char JOB_JSON[] =
    "{\"args\":{},\"device_id\":\"gira-5558-01\",\"id\":\"job-ping0001\",\"op\":\"ping\",\"seq\":1,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"8189bcbfa4dea83cfc2edea571fbb2b587e0e7a096c7763095bf2f7faedc9ed8\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char TREE_JSON[] =
    "{\"tree\":["
    "{\"path\":\"gira-link/devices/gira-5558-01/jobs/000001-job-ping0001.json\",\"type\":\"blob\",\"sha\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"},"
    "{\"path\":\"gira-link/devices/gira-5558-01/jobs/000002-job-ping0002.json\",\"type\":\"blob\",\"sha\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\"}]}";
static const char BASE[] = "/repos/coderbrenhikyy/gira-link-test";

struct Files {
    kbuf jobs, job, tree, cached, denied, limited, baddate, leapdate;
    static void raw(kbuf& o, const char* status, const char* headers, const char* body, size_t n) {
        o.clear();
        o.append("HTTP/1.1 ");
        o.append(status);
        o.append("\r\n");
        if (headers) o.append(headers);
        o.append("Content-Length: ");
        o.append_u64(n);
        o.append("\r\nConnection: close\r\n\r\n");
        o.append(body, n);
    }
    void build() {
        raw(jobs, "200 OK", "Date: Tue, 08 Dec 2026 05:00:00 GMT\r\nETag: \"v3\"\r\nContent-Type: application/json\r\n",
            JOBS_JSON, sizeof(JOBS_JSON) - 1);
        raw(job, "200 OK", "Date: Tue, 08 Dec 2026 05:00:00 GMT\r\nContent-Type: application/json\r\n",
            JOB_JSON, sizeof(JOB_JSON) - 1);
        raw(tree, "200 OK", "Date: Tue, 08 Dec 2026 05:00:00 GMT\r\nContent-Type: application/json\r\n",
            TREE_JSON, sizeof(TREE_JSON) - 1);
        raw(cached, "304 Not Modified", "Date: Tue, 08 Dec 2026 05:00:00 GMT\r\nETag: \"v3\"\r\n",
            "", 0);
        raw(denied, "401 Unauthorized", "Date: Tue, 08 Dec 2026 05:00:00 GMT\r\nContent-Type: application/json\r\n",
            "{\"message\":\"Bad credentials\"}", 27);
        raw(limited, "429 Too Many Requests", "Date: Tue, 08 Dec 2026 05:00:00 GMT\r\nRetry-After: 120\r\nContent-Type: application/json\r\n",
            "{\"message\":\"rate limited\"}", 26);
        // Date: invalido (31 de fevereiro): o transporte nao pode aceitar.
        raw(baddate, "200 OK", "Date: Tue, 31 Feb 2026 05:00:00 GMT\r\nContent-Type: text/plain\r\n",
            "ok", 2);
        // Date: valido em ano bissexto: 29 fev 2028 05:00 UTC = 1835413200.
        raw(leapdate, "200 OK", "Date: Wed, 29 Feb 2028 05:00:00 GMT\r\nContent-Type: text/plain\r\n",
            "ok", 2);
    }
    static const uint8_t* route(void* ctx, const char* path, size_t* len) {
        Files& f = *static_cast<Files*>(ctx);
        char full[320];
        kstd::strcpy_safe(full, BASE, sizeof(full));
        const kbuf* r = nullptr;
        char want[320];
        kstd::strcpy_safe(want, full, sizeof(want));
        kstd::strcat_safe(want, "/contents/gira-link/devices/gira-5558-01/jobs", sizeof(want));
        if (kstd::streq(path, want)) r = &f.jobs;
        else {
            kstd::strcpy_safe(want, full, sizeof(want));
            kstd::strcat_safe(want, "/contents/gira-link/devices/gira-5558-01/jobs/000001-job-ping0001.json", sizeof(want));
            if (kstd::streq(path, want)) r = &f.job;
            else {
                kstd::strcpy_safe(want, full, sizeof(want));
                kstd::strcat_safe(want, "/git/trees/main?recursive=1", sizeof(want));
                if (kstd::streq(path, want)) r = &f.tree;
                else {
                    kstd::strcpy_safe(want, full, sizeof(want));
                    kstd::strcat_safe(want, "/contents/gira-link/devices/gira-5558-01/jobs-cached", sizeof(want));
                    if (kstd::streq(path, want)) r = &f.cached;
                    else {
                        kstd::strcpy_safe(want, full, sizeof(want));
                        kstd::strcat_safe(want, "/contents/gira-link/devices/gira-5558-01/denied", sizeof(want));
                        if (kstd::streq(path, want)) r = &f.denied;
                        else {
                            kstd::strcpy_safe(want, full, sizeof(want));
                            kstd::strcat_safe(want, "/contents/gira-link/devices/gira-5558-01/limited", sizeof(want));
                            if (kstd::streq(path, want)) r = &f.limited;
                            else {
                                kstd::strcpy_safe(want, full, sizeof(want));
                                kstd::strcat_safe(want, "/contents/gira-link/devices/gira-5558-01/baddate", sizeof(want));
                                if (kstd::streq(path, want)) r = &f.baddate;
                                else {
                                    kstd::strcpy_safe(want, full, sizeof(want));
                                    kstd::strcat_safe(want, "/contents/gira-link/devices/gira-5558-01/leapdate", sizeof(want));
                                    if (kstd::streq(path, want)) r = &f.leapdate;
                                }
                            }
                        }
                    }
                }
            }
        }
        if (!r) return nullptr;
        *len = r->size;
        return reinterpret_cast<const uint8_t*>(r->data);
    }
};

// Espera o transporte terminar (uma bomba por iteracao do relogio virtual).
static bool drive_transport(net::Stack& s, giralink::HttpMailboxTransport& t, uint64_t max_us = 20000000) {
    return net_until(s, [&] { t.poll(); return t.done(); }, max_us, 250);
}

// Espera uma operacao do MailboxClient sair de IN_PROGRESS.
template <typename F>
static giralink::OpResult drive_op(net::Stack& s, giralink::HttpMailboxTransport& t, F poll_fn) {
    giralink::OpResult r = giralink::OpResult::IN_PROGRESS;
    net_until(s, [&] { t.poll(); r = poll_fn(); return r != giralink::OpResult::IN_PROGRESS; }, 20000000, 250);
    return r;
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    static vnet::Bench B;
    static net::Stack S;
    static Files F;
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x07};
    vnet::Router& R = B.dev.router;
    CHECK(B.init(&net_clock, mac), "H5: Bench (virtio-net + roteador virtual)");
    S.attach(&B.nic);
    CHECK(net_until(S, [&] { return S.up(); }, 200000), "H5: DHCP configura o IP");
    F.build();
    R.file_route = &Files::route;
    R.file_route_ctx = &F;

    giralink::HttpMailboxTransport T(S, "coderbrenhikyy", "gira-link-test");
    T.set_test_base("http://198.51.100.10");
    giralink::MailboxClient mc(&T, "gira-5558-01");

    // ---- 1. GET de lista: corpo, ETag e Date: com bytes reais ------------
    {
        char names[8][64];
        size_t count = 0;
        char etag[128] = "";
        CHECK(mc.begin_list("jobs", ""), "H5-lista: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_list(names, 8, count, etag, sizeof(etag)); });
        CHECK(r == giralink::OpResult::OK, "H5-lista: 200 OK real");
        CHECK(count == 2 && kstd::streq(names[0], "000001-job-ping0001.json") &&
              kstd::streq(names[1], "000002-job-ping0002.json"),
              "H5-lista: 2 nomes da lista real");
        CHECK(kstd::streq(etag, "\"v3\""), "H5-etag: ETag \"v3\" parseado da resposta real");
        CHECK(T.last_date_epoch() == 1796706000, "H5-date: Date: 08 Dec 2026 05:00 UTC -> 1796706000");
        CHECK(mc.last_status() == 200, "H5-lista: status 200 registrado");
    }
    // ---- 2. GET de arquivo: corpo integro --------------------------------
    {
        char body[8192];
        size_t len = 0;
        CHECK(mc.begin_download("jobs/000001-job-ping0001.json"), "H5-arquivo: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_download(body, sizeof(body), len); });
        CHECK(r == giralink::OpResult::OK, "H5-arquivo: 200 OK real");
        CHECK(len == sizeof(JOB_JSON) - 1 && memcmp(body, JOB_JSON, len) == 0,
              "H5-arquivo: corpo do job byte a byte igual ao servido");
        CHECK(T.last_date_epoch() == 1796706000, "H5-arquivo: Date: mantido apos 2o GET");
    }
    // ---- 3. Lista por git/trees -------------------------------------------
    {
        char names[8][64];
        size_t count = 0;
        char etag[128] = "";
        CHECK(mc.begin_list_tree("jobs", ""), "H5-arvore: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_list_tree(names, nullptr, 8, count, etag, sizeof(etag)); });
        CHECK(r == giralink::OpResult::OK, "H5-arvore: 200 OK real (?recursive=1)");
        CHECK(count == 2 && kstd::streq(names[0], "000001-job-ping0001.json") &&
              kstd::streq(names[1], "000002-job-ping0002.json"),
              "H5-arvore: 2 nomes extraidos do JSON da arvore real");
    }
    // ---- 4. 304 ------------------------------------------------------------
    {
        char names[8][64];
        size_t count = 0;
        char etag[128] = "";
        CHECK(mc.begin_list("jobs-cached", "\"v3\""), "H5-304: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_list(names, 8, count, etag, sizeof(etag)); });
        CHECK(r == giralink::OpResult::NOT_MODIFIED, "H5-304: 304 real -> NOT_MODIFIED");
        CHECK(mc.last_status() == 304, "H5-304: status 304 registrado");
    }
    // ---- 5. 401 ------------------------------------------------------------
    {
        char names[8][64];
        size_t count = 0;
        char etag[128] = "";
        CHECK(mc.begin_list("denied", ""), "H5-401: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_list(names, 8, count, etag, sizeof(etag)); });
        CHECK(r == giralink::OpResult::ERR_API && mc.last_status() == 401,
              "H5-401: 401 real -> ERR_API com status 401");
    }
    // ---- 6. 429 + Retry-After ----------------------------------------------
    {
        char names[8][64];
        size_t count = 0;
        char etag[128] = "";
        CHECK(mc.begin_list("limited", ""), "H5-429: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_list(names, 8, count, etag, sizeof(etag)); });
        CHECK(r == giralink::OpResult::ERR_API && mc.last_status() == 429,
              "H5-429: 429 real -> ERR_API com status 429");
        CHECK(mc.last_retry_after_s() == 120, "H5-retry-after: Retry-After: 120 parseado da resposta real");
    }
    // ---- 7. Date: invalido nao contamina o relogio -------------------------
    {
        char body[256];
        size_t len = 0;
        CHECK(mc.begin_download("baddate"), "H5-baddate: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_download(body, sizeof(body), len); });
        CHECK(r == giralink::OpResult::OK && len == 2 && memcmp(body, "ok", 2) == 0,
              "H5-baddate: 200 OK com corpo ok");
        CHECK(T.last_date_epoch() == 1796706000,
              "H5-baddate: Date: 31 fev recusado, epoch anterior mantido (nao vira lixo)");
    }
    // ---- 8. Date: bissexto --------------------------------------------------
    {
        char body[256];
        size_t len = 0;
        CHECK(mc.begin_download("leapdate"), "H5-leapdate: begin ok");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_download(body, sizeof(body), len); });
        CHECK(r == giralink::OpResult::OK, "H5-leapdate: 200 OK real");
        CHECK(T.last_date_epoch() == 1835413200, "H5-leapdate: 29 fev 2028 05:00 UTC -> 1835413200");
    }
    // ---- 9. PUT: o roteador de teste nao serve PUT (400 real) ---------------
    {
        const char put[] = "{\"content\":\"QUJD\",\"message\":\"GiraLink: teste\"}";
        CHECK(T.start_put("heartbeat.json", put, sizeof(put) - 1), "H5-put: begin ok");
        CHECK(drive_transport(S, T), "H5-put: requisicao terminou");
        char body[1024];
        size_t len = 0;
        char etag[128] = "", ra[32] = "";
        int st = T.finish(body, sizeof(body), len, etag, sizeof(etag), ra, sizeof(ra));
        CHECK(st == 400, "H5-put: PUT real volta 400 (roteador de teste nao serve PUT; o 422 e coberto pelo fake)");
    }
    // ---- 10. cancel() + reuso ------------------------------------------------
    {
        CHECK(mc.begin_list("jobs", ""), "H5-cancel: begin ok");
        T.cancel();
        CHECK(!T.busy() && T.done(), "H5-cancel: cancelado fica !busy && done");
        char names[8][64];
        size_t count = 0;
        char etag[128] = "";
        CHECK(mc.begin_list("jobs", ""), "H5-cancel: transporte reutilizavel apos cancel");
        giralink::OpResult r = drive_op(S, T, [&] { return mc.poll_list(names, 8, count, etag, sizeof(etag)); });
        CHECK(r == giralink::OpResult::OK && count == 2, "H5-cancel: GET seguinte funciona");
    }
    // ---- 11. PAT: set/wipe (valor falso, nunca um segredo real) --------------
    {
        T.set_pat("test-pat-000", 12);
        CHECK(T.has_pat(), "H5-pat: set_pat marca has_pat");
        T.wipe_pat();
        CHECK(!T.has_pat(), "H5-pat: wipe_pat apaga o PAT da RAM");
    }

    R.file_route = nullptr;
    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
