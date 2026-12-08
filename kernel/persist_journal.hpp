#pragma once
// GiraOS Elite v4.1 — Persistencia Automatica e Silenciosa (WAL Journal + Write-Back Cache)
//
// Garante comportamento estilo macOS / Windows no SSD/HDD/NVMe:
//   - Montagem RW persistente por padrao para arquivos de usuario, configuracoes,
//     redes Wi-Fi salvas, pareamentos Bluetooth e estado do sistema.
//   - NUNCA pede confirmacao ao usuario para gravar dados/configuracoes.
//   - Journaling transacional (Write-Ahead Log com geracao/epoch, CRC32 completo e
//     sequence numbers monotonicos) + recuperacao limpa de transacoes parciais apos
//     queda subita de energia (sem dependencia de libc/<string.h>).

#include <stdint.h>
#include <stddef.h>
#include "installer_stream64.hpp"

namespace persist {

inline constexpr uint32_t WAL_MAGIC      = 0x474A524Cu; // "GJRL"
inline constexpr uint32_t MAX_ENTRIES    = 128u;
inline constexpr size_t   MAX_KEY_LEN    = 64u;
inline constexpr size_t   MAX_VAL_LEN    = 256u;
inline constexpr uint32_t MAX_WAL_RECS   = 256u;

enum class RecordOp : uint8_t { PUT = 1, DELETE = 2, CHECKPOINT_END = 3 };

struct WalRecord {
    uint32_t magic = WAL_MAGIC;
    uint32_t generation = 0;
    uint32_t seq = 0;
    RecordOp op = RecordOp::PUT;
    uint8_t  committed = 0;
    uint16_t val_len = 0;
    char     key[MAX_KEY_LEN]{};
    uint8_t  val[MAX_VAL_LEN]{};
    uint32_t crc32 = 0;
};

struct Entry {
    bool     used = false;
    bool     dirty = false;
    char     key[MAX_KEY_LEN]{};
    uint8_t  val[MAX_VAL_LEN]{};
    uint16_t val_len = 0;
    uint32_t last_seq = 0;
};

struct Stats {
    uint32_t silent_writes = 0;
    uint32_t bg_flushes = 0;
    uint32_t journal_commits = 0;
    uint32_t journal_replays = 0;
    uint32_t corrupt_records_skipped = 0;
    uint32_t dirty_count = 0;
    uint64_t bytes_written_to_disk = 0;
};

// [R3-B1] Calcula LBA seguro para o WAL evitando colisao com a ultima particao GPT e o GPT de backup (33 setores).
inline bool compute_safe_wal_lba(uint64_t disk_sectors, uint64_t wal_total_sectors, uint64_t max_part_end_lba, uint64_t& out_lba) {
    constexpr uint64_t GPT_BACKUP_RESERVE = 64u; // >= 33 setores do GPT secundario + folga
    if (wal_total_sectors == 0u || disk_sectors <= wal_total_sectors + GPT_BACKUP_RESERVE + 2048u) return false;
    const uint64_t cand = disk_sectors - wal_total_sectors - GPT_BACKUP_RESERVE;
    if (max_part_end_lba > 0u && cand <= max_part_end_lba) return false;
    out_lba = cand;
    return true;
}

class SilentPersistStore {
public:
    void mount_rw(uint32_t flush_interval_ms = 2000u) {
        mounted_rw_ = true;
        flush_interval_ms_ = flush_interval_ms;
        last_flush_ms_ = 0;
    }

    bool is_mounted_rw() const { return mounted_rw_; }
    uint32_t wal_generation() const { return generation_; }
    uint32_t wal_count() const { return bank_count_[active_bank_ & 1u]; }

    // Gravacao silenciosa imediata (sem prompt de confirmacao).
    // Registra no write-back cache e adiciona entrada transacional no WAL.
    bool put_silent(const char* key, const void* data, size_t len, uint32_t now_ms) {
        if (!mounted_rw_ || !key || !key[0] || len > MAX_VAL_LEN) return false;
        if (len > 0 && !data) return false;
        if (str_len(key) >= MAX_KEY_LEN) return false;
        int slot = find_slot(key);
        if (slot < 0) slot = alloc_slot();
        if (slot < 0) return false;

        ++seq_;
        if (seq_ == 0) seq_ = 1u;
        Entry& e = entries_[slot];
        e.used = true;
        e.dirty = true;
        copy_str(e.key, key);
        installer64::mem_zero(e.val, MAX_VAL_LEN);
        if (len > 0) installer64::mem_copy(e.val, data, len);
        e.val_len = static_cast<uint16_t>(len);
        e.last_seq = seq_;

        append_wal(RecordOp::PUT, key, static_cast<const uint8_t*>(data), static_cast<uint16_t>(len), seq_, true);
        ++stats_.silent_writes;
        recount_dirty();
        if (now_ms - last_flush_ms_ >= flush_interval_ms_) {
            flush_now(now_ms);
        }
        return true;
    }

    bool put_string_silent(const char* key, const char* text, uint32_t now_ms) {
        if (!text) return false;
        return put_silent(key, text, str_len(text), now_ms);
    }

    bool remove_silent(const char* key, uint32_t now_ms) {
        if (!mounted_rw_ || !key || !key[0]) return false;
        if (str_len(key) >= MAX_KEY_LEN) return false;
        const int slot = find_slot(key);
        if (slot < 0) return false;
        ++seq_;
        if (seq_ == 0) seq_ = 1u;
        entries_[slot].used = false;
        entries_[slot].dirty = false;
        append_wal(RecordOp::DELETE, key, nullptr, 0, seq_, true);
        ++stats_.silent_writes;
        recount_dirty();
        if (now_ms - last_flush_ms_ >= flush_interval_ms_) {
            flush_now(now_ms);
        }
        return true;
    }

    bool get(const char* key, void* out_buf, size_t max_len, size_t& out_len) const {
        if (!key || !key[0]) return false;
        const int slot = find_slot(key);
        if (slot < 0) return false;
        const Entry& e = entries_[slot];
        if (e.val_len > max_len) return false;
        if (e.val_len > 0 && !out_buf) return false;
        if (e.val_len > 0) installer64::mem_copy(out_buf, e.val, e.val_len);
        out_len = e.val_len;
        return true;
    }

    bool get_string(const char* key, char* out_buf, size_t max_len) const {
        if (!out_buf || max_len == 0) return false;
        size_t n = 0;
        if (!get(key, out_buf, max_len - 1u, n)) return false;
        out_buf[n] = 0;
        return true;
    }

    // Flush automatico em segundo plano (write-back cache -> armazenamento duravel).
    bool tick_background_flush(uint32_t now_ms) {
        if (!mounted_rw_) return false;
        if (stats_.dirty_count == 0) return false;
        if (now_ms - last_flush_ms_ < flush_interval_ms_) return false;
        return flush_now(now_ms);
    }

    using DiskWriteFn = bool (*)(void* ctx, uint64_t lba, const void* buf, size_t bytes);
    using DiskFlushFn = bool (*)(void* ctx);
    using DiskReadFn  = bool (*)(void* ctx, uint64_t lba, void* buf, size_t bytes);

    void attach_disk_backend(void* ctx, uint64_t lba_base, DiskWriteFn wr, DiskFlushFn fl, DiskReadFn rd = nullptr) {
        disk_ctx_ = ctx;
        disk_lba_base_ = lba_base;
        disk_wr_ = wr;
        disk_fl_ = fl;
        disk_rd_ = rd;
    }
    bool has_disk_backend() const { return disk_wr_ != nullptr; }
    void set_allow_legacy_v1_checkpoint(bool on) { allow_legacy_v1_checkpoint_ = on; }

    // [GIRA-28] Carrega os dois bancos ping-pong do WAL a partir do disco e faz replay integro.
    uint32_t recover_from_disk() {
        if (!disk_rd_) return 0;
        const size_t bytes = sizeof(wal_banks_[0]);
        const uint64_t bank_sectors = (bytes + 511u) / 512u;
        for (uint32_t b = 0; b < 2u; ++b) {
            installer64::mem_zero(wal_banks_[b], bytes);
            bank_count_[b] = 0;
            if (!disk_rd_(disk_ctx_, disk_lba_base_ + static_cast<uint64_t>(b) * bank_sectors,
                          wal_banks_[b], bytes)) {
                continue;
            }
            uint32_t last_valid = 0;
            for (uint32_t i = 0; i < MAX_WAL_RECS; ++i) {
                if (wal_banks_[b][i].magic == WAL_MAGIC) last_valid = i + 1u;
            }
            bank_count_[b] = last_valid;
        }
        return recover_from_journal();
    }

    bool flush_now(uint32_t now_ms) {
        if (!mounted_rw_) return false;
        if (disk_wr_) {
            // [R3-B1] Evita amplificacao de escrita se nada mudou desde o ultimo flush duravel
            if (disk_synced_once_ && stats_.dirty_count == 0u) {
                last_flush_ms_ = now_ms ? now_ms : 1u;
                return true;
            }
            // [R2-W1] Ping-pong atomico em disco no banco INATIVO
            const uint32_t next_bank = 1u - (active_bank_ & 1u);
            uint32_t next_gen = generation_ + 1u;
            if (next_gen < 2u) next_gen = 2u;
            uint32_t out_cnt = 0;
            uint32_t new_seq = 0;
            build_checkpoint_in_bank(next_bank, next_gen, out_cnt, new_seq);

            const size_t bytes = sizeof(wal_banks_[next_bank]);
            const uint64_t bank_sectors = (bytes + 511u) / 512u;
            if (!disk_wr_(disk_ctx_, disk_lba_base_ + static_cast<uint64_t>(next_bank) * bank_sectors,
                          wal_banks_[next_bank], bytes)) {
                return false;
            }
            if (disk_fl_ && !disk_fl_(disk_ctx_)) return false;
            stats_.bytes_written_to_disk += static_cast<uint64_t>(bytes);
            disk_synced_once_ = true;

            bank_count_[next_bank] = out_cnt;
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            active_bank_ = next_bank;
            generation_ = next_gen;
            seq_ = new_seq;
        }
        for (uint32_t i = 0; i < MAX_ENTRIES; ++i) {
            if (entries_[i].used && entries_[i].dirty) {
                entries_[i].dirty = false;
            }
        }
        last_flush_ms_ = now_ms ? now_ms : 1u;
        ++stats_.bg_flushes;
        recount_dirty();
        return true;
    }

    // Simula/executa queda de energia (perde RAM volatil) e recupera estado integro do WAL.
    // Valida magic, geracao, committed, val_len, chave NUL-terminada, CRC32 completo e
    // monotonicidade de seq; descarta transacoes parciais/corrompidas e trunca cauda suja.
    uint32_t recover_from_journal() {
        for (uint32_t i = 0; i < MAX_ENTRIES; ++i) entries_[i] = Entry{};
        uint32_t replayed = 0;
        uint32_t skipped = 0;

        // 1a passada: seleciona a maior geracao COMPLETA entre os dois bancos ping-pong.
        // Geracao 1 (inicial, antes de qualquer compactacao) e valida se tiver ao menos um
        // registro integro; geracoes compactadas (> 1) exigem marcador RecordOp::CHECKPOINT_END
        // valido para garantir que nenhuma compactacao interrompida por queda de energia
        // substitua a geracao anterior e perca chaves vivas.
        uint32_t best_bank = active_bank_ & 1u;
        uint32_t active_gen = 0;
        for (uint32_t b = 0; b < 2u; ++b) {
            const uint32_t lim = bank_count_[b] <= MAX_WAL_RECS ? bank_count_[b] : MAX_WAL_RECS;
            uint32_t bank_gen = 0;
            for (uint32_t i = 0; i < lim; ++i) {
                const WalRecord& rec = wal_banks_[b][i];
                if (!is_record_valid(rec)) continue;
                if (rec.generation == 1u && rec.op != RecordOp::CHECKPOINT_END) {
                    if (1u > bank_gen) bank_gen = 1u;
                } else if (rec.generation > 1u && rec.op == RecordOp::CHECKPOINT_END) {
                    if (verify_checkpoint_bank(wal_banks_[b], i, rec, allow_legacy_v1_checkpoint_) && rec.generation > bank_gen) {
                        bank_gen = rec.generation;
                    }
                }
            }
            if (bank_gen > active_gen || (bank_gen == active_gen && bank_gen > 0 && b == (active_bank_ & 1u))) {
                active_gen = bank_gen;
                best_bank = b;
            }
        }

        // Descarta compactacao incompleta no banco auxiliar (geracao > active_gen sem CHECKPOINT_END)
        const uint32_t other_bank = 1u - best_bank;
        const uint32_t other_lim = bank_count_[other_bank] <= MAX_WAL_RECS ? bank_count_[other_bank] : MAX_WAL_RECS;
        bool other_incomplete = false;
        for (uint32_t i = 0; i < other_lim; ++i) {
            const WalRecord& rec = wal_banks_[other_bank][i];
            if (is_record_valid(rec) && rec.generation > active_gen) {
                other_incomplete = true;
                ++skipped;
            }
        }
        if (other_incomplete) {
            for (uint32_t i = 0; i < other_lim; ++i) wal_banks_[other_bank][i] = WalRecord{};
            bank_count_[other_bank] = 0;
        }

        WalRecord* wal = wal_banks_[best_bank];
        const uint32_t scan_limit = bank_count_[best_bank] <= MAX_WAL_RECS ? bank_count_[best_bank] : MAX_WAL_RECS;

        // 2a passada: aplica apenas registros integros da geracao ativa com seq monotonico
        uint32_t last_applied_seq = 0;
        uint32_t clean_wal_end = 0;
        for (uint32_t i = 0; i < scan_limit; ++i) {
            const WalRecord& rec = wal[i];
            if (!is_record_valid(rec)) {
                ++skipped;
                continue;
            }
            if (rec.generation != active_gen) {
                ++skipped;
                continue;
            }
            if (rec.seq <= last_applied_seq) {
                ++skipped;
                continue;
            }
            if (rec.op == RecordOp::PUT) {
                int slot = find_slot(rec.key);
                if (slot < 0) slot = alloc_slot();
                if (slot >= 0) {
                    entries_[slot].used = true;
                    entries_[slot].dirty = false;
                    copy_str(entries_[slot].key, rec.key);
                    installer64::mem_zero(entries_[slot].val, MAX_VAL_LEN);
                    if (rec.val_len > 0) installer64::mem_copy(entries_[slot].val, rec.val, rec.val_len);
                    entries_[slot].val_len = rec.val_len;
                    entries_[slot].last_seq = rec.seq;
                    last_applied_seq = rec.seq;
                    ++replayed;
                    if (clean_wal_end != i) wal[clean_wal_end] = rec;
                    ++clean_wal_end;
                } else {
                    ++skipped;
                }
            } else if (rec.op == RecordOp::DELETE) {
                const int slot = find_slot(rec.key);
                if (slot >= 0) {
                    entries_[slot].used = false;
                    entries_[slot].dirty = false;
                }
                last_applied_seq = rec.seq;
                ++replayed;
                if (clean_wal_end != i) wal[clean_wal_end] = rec;
                ++clean_wal_end;
            } else if (rec.op == RecordOp::CHECKPOINT_END) {
                last_applied_seq = rec.seq;
                if (clean_wal_end != i) wal[clean_wal_end] = rec;
                ++clean_wal_end;
            }
        }

        // Trunca registros corrompidos/parciais remanescentes no fim do WAL ativo
        for (uint32_t i = clean_wal_end; i < scan_limit; ++i) wal[i] = WalRecord{};
        bank_count_[best_bank] = clean_wal_end;
        active_bank_ = best_bank;
        if (active_gen > 0) generation_ = active_gen;
        seq_ = last_applied_seq;

        stats_.journal_replays += replayed;
        stats_.corrupt_records_skipped += skipped;
        recount_dirty();
        return replayed;
    }

    // Permite testar resiliencia a queda de energia injetando um registro parcial/corrompido no WAL
    void inject_torn_wal_record_for_test(const char* key) {
        const uint32_t b = active_bank_ & 1u;
        if (!key || bank_count_[b] >= MAX_WAL_RECS) return;
        WalRecord& rec = wal_banks_[b][bank_count_[b]++];
        rec = WalRecord{};
        rec.magic = WAL_MAGIC;
        rec.generation = generation_;
        rec.seq = ++seq_;
        rec.op = RecordOp::PUT;
        rec.committed = 1;
        copy_str(rec.key, key);
        rec.val_len = 4;
        rec.val[0] = 0xDE; rec.val[1] = 0xAD;
        rec.crc32 = 0xBAD00001u; // CRC invalido simulando corte de energia no meio da gravacao
    }

    // Simula transacao parcial (committed == 0) interrompida antes da barreira de commit
    void inject_uncommitted_wal_record_for_test(const char* key, const void* data, size_t len) {
        const uint32_t b = active_bank_ & 1u;
        if (!key || !key[0] || len > MAX_VAL_LEN || bank_count_[b] >= MAX_WAL_RECS) return;
        WalRecord& rec = wal_banks_[b][bank_count_[b]++];
        rec = WalRecord{};
        rec.magic = WAL_MAGIC;
        rec.generation = generation_;
        rec.seq = ++seq_;
        rec.op = RecordOp::PUT;
        rec.committed = 0; // Queda antes do commit
        rec.val_len = static_cast<uint16_t>(len);
        copy_str(rec.key, key);
        if (len > 0 && data) installer64::mem_copy(rec.val, data, len);
        rec.crc32 = compute_crc(rec);
    }

    // Simula registro stale de geracao anterior que sobrou no buffer do WAL
    void inject_stale_generation_record_for_test(const char* key, const void* data, size_t len, uint32_t old_gen) {
        const uint32_t b = active_bank_ & 1u;
        if (!key || !key[0] || len > MAX_VAL_LEN || bank_count_[b] >= MAX_WAL_RECS) return;
        WalRecord& rec = wal_banks_[b][bank_count_[b]++];
        rec = WalRecord{};
        rec.magic = WAL_MAGIC;
        rec.generation = old_gen;
        rec.seq = ++seq_;
        rec.op = RecordOp::PUT;
        rec.committed = 1;
        rec.val_len = static_cast<uint16_t>(len);
        copy_str(rec.key, key);
        if (len > 0 && data) installer64::mem_copy(rec.val, data, len);
        rec.crc32 = compute_crc(rec);
    }

    // Simula queda de energia no meio de compact_wal() (nova geracao parcial sem CHECKPOINT_END)
    void inject_incomplete_compaction_for_test(const char* partial_key, const void* data, size_t len) {
        if (!partial_key || !partial_key[0] || len > MAX_VAL_LEN) return;
        const uint32_t next_bank = 1u - (active_bank_ & 1u);
        uint32_t next_gen = generation_ + 1u;
        if (next_gen < 2u) next_gen = 2u;
        WalRecord& rec = wal_banks_[next_bank][0];
        rec = WalRecord{};
        rec.magic = WAL_MAGIC;
        rec.generation = next_gen;
        rec.seq = 1u;
        rec.op = RecordOp::PUT;
        rec.committed = 1u;
        rec.val_len = static_cast<uint16_t>(len);
        copy_str(rec.key, partial_key);
        if (len > 0 && data) installer64::mem_copy(rec.val, data, len);
        rec.crc32 = compute_crc(rec);
        bank_count_[next_bank] = 1u;
    }

    const Stats& stats() const { return stats_; }
    uint32_t entry_count() const {
        uint32_t c = 0;
        for (uint32_t i = 0; i < MAX_ENTRIES; ++i) if (entries_[i].used) ++c;
        return c;
    }

private:
    bool      mounted_rw_ = false;
    uint32_t  flush_interval_ms_ = 2000u;
    uint32_t  last_flush_ms_ = 0;
    uint32_t  generation_ = 1u;
    uint32_t  seq_ = 0;
    Entry     entries_[MAX_ENTRIES]{};
    WalRecord wal_banks_[2][MAX_WAL_RECS]{};
    uint32_t  bank_count_[2]{0, 0};
    uint32_t  active_bank_ = 0;
    Stats       stats_{};
    void*       disk_ctx_ = nullptr;
    uint64_t    disk_lba_base_ = 0;
    DiskWriteFn disk_wr_ = nullptr;
    DiskFlushFn disk_fl_ = nullptr;
    DiskReadFn  disk_rd_ = nullptr;
    bool        allow_legacy_v1_checkpoint_ = false;
    bool        disk_synced_once_ = false;

    static size_t str_len(const char* s) {
        size_t n = 0;
        while (s && s[n]) ++n;
        return n;
    }

    static bool str_eq(const char* a, const char* b) {
        if (!a || !b) return false;
        size_t i = 0;
        while (a[i] && b[i]) {
            if (a[i] != b[i]) return false;
            ++i;
        }
        return a[i] == b[i];
    }

    static void copy_str(char (&dst)[MAX_KEY_LEN], const char* s) {
        installer64::mem_zero(dst, MAX_KEY_LEN);
        size_t i = 0;
        for (; s && s[i] && i + 1 < MAX_KEY_LEN; ++i) dst[i] = s[i];
        dst[i] = 0;
    }

    static uint32_t compute_crc(const WalRecord& rec) {
        uint32_t c = 0;
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.magic), sizeof(rec.magic));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.generation), sizeof(rec.generation));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.seq), sizeof(rec.seq));
        const uint8_t op_b = static_cast<uint8_t>(rec.op);
        c = installer64::crc32_update(c, &op_b, 1);
        c = installer64::crc32_update(c, &rec.committed, sizeof(rec.committed));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(&rec.val_len), sizeof(rec.val_len));
        c = installer64::crc32_update(c, reinterpret_cast<const uint8_t*>(rec.key), MAX_KEY_LEN);
        const uint16_t safe_len = rec.val_len <= MAX_VAL_LEN ? rec.val_len : static_cast<uint16_t>(MAX_VAL_LEN);
        c = installer64::crc32_update(c, rec.val, safe_len);
        return c;
    }

    static bool is_record_valid(const WalRecord& rec) {
        if (rec.magic != WAL_MAGIC) return false;
        if (rec.generation == 0 || rec.seq == 0) return false;
        if (rec.committed != 1u) return false;
        if (rec.op != RecordOp::PUT && rec.op != RecordOp::DELETE && rec.op != RecordOp::CHECKPOINT_END) return false;
        if (rec.val_len > MAX_VAL_LEN) return false;
        if (rec.key[0] == '\0' || rec.key[MAX_KEY_LEN - 1] != '\0') return false;
        return compute_crc(rec) == rec.crc32;
    }

    static bool verify_checkpoint_bank(const WalRecord* bank, uint32_t end_idx, const WalRecord& end_rec, bool allow_legacy_v1) {
        // [R3-B1] Exige val_len == 8 (contagem + CRC agregado) em geracao >= 2.
        // Formato legado (val_len == 0) so e aceito mediante opt-in explicito de migracao.
        uint32_t rolling = 0;
        for (uint32_t i = 0; i < end_idx; ++i) {
            if (!is_record_valid(bank[i])) return false;
            if (bank[i].generation != end_rec.generation) return false;
            rolling = installer64::crc32_update(rolling, reinterpret_cast<const uint8_t*>(&bank[i].crc32), sizeof(uint32_t));
        }
        if (end_rec.val_len == 8u) {
            uint32_t exp_cnt = 0, exp_crc = 0;
            installer64::mem_copy(&exp_cnt, end_rec.val, 4u);
            installer64::mem_copy(&exp_crc, end_rec.val + 4u, 4u);
            return exp_cnt == end_idx && exp_crc == rolling;
        }
        return allow_legacy_v1 && end_rec.val_len == 0u;
    }

    void build_checkpoint_in_bank(uint32_t next_bank, uint32_t next_gen, uint32_t& out_cnt, uint32_t& new_seq) {
        WalRecord* dst = wal_banks_[next_bank];

        // Ordena indices vivos por last_seq crescente para manter monotonicidade de seq
        uint32_t order[MAX_ENTRIES]{};
        uint32_t n = 0;
        for (uint32_t i = 0; i < MAX_ENTRIES; ++i) {
            if (!entries_[i].used) continue;
            uint32_t pos = n++;
            while (pos > 0 && entries_[order[pos - 1]].last_seq > entries_[i].last_seq) {
                order[pos] = order[pos - 1];
                --pos;
            }
            order[pos] = i;
        }

        out_cnt = 0;
        new_seq = 0;
        uint32_t rolling = 0;
        for (uint32_t k = 0; k < n && out_cnt < MAX_WAL_RECS - 2u; ++k) {
            Entry& e = entries_[order[k]];
            ++new_seq;
            e.last_seq = new_seq;
            WalRecord& rec = dst[out_cnt++];
            rec = WalRecord{};
            rec.magic = WAL_MAGIC;
            rec.generation = next_gen;
            rec.seq = new_seq;
            rec.op = RecordOp::PUT;
            rec.committed = 0u;
            rec.val_len = e.val_len;
            copy_str(rec.key, e.key);
            if (rec.val_len > 0) installer64::mem_copy(rec.val, e.val, rec.val_len);
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            rec.committed = 1u;
            rec.crc32 = compute_crc(rec);
            rolling = installer64::crc32_update(rolling, reinterpret_cast<const uint8_t*>(&rec.crc32), sizeof(uint32_t));
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
        }

        // Grava marcador atomico de fim de checkpoint com contagem e CRC agregado do banco
        ++new_seq;
        const uint32_t rec_count = out_cnt;
        WalRecord& end_rec = dst[out_cnt++];
        end_rec = WalRecord{};
        end_rec.magic = WAL_MAGIC;
        end_rec.generation = next_gen;
        end_rec.seq = new_seq;
        end_rec.op = RecordOp::CHECKPOINT_END;
        end_rec.committed = 0u;
        end_rec.val_len = 8u;
        installer64::mem_copy(end_rec.val, &rec_count, 4u);
        installer64::mem_copy(end_rec.val + 4u, &rolling, 4u);
        copy_str(end_rec.key, "__checkpoint__");
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        end_rec.committed = 1u;
        end_rec.crc32 = compute_crc(end_rec);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);

        for (uint32_t i = out_cnt; i < MAX_WAL_RECS; ++i) dst[i] = WalRecord{};
    }

    void compact_wal() {
        // Nova geracao/epoch (>= 2) gravada no banco inativo (ping-pong) com marcador
        // final RecordOp::CHECKPOINT_END. Se a energia cair antes do CHECKPOINT_END,
        // o banco anterior permanece intacto e nenhuma chave viva e perdida.
        uint32_t next_gen = generation_ + 1u;
        if (next_gen < 2u) next_gen = 2u;
        const uint32_t next_bank = 1u - (active_bank_ & 1u);
        uint32_t out_cnt = 0;
        uint32_t new_seq = 0;
        build_checkpoint_in_bank(next_bank, next_gen, out_cnt, new_seq);
        bank_count_[next_bank] = out_cnt;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        active_bank_ = next_bank;
        generation_ = next_gen;
        seq_ = new_seq;
    }

    void append_wal(RecordOp op, const char* key, const uint8_t* val, uint16_t len, uint32_t seq, bool commit) {
        if (bank_count_[active_bank_ & 1u] >= MAX_WAL_RECS) {
            compact_wal();
            // Apos compact_wal(), seq_ foi renumerado: garante monotonicidade para a nova entrada
            seq = ++seq_;
            if (op == RecordOp::PUT) {
                int slot = find_slot(key);
                if (slot >= 0) entries_[slot].last_seq = seq;
            }
        }
        const uint32_t b = active_bank_ & 1u;
        WalRecord& rec = wal_banks_[b][bank_count_[b]++];
        rec = WalRecord{};
        rec.magic = WAL_MAGIC;
        rec.generation = generation_;
        rec.seq = seq;
        rec.op = op;
        rec.committed = 0u;
        rec.val_len = len;
        copy_str(rec.key, key);
        if (len > 0 && val) installer64::mem_copy(rec.val, val, len);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (commit) {
            rec.committed = 1u;
            rec.crc32 = compute_crc(rec);
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            ++stats_.journal_commits;
        }
    }

    int find_slot(const char* key) const {
        for (uint32_t i = 0; i < MAX_ENTRIES; ++i) {
            if (entries_[i].used && str_eq(entries_[i].key, key)) return static_cast<int>(i);
        }
        return -1;
    }

    int alloc_slot() const {
        for (uint32_t i = 0; i < MAX_ENTRIES; ++i) {
            if (!entries_[i].used) return static_cast<int>(i);
        }
        return -1;
    }

    void recount_dirty() {
        uint32_t d = 0;
        for (uint32_t i = 0; i < MAX_ENTRIES; ++i) {
            if (entries_[i].used && entries_[i].dirty) ++d;
        }
        stats_.dirty_count = d;
    }
};

inline SilentPersistStore& store() {
    static SilentPersistStore s;
    return s;
}

} // namespace persist
