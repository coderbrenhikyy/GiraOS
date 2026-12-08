// GiraLink L1 — passo 7: auditoria append-only na FAT (PROTOCOL.md 5).
//
// Volume::append_file sobre RamDisk FAT32 (padrao de tests/v41_hardening_test.cpp):
// 1.000 linhas via AuditLog, ordem + integridade apos leitura, multiplos
// clusters; queda simulada no meio do append (FlakyCtx, padrao de
// tests/installer_audit.cpp): o conteudo antigo sobrevive intacto e o
// tamanho nao muda; varredura de segredos no arquivo (device_key,
// session_key, codigo de pareamento, PAT — nenhum pode aparecer).
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../kernel/block.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../kernel/json.hpp"
#include "../net/giralink/audit.hpp"
#include <cstdio>
#include <cstring>

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[256u << 20];  // 2 discos de 64 MiB + folga (kmalloc do RamDisk)

// Dispositivo com falha de escrita programavel (queda de energia / erro de I/O).
struct FlakyCtx { block::RamDisk* rd; int64_t writes_left; };
static bool flaky_wr(void* c, uint64_t lba, uint32_t n, const void* b) {
    auto* f = static_cast<FlakyCtx*>(c);
    if (f->writes_left == 0) return false;
    if (f->writes_left > 0) --f->writes_left;
    return block::RamDisk::wr_cb(f->rd, lba, n, b);
}
static bool flaky_rd(void* c, uint64_t lba, uint32_t n, void* b) {
    return block::RamDisk::rd_cb(static_cast<FlakyCtx*>(c)->rd, lba, n, b);
}
static bool flaky_fl(void* c) { return block::RamDisk::fl_cb(static_cast<FlakyCtx*>(c)->rd); }

struct VolCtx {
    fat32::Volume vol;
    bool append(const char* data, size_t n) { return vol.append_file("/gira/logs/gira-link-audit.log", data, n); }
};
static bool audit_append_thunk(void* ctx, const char* data, size_t n) {
    return static_cast<VolCtx*>(ctx)->append(data, n);
}

static const uint64_t DISK_SECS = 131072ULL;  // 64 MiB
static const uint64_t ESP_START = 2048ULL;
static const uint64_t ESP_SECS = 81920ULL;    // 40 MiB FAT32
static const uint64_t WIN_START = 83968ULL;
static const uint64_t WIN_SECS = 40960ULL;

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    // ---- Disco 1: 1.000 linhas ---------------------------------------
    block::RamDisk rd{};
    CHECK(rd.init(DISK_SECS, 512u), "disco: RamDisk 64 MiB");
    block::manager().reset();
    int idx = block::manager().register_device(
        "nvme0", "Inspiron SSD Test", "SN-AUDIT", block::BusType::NVME,
        512u, rd.sectors, false, false, true,
        &rd, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
    block::Device* dev = block::manager().get(idx);
    CHECK(dev != nullptr, "disco: device registrado");
    CHECK(fat32::write_gpt_layout(*dev, ESP_START, ESP_SECS, WIN_START, WIN_SECS), "disco: GPT (ESP + NTFS)");
    CHECK(fat32::format_fat32(*dev, ESP_START, ESP_SECS, "SYSTEM"), "disco: format FAT32 na ESP");

    VolCtx ctx;
    CHECK(ctx.vol.open(dev, ESP_START), "volume: aberto");
    CHECK(ctx.vol.mkdir("/gira") && ctx.vol.mkdir("/gira/logs"), "volume: mkdir /gira/logs");

    giralink::AuditLog log;
    log.ctx = &ctx;
    log.append = &audit_append_thunk;
    const uint64_t T0 = 1796706000000ULL;
    bool all_ok = true;
    for (int i = 0; i < 1000; ++i) {
        const char* op = (i % 3 == 0) ? "ping" : ((i % 3 == 1) ? "status" : "paired");
        if (!log.write(T0 + static_cast<uint64_t>(i) * 1000, "device->operator", "gira-5558-01",
                       "job", "job-abcdef01", op, (i % 2 == 0) ? 1 : 0)) { all_ok = false; break; }
    }
    CHECK(all_ok, "append: 1.000 linhas escritas");
    CHECK(log.lines == 1000, "append: AuditLog.lines == 1000");

    // Leitura de volta: ordem + integridade.
    static uint8_t buf[512u << 10];
    size_t len = 0;
    CHECK(ctx.vol.read_file("/gira/logs/gira-link-audit.log", buf, sizeof(buf), len), "leitura: arquivo lido");
    CHECK(len > 100 * 1024, "leitura: > 100 KiB (varios clusters)");
    buf[len] = 0;
    // Conta linhas e confere ts_ms crescente + campos.
    int lines = 0;
    uint64_t prev_ts = 0;
    bool ordered = true, shape = true;
    const char* p = reinterpret_cast<const char*>(buf);
    while (*p) {
        const char* e = strchr(p, '\n');
        if (!e) break;
        ++lines;
        if (!strstr(p, "\"ts_ms\":") || !strstr(p, "\"device_id\":\"gira-5558-01\"") || !strstr(p, "\"op\":")) shape = false;
        // ts_ms e o primeiro campo; extrai o numero.
        const char* t = strstr(p, "\"ts_ms\":");
        uint64_t ts = 0;
        if (t) {
            t += 9;
            while (*t >= '0' && *t <= '9') { ts = ts * 10 + static_cast<uint64_t>(*t - '0'); ++t; }
        }
        if (ts <= prev_ts && lines > 1) ordered = false;
        prev_ts = ts;
        p = e + 1;
    }
    CHECK(lines == 1000, "leitura: 1.000 linhas de volta");
    CHECK(ordered, "leitura: ts_ms em ordem crescente");
    CHECK(shape, "leitura: toda linha tem ts_ms/device_id/op");
    // Primeira linha parseia como JSON com os 7 campos (json::Doc).
    {
        json::Doc doc;
        const char* e = strchr(reinterpret_cast<const char*>(buf), '\n');
        size_t first_len = e ? static_cast<size_t>(e - reinterpret_cast<const char*>(buf)) : 0;
        CHECK(first_len > 0 && doc.parse(reinterpret_cast<const char*>(buf), first_len), "leitura: 1a linha parseia como JSON");
        CHECK(doc.path("ts_ms") >= 0 && doc.path("dir") >= 0 && doc.path("device_id") >= 0 &&
              doc.path("type") >= 0 && doc.path("job_id") >= 0 && doc.path("op") >= 0 && doc.path("ok") >= 0,
              "leitura: 1a linha tem os 7 campos");
    }
    // Varredura de segredos no arquivo inteiro.
    {
        uint8_t device_key[32], session_key[32];
        for (int i = 0; i < 32; ++i) { device_key[i] = static_cast<uint8_t>(i); session_key[i] = static_cast<uint8_t>(0x21 + i); }
        auto contains = [&](const uint8_t* needle, size_t n) {
            if (len < n) return false;
            for (size_t i = 0; i + n <= len; ++i) if (memcmp(buf + i, needle, n) == 0) return true;
            return false;
        };
        CHECK(!contains(device_key, 32), "segredos: device_key NAO esta no log");
        CHECK(!contains(session_key, 32), "segredos: session_key NAO esta no log");
        CHECK(strstr(reinterpret_cast<const char*>(buf), "482913") == nullptr, "segredos: codigo de pareamento NAO esta no log");
        CHECK(strstr(reinterpret_cast<const char*>(buf), "ghp_") == nullptr, "segredos: PAT NAO esta no log");
    }

    // ---- Disco 2: queda no meio do append -----------------------------
    block::RamDisk rd2{};
    CHECK(rd2.init(DISK_SECS, 512u), "queda: RamDisk 2");
    FlakyCtx flaky{&rd2, -1};  // -1 = ilimitado, ate programar a falha
    block::manager().reset();
    int idx2 = block::manager().register_device(
        "nvme1", "Inspiron SSD Test 2", "SN-AUDIT2", block::BusType::NVME,
        512u, rd2.sectors, false, false, true,
        &flaky, flaky_rd, flaky_wr, flaky_fl);
    block::Device* dev2 = block::manager().get(idx2);
    CHECK(dev2 != nullptr && fat32::write_gpt_layout(*dev2, ESP_START, ESP_SECS, WIN_START, WIN_SECS) &&
          fat32::format_fat32(*dev2, ESP_START, ESP_SECS, "SYSTEM"), "queda: disco 2 formatado");
    VolCtx ctx2;
    CHECK(ctx2.vol.open(dev2, ESP_START) && ctx2.vol.mkdir("/gira") && ctx2.vol.mkdir("/gira/logs"),
          "queda: volume 2 aberto");
    // Semente: 10 linhas (conteudo antigo que deve sobreviver).
    giralink::AuditLog log2;
    log2.ctx = &ctx2;
    log2.append = &audit_append_thunk;
    bool seed_ok = true;
    for (int i = 0; i < 10; ++i)
        seed_ok = seed_ok && log2.write(T0 + static_cast<uint64_t>(i) * 1000, "device->operator", "gira-5558-01", "job", "job-seed0001", "ping", 1);
    CHECK(seed_ok && log2.lines == 10, "queda: semente de 10 linhas");
    size_t seed_len = 0;
    static uint8_t seed_buf[64u << 10];
    CHECK(ctx2.vol.read_file("/gira/logs/gira-link-audit.log", seed_buf, sizeof(seed_buf), seed_len), "queda: semente lida");
    // Falha imediata (0 escritas): append recusa e nao toca no original.
    flaky.writes_left = 0;
    const char fail_line[] = "{\"ts_ms\":9999999999999}\n";
    CHECK(!ctx2.append(fail_line, sizeof(fail_line) - 1), "queda: append com disco falhando recusa");
    size_t len2 = 0;
    static uint8_t buf2[64u << 10];
    CHECK(ctx2.vol.read_file("/gira/logs/gira-link-audit.log", buf2, sizeof(buf2), len2), "queda: arquivo legivel apos falha");
    CHECK(len2 == seed_len && memcmp(buf2, seed_buf, seed_len) == 0, "queda: conteudo antigo intacto (falha imediata)");
    // Falha no meio (1 escrita permitida, append de 64 KiB): recusa e o
    // tamanho nao muda — o diretorio so e atualizado DEPOIS dos dados+FAT.
    flaky.writes_left = 1;
    static char big[64u << 10];
    memset(big, 'X', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\n';
    CHECK(!ctx2.append(big, sizeof(big)), "queda: append de 64 KiB com 1 escrita recusa");
    size_t len3 = 0;
    CHECK(ctx2.vol.read_file("/gira/logs/gira-link-audit.log", buf2, sizeof(buf2), len3), "queda: arquivo legivel apos falha no meio");
    CHECK(len3 == seed_len && memcmp(buf2, seed_buf, seed_len) == 0, "queda: conteudo antigo intacto (falha no meio, tamanho igual)");
    // Com o disco bom de novo, o append volta a funcionar no mesmo arquivo.
    flaky.writes_left = -1;
    const char ok_line[] = "{\"ts_ms\":1796706010000}\n";
    CHECK(ctx2.append(ok_line, sizeof(ok_line) - 1), "queda: append volta a funcionar com disco bom");
    size_t len4 = 0;
    CHECK(ctx2.vol.read_file("/gira/logs/gira-link-audit.log", buf2, sizeof(buf2), len4) && len4 == seed_len + (sizeof(ok_line) - 1),
          "queda: arquivo cresce apos recuperacao (semente + 24)");

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
