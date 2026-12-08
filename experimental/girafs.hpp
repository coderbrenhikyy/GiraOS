#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v3.0 Foundation — GiraFS (CoW + 4Kn + CRC-32C) & Interop exFAT/NTFS/ext4 (Fase 6).
// Freestanding C++20: zero heap obrigatorio, zero libc.
#include "../include/types.hpp"
#include "../kernel/crc32_hw.hpp"

namespace girafs {

constexpr uint32_t BLOCK_4KN = 4096;
constexpr uint32_t MAGIC = 0x53465247u; // "GRFS"

struct Superblock {
    uint32_t magic = MAGIC;
    uint32_t block_size = BLOCK_4KN;
    uint64_t generation = 1;
    uint64_t total_blocks = 0; // [T-33] 64 bits (volumes > 16 TiB)
    uint32_t root_extent = 0;
    uint32_t crc32c = 0;
};

struct FileEntry {
    char     name[48]{};
    uint32_t block_idx = 0;
    uint32_t size = 0;
    uint32_t data_crc = 0;
    bool     used = false;
};

// Volume GiraFS Copy-on-Write em blocos 4Kn com snapshots atomicos e verificacao CRC-32C.
struct Volume4Kn {
    static constexpr uint32_t MAX_BLOCKS = 32;
    static constexpr size_t   MAX_FILES = 12;
    Superblock sb{};
    Superblock sb_alt[2]{}; // [T-33] dois superblocos alternados para commit CoW atomico
    FileEntry  files[MAX_FILES]{};
    FileEntry  snapshot_files[MAX_FILES]{};
    bool       has_snapshot = false;
    uint8_t    blocks[MAX_BLOCKS][BLOCK_4KN]{};
    bool       allocated[MAX_BLOCKS]{};
    uint16_t   refcnt[MAX_BLOCKS]{}; // [T-23] contagem de referencias CoW para liberar blocos antigos

    void format() {
        sb = Superblock{};
        sb.total_blocks = MAX_BLOCKS;
        for (size_t i = 0; i < MAX_FILES; ++i) files[i] = FileEntry{};
        memset(allocated, 0, sizeof(allocated));
        memset(refcnt, 0, sizeof(refcnt));
        allocated[0] = true; refcnt[0] = 1; // superbloco
        has_snapshot = false;
        seal_superblock();
    }

    static bool verify_sb_copy(const Superblock& s) {
        if (s.magic != MAGIC || s.block_size != BLOCK_4KN) return false;
        uint32_t c = crc32hw::crc32c(reinterpret_cast<const uint8_t*>(&s), __builtin_offsetof(Superblock, crc32c), 0);
        return c == s.crc32c;
    }

    // [T-33] Commit CoW com barreira de escrita e dois superblocos alternados (generation & 1).
    void seal_superblock() {
        __atomic_thread_fence(__ATOMIC_SEQ_CST); // barreira antes de publicar novo superbloco
        sb.crc32c = crc32hw::crc32c(reinterpret_cast<const uint8_t*>(&sb), __builtin_offsetof(Superblock, crc32c), 0);
        sb_alt[sb.generation & 1u] = sb;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    }

    // [T-33] Recupera o superbloco mais recente valido apos corte de energia em um dos dois slots.
    bool recover_superblock() {
        bool v0 = verify_sb_copy(sb_alt[0]);
        bool v1 = verify_sb_copy(sb_alt[1]);
        if (!v0 && !v1) return false;
        if (v0 && !v1) { sb = sb_alt[0]; return true; }
        if (!v0 && v1) { sb = sb_alt[1]; return true; }
        sb = (sb_alt[1].generation >= sb_alt[0].generation) ? sb_alt[1] : sb_alt[0];
        return true;
    }

    bool verify_superblock() const {
        if (sb.magic != MAGIC || sb.block_size != BLOCK_4KN) return false;
        uint32_t c = crc32hw::crc32c(reinterpret_cast<const uint8_t*>(&sb), __builtin_offsetof(Superblock, crc32c), 0);
        return c == sb.crc32c;
    }

    int alloc_block() {
        for (uint32_t i = 1; i < MAX_BLOCKS; ++i) {
            if (!allocated[i]) { allocated[i] = true; refcnt[i] = 1; return static_cast<int>(i); }
        }
        return -1;
    }

    // Escrita Copy-on-Write: grava sempre em um novo bloco 4Kn antes de atualizar o ponteiro.
    bool write_cow(const char* name, const uint8_t* data, uint32_t len) {
        if (!name || !data || len > BLOCK_4KN) return false;
        int blk = alloc_block();
        if (blk < 0) return false;
        memset(blocks[blk], 0, BLOCK_4KN);
        memcpy(blocks[blk], data, len);
        uint32_t dcrc = crc32hw::crc32c(blocks[blk], len, 0);

        int slot = -1;
        for (size_t i = 0; i < MAX_FILES; ++i) {
            if (files[i].used && kstd::streq(files[i].name, name)) { slot = static_cast<int>(i); break; }
            if (!files[i].used && slot < 0) slot = static_cast<int>(i);
        }
        if (slot < 0) {
            if (refcnt[blk] > 0 && --refcnt[blk] == 0) allocated[blk] = false;
            return false;
        }
        const bool had_old = files[slot].used;
        const uint32_t old_blk = had_old ? files[slot].block_idx : MAX_BLOCKS;
        kstd::strcpy_safe(files[slot].name, name, sizeof(files[slot].name));
        files[slot].block_idx = static_cast<uint32_t>(blk);
        files[slot].size = len;
        files[slot].data_crc = dcrc;
        files[slot].used = true;
        ++sb.generation;
        // Ordem CoW segura: sela o novo superbloco ANTES de liberar o bloco anterior
        seal_superblock();
        if (had_old && old_blk < MAX_BLOCKS && refcnt[old_blk] > 0) {
            if (--refcnt[old_blk] == 0) allocated[old_blk] = false;
        }
        return true;
    }

    bool read_verified(const char* name, uint8_t* out, uint32_t cap, uint32_t& out_len) const {
        if (!name || !out) return false;
        for (size_t i = 0; i < MAX_FILES; ++i) {
            if (files[i].used && kstd::streq(files[i].name, name)) {
                if (files[i].block_idx >= MAX_BLOCKS || files[i].size > BLOCK_4KN || files[i].size > cap) return false;
                const uint8_t* src = blocks[files[i].block_idx];
                if (crc32hw::crc32c(src, files[i].size, 0) != files[i].data_crc) return false;
                memcpy(out, src, files[i].size);
                out_len = files[i].size;
                return true;
            }
        }
        return false;
    }

    void take_snapshot() {
        if (has_snapshot) {
            for (size_t i = 0; i < MAX_FILES; ++i)
                if (snapshot_files[i].used && snapshot_files[i].block_idx < MAX_BLOCKS && refcnt[snapshot_files[i].block_idx] > 0)
                    if (--refcnt[snapshot_files[i].block_idx] == 0) allocated[snapshot_files[i].block_idx] = false;
        }
        memcpy(snapshot_files, files, sizeof(files));
        for (size_t i = 0; i < MAX_FILES; ++i)
            if (files[i].used && files[i].block_idx < MAX_BLOCKS) ++refcnt[files[i].block_idx];
        has_snapshot = true;
    }

    bool rollback_snapshot() {
        if (!has_snapshot) return false;
        for (size_t i = 0; i < MAX_FILES; ++i) {
            if (files[i].used && files[i].block_idx < MAX_BLOCKS && refcnt[files[i].block_idx] > 0) {
                if (--refcnt[files[i].block_idx] == 0) allocated[files[i].block_idx] = false;
            }
        }
        memcpy(files, snapshot_files, sizeof(files));
        for (size_t i = 0; i < MAX_FILES; ++i) {
            if (files[i].used && files[i].block_idx < MAX_BLOCKS) {
                ++refcnt[files[i].block_idx];
                allocated[files[i].block_idx] = true;
            }
        }
        ++sb.generation;
        seal_superblock();
        return true;
    }
};

// ---- Interoperabilidade de Filesystems: exFAT, NTFS e ext4 (deteccao e metadados reais) ----
enum class FsKind : uint8_t { UNKNOWN = 0, EXFAT = 1, NTFS = 2, EXT4 = 3, GIRAFS = 4 };

struct FsProbe {
    FsKind   kind = FsKind::UNKNOWN;
    uint32_t block_or_cluster_bytes = 0;
    uint64_t total_sectors = 0;
};

inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

inline FsProbe probe_filesystem(const uint8_t* img, size_t len) {
    FsProbe r{};
    if (!img || len < 512) return r;
    // exFAT: OEMName "EXFAT   " em offset 3, bytes/sector shift em 108, sectors/cluster shift em 109
    if (memcmp(img + 3, "EXFAT   ", 8) == 0 && img[510] == 0x55 && img[511] == 0xAA) {
        uint8_t bps_s = img[108], spc_s = img[109];
        if (bps_s >= 9 && bps_s <= 12 && spc_s <= 20 && static_cast<uint32_t>(bps_s) + static_cast<uint32_t>(spc_s) <= 25u) {
            r.kind = FsKind::EXFAT;
            r.block_or_cluster_bytes = 1u << (bps_s + spc_s);
            return r;
        }
    }
    // NTFS: OEMName "NTFS    " em offset 3, bytes/sector em 11..12, sectors/cluster em 13
    if (memcmp(img + 3, "NTFS    ", 8) == 0 && img[510] == 0x55 && img[511] == 0xAA) {
        uint16_t bps = rd16(img + 11);
        uint8_t spc = img[13];
        if ((bps == 512 || bps == 4096) && spc > 0) {
            r.kind = FsKind::NTFS;
            r.block_or_cluster_bytes = static_cast<uint32_t>(bps) * spc;
            return r;
        }
    }
    // ext4: superbloco em offset 1024, magic 0xEF53 em 1024+56, s_log_block_size em 1024+24
    if (len >= 2048 && rd16(img + 1024 + 56) == 0xEF53u) {
        uint32_t log_bs = rd32(img + 1024 + 24);
        if (log_bs <= 6) {
            r.kind = FsKind::EXT4;
            r.block_or_cluster_bytes = 1024u << log_bs;
            return r;
        }
    }
    return r;
}

}  // namespace girafs
