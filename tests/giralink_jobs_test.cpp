// GiraLink L1 — passo 6: jobs ping/status/log.read com whitelist,
// sha256+sig verificados antes de executar, idempotencia por id,
// in-flight=1, timeout 30 s. file.patch RECUSADO (op_denied).
//
// Os vetores de job sao gerados pelo lado Python (l1_sealedbox.py,
// make_job corrigido para v="gira-link/1.0") com a session_key fixa
// 0x21..0x40 — a mesma que o pareamento entrega aqui. A assinatura do
// resultado do ping e conferida contra o valor Python (rsig). A parte B
// e dirigida por step(): lista fora de ordem (seq 2 antes do 1) e
// duplicata sao tratadas (ordena por seq, ignora id ja processado e
// seq <= last_seq_).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../kernel/json.hpp"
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
    uint64_t now = 0, up = 1000;  // uptime 1 s (fixo: o rsig do ping depende dele)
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
};

struct FakeTransport : giralink::MailboxTransport {
    int next_status = 200;
    char pair_list_body[512] = "[]";
    char jobs_list_body[512] = "[]";
    char pair_doc[1024] = "";
    struct JobDoc { char name[64]; char body[1024]; };
    JobDoc job_docs[8];
    size_t n_job_docs = 0;
    int calls = 0;
    char last_path[256] = "";
    char last_put_path[256] = "";
    char last_put_body[8192] = "";
    char result_put_path[256] = "";
    char result_put_body[8192] = "";
    char downloads[8][128];
    size_t n_downloads = 0;
    bool busy_ = false, done_ = false;
    bool start_get(const char* path, const char* /*if_none_match*/) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        if (strstr(path, "/jobs/") || strstr(path, "/pair/")) {
            if (n_downloads < 8) kstd::strcpy_safe(downloads[n_downloads++], path, sizeof(downloads[0]));
        }
        busy_ = true; done_ = false;
        return true;
    }
    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        kstd::strcpy_safe(last_put_path, path, sizeof(last_put_path));
        size_t n = body_len < sizeof(last_put_body) - 1 ? body_len : sizeof(last_put_body) - 1;
        memcpy(last_put_body, body, n);
        last_put_body[n] = 0;
        if (strstr(path, "results/")) {
            kstd::strcpy_safe(result_put_path, path, sizeof(result_put_path));
            memcpy(result_put_body, body, n);
            result_put_body[n] = 0;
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
        else if (strstr(last_path, "/jobs/")) {
            src = "";
            for (size_t i = 0; i < n_job_docs; ++i)
                if (strstr(last_path, job_docs[i].name)) { src = job_docs[i].body; break; }
        } else if (strstr(last_path, "/jobs")) src = jobs_list_body;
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

static const uint64_t T0 = 1796706000000ULL;  // 2026-12-08 05:00:00 UTC, em ms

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

// Pareia o agente (session_key 0x21..0x40, a mesma dos vetores Python).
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
    // O pareamento pode completar um passo antes do fim (e o agente ja
    // avanca para POLLING); o que prova o pareamento e a sessao ativa.
    return agent.identity().has_session;
}

// Roda um job cru e devolve o resultado como string (vazia se ignorado).
// Usa o mesmo heap do teste (ja inicializado no main); nunca re-inicia
// o kheap no meio do teste (invalidaria os kbufs do agente).
static bool run_job(giralink::Agent& agent, const char* job, char* out, size_t cap) {
    kbuf result;
    if (!result.reserve(8192)) return false;
    bool ok = agent.process_job_for_test(job, kstd::strlen(job), result);
    if (!ok) { out[0] = 0; return false; }
    size_t n = result.size < cap - 1 ? result.size : cap - 1;
    memcpy(out, result.data, n);
    out[n] = 0;
    return true;
}

// Extrai o "content" base64 do PUT body e decodifica em `out`.
static bool decode_put_content(const char* put_body, char* out, size_t cap) {
    const char* p = strstr(put_body, "\"content\":\"");
    if (!p) return false;
    p += 11;
    const char* e = strchr(p, '"');
    if (!e) return false;
    char b64[8192];
    size_t n = static_cast<size_t>(e - p);
    if (n >= sizeof(b64)) return false;
    memcpy(b64, p, n);
    b64[n] = 0;
    size_t dl = giralink::b64_decode(b64, n, reinterpret_cast<uint8_t*>(out), cap - 1);
    if (!dl) return false;
    out[dl] = 0;
    return true;
}

// Job assinado em C++ (para os casos de regra: o caminho da assinatura
// ja esta provado pelos vetores Python; aqui o alvo e a regra em si).
static bool sign_job_cpp(const uint8_t sk[32], const char* id, const char* seq, const char* op,
                         const char* args_json, char* out, size_t cap) {
    char sha[65];
    giralink::args_sha256_hex(args_json, sha);
    char sig[65];
    giralink::sign_job(sk, "gira-link/1.0", "job", id, seq, "gira-5558-01", op, args_json, sha, sig);
    char id_j[64], op_j[64], sha_j[128], sig_j[128], dv_j[64];
    if (!giralink::json_str(id, id_j, sizeof(id_j)) || !giralink::json_str(op, op_j, sizeof(op_j)) ||
        !giralink::json_str(sha, sha_j, sizeof(sha_j)) || !giralink::json_str(sig, sig_j, sizeof(sig_j)) ||
        !giralink::json_str("gira-5558-01", dv_j, sizeof(dv_j))) return false;
    giralink::JsonPair p[8] = {
        {"args", args_json}, {"device_id", dv_j}, {"id", id_j}, {"op", op_j},
        {"seq", seq}, {"sha256", sha_j}, {"sig", sig_j}, {"type", "\"job\""},
    };
    char tmp[1024];
    if (!giralink::json_object(p, 8, tmp, sizeof(tmp))) return false;
    // Adiciona "v" (json_object ordena; o "v" vai por ultimo na ordem).
    size_t n = kstd::strlen(tmp);
    if (n + 24 >= cap) return false;
    memcpy(out, tmp, n - 1);
    kstd::strcpy_safe(out + n - 1, ",\"v\":\"gira-link/1.0\"}", cap - (n - 1));
    return true;
}

// Vetores Python (l1_sealedbox.py make_job, session 0x21..0x40).
static const char JOB_PING[] =
    "{\"args\":{},\"device_id\":\"gira-5558-01\",\"id\":\"job-ping0001\",\"op\":\"ping\",\"seq\":1,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"8189bcbfa4dea83cfc2edea571fbb2b587e0e7a096c7763095bf2f7faedc9ed8\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_STATUS[] =
    "{\"args\":{},\"device_id\":\"gira-5558-01\",\"id\":\"job-stat0001\",\"op\":\"status\",\"seq\":2,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"7c79d47b3bcad9080fde502d769a8041fcb7d9a1099f1eb3c481bf558c0194fb\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_LOGREAD[] =
    "{\"args\":{\"lines\":50,\"path\":\"/gira/logs/gira-link-audit.log\"},\"device_id\":\"gira-5558-01\",\"id\":\"job-log00001\",\"op\":\"log.read\",\"seq\":3,"
    "\"sha256\":\"176307e84ef5d0dc865414103bb294a246a189ed2e2fc0ab890fa65285d9fec7\","
    "\"sig\":\"e8af6602f8d1d6f2380eae3db90bb080e374957f8cbbae01d90424576247347f\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_PATCH[] =
    "{\"args\":{\"path\":\"/gira/x\",\"sha256\":\"00\"},\"device_id\":\"gira-5558-01\",\"id\":\"job-patch001\",\"op\":\"file.patch\",\"seq\":4,"
    "\"sha256\":\"736a12e2c1ef7a1d712147c4dc2dca4f1abcbe2a1ecf40c70ff2a7aed1396540\","
    "\"sig\":\"d98927d8b7f1182ad5c9bc1613fbb63f035c3b79376b5772a1a3c8c068ac1970\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_REBOOT[] =
    "{\"args\":{},\"device_id\":\"gira-5558-01\",\"id\":\"job-reboot01\",\"op\":\"reboot\",\"seq\":5,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"99e0ca39728894f157df9cc6816feed2308cfb33832a5da7b9aba792c73ce51e\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_SHOT[] =
    "{\"args\":{\"quality\":80},\"device_id\":\"gira-5558-01\",\"id\":\"job-shot0001\",\"op\":\"screenshot\",\"seq\":7,"
    "\"sha256\":\"9d776301e178b90c0a8f52b551e9f16f14ac673693e5237be11b72cb8bd176f6\","
    "\"sig\":\"4aeecd86defdb2b2dd730ecf4a623147f64fa009bea604fb73a534846050c557\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_OUTRO[] =
    "{\"args\":{},\"device_id\":\"gira-9999-99\",\"id\":\"job-outro001\",\"op\":\"ping\",\"seq\":6,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"78c40a56a298fc85c93109fa0cb345be94481e16daa07e921920b0153dff55e7\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_BAD_SHA[] =
    "{\"args\":{\"lines\":51,\"path\":\"/gira/logs/gira-link-audit.log\"},\"device_id\":\"gira-5558-01\",\"id\":\"job-log00001\",\"op\":\"log.read\",\"seq\":3,"
    "\"sha256\":\"176307e84ef5d0dc865414103bb294a246a189ed2e2fc0ab890fa65285d9fec7\","
    "\"sig\":\"e8af6602f8d1d6f2380eae3db90bb080e374957f8cbbae01d90424576247347f\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
static const char JOB_BAD_SIG[] =
    "{\"args\":{},\"device_id\":\"gira-5558-01\",\"id\":\"job-ping0001\",\"op\":\"ping\",\"seq\":1,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"0189bcbfa4dea83cfc2edea571fbb2b587e0e7a096c7763095bf2f7faedc9ed8\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
// rsig do ping com uptime_s=1, calculado pelo lado Python (sign_result).
static const char PING_RSIG[] = "29e34105ecd67505c761c7c14440be050b74da57cfbc4c95cffbcfcd3632bce4";

int main() {
    kheap().init(g_arena, sizeof(g_arena));
    uint8_t sk[32];
    for (int i = 0; i < 32; ++i) sk[i] = static_cast<uint8_t>(0x21 + i);

    FakeClock clock;
    FakeNet net;
    FakeStore store;
    FakeTransport transport;
    const char repo[] = "coderbrenhikyy/gira-link-test";
    store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
    giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, "gira-5558-01");
    CHECK(agent.init(), "jobs: init ok");
    CHECK(pair_agent(agent, clock, net, transport), "jobs: pareado (sessao 0x21..0x40)");

    char res[8192];
    // ---- A. ping (vetor Python) --------------------------------------
    CHECK(run_job(agent, JOB_PING, res, sizeof(res)), "ping: processado");
    CHECK(strstr(res, "\"ok\":true") && strstr(res, "\"pong\":true") && strstr(res, "\"uptime_s\":1"),
          "ping: resultado ok com pong + uptime_s=1");
    CHECK(strstr(res, PING_RSIG) != nullptr, "ping: rsig == valor Python (29e34105...)");

    // ---- B. status ----------------------------------------------------
    CHECK(run_job(agent, JOB_STATUS, res, sizeof(res)), "status: processado");
    CHECK(strstr(res, "\"ok\":true") && strstr(res, "\"procs\":3") && strstr(res, "\"ip\":\"192.168.0.42\"") &&
          strstr(res, "\"slot\":\"A\""), "status: procs/ip/slot no resultado");

    // ---- C. log.read (arquivo conhecido, 3 linhas) --------------------
    {
        const char logtxt[] = "linha um do log\nlinha dois do log\nlinha tres do log\n";
        store.write("/gira/logs/gira-link-audit.log", logtxt, sizeof(logtxt) - 1);
    }
    CHECK(run_job(agent, JOB_LOGREAD, res, sizeof(res)), "log.read: processado");
    CHECK(strstr(res, "\"ok\":true") && strstr(res, "linha um do log") && strstr(res, "linha dois do log") &&
          strstr(res, "linha tres do log") && strstr(res, "\"total\":3"),
          "log.read: 3 linhas + total=3");
    // log.read: fora de /gira/logs/ -> op_denied (job assinado em C++).
    {
        char job[1024];
        CHECK(sign_job_cpp(sk, "job-log00002", "8", "log.read", "{\"lines\":10,\"path\":\"/gira/identity.bin\"}", job, sizeof(job)),
              "log.read fora: job montado");
        CHECK(run_job(agent, job, res, sizeof(res)), "log.read fora: processado (recusa)");
        CHECK(strstr(res, "\"ok\":false") && strstr(res, "\"code\":\"op_denied\""), "log.read fora de /gira/logs/ -> op_denied");
    }
    // log.read: ".." no caminho -> op_denied.
    {
        char job[1024];
        CHECK(sign_job_cpp(sk, "job-log00003", "9", "log.read", "{\"lines\":10,\"path\":\"/gira/logs/../identity.bin\"}", job, sizeof(job)),
              "log.read ..: job montado");
        CHECK(run_job(agent, job, res, sizeof(res)), "log.read ..: processado (recusa)");
        CHECK(strstr(res, "\"code\":\"op_denied\""), "log.read com .. -> op_denied");
    }
    // log.read: lines=0 e lines=201 -> bad_args.
    {
        char job[1024];
        CHECK(sign_job_cpp(sk, "job-log00004", "10", "log.read", "{\"lines\":0,\"path\":\"/gira/logs/x.log\"}", job, sizeof(job)),
              "log.read lines=0: job montado");
        CHECK(run_job(agent, job, res, sizeof(res)) && strstr(res, "\"code\":\"bad_args\""), "log.read lines=0 -> bad_args");
        CHECK(sign_job_cpp(sk, "job-log00005", "11", "log.read", "{\"lines\":201,\"path\":\"/gira/logs/x.log\"}", job, sizeof(job)),
              "log.read lines=201: job montado");
        CHECK(run_job(agent, job, res, sizeof(res)) && strstr(res, "\"code\":\"bad_args\""), "log.read lines=201 -> bad_args");
    }
    // log.read: arquivo inexistente -> not_found.
    {
        char job[1024];
        CHECK(sign_job_cpp(sk, "job-log00006", "12", "log.read", "{\"lines\":5,\"path\":\"/gira/logs/nao-existe.log\"}", job, sizeof(job)),
              "log.read ausente: job montado");
        CHECK(run_job(agent, job, res, sizeof(res)) && strstr(res, "\"code\":\"not_found\""), "log.read ausente -> not_found");
    }

    // ---- D. file.patch RECUSADO ---------------------------------------
    CHECK(run_job(agent, JOB_PATCH, res, sizeof(res)), "file.patch: processado (recusa)");
    CHECK(strstr(res, "\"ok\":false") && strstr(res, "\"code\":\"op_denied\"") && strstr(res, "sem A/B"),
          "file.patch -> op_denied (sem A/B nem watchdog)");

    // ---- E. op fora da whitelist --------------------------------------
    CHECK(run_job(agent, JOB_REBOOT, res, sizeof(res)), "reboot: processado (recusa)");
    CHECK(strstr(res, "\"ok\":false") && strstr(res, "\"code\":\"op_denied\""), "reboot (fora da whitelist) -> op_denied");

    // ---- F. sha256 errado ---------------------------------------------
    CHECK(run_job(agent, JOB_BAD_SHA, res, sizeof(res)), "bad sha: processado (recusa)");
    CHECK(strstr(res, "\"ok\":false") && strstr(res, "\"code\":\"bad_checksum\""), "sha256 divergente -> bad_checksum");

    // ---- G. sig errada -------------------------------------------------
    CHECK(run_job(agent, JOB_BAD_SIG, res, sizeof(res)), "bad sig: processado (recusa)");
    CHECK(strstr(res, "\"ok\":false") && strstr(res, "\"code\":\"bad_signature\""), "sig HMAC divergente -> bad_signature");

    // ---- H. job de outro aparelho: ignorado, sem resultado ------------
    CHECK(!run_job(agent, JOB_OUTRO, res, sizeof(res)), "outro aparelho: ignorado (sem resultado)");
    CHECK(res[0] == 0, "outro aparelho: resultado vazio");

    // ---- I. screenshot sem framebuffer -> no_framebuffer ---------------
    CHECK(run_job(agent, JOB_SHOT, res, sizeof(res)), "screenshot sem fb: processado (recusa)");
    CHECK(strstr(res, "\"ok\":false") && strstr(res, "\"code\":\"no_framebuffer\""), "screenshot sem shot_ -> no_framebuffer");

    // ---- I2. screenshot JPEG inline (com framebuffer) -----------------
    // Regressao do aliasing achado pelo passo 11: o image_b64 era escrito
    // em data_.data e o append do JSON sobrescrevia o inicio dele. O
    // base64 de um JPEG comeca com "/9j/" (FF D8 FF); antes do fix vinha
    // com o prefixo do JSON dentro e o resultado saia invalido.
    {
        FakeClock clock2;
        FakeNet net2;
        FakeStore store2;
        FakeTransport transport2;
        struct Shot320 : giralink::AgentShot {
            uint32_t px[320u * 240u];
            Shot320() {
                for (int y = 0; y < 240; ++y)
                    for (int x = 0; x < 320; ++x)
                        px[y * 320 + x] = ((x / 8 + y / 8) & 1) ? 0xFFFFFF : 0x204060;
            }
            bool pixels(const uint32_t*& px, int32_t& w, int32_t& h) override {
                px = this->px;
                w = 320;
                h = 240;
                return true;
            }
        };
        Shot320 shot;
        store2.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);
        giralink::Agent agent2(&clock2, &net2, &store2, &transport2, &shot, test_fill, "gira-5558-01");
        CHECK(agent2.init(), "shot jpeg: init ok");
        CHECK(pair_agent(agent2, clock2, net2, transport2), "shot jpeg: pareado");
        CHECK(run_job(agent2, JOB_SHOT, res, sizeof(res)), "shot jpeg: processado");
        CHECK(strstr(res, "\"ok\":true") && strstr(res, "\"format\":\"jpeg\"") &&
              strstr(res, "\"image_b64\":\"/9j/") != nullptr,
              "shot jpeg: image_b64 comeca com /9j/ (JPEG valido, sem aliasing)");
        // O resultado inteiro parseia como JSON (antes do fix, nao parseava).
        json::Doc doc;
        CHECK(doc.parse(res, kstd::strlen(res)), "shot jpeg: resultado parseia como JSON");
        CHECK(doc.path("data") >= 0 && doc.path("sig") >= 0, "shot jpeg: resultado tem data + sig");
    }

    // ---- J. agent.off --------------------------------------------------
    {
        char job[1024];
        CHECK(sign_job_cpp(sk, "job-off00001", "13", "agent.off", "{}", job, sizeof(job)), "agent.off: job montado");
        CHECK(run_job(agent, job, res, sizeof(res)), "agent.off: processado");
        CHECK(strstr(res, "\"ok\":true") && strstr(res, "\"agent\":\"off\""), "agent.off: resultado ok com agent=off");
    }

    // ---- K. dirigido por step(): ordem + idempotencia ------------------
    // Lista fora de ordem (seq 2 antes do 1): o agente ordena e baixa o 1 primeiro.
    kstd::strcpy_safe(transport.job_docs[0].name, "000001-job-ping0001.json", sizeof(transport.job_docs[0].name));
    kstd::strcpy_safe(transport.job_docs[0].body, JOB_PING, sizeof(transport.job_docs[0].body));
    kstd::strcpy_safe(transport.job_docs[1].name, "000002-job-stat0001.json", sizeof(transport.job_docs[1].name));
    kstd::strcpy_safe(transport.job_docs[1].body, JOB_STATUS, sizeof(transport.job_docs[1].body));
    transport.n_job_docs = 2;
    kstd::strcpy_safe(transport.jobs_list_body,
                      "[{\"name\":\"000002-job-stat0001.json\",\"type\":\"file\"},{\"name\":\"000001-job-ping0001.json\",\"type\":\"file\"}]",
                      sizeof(transport.jobs_list_body));
    transport.n_downloads = 0;
    clock.now += 3100;
    agent.step();  // GET jobs/
    clock.now += 300;
    agent.step();  // lista -> ordena -> GET 000001 (seq 1) primeiro
    CHECK(transport.n_downloads == 1 && strstr(transport.downloads[0], "000001-job-ping0001.json") != nullptr,
          "step: lista fora de ordem -> baixa seq 1 primeiro");
    clock.now += 300;
    agent.step();  // download -> executa ping -> PUT resultado
    CHECK(strstr(transport.last_put_path, "results/000001-job-ping0001.result.json") != nullptr,
          "step: resultado do ping em results/000001-job-ping0001.result.json");
    {
        char decoded[8192];
        CHECK(decode_put_content(transport.result_put_body, decoded, sizeof(decoded)), "step: PUT do resultado decodifica");
        CHECK(strstr(decoded, PING_RSIG) != nullptr, "step: resultado enviado tem rsig Python");
    }
    clock.now += 300;
    agent.step();  // PUT concluido -> marca processado
    CHECK(agent.is_processed_for_test("job-ping0001"), "step: ping marcado como processado");
    CHECK(agent.last_seq() == 1, "step: last_seq=1 apos ping");
    // Lista de novo com o mesmo seq 1 + seq 2: seq 1 ignorado, seq 2 baixado.
    clock.now += 3100;
    agent.step();  // GET jobs/
    clock.now += 300;
    agent.step();  // lista -> pula seq 1 -> GET 000002
    CHECK(transport.n_downloads == 2 && strstr(transport.downloads[1], "000002-job-stat0001.json") != nullptr,
          "step: duplicata seq 1 ignorada, seq 2 baixado");
    clock.now += 300;
    agent.step();  // download -> executa status -> PUT resultado
    clock.now += 300;
    agent.step();  // PUT concluido
    CHECK(agent.is_processed_for_test("job-stat0001"), "step: status marcado como processado");
    CHECK(agent.last_seq() == 2, "step: last_seq=2 apos status");
    // Lista so com seq 1 (antigo): nada baixado (seq <= last_seq_).
    kstd::strcpy_safe(transport.jobs_list_body, "[{\"name\":\"000001-job-ping0001.json\",\"type\":\"file\"}]",
                      sizeof(transport.jobs_list_body));
    size_t dl_before = transport.n_downloads;
    clock.now += 3100;
    agent.step();  // GET jobs/
    clock.now += 300;
    agent.step();  // lista -> seq 1 <= last_seq_ -> nada
    CHECK(transport.n_downloads == dl_before, "step: seq antigo (<= last_seq_) nao e baixado de novo");

    // Nome de job fora do formato (id com 16 chars > limite de 15):
    // nao e baixado e fica registrado na auditoria (achado do passo 11).
    kstd::strcpy_safe(transport.jobs_list_body,
                      "[{\"name\":\"000099-job-log-read0003-too-long.json\",\"type\":\"file\"}]",
                      sizeof(transport.jobs_list_body));
    dl_before = transport.n_downloads;
    clock.now += 3100;
    agent.step();  // GET jobs/
    clock.now += 300;
    agent.step();  // lista -> nome invalido -> nada
    CHECK(transport.n_downloads == dl_before, "step: nome de job invalido nao e baixado");
    {
        char audit_buf[8192];
        size_t audit_len = 0;
        CHECK(store.read("/gira/logs/gira-link-audit.log", audit_buf, sizeof(audit_buf) - 1, audit_len),
              "step: auditoria existe");
        audit_buf[audit_len] = 0;
        CHECK(strstr(audit_buf, "job_name_bad") != nullptr, "step: nome invalido registrado como job_name_bad");
    }

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
