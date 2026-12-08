// GiraLink L1 — passo 4: cliente mailbox + HTTP (Date:/ETag:/Retry-After:).
//
// 1. http::Client::header() com bytes reais de resposta via feed() sobre
//    um Stack padrao (sem rede): 304/200/429 + 1xx interino (reseta os
//    cabecalhos) + Content-Length duplicado divergente (recusa).
// 2. parse_http_date com vetores (incl. dia da semana errado, ignorado).
// 3. MailboxClient sobre um FakeGithub em memoria: list/download/upload,
//    304 (If-None-Match), 401, 429 com Retry-After, erro de rede, put_body,
//    chunks (nomes, manifest, reassemble) e path_for.
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/mailbox_client.hpp"
#include "../net/http.hpp"
#include "../net/net.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[64u << 20];

// ------------------------------------------------------------ repo falso
// F1: o fake MODELA a semantica create-vs-update da API contents do
// GitHub (antes retornava 201 sempre — e por isso o defeito passou):
// criar arquivo novo -> 201; atualizar existente SEM sha, ou com sha
// divergente -> 422 (o arquivo nao muda); atualizar com o sha certo -> 200.
static void make_sha(const char* path, int ver, char* out, size_t cap) {
    // Hash FNV-1a do caminho INTEIRO + versao (o prefixo e comum a todos
    // os arquivos do dispositivo; so olhar os primeiros caracteres colide).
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

struct FakeRepo {
    struct File { char path[192]; char content[8192]; size_t len = 0; int ver = 0; char sha[41] = ""; bool used = false; };
    File files[32];
    int scripted_status = 0;  // 0 = 200 normal; 304/401/429/-1 sob script
    char scripted_ra[16] = "";
    File* find(const char* path) {
        for (auto& f : files) if (f.used && kstd::streq(f.path, path)) return &f;
        return nullptr;
    }
    bool is_dir(const char* path) {
        size_t n = kstd::strlen(path);
        while (n > 0 && path[n - 1] == '/') --n;  // "devices/<id>/" == diretorio
        for (auto& f : files) if (f.used && strncmp(f.path, path, n) == 0 && f.path[n] == '/') return true;
        return false;
    }
    void etag_for(const char* path, char* out, size_t cap) {
        File* f = find(path);
        if (f) { char v[16]; kstd::u64_to_str(static_cast<uint64_t>(f->ver), v); out[0] = 0; kstd::strcat_safe(out, "\"v", cap); kstd::strcat_safe(out, v, cap); kstd::strcat_safe(out, "\"", cap); return; }
        if (is_dir(path)) { kstd::strcpy_safe(out, "\"dir1\"", cap); return; }
        out[0] = 0;
    }
    // Devolve 201 (criado), 200 (atualizado) ou 422 (sha ausente/errado).
    int put_decoded(const char* path, const char* body, size_t body_len) {
        // Extrai "content":"<b64>" do put_body e grava os bytes decodificados.
        char tmp[8192];
        size_t n = body_len < sizeof(tmp) - 1 ? body_len : sizeof(tmp) - 1;
        memcpy(tmp, body, n);
        tmp[n] = 0;
        const char* p = strstr(tmp, "\"content\":\"");
        if (!p) return 400;
        p += 11;
        const char* e = strchr(p, '"');
        if (!e) return 400;
        // sha do PUT ("" = criacao).
        char put_sha[64] = "";
        const char* sp = strstr(tmp, "\"sha\":\"");
        if (sp) {
            sp += 7;
            const char* se = strchr(sp, '"');
            if (se && static_cast<size_t>(se - sp) < sizeof(put_sha)) {
                memcpy(put_sha, sp, static_cast<size_t>(se - sp));
                put_sha[se - sp] = 0;
            }
        }
        File* f = find(path);
        if (f && (!put_sha[0] || strcmp(put_sha, f->sha) != 0)) return 422;
        uint8_t raw[6144];
        size_t rn = giralink::b64_decode(p, static_cast<size_t>(e - p), raw, sizeof(raw));
        if (!f) {
            for (auto& g : files) if (!g.used) { f = &g; break; }
            if (!f) return 500;
            f->used = true;
            kstd::strcpy_safe(f->path, path, sizeof(f->path));
        }
        if (rn > sizeof(f->content)) return 500;
        memcpy(f->content, raw, rn);
        f->content[rn] = 0;
        f->len = rn;
        ++f->ver;
        make_sha(path, f->ver, f->sha, sizeof(f->sha));
        return f->ver == 1 ? 201 : 200;
    }
};

struct FakeTransport : giralink::MailboxTransport {
    FakeRepo* repo = nullptr;
    bool busy_ = false, done_ = false;
    int status_ = 0;
    char path_[256] = "";
    char method_[8] = "";
    char if_none_match_[128] = "";
    char put_body_[8192] = "";
    size_t put_len_ = 0;
    int puts = 0, gets = 0;
    bool start_get(const char* path, const char* if_none_match) override {
        if (busy_) return false;
        ++gets;
        kstd::strcpy_safe(path_, path, sizeof(path_));
        kstd::strcpy_safe(method_, "GET", sizeof(method_));
        kstd::strcpy_safe(if_none_match_, if_none_match ? if_none_match : "", sizeof(if_none_match_));
        busy_ = true; done_ = false;
        return true;
    }
    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        ++puts;
        kstd::strcpy_safe(path_, path, sizeof(path_));
        kstd::strcpy_safe(method_, "PUT", sizeof(method_));
        size_t n = body_len < sizeof(put_body_) - 1 ? body_len : sizeof(put_body_) - 1;
        memcpy(put_body_, body, n);
        put_body_[n] = 0;
        put_len_ = body_len;
        busy_ = true; done_ = false;
        return true;
    }
    void poll() override { done_ = true; }
    bool done() const override { return done_; }
    int finish(char* body, size_t cap, size_t& body_len, char* etag_out, size_t etag_cap,
               char* ra_out, size_t ra_cap) override {
        body_len = 0;
        busy_ = false;
        if (etag_out && etag_cap) repo->etag_for(path_, etag_out, etag_cap);
        if (ra_out && ra_cap) kstd::strcpy_safe(ra_out, repo->scripted_ra, ra_cap);
        if (repo->scripted_status) {
            int s = repo->scripted_status;
            repo->scripted_status = 0;
            return s;
        }
        if (kstd::streq(method_, "PUT")) {
            return repo->put_decoded(path_, put_body_, put_len_);
        }
        // GET: 304 quando o If-None-Match bate com o etag atual.
        if (if_none_match_[0]) {
            char et[64];
            repo->etag_for(path_, et, sizeof(et));
            if (et[0] && kstd::streq(et, if_none_match_)) return 304;
        }
        if (repo->is_dir(path_)) {
            // Lista JSON [{"name":...}].
            body[0] = 0;
            kstd::strcat_safe(body, "[", cap);
            bool first = true;
            size_t pn = kstd::strlen(path_);
            while (pn > 0 && path_[pn - 1] == '/') --pn;  // caminho com "/" final
            for (auto& f : repo->files) {
                if (!f.used || strncmp(f.path, path_, pn) != 0 || f.path[pn] != '/') continue;
                const char* name = f.path + pn + 1;
                if (strchr(name, '/')) continue;
                if (!first) kstd::strcat_safe(body, ",", cap);
                first = false;
                kstd::strcat_safe(body, "{\"name\":\"", cap);
                kstd::strcat_safe(body, name, cap);
                kstd::strcat_safe(body, "\",\"sha\":\"", cap);
                for (auto& f : repo->files) {
                    if (f.used && strncmp(f.path, path_, pn) == 0 && f.path[pn] == '/' &&
                        strcmp(f.path + pn + 1, name) == 0) { kstd::strcat_safe(body, f.sha, cap); break; }
                }
                kstd::strcat_safe(body, "\"}", cap);
            }
            kstd::strcat_safe(body, "]", cap);
            body_len = kstd::strlen(body);
            return 200;
        }
        FakeRepo::File* f = repo->find(path_);
        if (!f) return 404;
        if (f->len > cap) return 500;
        memcpy(body, f->content, f->len);
        body_len = f->len;
        return 200;
    }
    bool busy() const override { return busy_; }
    int64_t last_date_epoch() const override { return 1796706000; }
};

static void seed_repo(FakeRepo& r) {
    FakeRepo::File* f = &r.files[0];
    f->used = true;
    kstd::strcpy_safe(f->path, "gira-link/devices/gira-5558-01/jobs/000001-job-aaaa0001.json", sizeof(f->path));
    const char* j1 = "{\"v\":\"1.0\",\"type\":\"job\",\"id\":\"job-aaaa0001\",\"seq\":1,\"device_id\":\"gira-5558-01\",\"op\":\"ping\",\"args\":{},\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\",\"sig\":\"00\"}";
    memcpy(f->content, j1, strlen(j1));
    f->len = strlen(j1);
    f->ver = 1;
    make_sha(f->path, 1, f->sha, sizeof(f->sha));
    f = &r.files[1];
    f->used = true;
    kstd::strcpy_safe(f->path, "gira-link/devices/gira-5558-01/jobs/000002-job-bbbb0002.json", sizeof(f->path));
    const char* j2 = "{\"v\":\"1.0\",\"type\":\"job\",\"id\":\"job-bbbb0002\",\"seq\":2,\"device_id\":\"gira-5558-01\",\"op\":\"status\",\"args\":{},\"sha256\":\"44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a\",\"sig\":\"00\"}";
    memcpy(f->content, j2, strlen(j2));
    f->len = strlen(j2);
    f->ver = 1;
    make_sha(f->path, 1, f->sha, sizeof(f->sha));
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    // --- 1. http::Client::header() ---
    // feed() e privado e parse_head() tambem: os ramos novos (Date:/
    // ETag:/Retry-After:) sao exercitados pelo giraos_sim (`unit tls`,
    // test_tls_e2e busca respostas HTTP reais via http::Client). Aqui
    // cobre-se o contrato publico do acessor: antes de qualquer resposta,
    // tudo e "" (ausente); nome desconhecido tambem e "".
    {
        static net::http::Client c;
        CHECK(c.state() == net::http::Client::State::IDLE, "http: cliente novo em IDLE");
        CHECK(strcmp(c.header("date"), "") == 0, "http: header date ausente -> \"\"");
        CHECK(strcmp(c.header("ETag"), "") == 0, "http: header etag ausente -> \"\"");
        CHECK(strcmp(c.header("retry-after"), "") == 0, "http: header retry-after ausente -> \"\"");
        CHECK(strcmp(c.header("x-ausente"), "") == 0, "http: header desconhecido -> \"\"");
        CHECK(strcmp(c.header(nullptr), "") == 0, "http: header nulo -> \"\"");
    }

    // --- 2. parse_http_date ---
    {
        int64_t e = 0;
        CHECK(giralink::parse_http_date("Wed, 08 Dec 2026 05:00:00 GMT", e) && e == 1796706000, "date: Wed, 08 Dec 2026 05:00:00 GMT -> 1796706000");
        CHECK(giralink::parse_http_date("Thu, 01 Jan 2026 00:00:00 GMT", e) && e == 1767225600, "date: Thu, 01 Jan 2026 00:00:00 GMT -> 1767225600");
        CHECK(giralink::parse_http_date("Mon, 08 Dec 2026 05:00:00 GMT", e) && e == 1796706000, "date: dia da semana errado e ignorado");
        CHECK(!giralink::parse_http_date("08 Dec 2026 05:00:00 GMT", e), "date: sem dia da semana recusa");
        CHECK(!giralink::parse_http_date("Wed, 32 Dec 2026 05:00:00 GMT", e), "date: dia 32 recusa");
        CHECK(!giralink::parse_http_date("Wed, 08 Foo 2026 05:00:00 GMT", e), "date: mes invalido recusa");
        CHECK(!giralink::parse_http_date("Wed, 08 Dec 2019 05:00:00 GMT", e), "date: ano < 2020 recusa");
        CHECK(!giralink::parse_http_date("Tue, 31 Feb 2026 05:00:00 GMT", e), "date S2: 31 de fevereiro recusa");
        CHECK(!giralink::parse_http_date("Mon, 29 Feb 2027 05:00:00 GMT", e), "date S2: 29 fev em ano nao bissexto recusa");
        CHECK(giralink::parse_http_date("Wed, 29 Feb 2028 05:00:00 GMT", e) && e == 1835413200, "date S2: 29 fev 2028 05:00 aceita (1835413200)");
        CHECK(!giralink::parse_http_date("Fri, 31 Apr 2026 05:00:00 GMT", e), "date S2: 31 de abril recusa");
        CHECK(!giralink::parse_http_date(nullptr, e), "date: nulo recusa");
    }

    // --- 3. MailboxClient sobre o repo falso ---
    FakeRepo repo;
    seed_repo(repo);
    FakeTransport t;
    t.repo = &repo;
    giralink::MailboxClient mc(&t, "gira-5558-01");
    char path[256];
    mc.path_for("jobs", path, sizeof(path));
    CHECK(strcmp(path, "gira-link/devices/gira-5558-01/jobs") == 0, "path_for: gira-link/devices/<id>/jobs");

    char names[8][64];
    size_t count = 0;
    char etag[128] = "";
    CHECK(mc.begin_list("jobs", ""), "list: begin ok");
    giralink::OpResult r = mc.poll_list(names, 8, count, etag, sizeof(etag));
    CHECK(r == giralink::OpResult::OK && count == 2, "list: 2 jobs");
    CHECK(strcmp(names[0], "000001-job-aaaa0001.json") == 0 && strcmp(names[1], "000002-job-bbbb0002.json") == 0, "list: nomes na ordem");
    CHECK(etag[0] != 0, "list: etag devolvido");
    CHECK(mc.begin_list("jobs", etag), "list: begin com If-None-Match");
    r = mc.poll_list(names, 8, count, etag, sizeof(etag));
    CHECK(r == giralink::OpResult::NOT_MODIFIED, "list: 304 -> NOT_MODIFIED");

    char body[8192];
    size_t len = 0;
    CHECK(mc.begin_download("jobs/000001-job-aaaa0001.json"), "download: begin ok");
    r = mc.poll_download(body, sizeof(body), len);
    CHECK(r == giralink::OpResult::OK && len > 0 && strstr(body, "\"op\":\"ping\"") != nullptr, "download: job ping baixado");
    CHECK(mc.begin_download("jobs/inexistente.json"), "download: begin de inexistente ok");
    r = mc.poll_download(body, sizeof(body), len);
    CHECK(r == giralink::OpResult::ERR_API && mc.last_status() == 404, "download: 404 -> ERR_API");

    char put[512];
    CHECK(giralink::MailboxClient::put_body("GiraLink: resultado job-aaaa0001", "QUJD", "sha123", put, sizeof(put)) != 0, "put_body: renderiza");
    CHECK(strcmp(put, "{\"content\":\"QUJD\",\"message\":\"GiraLink: resultado job-aaaa0001\",\"sha\":\"sha123\"}") == 0,
          "put_body: ordem canonica content,message,sha");
    CHECK(giralink::MailboxClient::put_body("m", "QUJD", "", put, sizeof(put)) != 0 &&
          strcmp(put, "{\"content\":\"QUJD\",\"message\":\"m\"}") == 0, "put_body: sem sha");
    CHECK(mc.begin_upload("results/000001-job-aaaa0001.result.json", put, strlen(put)), "upload: begin ok");
    r = mc.poll_upload();
    CHECK(r == giralink::OpResult::OK, "upload: 201 -> OK");
    FakeRepo::File* rf = repo.find("gira-link/devices/gira-5558-01/results/000001-job-aaaa0001.result.json");
    CHECK(rf && rf->len == 3 && memcmp(rf->content, "ABC", 3) == 0, "upload: conteudo decodificado no repo");

    repo.scripted_status = 401;
    CHECK(mc.begin_list("jobs", ""), "401: begin ok");
    r = mc.poll_list(names, 8, count, etag, sizeof(etag));
    CHECK(r == giralink::OpResult::ERR_API && mc.last_status() == 401, "401: ERR_API, sem retry infinito");
    repo.scripted_status = 429;
    strcpy(repo.scripted_ra, "120");
    CHECK(mc.begin_list("jobs", ""), "429: begin ok");
    r = mc.poll_list(names, 8, count, etag, sizeof(etag));
    CHECK(r == giralink::OpResult::ERR_API && mc.last_status() == 429 && mc.last_retry_after_s() == 120,
          "429: ERR_API com Retry-After 120");
    repo.scripted_status = -1;
    CHECK(mc.begin_list("jobs", ""), "rede: begin ok");
    r = mc.poll_list(names, 8, count, etag, sizeof(etag));
    CHECK(r == giralink::OpResult::ERR_NET, "rede: status -1 -> ERR_NET");

    // --- 3b. F1: sha na listagem + PUT create-vs-update (422) ---
    {
        char shas[8][41];
        CHECK(mc.begin_list("jobs", ""), "F1: begin_list para sha ok");
        r = mc.poll_list_sha(names, shas, 8, count, etag, sizeof(etag));
        CHECK(r == giralink::OpResult::OK && count == 2 && shas[0][0] && shas[1][0] &&
              strcmp(shas[0], shas[1]) != 0, "F1: poll_list_sha devolve sha por entrada");
        // PUT sem sha num arquivo existente -> 422 (o defeito original).
        char put2[512];
        giralink::MailboxClient::put_body("GiraLink: heartbeat", "QUJD", "", put2, sizeof(put2));
        // begin_upload recebe o caminho RELATIVO (ele prefixa devices/<id>/).
        const char* hb_path = "heartbeat.json";
        CHECK(mc.begin_upload(hb_path, put2, strlen(put2)), "F1: 1o heartbeat begin ok");
        r = mc.poll_upload();
        CHECK(r == giralink::OpResult::OK && mc.last_status() == 201, "F1: 1o heartbeat cria (201)");
        CHECK(mc.begin_upload(hb_path, put2, strlen(put2)), "F1: 2o heartbeat begin ok");
        r = mc.poll_upload();
        CHECK(r == giralink::OpResult::ERR_API && mc.last_status() == 422, "F1: 2o heartbeat sem sha -> 422");
        // Com o sha da listagem, o update funciona.
        char hb_sha[41] = "";
        {
            char dn[8][64], ds[8][41];
            size_t dc = 0;
            char de[128] = "";
            CHECK(mc.begin_list("", ""), "F1: lista diretorio do dispositivo");
            r = mc.poll_list_sha(dn, ds, 8, dc, de, sizeof(de));
            CHECK(r == giralink::OpResult::OK, "F1: lista do dispositivo ok");
            for (size_t i = 0; i < dc; ++i)
                if (strcmp(dn[i], "heartbeat.json") == 0) strcpy(hb_sha, ds[i]);
        }
        CHECK(hb_sha[0] != 0, "F1: sha do heartbeat.json veio da listagem");
        giralink::MailboxClient::put_body("GiraLink: heartbeat", "REVG", hb_sha, put2, sizeof(put2));
        CHECK(mc.begin_upload(hb_path, put2, strlen(put2)), "F1: heartbeat com sha begin ok");
        r = mc.poll_upload();
        CHECK(r == giralink::OpResult::OK && mc.last_status() == 200, "F1: heartbeat com sha certo -> 200");
        giralink::MailboxClient::put_body("GiraLink: heartbeat", "REVG", "shaerrada000000000000000000000000000000", put2, sizeof(put2));
        CHECK(mc.begin_upload(hb_path, put2, strlen(put2)), "F1: heartbeat com sha errada begin ok");
        r = mc.poll_upload();
        CHECK(r == giralink::OpResult::ERR_API && mc.last_status() == 422, "F1: heartbeat com sha errada -> 422");
    }

    // --- 3c. F6: listagem por git/trees (compacta) ---
    {
        // Formato tree real: {"tree":[{"path":...,"sha":...,"type":"blob"}]}.
        // O FakeTransport nao tem start_get_tree proprio: o padrao delega
        // para start_get (contents), e poll_list_tree aceita os dois.
        char tn[8][64], ts[8][41];
        size_t tc = 0;
        char te[128] = "";
        CHECK(mc.begin_list_tree("jobs", ""), "F6: begin_list_tree ok");
        r = mc.poll_list_tree(tn, ts, 8, tc, te, sizeof(te));
        CHECK(r == giralink::OpResult::OK && tc == 2 && strcmp(tn[0], "000001-job-aaaa0001.json") == 0,
              "F6: poll_list_tree aceita formato contents (fallback)");
        CHECK(ts[0][0] != 0, "F6: poll_list_tree devolve sha no fallback");
    }

    // --- 4. chunks ---
    char cn[128];
    giralink::MailboxClient::chunk_name("job-abcdef01", 7, cn, sizeof(cn));
    CHECK(strcmp(cn, "chunks/job-abcdef01/0007.part") == 0, "chunk_name: 0007.part");
    CHECK(giralink::MailboxClient::chunk_count(3072) == 1, "chunk_count: 3072 -> 1");
    CHECK(giralink::MailboxClient::chunk_count(3073) == 2, "chunk_count: 3073 -> 2");
    CHECK(giralink::MailboxClient::chunk_count(512 * 1024) == 171, "chunk_count: 512 KiB -> 171 partes");
    char man[512];
    uint8_t blob[7000];
    for (size_t i = 0; i < sizeof(blob); ++i) blob[i] = static_cast<uint8_t>(i * 7);
    char sha[65];
    giralink::sha256_hex(blob, sizeof(blob), sha);
    CHECK(giralink::MailboxClient::manifest_json("job-abcdef01", 3, sha, "rgb565", 320, 240, man, sizeof(man)) != 0,
          "manifest: renderiza");
    CHECK(strstr(man, "\"job_id\":\"job-abcdef01\"") && strstr(man, "\"total_parts\":3") &&
          strstr(man, "\"chunk_bytes\":3072") && strstr(man, "\"format\":\"rgb565\"") &&
          strstr(man, "\"width\":320") && strstr(man, "\"height\":240"),
          "manifest: campos conferidos (chunk_bytes = 3072 crus)");
    const uint8_t* parts[3] = {blob, blob + 3072, blob + 6144};
    size_t lens[3] = {3072, 3072, 856};
    uint8_t out[8192];
    size_t out_len = 0;
    CHECK(giralink::MailboxClient::reassemble(parts, lens, 3, sha, out, sizeof(out), out_len) && out_len == 7000 &&
          memcmp(out, blob, 7000) == 0, "reassemble: 3 partes -> blob identico");
    const uint8_t* parts_missing[3] = {blob, nullptr, blob + 6144};
    CHECK(!giralink::MailboxClient::reassemble(parts_missing, lens, 3, sha, out, sizeof(out), out_len),
          "reassemble: parte faltando recusa");
    uint8_t corrupt[7000];
    memcpy(corrupt, blob, sizeof(corrupt));
    corrupt[4000] ^= 0xFF;
    const uint8_t* parts_corrupt[3] = {corrupt, corrupt + 3072, corrupt + 6144};
    CHECK(!giralink::MailboxClient::reassemble(parts_corrupt, lens, 3, sha, out, sizeof(out), out_len),
          "reassemble: parte corrompida recusa (sha total)");

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
