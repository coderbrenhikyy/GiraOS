// GiraLink L1 — passo 11: integracao (loop completo contra a caixa de
// correio local, dirigida por work/gira-link/l1_integration_driver.py).
//
// Binario do lado do aparelho: o agente roda com relogio real e um
// transporte que EMULA a API contents do GitHub sobre um diretorio local
// (devices/<id>/{device.json,pair/,jobs/,results/,chunks/,heartbeat.json}
// — o mesmo layout de mailbox.py). O driver Python e o operador: le
// device.json, pareia com sealed box real, escreve jobs e confere os
// resultados assinados. O codigo de pareamento sai por um side-channel
// (arquivo code_file, so no harness de teste — no aparelho real ele vai
// para a tela do Goose).
//
// Uso: giralink_integration_test <mailbox_dir> <device_id> <code_file>
// Sai 0 quando o job agent.off conclui (agente se desliga) e 1 em timeout.
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/agent.hpp"
#include "../net/giralink/sealed.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>  // clock_gettime / nanosleep

static uint8_t g_arena[256u << 20];

static uint64_t g_rng = 0x13579bdf2468aceULL;
static bool test_fill(void* out, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < n; ++i) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
        p[i] = static_cast<uint8_t>(g_rng >> 56);
    }
    return true;
}

static uint64_t epoch_ms() {
    struct timespec ts {};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

struct RealClock : giralink::AgentClock {
    uint64_t t0 = 0;
    uint64_t now_ms() const override { return epoch_ms(); }
    uint64_t uptime_ms() const override { return epoch_ms() - t0; }
};

struct RealNet : giralink::AgentNet {
    bool link_up() const override { return true; }
    bool has_ip() const override { return true; }
    void ip_str(char* out, size_t cap) const override { kstd::strcpy_safe(out, "192.168.0.42", cap); }
    const char* net_name() const override { return "ethernet"; }
    uint32_t procs() const override { return 3; }
};

struct MemStore : giralink::AgentStore {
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

// Transporte sobre diretorio local, emulando a API contents do GitHub:
// GET lista -> [{"name":...,"type":"file"}]; GET arquivo -> bytes crus;
// PUT {"content": b64, ...} -> decodifica e grava o arquivo.
struct DirTransport : giralink::MailboxTransport {
    char root[512] = "";
    char devdir[576] = "";
    uint64_t gets = 0, puts = 0;
    bool busy_ = false, done_ = false;
    char pending_path[768] = "";
    char pending_body[256u << 10] = "";
    size_t pending_len = 0;
    bool is_put = false;

    void rel_path(const char* path, char* out, size_t cap) {
        // "gira-link/devices/<id>/<rel>" -> <root>/devices/<id>/<rel>
        const char* p = strstr(path, "devices/");
        if (!p) { out[0] = 0; return; }
        kstd::strcpy_safe(out, root, cap);
        kstd::strcat_safe(out, "/", cap);
        kstd::strcat_safe(out, p, cap);
    }
    static int cmp_str(const void* a, const void* b) {
        return strcmp(static_cast<const char*>(a), static_cast<const char*>(b));
    }
    bool start_get(const char* path, const char* /*if_none_match*/) override {
        if (busy_) return false;
        ++gets;
        kstd::strcpy_safe(pending_path, path, sizeof(pending_path));
        is_put = false;
        busy_ = true; done_ = false;
        return true;
    }
    bool start_put(const char* path, const char* body, size_t body_len) override {
        if (busy_) return false;
        ++puts;
        kstd::strcpy_safe(pending_path, path, sizeof(pending_path));
        size_t n = body_len < sizeof(pending_body) - 1 ? body_len : sizeof(pending_body) - 1;
        memcpy(pending_body, body, n);
        pending_body[n] = 0;
        pending_len = n;
        is_put = true;
        busy_ = true; done_ = false;
        return true;
    }
    void poll() override { done_ = true; }
    bool done() const override { return done_; }
    int finish(char* body, size_t cap, size_t& body_len, char* etag_out, size_t etag_cap,
               char* /*ra*/, size_t /*ra_cap*/) override {
        body_len = 0;
        if (etag_out && etag_cap) etag_out[0] = 0;
        busy_ = false;
        if (is_put) {
            // Decodifica o content e grava.
            const char* p = strstr(pending_body, "\"content\":\"");
            if (!p) return 400;
            p += 11;
            const char* e = strchr(p, '"');
            if (!e) return 400;
            size_t n = static_cast<size_t>(e - p);
            static char b64[256u << 10];
            if (n >= sizeof(b64)) return 400;
            memcpy(b64, p, n);
            b64[n] = 0;
            static uint8_t raw[256u << 10];
            size_t rl = giralink::b64_decode(b64, n, raw, sizeof(raw));
            if (!rl && n > 0) return 400;
            char fp[768];
            rel_path(pending_path, fp, sizeof(fp));
            FILE* f = fopen(fp, "wb");
            if (!f) return 404;
            size_t w = fwrite(raw, 1, rl, f);
            fclose(f);
            return w == rl ? 201 : 500;
        }
        char fp[768];
        rel_path(pending_path, fp, sizeof(fp));
        // Lista de diretorio? (opendir: qualquer diretorio do layout,
        // incluindo o diretorio do dispositivo — a busca de sha de F1
        // lista "" para device.json/heartbeat.json.)
        size_t fplen = kstd::strlen(fp);
        while (fplen > 0 && fp[fplen - 1] == '/') fp[--fplen] = 0;
        DIR* probe = opendir(fp);
        bool is_dir = probe != nullptr;
        if (probe) closedir(probe);
        if (is_dir) {
            DIR* d = opendir(fp);
            if (!d) return 404;
            static char names[64][64];
            size_t count = 0;
            struct dirent* ent;
            while ((ent = readdir(d)) != nullptr && count < 64) {
                if (ent->d_name[0] == '.') continue;
                kstd::strcpy_safe(names[count], ent->d_name, sizeof(names[count]));
                ++count;
            }
            closedir(d);
            qsort(names, count, sizeof(names[0]), &DirTransport::cmp_str);
            body_len = 0;
            body[body_len++] = '[';
            for (size_t i = 0; i < count; ++i) {
                if (i) body[body_len++] = ',';
                size_t nl = kstd::strlen(names[i]);
                if (body_len + nl + 64 > cap) break;
                memcpy(body + body_len, "{\"name\":\"", 9);
                body_len += 9;
                memcpy(body + body_len, names[i], nl);
                body_len += nl;
                // sha falso deterministico por nome (o PUT do DirTransport
                // ignora o sha; o agente so precisa de um valor nao-vazio).
                unsigned h = 2166136261u;
                for (size_t k = 0; k < nl; ++k) { h ^= static_cast<unsigned char>(names[i][k]); h *= 16777619u; }
                char sha_txt[64];
                snprintf(sha_txt, sizeof(sha_txt), "\",\"sha\":\"%08x%08x%08x%08x%08x\"}", h, h ^ 0xabcdef01u,
                         h * 2654435761u, h + 0x12345678u, h ^ 0xdeadbeefu);
                size_t sl = kstd::strlen(sha_txt);
                memcpy(body + body_len, sha_txt, sl);
                body_len += sl;
            }
            body[body_len++] = ']';
            body[body_len] = 0;
            return 200;
        }
        FILE* f = fopen(fp, "rb");
        if (!f) return 404;
        body_len = fread(body, 1, cap, f);
        fclose(f);
        return 200;
    }
    bool busy() const override { return busy_; }
};

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "uso: %s <mailbox_dir> <device_id> <code_file>\n", argv[0]);
        return 2;
    }
    const char* mailbox = argv[1];
    const char* device_id = argv[2];
    const char* code_file = argv[3];
    kheap().init(g_arena, sizeof(g_arena));

    RealClock clock;
    clock.t0 = epoch_ms();
    RealNet net;
    MemStore store;
    DirTransport transport;
    Shot320 shot;
    kstd::strcpy_safe(transport.root, mailbox, sizeof(transport.root));
    const char repo[] = "coderbrenhikyy/gira-link-test";
    store.write("/gira/mailbox_repo.txt", repo, sizeof(repo) - 1);

    giralink::Agent agent(&clock, &net, &store, &transport, &shot, test_fill, device_id);
    if (!agent.init()) {
        printf("INTEGRATION device init falhou\n");
        return 1;
    }
    printf("INTEGRATION device init ok, estado=%d\n", static_cast<int>(agent.status().state));
    fflush(stdout);

    uint32_t last_code = 0;
    bool paired_reported = false;
    uint64_t start = epoch_ms();
    const uint64_t TIMEOUT_MS = 120000;
    while (epoch_ms() - start < TIMEOUT_MS) {
        agent.step();
        const giralink::AgentStatus& st = agent.status();
        if (st.code_active && st.pairing_code != 0 && st.pairing_code != last_code) {
            last_code = st.pairing_code;
            FILE* f = fopen(code_file, "w");
            if (f) {
                fprintf(f, "%06u\n", st.pairing_code);
                fclose(f);
            }
            printf("CODE %06u\n", st.pairing_code);
            fflush(stdout);
        }
        if (!paired_reported && st.state == giralink::LinkState::PAIRED) {
            paired_reported = true;
            printf("STATE PAIRED after %llu ms\n", (unsigned long long)(epoch_ms() - start));
            fflush(stdout);
        }
        if (!agent.enabled()) {
            printf("STATE OFF (agent.off) after %llu ms, jobs_done=%llu jobs_refused=%llu gets=%llu puts=%llu\n",
                   (unsigned long long)(epoch_ms() - start),
                   (unsigned long long)st.jobs_done, (unsigned long long)st.jobs_refused,
                   (unsigned long long)transport.gets, (unsigned long long)transport.puts);
            printf("INTEGRATION device OK\n");
            fflush(stdout);
            return 0;
        }
        // 50 ms por iteracao (relogio real).
        struct timespec ts {};
        ts.tv_nsec = 50 * 1000 * 1000;
        nanosleep(&ts, nullptr);
    }
    printf("INTEGRATION device TIMEOUT estado=%d gets=%llu puts=%llu\n",
           static_cast<int>(agent.status().state),
           (unsigned long long)transport.gets, (unsigned long long)transport.puts);
    fflush(stdout);
    return 1;
}
