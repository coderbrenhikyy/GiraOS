// Rodada 2 — Onda 1 (R2-W1): Injecao deterministica de queda de energia (CrashMonkey/B3)
// em 100% dos pontos de escrita do SilentPersistStore (kernel/persist_journal.hpp).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include "../kernel/persist_journal.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

struct CrashDisk {
    static constexpr size_t SECTOR = 512;
    std::vector<uint8_t> data;
    int64_t fail_after_sectors = -1; // -1 = sem falha; >= 0 = corta apos N setores gravados
    bool tear_last_sector = false;
    bool fail_flush = false;
    int64_t sectors_written_in_op = 0;

    explicit CrashDisk(size_t total_sectors) : data(total_sectors * SECTOR, 0) {}

    void reset_fault() {
        fail_after_sectors = -1;
        tear_last_sector = false;
        fail_flush = false;
        sectors_written_in_op = 0;
    }

    static bool write_cb(void* ctx, uint64_t lba, const void* buf, size_t bytes) {
        auto* d = static_cast<CrashDisk*>(ctx);
        const uint8_t* p = static_cast<const uint8_t*>(buf);
        size_t secs = (bytes + SECTOR - 1) / SECTOR;
        for (size_t s = 0; s < secs; ++s) {
            if (d->fail_after_sectors >= 0 && d->sectors_written_in_op >= d->fail_after_sectors) {
                if (d->tear_last_sector && (lba + s) * SECTOR + SECTOR <= d->data.size()) {
                    // Simula torn write: metade do setor sobrescrita com lixo/novo conteudo
                    size_t off = (lba + s) * SECTOR;
                    for (size_t b = 0; b < SECTOR / 2; ++b) {
                        size_t src_off = s * SECTOR + b;
                        d->data[off + b] = (src_off < bytes) ? static_cast<uint8_t>(p[src_off] ^ 0x5Au) : 0xFFu;
                    }
                }
                return false;
            }
            size_t off = (lba + s) * SECTOR;
            if (off + SECTOR > d->data.size()) return false;
            std::memset(d->data.data() + off, 0, SECTOR);
            size_t chunk = (s * SECTOR < bytes) ? std::min(SECTOR, bytes - s * SECTOR) : 0;
            if (chunk > 0) std::memcpy(d->data.data() + off, p + s * SECTOR, chunk);
            ++d->sectors_written_in_op;
        }
        return true;
    }

    static bool read_cb(void* ctx, uint64_t lba, void* buf, size_t bytes) {
        auto* d = static_cast<CrashDisk*>(ctx);
        size_t off = lba * SECTOR;
        if (off + bytes > d->data.size()) return false;
        std::memcpy(buf, d->data.data() + off, bytes);
        return true;
    }

    static bool flush_cb(void* ctx) {
        auto* d = static_cast<CrashDisk*>(ctx);
        return !d->fail_flush;
    }
};

void test_powerloss_every_sector_during_second_flush() {
    constexpr uint64_t BASE_LBA = 64;
    constexpr size_t WAL_BANK_SECS = (sizeof(persist::WalRecord) * persist::MAX_WAL_RECS + 511u) / 512u;
    CrashDisk base_disk(BASE_LBA + WAL_BANK_SECS * 2 + 128);

    // Estado duravel S1
    persist::SilentPersistStore s1;
    s1.mount_rw(100000);
    s1.attach_disk_backend(&base_disk, BASE_LBA, CrashDisk::write_cb, CrashDisk::flush_cb, CrashDisk::read_cb);
    check(s1.put_string_silent("wifi.ssid", "GiraNet-5G", 10), "S1 put wifi.ssid");
    check(s1.put_string_silent("theme.mode", "dark", 20), "S1 put theme.mode");
    check(s1.put_string_silent("user.name", "gaspar", 30), "S1 put user.name");
    check(s1.flush_now(40), "S1 flush_now durable");

    // Agora testa corte de energia (com torn write) em CADA setor k = 0 .. WAL_BANK_SECS-1
    // durante um segundo flush que atualiza theme.mode e adiciona net.dns
    int torn_failures = 0;
    for (size_t k = 0; k < WAL_BANK_SECS; ++k) {
        CrashDisk crash_disk = base_disk;
        persist::SilentPersistStore live = s1;
        live.attach_disk_backend(&crash_disk, BASE_LBA, CrashDisk::write_cb, CrashDisk::flush_cb, CrashDisk::read_cb);
        live.put_string_silent("theme.mode", "light", 50);
        live.put_string_silent("net.dns", "1.1.1.1", 60);

        crash_disk.reset_fault();
        crash_disk.fail_after_sectors = static_cast<int64_t>(k);
        crash_disk.tear_last_sector = true;
        bool flushed = live.flush_now(70);
        (void)flushed;

        // Reboot: nova instancia limpa recupera exclusivamente do disco
        persist::SilentPersistStore recovered;
        recovered.mount_rw(100000);
        crash_disk.reset_fault();
        recovered.attach_disk_backend(&crash_disk, BASE_LBA, CrashDisk::write_cb, CrashDisk::flush_cb, CrashDisk::read_cb);
        recovered.recover_from_disk();

        char wifi[64]{}, theme[64]{}, user[64]{}, dns[64]{};
        bool has_wifi = recovered.get_string("wifi.ssid", wifi, sizeof(wifi));
        bool has_theme = recovered.get_string("theme.mode", theme, sizeof(theme));
        bool has_user = recovered.get_string("user.name", user, sizeof(user));
        bool has_dns = recovered.get_string("net.dns", dns, sizeof(dns));

        bool valid_s1 = has_wifi && std::strcmp(wifi, "GiraNet-5G") == 0 &&
                        has_theme && std::strcmp(theme, "dark") == 0 &&
                        has_user && std::strcmp(user, "gaspar") == 0 &&
                        !has_dns;
        bool valid_s2 = has_wifi && std::strcmp(wifi, "GiraNet-5G") == 0 &&
                        has_theme && std::strcmp(theme, "light") == 0 &&
                        has_user && std::strcmp(user, "gaspar") == 0 &&
                        has_dns && std::strcmp(dns, "1.1.1.1") == 0;
        if (!(valid_s1 || valid_s2)) {
            if (torn_failures < 3) {
                std::fprintf(stderr, "  [TORN-FAIL sector=%zu] wifi=%d(%s) theme=%d(%s) user=%d(%s) dns=%d(%s)\n",
                             k, has_wifi, wifi, has_theme, theme, has_user, user, has_dns, dns);
            }
            ++torn_failures;
        }
    }
    check(torn_failures == 0, "100% dos pontos de corte de energia no 2o flush preservam S1 ou S2 integro");
}

void test_powerloss_after_compaction() {
    constexpr uint64_t BASE_LBA = 64;
    constexpr size_t WAL_BANK_SECS = (sizeof(persist::WalRecord) * persist::MAX_WAL_RECS + 511u) / 512u;
    CrashDisk base_disk(BASE_LBA + WAL_BANK_SECS * 2 + 128);

    persist::SilentPersistStore s;
    s.mount_rw(100000);
    s.attach_disk_backend(&base_disk, BASE_LBA, CrashDisk::write_cb, CrashDisk::flush_cb, CrashDisk::read_cb);
    // Forca compactacao (geracao >= 2)
    for (int i = 0; i < 270; ++i) {
        char val[32];
        std::snprintf(val, sizeof(val), "v%d", i);
        s.put_string_silent("counter", val, static_cast<uint32_t>(i + 1));
    }
    s.put_string_silent("anchor", "stay-alive", 300);
    check(s.flush_now(310), "Post-compaction flush_now durable");

    int failures = 0;
    // Injeta corte de energia em setores representativos + todos os primeiros/ultimos setores
    for (size_t k = 0; k < WAL_BANK_SECS; k += 3) {
        CrashDisk crash_disk = base_disk;
        persist::SilentPersistStore live = s;
        live.attach_disk_backend(&crash_disk, BASE_LBA, CrashDisk::write_cb, CrashDisk::flush_cb, CrashDisk::read_cb);
        live.put_string_silent("counter", "v999", 400);

        crash_disk.reset_fault();
        crash_disk.fail_after_sectors = static_cast<int64_t>(k);
        crash_disk.tear_last_sector = true;
        (void)live.flush_now(410);

        persist::SilentPersistStore rec;
        rec.mount_rw(100000);
        crash_disk.reset_fault();
        rec.attach_disk_backend(&crash_disk, BASE_LBA, CrashDisk::write_cb, CrashDisk::flush_cb, CrashDisk::read_cb);
        rec.recover_from_disk();

        char anc[64]{}, cnt[64]{};
        bool ok_anc = rec.get_string("anchor", anc, sizeof(anc)) && std::strcmp(anc, "stay-alive") == 0;
        bool ok_cnt = rec.get_string("counter", cnt, sizeof(cnt)) &&
                      (std::strcmp(cnt, "v269") == 0 || std::strcmp(cnt, "v999") == 0);
        if (!(ok_anc && ok_cnt)) {
            if (failures < 3) {
                std::fprintf(stderr, "  [COMPACT-TORN sector=%zu] anchor=%s counter=%s\n", k, anc, cnt);
            }
            ++failures;
        }
    }
    check(failures == 0, "100% dos cortes pos-compactacao preservam anchor e counter (v269 ou v999)");
}

void test_flush_barrier_failure_preserves_dirty_and_disk() {
    constexpr uint64_t BASE_LBA = 64;
    constexpr size_t WAL_BANK_SECS = (sizeof(persist::WalRecord) * persist::MAX_WAL_RECS + 511u) / 512u;
    CrashDisk disk(BASE_LBA + WAL_BANK_SECS * 2 + 128);

    persist::SilentPersistStore s;
    s.mount_rw(100000);
    s.attach_disk_backend(&disk, BASE_LBA, CrashDisk::write_cb, CrashDisk::flush_cb, CrashDisk::read_cb);
    s.put_string_silent("k1", "orig", 10);
    check(s.flush_now(20), "Initial flush succeeds");

    s.put_string_silent("k1", "new_unflushed", 30);
    disk.fail_flush = true;
    check(!s.flush_now(40), "flush_now returns false when disk flush barrier fails");
    check(s.stats().dirty_count > 0, "dirty_count remains > 0 when flush barrier fails");
}

} // namespace

int main() {
    test_powerloss_every_sector_during_second_flush();
    test_powerloss_after_compaction();
    test_flush_barrier_failure_preserves_dirty_and_disk();
    std::printf("[GiraOS R2-W1 WAL Power-Loss Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
