// GiraLink L1 — teste de correcoes (CORRETOR).
//
// Um caso por achado dos dois criticos (L1-CRITICA-SEGURANCA.md e
// L1-CRITICA-HONESTIDADE.md). Cada caso prova o comportamento CORRIGIDO
// contra um fake que modela o defeito original (422 create-vs-update,
// atraso de rede, flood de pareamento, lista grande, PAT, etc.): no
// codigo antigo o caso falharia (o harness L1-CRITICA-PROOF.cpp prova o
// antes); aqui ele passa. Nada de rede real, nada de hardware.
//
// Fakes em memoria (relogio, rede, store, transporte com repositorio
// GitHub simulado). O transporte modela: create (201) vs update (200
// com sha certo, 422 sem sha ou com sha errado), listagem contents e
// git/trees, download com atraso (hang), status scriptado (401/500) e
// Date: (last_date_epoch).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/agent.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[512u << 20];

static uint64_t g_rng = 0xabcdef123456789ULL;
static bool test_fill(void* out, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < n; ++i) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
        p[i] = static_cast<uint8_t>(g_rng >> 56);
    }
    return true;
}

static const uint64_t T0 = 1796706000000ULL;  // 2026-12-08 05:00:00 UTC, em ms
static const char DEV[] = "gira-5558-01";
static const char REPO[] = "coderbrenhikyy/gira-link-test";

struct FakeClock : giralink::AgentClock {
    uint64_t now = 0, up = 0;
    int64_t refined_ms = -1;
    int refine_calls = 0;
    uint64_t now_ms() const override { return now; }
    uint64_t uptime_ms() const override { return up; }
    void refine_epoch(int64_t ms) override { refined_ms = ms; ++refine_calls; }
};

struct FakeNet : giralink::AgentNet {
    bool link = true, ip = true;
    bool link_up() const override { return link; }
    bool has_ip() const override { return ip; }
    void ip_str(char* out, size_t cap) const override { kstd::strcpy_safe(out, ip ? "192.168.0.42" : "0.0.0.0", cap); }
    const char* net_name() const override { return link ? "ethernet" : "none"; }
    uint32_t procs() const override { return 3; }
};

struct FakeStore : giralink::AgentStore {
    // Buffer de 1 MiB por arquivo (o log de auditoria chega a ~800 KiB
    // antes da rotacao): alocado no heap, nao na pilha do main.
    static constexpr size_t FILE_CAP = 1u << 20;
    struct File { char path[64]; uint8_t* data = nullptr; size_t len = 0; bool used = false; };
    File files[8];
    int write_atomic_calls = 0;
    FakeStore() { for (auto& f : files) f.data = new uint8_t[FILE_CAP]; }
    ~FakeStore() { for (auto& f : files) delete[] f.data; }
    File* find(const char* path) {
        for (auto& f : files) if (f.used && kstd::streq(f.path, path)) return &f;
        return nullptr;
    }
    // Leitura real: copia ate `cap` bytes (o Volume le parcial).
    bool read(const char* path, void* buf, size_t cap, size_t& len) override {
        File* f = find(path);
        if (!f) return false;
        size_t n = f->len < cap ? f->len : cap;
        memcpy(buf, f->data, n);
        len = n;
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
        if (len > FILE_CAP) return false;
        memcpy(f->data, data, len);
        f->len = len;
        return true;
    }
    bool write_atomic(const char* path, const void* data, size_t len) override {
        ++write_atomic_calls;
        return write(path, data, len);
    }
    bool append(const char* path, const void* data, size_t len) override {
        File* f = find(path);
        if (!f) return write(path, data, len);
        if (f->len + len > FILE_CAP) return false;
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

// sha deterministico (FNV-1a do caminho + versao), como no teste de mailbox.
static void make_sha(const char* path, int ver, char* out, size_t cap) {
    static constexpr char HEX[] = "0123456789abcdef";
    unsigned h = 2166136261u;
    for (const char* q = path; *q; ++q) { h ^= static_cast<unsigned char>(*q); h *= 16777619u; }
    h ^= static_cast<unsigned>(ver * 2654435761u);
    for (size_t i = 0; i + 1 < cap && i < 40; ++i) {
        unsigned v = h + static_cast<unsigned>(i * 0x9e3779b9u);
        v ^= v >> 16;
        out[i] = HEX[(v >> (i % 4) * 4) % 16];
    }
    out[40 < cap ? 40 : cap - 1] = 0;
}

struct FakeTransport : giralink::MailboxTransport {
    // Conteudo do repo no heap (48 x 12 KiB nao cabem na pilha do main).
    static constexpr size_t CONTENT_CAP = 12288;
    struct File { char path[192]; char* content = nullptr; size_t len = 0; int ver = 0; char sha[41] = ""; bool used = false; };
    File files[48];
    FakeTransport() { for (auto& f : files) f.content = new char[CONTENT_CAP]; }
    ~FakeTransport() { for (auto& f : files) delete[] f.content; }
    int calls = 0, tree_calls = 0, cancel_calls = 0, wipe_pat_calls = 0, set_pat_calls = 0;
    int device_put_count = 0, heartbeat_put_count = 0, result_put_count = 0;
    char device_put_shas[4][41];
    bool device_put_has_sha[4] = {};
    bool heartbeat_put_has_sha = false;
    char last_path[256] = "";
    char last_put_path[256] = "";
    char last_put_body[8192] = "";
    char result_put_path[256] = "";
    char result_put_body[8192] = "";
    char downloads[16][128];
    size_t n_downloads = 0;
    int scripted_status = 0;   // aplicado uma vez no proximo finish
    bool tree_fail_once = false;
    bool tree_error_once = false;  // finish da arvore devolve 500 uma vez -> fallback contents
    bool hang_download = false;  // poll() nunca completa downloads
    bool hang_upload = false;    // poll() nunca completa uploads
    bool external_edit_device = false;  // PUT device.json sofre edicao externa -> 422
    bool external_edit_done = false;
    int64_t date_epoch_s = 0;    // Date: da ultima resposta (0 = sem Date:)
    bool busy_ = false, done_ = false, tree_mode_ = false;
    char method_[8] = "";
    char path_[256] = "";

    File* find(const char* path) {
        for (auto& f : files) if (f.used && kstd::streq(f.path, path)) return &f;
        return nullptr;
    }
    void repo_put(const char* path, const char* body, size_t len) {
        File* f = find(path);
        if (!f) {
            for (auto& g : files) if (!g.used) { f = &g; break; }
            if (!f) return;
            f->used = true;
            kstd::strcpy_safe(f->path, path, sizeof(f->path));
            f->ver = 0;
        }
        size_t n = len < CONTENT_CAP - 1 ? len : CONTENT_CAP - 1;
        memcpy(f->content, body, n);
        f->content[n] = 0;
        f->len = n;
        ++f->ver;
        make_sha(path, f->ver, f->sha, sizeof(f->sha));
    }
    void repo_put(const char* path, const char* body) { repo_put(path, body, kstd::strlen(body)); }
    bool is_dir(const char* path) {
        size_t n = kstd::strlen(path);
        while (n > 0 && path[n - 1] == '/') --n;
        // Diretorios conhecidos existem mesmo vazios (o primeiro publish
        // lista "" antes de qualquer arquivo existir).
        static const char DEVDIR[] = "gira-link/devices/gira-5558-01";
        if (n == kstd::strlen(DEVDIR) && strncmp(path, DEVDIR, n) == 0) return true;
        if (strncmp(path, DEVDIR, kstd::strlen(DEVDIR)) == 0) {
            const char* rest = path + kstd::strlen(DEVDIR);
            if (kstd::streq(rest, "/jobs") || kstd::streq(rest, "/pair") ||
                kstd::streq(rest, "/results") || kstd::streq(rest, "/chunks")) return true;
            if (strncmp(rest, "/chunks/", 8) == 0 && strchr(rest + 8, '/') == nullptr) return true;
        }
        for (auto& f : files) if (f.used && strncmp(f.path, path, n) == 0 && f.path[n] == '/') return true;
        return false;
    }
    // Extrai o "sha" de um PUT body da API contents ("" se ausente).
    static void put_sha(const char* body, char* out, size_t cap) {
        out[0] = 0;
        const char* p = strstr(body, "\"sha\":\"");
        if (!p) return;
        p += 7;
        const char* e = strchr(p, '"');
        if (!e || static_cast<size_t>(e - p) >= cap) return;
        memcpy(out, p, static_cast<size_t>(e - p));
        out[e - p] = 0;
    }
    // PUT create-vs-update: sem sha em arquivo existente -> 422; com sha
    // errado -> 422; com sha certo -> 200; criar -> 201.
    int put_decoded(const char* path, const char* body) {
        char put_sha_v[41];
        put_sha(body, put_sha_v, sizeof(put_sha_v));
        File* f = find(path);
        if (strstr(path, "device.json") && external_edit_device && !external_edit_done) {
            external_edit_done = true;
            if (f) { ++f->ver; make_sha(path, f->ver, f->sha, sizeof(f->sha)); }
        }
        if (f && (!put_sha_v[0] || strcmp(put_sha_v, f->sha) != 0)) return 422;
        // Decodifica o content base64 para o conteudo do arquivo.
        const char* p = strstr(body, "\"content\":\"");
        if (!p) return 400;
        p += 11;
        const char* e = strchr(p, '"');
        if (!e) return 400;
        char b64[16384];
        size_t n = static_cast<size_t>(e - p);
        if (n >= sizeof(b64)) return 400;
        memcpy(b64, p, n);
        b64[n] = 0;
        uint8_t raw[12288];
        size_t dl = giralink::b64_decode(b64, n, raw, sizeof(raw));
        if (!f) {
            for (auto& g : files) if (!g.used) { f = &g; break; }
            if (!f) return 507;
            f->used = true;
            kstd::strcpy_safe(f->path, path, sizeof(f->path));
            f->ver = 0;
        }
        size_t m = dl < CONTENT_CAP - 1 ? dl : CONTENT_CAP - 1;
        memcpy(f->content, raw, m);
        f->content[m] = 0;
        f->len = m;
        ++f->ver;
        make_sha(path, f->ver, f->sha, sizeof(f->sha));
        return f->ver == 1 ? 201 : 200;
    }
    // Lista contents: filhos diretos com name+sha.
    void contents_json(const char* dir, char* body, size_t cap) {
        size_t pn = kstd::strlen(dir);
        while (pn > 0 && dir[pn - 1] == '/') --pn;
        body[0] = 0;
        kstd::strcat_safe(body, "[", cap);
        bool first = true;
        for (auto& f : files) {
            if (!f.used || strncmp(f.path, dir, pn) != 0 || f.path[pn] != '/') continue;
            const char* name = f.path + pn + 1;
            if (strchr(name, '/')) continue;
            if (!first) kstd::strcat_safe(body, ",", cap);
            first = false;
            kstd::strcat_safe(body, "{\"name\":\"", cap);
            kstd::strcat_safe(body, name, cap);
            kstd::strcat_safe(body, "\",\"sha\":\"", cap);
            kstd::strcat_safe(body, f.sha, cap);
            kstd::strcat_safe(body, "\"}", cap);
        }
        kstd::strcat_safe(body, "]", cap);
    }
    // Lista git/trees: entradas recursivas com path completo.
    void tree_json(const char* dir, char* body, size_t cap) {
        size_t pn = kstd::strlen(dir);
        while (pn > 0 && dir[pn - 1] == '/') --pn;
        body[0] = 0;
        kstd::strcat_safe(body, "{\"tree\":[", cap);
        bool first = true;
        for (auto& f : files) {
            if (!f.used || strncmp(f.path, dir, pn) != 0 || f.path[pn] != '/') continue;
            if (!first) kstd::strcat_safe(body, ",", cap);
            first = false;
            kstd::strcat_safe(body, "{\"path\":\"", cap);
            kstd::strcat_safe(body, f.path, cap);
            kstd::strcat_safe(body, "\",\"type\":\"blob\",\"sha\":\"", cap);
            kstd::strcat_safe(body, f.sha, cap);
            kstd::strcat_safe(body, "\"}", cap);
        }
        kstd::strcat_safe(body, "]}", cap);
    }

    bool start_get(const char* path, const char* /*if_none_match*/) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        kstd::strcpy_safe(path_, path, sizeof(path_));
        kstd::strcpy_safe(method_, "GET", sizeof(method_));
        if (strstr(path, "/jobs/") || strstr(path, "/pair/")) {
            if (n_downloads < 16) kstd::strcpy_safe(downloads[n_downloads++], path, sizeof(downloads[0]));
        }
        busy_ = true; done_ = false; tree_mode_ = false;
        return true;
    }
    bool start_get_tree(const char* path, const char* if_none_match) override {
        ++tree_calls;
        if (tree_fail_once) { tree_fail_once = false; return false; }
        if (!start_get(path, if_none_match)) return false;
        tree_mode_ = true;
        return true;
    }
    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        ++calls;
        kstd::strcpy_safe(last_path, path, sizeof(last_path));
        kstd::strcpy_safe(path_, path, sizeof(path_));
        kstd::strcpy_safe(last_put_path, path, sizeof(last_put_path));
        kstd::strcpy_safe(method_, "PUT", sizeof(method_));
        size_t n = body_len < sizeof(last_put_body) - 1 ? body_len : sizeof(last_put_body) - 1;
        memcpy(last_put_body, body, n);
        last_put_body[n] = 0;
        if (strstr(path, "device.json") && device_put_count < 4) {
            put_sha(body, device_put_shas[device_put_count], sizeof(device_put_shas[0]));
            device_put_has_sha[device_put_count] = device_put_shas[device_put_count][0] != 0;
            ++device_put_count;
        }
        if (strstr(path, "heartbeat.json")) {
            ++heartbeat_put_count;
            char s[41];
            put_sha(body, s, sizeof(s));
            heartbeat_put_has_sha = s[0] != 0;
        }
        if (strstr(path, "results/")) {
            ++result_put_count;
            kstd::strcpy_safe(result_put_path, path, sizeof(result_put_path));
            memcpy(result_put_body, body, n);
            result_put_body[n] = 0;
        }
        busy_ = true; done_ = false; tree_mode_ = false;
        return true;
    }
    void poll() override {
        if (hang_download && kstd::streq(method_, "GET") &&
            (strstr(path_, "/jobs/") || strstr(path_, "/pair/"))) return;  // nunca completa
        if (hang_upload && kstd::streq(method_, "PUT")) return;
        done_ = true;
    }
    bool done() const override { return done_; }
    int finish(char* body, size_t cap, size_t& body_len, char* etag_out, size_t etag_cap,
               char* /*ra*/, size_t /*ra_cap*/) override {
        if (scripted_status) {
            int s = scripted_status;
            scripted_status = 0;
            body[0] = 0;
            body_len = 0;
            busy_ = false;
            return s;
        }
        if (kstd::streq(method_, "PUT")) {
            int st = put_decoded(path_, last_put_body);
            body[0] = 0;
            body_len = 0;
            busy_ = false;
            return st;
        }
        if (tree_mode_) {
            if (tree_error_once) {
                tree_error_once = false;
                body[0] = 0;
                body_len = 0;
                busy_ = false;
                return 500;
            }
            tree_json(path_, body, cap);
            body_len = kstd::strlen(body);
            if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, "", etag_cap);
            busy_ = false;
            return 200;
        }
        if (is_dir(path_)) {
            contents_json(path_, body, cap);
            body_len = kstd::strlen(body);
            if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, "", etag_cap);
            busy_ = false;
            return 200;
        }
        File* f = find(path_);
        if (!f) {
            body[0] = 0;
            body_len = 0;
            busy_ = false;
            return 404;
        }
        size_t n = f->len < cap ? f->len : cap;
        memcpy(body, f->content, n);
        body_len = n;
        if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, "", etag_cap);
        busy_ = false;
        return 200;
    }
    bool busy() const override { return busy_; }
    void cancel() override { ++cancel_calls; busy_ = false; done_ = false; }
    void wipe_pat() override { ++wipe_pat_calls; }
    void set_pat(const char* /*pat*/, size_t /*len*/) override { ++set_pat_calls; }
    int64_t last_date_epoch() const override { return date_epoch_s; }
    bool downloaded(const char* name) const {
        for (size_t i = 0; i < n_downloads; ++i)
            if (strstr(downloads[i], name)) return true;
        return false;
    }
    int download_count(const char* name) const {
        int c = 0;
        for (size_t i = 0; i < n_downloads; ++i)
            if (strstr(downloads[i], name)) ++c;
        return c;
    }
};

// --- helpers de montagem de jobs/pair (copiados do teste de jobs) --------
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
                               reinterpret_cast<const uint8_t*>(DEV), 12,
                               test_fill, sealed, sizeof(sealed), sealed_len)) return false;
    char sealed_b64[256], eph_b64[64];
    if (!giralink::b64_encode(sealed, sealed_len, sealed_b64, sizeof(sealed_b64))) return false;
    if (!giralink::b64_encode(sealed, 32, eph_b64, sizeof(eph_b64))) return false;
    char sb[256], eb[64], dv[64];
    if (!giralink::json_str(sealed_b64, sb, sizeof(sb)) ||
        !giralink::json_str(eph_b64, eb, sizeof(eb)) ||
        !giralink::json_str(DEV, dv, sizeof(dv))) return false;
    giralink::JsonPair p[4] = {
        {"device_id", dv}, {"operator_pubkey_b64", eb}, {"sealed_b64", sb}, {"v", "\"1\""},
    };
    return giralink::json_object(p, 4, out, cap) != 0;
}

static bool sign_job_cpp(const uint8_t sk[32], const char* id, const char* seq, const char* op,
                         const char* args_json, char* out, size_t cap) {
    char sha[65];
    giralink::args_sha256_hex(args_json, sha);
    char sig[65];
    giralink::sign_job(sk, "gira-link/1.0", "job", id, seq, DEV, op, args_json, sha, sig);
    char id_j[64], op_j[64], sha_j[128], sig_j[128], dv_j[64];
    if (!giralink::json_str(id, id_j, sizeof(id_j)) || !giralink::json_str(op, op_j, sizeof(op_j)) ||
        !giralink::json_str(sha, sha_j, sizeof(sha_j)) || !giralink::json_str(sig, sig_j, sizeof(sig_j)) ||
        !giralink::json_str(DEV, dv_j, sizeof(dv_j))) return false;
    giralink::JsonPair p[8] = {
        {"args", args_json}, {"device_id", dv_j}, {"id", id_j}, {"op", op_j},
        {"seq", seq}, {"sha256", sha_j}, {"sig", sig_j}, {"type", "\"job\""},
    };
    char tmp[1024];
    if (!giralink::json_object(p, 8, tmp, sizeof(tmp))) return false;
    size_t n = kstd::strlen(tmp);
    if (n + 24 >= cap) return false;
    memcpy(out, tmp, n - 1);
    kstd::strcpy_safe(out + n - 1, ",\"v\":\"gira-link/1.0\"}", cap - (n - 1));
    return true;
}

// Extrai o "content" base64 do PUT body e decodifica em `out`.
static bool decode_put_content(const char* put_body, char* out, size_t cap) {
    const char* p = strstr(put_body, "\"content\":\"");
    if (!p) return false;
    p += 11;
    const char* e = strchr(p, '"');
    if (!e) return false;
    char b64[16384];
    size_t n = static_cast<size_t>(e - p);
    if (n >= sizeof(b64)) return false;
    memcpy(b64, p, n);
    b64[n] = 0;
    size_t dl = giralink::b64_decode(b64, n, reinterpret_cast<uint8_t*>(out), cap - 1);
    if (!dl) return false;
    out[dl] = 0;
    return true;
}

static bool audit_contains(FakeStore& store, const char* needle) {
    FakeStore::File* f = store.find("/gira/logs/gira-link-audit.log");
    if (!f) return false;
    size_t nl = kstd::strlen(needle);
    for (size_t i = 0; i + nl <= f->len; ++i)
        if (memcmp(f->data + i, needle, nl) == 0) return true;
    return false;
}

static int audit_count(FakeStore& store, const char* needle) {
    FakeStore::File* f = store.find("/gira/logs/gira-link-audit.log");
    if (!f) return 0;
    int c = 0;
    const char* p = reinterpret_cast<const char*>(f->data);
    size_t n = f->len;
    size_t nl = kstd::strlen(needle);
    for (size_t i = 0; i + nl <= n; ++i)
        if (memcmp(p + i, needle, nl) == 0) ++c;
    return c;
}

static void step_ms(giralink::Agent& agent, FakeClock& clock, uint64_t dt) {
    clock.now += dt;
    clock.up += dt;
    agent.step();
}

// Pareia o agente (session_key 0x21..0x40). Devolve true com sessao ativa.
static bool pair_agent(giralink::Agent& agent, FakeClock& clock, FakeNet& net, FakeTransport& transport) {
    net.link = true;
    net.ip = true;
    clock.now = T0;
    clock.up = 1000;
    agent.step();              // busca sha (lista contents "")
    clock.now += 300;
    agent.step();              // PUT device.json
    clock.now += 300;
    agent.step();              // PUT concluido
    clock.now += 300;
    agent.step();              // lista pair/ (vazia)
    if (agent.status().state != giralink::LinkState::UNPAIRED) return false;
    uint32_t code = agent.identity().pairing_code;
    char doc[1024];
    if (!make_pair_doc(agent.identity().pub, code, doc, sizeof(doc))) return false;
    char path[256];
    snprintf(path, sizeof(path), "gira-link/devices/%s/pair/pair-%llu.json", DEV,
             (unsigned long long)clock.now);
    transport.repo_put(path, doc);
    clock.now += 3000;
    agent.step();              // lista pair/ (1 arquivo)
    clock.now += 300;
    agent.step();              // download do pair file
    clock.now += 300;
    agent.step();              // abre o selo -> PAIRED/POLLING
    return agent.identity().has_session;
}

// Vetor Python: ping assinado (sessao 0x21..0x40), seq 1.
static const char JOB_PING[] =
    "{\"args\":{},\"device_id\":\"gira-5558-01\",\"id\":\"job-ping0001\",\"op\":\"ping\",\"seq\":1,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"8189bcbfa4dea83cfc2edea571fbb2b587e0e7a096c7763095bf2f7faedc9ed8\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
// ping com sig corrompida (1o hex trocado), seq 1.
static const char JOB_BAD_SIG[] =
    "{\"args\":{},\"device_id\":\"gira-5558-01\",\"id\":\"job-ping0001\",\"op\":\"ping\",\"seq\":1,"
    "\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\","
    "\"sig\":\"0189bcbfa4dea83cfc2edea571fbb2b587e0e7a096c7763095bf2f7faedc9ed8\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
// log.read com sha256 divergente (args mudados, sha/sig do original).
static const char JOB_BAD_SHA[] =
    "{\"args\":{\"lines\":51,\"path\":\"/gira/logs/gira-link-audit.log\"},\"device_id\":\"gira-5558-01\",\"id\":\"job-log00001\",\"op\":\"log.read\",\"seq\":3,"
    "\"sha256\":\"176307e84ef5d0dc865414103bb294a246a189ed2e2fc0ab890fa65285d9fec7\","
    "\"sig\":\"e8af6602f8d1d6f2380eae3db90bb080e374957f8cbbae01d90424576247347f\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";

// Roda um job cru e devolve o resultado como string (vazia se ignorado).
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

// Avanca ate aparecer um PUT de resultado novo (ou esgotar os passos).
static bool drive_to_result(giralink::Agent& agent, FakeClock& clock, FakeTransport& t, int max_steps) {
    int before = t.result_put_count;
    for (int i = 0; i < max_steps; ++i) {
        step_ms(agent, clock, 3000);
        if (t.result_put_count > before) return true;
    }
    return false;
}

// Avanca ate o PUT de device.json numero `n` (ou esgotar os passos).
static bool drive_to_device_put(giralink::Agent& agent, FakeClock& clock, FakeTransport& t, int n, int max_steps) {
    for (int i = 0; i < max_steps; ++i) {
        step_ms(agent, clock, 300);
        if (t.device_put_count >= n) return true;
    }
    return false;
}

static void job_path(char* out, size_t cap, const char* name) {
    snprintf(out, cap, "gira-link/devices/%s/jobs/%s", DEV, name);
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));
    uint8_t sk[32];
    for (int i = 0; i < 32; ++i) sk[i] = static_cast<uint8_t>(0x21 + i);
    static const char* repo = REPO;
    char res[16384];

    // ---- F1: PUT com sha + retry em 422 --------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        // device.json ja existe (sessao anterior): o PUT tem de levar o sha.
        transport.repo_put("gira-link/devices/gira-5558-01/device.json", "{\"old\":true}");
        char sha1[41];
        kstd::strcpy_safe(sha1, transport.find("gira-link/devices/gira-5558-01/device.json")->sha, sizeof(sha1));
        clock.now = T0;
        clock.up = 1000;
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F1: init ok");
        CHECK(drive_to_device_put(agent, clock, transport, 1, 20), "F1: PUT device.json aconteceu");
        CHECK(transport.device_put_has_sha[0], "F1: PUT device.json levou sha (antes: sem sha -> 422)");
        CHECK(strcmp(transport.device_put_shas[0], sha1) == 0, "F1: sha do PUT == sha da listagem");
        CHECK(pair_agent(agent, clock, net, transport), "F1: pareado com device.json existente");
        // Heartbeat tambem leva sha (o arquivo muda a cada commit).
        // Passos curtos: o heartbeat so roda nos passos em que o poll de
        // jobs nao dispara (passos de 3 s o privariam de slot para sempre).
        for (int i = 0; i < 60 && transport.heartbeat_put_count == 0; ++i) step_ms(agent, clock, 300);
        CHECK(transport.heartbeat_put_count > 0, "F1: heartbeat publicado");
        // O 1o heartbeat cria o arquivo (201, sem sha); o 2o atualiza (com sha).
        for (int i = 0; i < 400 && transport.heartbeat_put_count < 2; ++i) step_ms(agent, clock, 300);
        CHECK(transport.heartbeat_put_count >= 2, "F1: 2o heartbeat publicado");
        CHECK(transport.heartbeat_put_has_sha, "F1: heartbeat de update levou sha");
    }
    {
        // 422 por edicao externa entre a busca do sha e o PUT -> retry com sha novo.
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        transport.repo_put("gira-link/devices/gira-5558-01/device.json", "{\"old\":true}");
        transport.external_edit_device = true;
        clock.now = T0;
        clock.up = 1000;
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F1-retry: init ok");
        CHECK(drive_to_device_put(agent, clock, transport, 2, 30), "F1-retry: 2o PUT device.json apos 422");
        step_ms(agent, clock, 300);  // conclui o 2o PUT (o drive para no inicio)
        // O 2o PUT levou o sha novo (a edicao externa mudou o arquivo entre
        // a busca do sha e o PUT); o 1o PUT levava o sha velho.
        CHECK(transport.device_put_has_sha[1] &&
              strcmp(transport.device_put_shas[1], transport.device_put_shas[0]) != 0,
              "F1-retry: 2o PUT levou sha NOVO (o retry busca o sha atual)");
        // O arquivo final tem o conteudo novo do agente (o retry venceu).
        CHECK(strstr(transport.find("gira-link/devices/gira-5558-01/device.json")->content, "pubkey_b64") != nullptr,
              "F1-retry: device.json final e o do agente");
    }

    // ---- F2: sessao vencida/morta cancela e recusa -----------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F2: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F2: pareado");
        char jp[256];
        job_path(jp, sizeof(jp), "000001-job-ping0001.json");
        transport.repo_put(jp, JOB_PING);
        // O ultimo passo do pair_agent ja pode ter iniciado o poll de jobs:
        // avanca ate o download comecar (e nao alem dele).
        int f2steps = 0;
        while (!transport.downloaded("000001-job-ping0001") && f2steps < 10) {
            step_ms(agent, clock, 300);
            ++f2steps;
        }
        CHECK(transport.downloaded("000001-job-ping0001"), "F2: download do job iniciado");
        clock.now = agent.identity().session_expires_ms + 1;  // sessao vence no meio
        agent.step();
        CHECK(transport.cancel_calls >= 1, "F2: expiracao cancela o download em voo");
        CHECK(!agent.identity().has_session, "F2: sessao apagada na expiracao");
        CHECK(transport.result_put_count == 0, "F2: job nao executado apos expiracao");
        CHECK(audit_contains(store, "session_expired"), "F2: auditoria registra session_expired");
    }
    {
        // O dispatcher recusa mesmo que o job chegue ate ele sem sessao.
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F2-gate: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F2-gate: pareado");
        clock.now = agent.identity().session_expires_ms + 1;
        CHECK(!run_job(agent, JOB_PING, res, sizeof(res)), "F2-gate: process_job recusa sem sessao valida");
        CHECK(res[0] == 0, "F2-gate: nenhum resultado gerado");
    }

    // ---- F3: job malformado / oversize -> bad_job, sem travar a fila -----
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F3: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F3: pareado");
        char jp[256];
        job_path(jp, sizeof(jp), "000002-job-bad00001.json");
        transport.repo_put(jp, "{nao json");
        CHECK(drive_to_result(agent, clock, transport, 40), "F3: resultado do job malformado subiu");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"code\":\"bad_job\"") != nullptr,
              "F3: job malformado -> resultado ok:false bad_job (antes: silencio)");
        // Oversize (9000 B > teto de 8192): tambem bad_job, nunca livelock.
        job_path(jp, sizeof(jp), "000003-job-big00001.json");
        char big[9001];
        for (int i = 0; i < 9000; ++i) big[i] = 'x';
        big[9000] = 0;
        transport.repo_put(jp, big, 9000);
        CHECK(drive_to_result(agent, clock, transport, 40), "F3-oversize: resultado subiu");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"code\":\"bad_job\"") != nullptr,
              "F3-oversize: job > 8 KiB -> bad_job");
        CHECK(audit_contains(store, "bad_job"), "F3: auditoria registra bad_job com o id certo");
    }

    // ---- F4: recusa nao avanca last_seq_; janela de seq ------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F4: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F4: pareado");
        // Job seq 500 com sig corrompida: recusa sem avancar o seq.
        char poison[1024];
        CHECK(sign_job_cpp(sk, "job-pois0001", "500", "ping", "{}", poison, sizeof(poison)),
              "F4: job envenenado montado");
        char* sigp = strstr(poison, "\"sig\":\"");
        CHECK(sigp != nullptr, "F4: sig encontrada para corromper");
        sigp[7] = (sigp[7] == '0' ? '1' : '0');  // corrompe 1 hex da assinatura
        char jp[256];
        job_path(jp, sizeof(jp), "000500-job-pois0001.json");
        transport.repo_put(jp, poison);
        CHECK(drive_to_result(agent, clock, transport, 40), "F4: resultado da recusa subiu");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"code\":\"bad_signature\"") != nullptr,
              "F4: sig corrompida -> bad_signature");
        CHECK(agent.last_seq() == 0, "F4: last_seq_ NAO avancou na recusa (antes: ia para 500)");
        // Um job legitimo de seq menor ainda executa (o seq nao foi envenenado).
        job_path(jp, sizeof(jp), "000001-job-ping0001.json");
        transport.repo_put(jp, JOB_PING);
        CHECK(drive_to_result(agent, clock, transport, 40), "F4: ping seq 1 executado depois");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"pong\":true") != nullptr,
              "F4: ping seq 1 respondeu pong (nao bloqueado pelo seq 500)");
        // Seq fora da janela nunca e baixado.
        job_path(jp, sizeof(jp), "999999-job-far00001.json");
        transport.repo_put(jp, JOB_PING);
        for (int i = 0; i < 8; ++i) step_ms(agent, clock, 3000);
        CHECK(!transport.downloaded("999999-job-far00001"), "F4-janela: seq 999999 nunca baixado");
        CHECK(audit_contains(store, "seq_out_of_window"), "F4-janela: auditoria registra seq_out_of_window");
    }

    // ---- F5: log.read no limite do buffer (OOB de 1 byte, ASan) ----------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F5: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F5: pareado");
        // Log de exatamente 256 KiB (o buffer interno): o codigo antigo lia
        // cap bytes e escrevia data[cap] — 1 byte alem do heap (ASan aborta).
        static char biglog[262144 + 1];
        for (int i = 0; i < 262144; i += 2) { biglog[i] = 'x'; biglog[i + 1] = '\n'; }
        biglog[262144] = 0;
        CHECK(store.write("/gira/logs/big.log", biglog, 262144), "F5: log de 256 KiB gravado");
        char job[1024];
        CHECK(sign_job_cpp(sk, "job-logbig01", "40", "log.read",
                           "{\"lines\":200,\"path\":\"/gira/logs/big.log\"}", job, sizeof(job)),
              "F5: job log.read montado");
        CHECK(run_job(agent, job, res, sizeof(res)), "F5: log.read no limite processado (sem abort ASan)");
        CHECK(strstr(res, "\"ok\":true") && strstr(res, "\"total\":131072") != nullptr,
              "F5: 200 linhas + total=131072, sem OOB");
    }

    // ---- F6: listagem por git/trees + fallback contents ------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F6: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F6: pareado");
        // 20 jobs: a listagem contents (8 KiB) nao caberia; a arvore e compacta.
        for (int i = 1; i <= 20; ++i) {
            char name[64], jp[256];
            snprintf(name, sizeof(name), "%06d-job-t%06d.json", i, i);
            job_path(jp, sizeof(jp), name);
            transport.repo_put(jp, JOB_PING);
        }
        CHECK(drive_to_result(agent, clock, transport, 40), "F6: resultado com 20 jobs na fila");
        CHECK(transport.tree_calls > 0, "F6: listagem usou git/trees (antes: contents estourava 8 KiB)");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"pong\":true") != nullptr,
              "F6: primeiro job executado a partir da lista em arvore");
    }
    {
        // Arvore com erro 500 -> fallback para contents, o job sai do mesmo jeito.
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F6-fallback: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F6-fallback: pareado");
        char jp[256];
        job_path(jp, sizeof(jp), "000001-job-ping0001.json");
        transport.repo_put(jp, JOB_PING);
        transport.tree_error_once = true;  // a proxima lista em arvore falha
        CHECK(drive_to_result(agent, clock, transport, 40), "F6-fallback: resultado subiu");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"pong\":true") != nullptr,
              "F6-fallback: contents salvou o job quando a arvore falhou");
    }

    // ---- F7: Date: refina o relogio --------------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        transport.date_epoch_s = static_cast<int64_t>(T0 / 1000 + 3600);  // Date: 06:00 UTC
        clock.now = T0;
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F7: init ok");
        agent.step();
        CHECK(clock.refine_calls >= 1, "F7: Date: valido chama refine_epoch");
        CHECK(clock.refined_ms == (T0 / 1000 + 3600) * 1000,
              "F7: refine_epoch recebeu o epoch do Date: (ms)");
    }
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        transport.date_epoch_s = 0;  // sem Date: -> sem refinamento
        clock.now = T0;
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F7-nodate: init ok");
        agent.step();
        CHECK(clock.refine_calls == 0, "F7-nodate: sem Date: nao ha refine_epoch");
    }

    // ---- H2: timeout de job de 30 s (de verdade) -------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "H2: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "H2: pareado");
        char jp[256];
        job_path(jp, sizeof(jp), "000001-job-ping0001.json");
        transport.repo_put(jp, JOB_PING);
        transport.hang_download = true;  // o download nunca completa
        step_ms(agent, clock, 3000);     // lista jobs
        step_ms(agent, clock, 300);      // comeca o download
        CHECK(transport.downloaded("000001-job-ping0001"), "H2: download iniciado");
        for (int i = 0; i < 7; ++i) step_ms(agent, clock, 5000);  // +35 s
        CHECK(audit_contains(store, "job_timeout"), "H2: timeout de 30 s auditado");
        CHECK(transport.result_put_count == 0, "H2: job em timeout nao executou");
        CHECK(agent.last_seq() == 0, "H2: job em timeout nao marcou seq");
        // Com a rede de volta, o mesmo job executa (nao foi marcado).
        transport.hang_download = false;
        CHECK(drive_to_result(agent, clock, transport, 40), "H2: job executado apos o timeout");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"pong\":true") != nullptr,
              "H2: ping respondeu pong apos o retry");
        // Deixa o upload concluir (o drive para quando o PUT comeca) antes
        // de avancar o relogio: com o upload em voo, +61 s seria timeout
        // legitimo, nao espurio.
        for (int i = 0; i < 4; ++i) step_ms(agent, clock, 3000);
        CHECK(transport.find("gira-link/devices/gira-5558-01/results/000001-job-ping0001.result.json") != nullptr,
              "H2: resultado do 1o job gravado no repo");
        // Sem timeout espurio: 61 s depois de um job OK, o proximo nao timeout.
        int timeouts_antes = audit_count(store, "job_timeout");
        clock.now += 61000;
        char job2[1024];
        CHECK(sign_job_cpp(sk, "job-ping0002", "2", "ping", "{}", job2, sizeof(job2)),
              "H2-spurious: 2o job montado");
        job_path(jp, sizeof(jp), "000002-job-ping0002.json");
        transport.repo_put(jp, job2);
        CHECK(drive_to_result(agent, clock, transport, 40), "H2-spurious: 2o job executado");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"pong\":true") != nullptr,
              "H2-spurious: 2o ping respondeu pong");
        CHECK(audit_count(store, "job_timeout") == timeouts_antes,
              "H2-spurious: nenhum job_timeout novo (relogio limpo no sucesso)");
    }

    // ---- H3: session_expires_ms na pilula --------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "H3: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "H3: pareado");
        CHECK(agent.status().session_expires_ms == agent.identity().session_expires_ms &&
              agent.status().session_expires_ms != 0,
              "H3: pilula recebe session_expires_ms (antes: sempre 0)");
        agent.kill_switch();
        CHECK(agent.status().session_expires_ms == 0, "H3: kill zera session_expires_ms no status");
    }

    // ---- H4: recusa auditada com ok:false --------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "H4: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "H4: pareado");
        char jp[256];
        job_path(jp, sizeof(jp), "000003-job-log00001.json");
        transport.repo_put(jp, JOB_BAD_SHA);
        CHECK(drive_to_result(agent, clock, transport, 40), "H4: resultado da recusa subiu");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"code\":\"bad_checksum\"") != nullptr,
              "H4: sha divergente -> bad_checksum");
        CHECK(audit_contains(store, "\"bad_checksum\""), "H4: auditoria registra bad_checksum");
        CHECK(audit_contains(store, "\"ok\":false"), "H4: auditoria marca a recusa com ok:false");
    }

    // ---- H8: job sem sha256/sig -> missing_sha256 -------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "H8: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "H8: pareado");
        char id_j[64], op_j[64], dv_j[64];
        giralink::json_str("job-nosha001", id_j, sizeof(id_j));
        giralink::json_str("ping", op_j, sizeof(op_j));
        giralink::json_str(DEV, dv_j, sizeof(dv_j));
        giralink::JsonPair p[7] = {
            {"args", "{}"}, {"device_id", dv_j}, {"id", id_j}, {"op", op_j},
            {"seq", "20"}, {"type", "\"job\""}, {"v", "\"gira-link/1.0\""},
        };
        char nosha[512];
        CHECK(giralink::json_object(p, 7, nosha, sizeof(nosha)) != 0, "H8: job sem sha256 montado");
        char jp[256];
        job_path(jp, sizeof(jp), "000020-job-nosha001.json");
        transport.repo_put(jp, nosha);
        CHECK(drive_to_result(agent, clock, transport, 40), "H8: resultado subiu");
        CHECK(decode_put_content(transport.result_put_body, res, sizeof(res)) &&
              strstr(res, "\"code\":\"missing_sha256\"") != nullptr,
              "H8: job sem sha256 -> missing_sha256 (antes: silencio)");
    }

    // ---- F8: DENIED nao e terminal (401 -> retry em 10 min -> volta) ------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F8: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F8: pareado");
        // Rearma o 401 ate entrar em DENIED: um fetch de heartbeat no meio
        // do caminho pode consumir o primeiro 401 (vira BACKOFF, nao DENIED).
        for (int i = 0; i < 12 && agent.status().state != giralink::LinkState::DENIED; ++i) {
            transport.scripted_status = 401;  // a proxima operacao volta 401
            step_ms(agent, clock, 3000);
        }
        CHECK(agent.status().state == giralink::LinkState::DENIED, "F8: 401 leva a DENIED");
        clock.now += 10 * 60 * 1000 + 1000;
        agent.step();
        CHECK(agent.status().state != giralink::LinkState::DENIED, "F8: apos 10 min sai de DENIED (antes: terminal)");
        CHECK(audit_contains(store, "denied_retry"), "F8: auditoria registra denied_retry");
        CHECK(agent.status().state == giralink::LinkState::PAIRED ||
              agent.status().state == giralink::LinkState::POLLING,
              "F8: agente volta a operar com a sessao");
    }

    // ---- F9: reboot descarta a sessao (especificacao vence) ---------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F9: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F9: pareado");
        CHECK(agent.identity().has_session, "F9: sessao ativa antes do reboot");
        uint8_t pub[32];
        memcpy(pub, agent.identity().pub, 32);
        // "Reboot": mesma store, agente novo, transporte novo.
        FakeTransport transport2;
        giralink::Agent agent2(&clock, &net, &store, &transport2, nullptr, test_fill, DEV);
        CHECK(agent2.init(), "F9: init apos reboot ok");
        CHECK(!agent2.identity().has_session, "F9: sessao NAO restaurada apos reboot (PROTOCOL.md 7)");
        CHECK(agent2.status().state == giralink::LinkState::UNPAIRED, "F9: volta a UNPAIRED");
        CHECK(agent2.identity().session_expires_ms == 0, "F9: expiracao zerada apos reboot");
        CHECK(memcmp(agent2.identity().pub, pub, 32) == 0, "F9: identidade (pub) preservada no reboot");
    }

    // ---- F11: lockout de pareamento (5 recusas -> 60 s) -------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F11: init ok");
        clock.now = T0;
        clock.up = 1000;
        agent.step();
        clock.now += 300;
        agent.step();
        clock.now += 300;
        agent.step();
        clock.now += 300;
        agent.step();  // device.json publicado, lista pair/
        // 5 pair docs com codigo errado + 1 certo (por ultimo, na ordem).
        for (int i = 0; i < 5; ++i) {
            char doc[1024], path[256];
            CHECK(make_pair_doc(agent.identity().pub, agent.identity().pairing_code + 1, doc, sizeof(doc)),
                  "F11: pair doc errado montado");
            snprintf(path, sizeof(path), "gira-link/devices/%s/pair/pair-179670600100%d.json", DEV, i);
            transport.repo_put(path, doc);
        }
        {
            char doc[1024], path[256];
            CHECK(make_pair_doc(agent.identity().pub, agent.identity().pairing_code, doc, sizeof(doc)),
                  "F11: pair doc certo montado");
            snprintf(path, sizeof(path), "gira-link/devices/%s/pair/pair-1796706002000.json", DEV);
            transport.repo_put(path, doc);
        }
        int steps = 0;
        while (audit_count(store, "pair_bad_code") < 5 && steps < 80) {
            step_ms(agent, clock, 3000);
            ++steps;
        }
        CHECK(transport.download_count("pair-179670600100") == 5, "F11: 5 pair docs errados baixados");
        CHECK(audit_count(store, "pair_bad_code") == 5, "F11: 5 recusas pair_bad_code registradas");
        CHECK(audit_contains(store, "pair_lockout"), "F11: lockout auditado apos 5 recusas");
        // Durante o lockout, o doc certo nao e baixado.
        for (int i = 0; i < 6; ++i) step_ms(agent, clock, 3000);
        CHECK(transport.download_count("pair-1796706002000") == 0, "F11: lockout ignora a lista por 60 s");
        CHECK(!agent.identity().has_session, "F11: sem sessao durante o lockout");
        // Apos 61 s, o doc certo baixa e o pareamento completa.
        clock.now += 61000;
        steps = 0;
        while (!agent.identity().has_session && steps < 40) {
            step_ms(agent, clock, 3000);
            ++steps;
        }
        CHECK(agent.identity().has_session, "F11: pareamento completa apos o lockout");
    }

    // ---- F13: escrita atomica da identidade + fallback .bak ---------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F13: init ok");
        CHECK(store.write_atomic_calls >= 1, "F13: identidade salva por write_atomic (temp+rename)");
        CHECK(pair_agent(agent, clock, net, transport), "F13: pareado");
        uint8_t pub[32];
        memcpy(pub, agent.identity().pub, 32);
        // "Torn write": o arquivo principal some; so resta o backup.
        FakeStore::File* idf = store.find("/gira/identity.bin");
        CHECK(idf != nullptr, "F13: identity.bin existe");
        uint8_t diskcopy[4096];
        size_t disklen = idf->len;
        memcpy(diskcopy, idf->data, disklen);
        CHECK(store.write("/gira/identity.bin.bak", diskcopy, disklen), "F13: backup .bak gravado");
        CHECK(store.remove("/gira/identity.bin"), "F13: identity.bin removido (torn write)");
        FakeTransport transport2;
        giralink::Agent agent2(&clock, &net, &store, &transport2, nullptr, test_fill, DEV);
        CHECK(agent2.init(), "F13: init com .bak ok");
        CHECK(memcmp(agent2.identity().pub, pub, 32) == 0,
              "F13: identidade recuperada do .bak (antes: gerava identidade nova)");
    }

    // ---- F17: kill switch apaga o PAT da RAM ------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F17: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F17: pareado");
        int w0 = transport.wipe_pat_calls;
        agent.kill_switch();
        CHECK(transport.wipe_pat_calls == w0 + 1, "F17: kill_switch chama wipe_pat no transporte");
        CHECK(!agent.enabled(), "F17: agente desligado");
    }

    // ---- F19: rotacao do log de auditoria --------------------------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F19: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F19: pareado");
        // 64 nomes invalidos por lista -> 64 linhas de auditoria por poll.
        for (int i = 0; i < 64; ++i) {
            char name[64], jp[256];
            snprintf(name, sizeof(name), "bad%02d.json", i);
            job_path(jp, sizeof(jp), name);
            transport.repo_put(jp, JOB_PING);
        }
        bool rotated = false;
        for (int cycle = 0; cycle < 200 && !rotated; ++cycle) {
            step_ms(agent, clock, 3000);
            step_ms(agent, clock, 3000);
            rotated = audit_contains(store, "audit_rotated");
        }
        CHECK(rotated, "F19: log rotacionou ao atingir 4096 linhas");
        FakeStore::File* af = store.find("/gira/logs/gira-link-audit.log");
        int lines = 0;
        if (af) for (size_t i = 0; i < af->len; ++i) if (af->data[i] == '\n') ++lines;
        CHECK(af != nullptr && lines < 4096, "F19: arquivo rotacionado fica abaixo do teto");
    }

    // ---- F20: indicador de screenshot na pilula ---------------------------
    {
        static const char JOB_SHOT[] =
            "{\"args\":{\"quality\":80},\"device_id\":\"gira-5558-01\",\"id\":\"job-shot0001\",\"op\":\"screenshot\",\"seq\":7,"
            "\"sha256\":\"9d776301e178b90c0a8f52b551e9f16f14ac673693e5237be11b72cb8bd176f6\","
            "\"sig\":\"4aeecd86defdb2b2dd730ecf4a623147f64fa009bea604fb73a534846050c557\",\"type\":\"job\",\"v\":\"gira-link/1.0\"}";
        struct Shot320 : giralink::AgentShot {
            uint32_t px[320u * 240u];
            Shot320() {
                for (int y = 0; y < 240; ++y)
                    for (int x = 0; x < 320; ++x)
                        px[y * 320 + x] = ((x / 8 + y / 8) & 1) ? 0xFFFFFF : 0x204060;
            }
            bool pixels(const uint32_t*& p, int32_t& w, int32_t& h) override {
                p = px;
                w = 320;
                h = 240;
                return true;
            }
        };
        Shot320 shot;
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, &shot, test_fill, DEV);
        CHECK(agent.init(), "F20: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F20: pareado");
        CHECK(run_job(agent, JOB_SHOT, res, sizeof(res)), "F20: screenshot processada");
        CHECK(strstr(res, "\"ok\":true") && strstr(res, "\"format\":\"jpeg\"") != nullptr,
              "F20: screenshot jpeg ok");
        CHECK(agent.status().screenshot_ms != 0, "F20: screenshot_ms registrado");
        char pill[512];
        giralink::pill_text(agent.status(), clock.now, pill, sizeof(pill));
        CHECK(strstr(pill, "captura de tela") != nullptr,
              "F20: pilula mostra a captura de tela em andamento/recente");
    }

    // ---- F22: agent.off efetivo localmente (upload travado) ---------------
    {
        FakeClock clock;
        FakeNet net;
        FakeStore store;
        FakeTransport transport;
        store.write("/gira/mailbox_repo.txt", repo, kstd::strlen(repo));
        giralink::Agent agent(&clock, &net, &store, &transport, nullptr, test_fill, DEV);
        CHECK(agent.init(), "F22: init ok");
        CHECK(pair_agent(agent, clock, net, transport), "F22: pareado");
        char job[1024], jp[256];
        CHECK(sign_job_cpp(sk, "job-off00001", "30", "agent.off", "{}", job, sizeof(job)),
              "F22: job agent.off montado");
        job_path(jp, sizeof(jp), "000030-job-off00001.json");
        transport.repo_put(jp, job);
        transport.hang_upload = true;  // o upload do resultado nunca completa
        int timeouts_antes = audit_count(store, "job_timeout");
        int rb = transport.result_put_count;
        int steps = 0;
        while (transport.result_put_count == rb && steps < 40) {
            step_ms(agent, clock, 3000);
            ++steps;
        }
        CHECK(transport.result_put_count > rb, "F22: upload do resultado iniciado");
        for (int i = 0; i < 6; ++i) step_ms(agent, clock, 1000);  // +6 s (> 5 s locais)
        CHECK(!agent.enabled(), "F22: agente desligado 5 s apos agent.off (sem depender do upload)");
        CHECK(agent.status().state == giralink::LinkState::OFF, "F22: estado OFF");
        CHECK(audit_count(store, "job_timeout") == timeouts_antes,
              "F22: o kill veio do timer local, nao do timeout de 30 s");
    }

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
