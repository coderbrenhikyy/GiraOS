// Rodada 3 — Bloco B (R3-B1): Endurecimento estrito do WAL (val_len==8 obrigatorio em gen>=2,
// migracao explicita legada, medicao de amplificacao de escrita e guarda anti-colisao GPT).
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../kernel/persist_journal.hpp"
#include "../kernel/fat32_rw.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) ++g_pass;
    else { ++g_fail; std::fprintf(stderr, "FAIL: %s\n", msg); }
}

void test_reject_val_len_zero_and_legacy_migration() {
    constexpr size_t WAL_BANK_SECS = (sizeof(persist::WalRecord) * persist::MAX_WAL_RECS + 511u) / 512u;
    std::vector<uint8_t> disk(WAL_BANK_SECS * 2 * 512, 0);
    auto wr = [](void* ctx, uint64_t lba, const void* buf, size_t bytes) -> bool {
        auto* d = static_cast<std::vector<uint8_t>*>(ctx);
        if (lba * 512 + bytes > d->size()) return false;
        std::memcpy(d->data() + lba * 512, buf, bytes);
        return true;
    };
    auto rd = [](void* ctx, uint64_t lba, void* buf, size_t bytes) -> bool {
        auto* d = static_cast<std::vector<uint8_t>*>(ctx);
        if (lba * 512 + bytes > d->size()) return false;
        std::memcpy(buf, d->data() + lba * 512, bytes);
        return true;
    };
    auto fl = [](void*) -> bool { return true; };

    // 1) Cria um registro CHECKPOINT_END no formato legado (val_len == 0) na geracao 2 no banco 1
    persist::WalRecord bank[persist::MAX_WAL_RECS]{};
    // Registro 0: PUT k1=legacy
    bank[0].magic = persist::WAL_MAGIC;
    bank[0].generation = 2;
    bank[0].seq = 1;
    bank[0].op = persist::RecordOp::PUT;
    bank[0].committed = 1;
    std::strcpy(bank[0].key, "k1");
    std::memcpy(bank[0].val, "legacy", 6);
    bank[0].val_len = 6;
    // Calcula CRC compativel
    auto calc_crc = [](const persist::WalRecord& rec) -> uint32_t {
        uint32_t c = 0;
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.magic), sizeof(rec.magic));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.generation), sizeof(rec.generation));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.seq), sizeof(rec.seq));
        uint8_t op_b = static_cast<uint8_t>(rec.op);
        c = installer64::crc32_update(c, &op_b, 1);
        c = installer64::crc32_update(c, &rec.committed, sizeof(rec.committed));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.val_len), sizeof(rec.val_len));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(rec.key), persist::MAX_KEY_LEN);
        c = installer64::crc32_update(c, rec.val, rec.val_len);
        return c;
    };
    bank[0].crc32 = calc_crc(bank[0]);

    // Registro 1: CHECKPOINT_END com val_len == 0 (formato legado pre-R2)
    bank[1].magic = persist::WAL_MAGIC;
    bank[1].generation = 2;
    bank[1].seq = 2;
    bank[1].op = persist::RecordOp::CHECKPOINT_END;
    bank[1].committed = 1;
    bank[1].val_len = 0;
    std::strcpy(bank[1].key, "__checkpoint__");
    bank[1].crc32 = calc_crc(bank[1]);

    std::memcpy(disk.data() + WAL_BANK_SECS * 512, bank, sizeof(bank));

    // Por padrao (modo estrito R3-B1): DEVE rejeitar val_len == 0 em gen >= 2!
    persist::SilentPersistStore strict_store;
    strict_store.mount_rw(100000);
    strict_store.attach_disk_backend(&disk, 0, wr, fl, rd);
    strict_store.recover_from_disk();
    char buf[32]{};
    check(!strict_store.get_string("k1", buf, sizeof(buf)),
          "R3-B1: CHECKPOINT_END com val_len==0 rejeitado por padrao em gen>=2");

    // Com flag explicita de migracao legada: DEVE aceitar
    persist::SilentPersistStore mig_store;
    mig_store.mount_rw(100000);
    mig_store.set_allow_legacy_v1_checkpoint(true);
    mig_store.attach_disk_backend(&disk, 0, wr, fl, rd);
    mig_store.recover_from_disk();
    check(mig_store.get_string("k1", buf, sizeof(buf)) && std::strcmp(buf, "legacy") == 0,
          "R3-B1: migracao explicita allow_legacy_v1_checkpoint(true) recupera disco legado");
}

void test_write_amplification_and_gpt_collision_guard() {
    constexpr size_t WAL_BANK_SECS = (sizeof(persist::WalRecord) * persist::MAX_WAL_RECS + 511u) / 512u;
    std::vector<uint8_t> disk(WAL_BANK_SECS * 2 * 512, 0);
    auto wr = [](void* ctx, uint64_t lba, const void* buf, size_t bytes) -> bool {
        auto* d = static_cast<std::vector<uint8_t>*>(ctx);
        if (lba * 512 + bytes > d->size()) return false;
        std::memcpy(d->data() + lba * 512, buf, bytes);
        return true;
    };
    auto fl = [](void*) -> bool { return true; };

    persist::SilentPersistStore s;
    s.mount_rw(100000);
    s.attach_disk_backend(&disk, 0, wr, fl, nullptr);
    s.put_string_silent("a", "1", 10);
    check(s.flush_now(20), "Flush 1 succeeds");
    const uint64_t b1 = s.stats().bytes_written_to_disk;
    check(b1 == sizeof(persist::WalRecord) * persist::MAX_WAL_RECS,
          "R3-B1: bytes_written_to_disk mede exatamente 1 banco por flush");
    // Segundo flush sem dirty nao deve regravar disco desnecessariamente
    check(s.flush_now(30), "Flush 2 (clean) succeeds");
    check(s.stats().bytes_written_to_disk == b1,
          "R3-B1: flush_now() sem dirty evita amplificacao de escrita");
    std::printf("  [R3-B1 METRIC] bytes_per_flush=%llu (%.1f KiB) | max_rate_2s=%.1f MiB/h\n",
                static_cast<unsigned long long>(b1),
                static_cast<double>(b1) / 1024.0,
                (static_cast<double>(b1) * 1800.0) / (1024.0 * 1024.0));

    // Guarda anti-colisao GPT
    const uint64_t wal_total_secs = WAL_BANK_SECS * 2u;
    uint64_t out_lba = 0;
    // Caso 1: disco muito pequeno -> recusado
    check(!persist::compute_safe_wal_lba(500u, wal_total_secs, 0u, out_lba),
          "R3-B1: disco pequeno demais recusado");
    // Caso 2: ultima particao GPT invade a area reservada no fim do disco -> recusado!
    check(!persist::compute_safe_wal_lba(20000u, wal_total_secs, 19800u, out_lba),
          "R3-B1: colisao com ultima particao GPT recusada (fail-safe)");
    // Caso 3: espaco livre suficiente apos ultima particao e antes do backup GPT (33 setores) -> aceito
    check(persist::compute_safe_wal_lba(20000u, wal_total_secs, 10000u, out_lba) &&
          out_lba > 10000u && out_lba + wal_total_secs <= 20000u - 33u,
          "R3-B1: regiao WAL segura entre ultima particao e backup GPT aceita");
}

} // namespace

int main() {
    test_reject_val_len_zero_and_legacy_migration();
    test_write_amplification_and_gpt_collision_guard();
    std::printf("[GiraOS R3-B1 WAL Hardening Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
