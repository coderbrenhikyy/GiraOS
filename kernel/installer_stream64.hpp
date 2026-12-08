#pragma once
// GiraOS Elite v4.1 — Instalador 64-bit LBA48 (>4 GB) com Streaming Direto e Chunks < 2 GiB
//
// Elimina qualquer teto de 4 GiB - 1 (FAT32), dependencia de libc (<string.h>) e
// qualquer truncamento/overflow de 32 ou 64 bits em offsets, descritores DMA e LBA48.
// Suporta:
//   1) Streaming direto em particao GPT nativa 64-bit (GiraFS / exFAT-64) ate o teto LBA48.
//   2) Divisao automatica em chunks < 2 GiB (padrao 1 GiB) com checksum por chunk quando
//      hospedado em midia FAT32 intermediaria, remontando o stream continuo de 8 GB, 16 GB, 32 GB+.

#include <stdint.h>
#include <stddef.h>
#include "../arch/hash_accel.hpp"  // [FASE2-R2 dedup Nota 7] CRC-32/IEEE canonico

namespace installer64 {

inline constexpr uint64_t SECTOR_BYTES      = 512ULL;
inline constexpr uint64_t MAX_FAT32_CHUNK   = 1024ULL * 1024ULL * 1024ULL; // 1 GiB (< 2 GiB)
inline constexpr uint64_t LBA48_MAX_SECTORS = (1ULL << 48) - 1ULL;
inline constexpr uint32_t MAX_CHUNKS        = 64u;

// Helpers freestanding (sem <string.h> / libc do host)
inline void mem_zero(void* dst, size_t len) {
    auto* p = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < len; ++i) p[i] = 0;
}

inline void mem_copy(void* dst, const void* src, size_t len) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < len; ++i) d[i] = s[i];
}

inline uint64_t ceil_div_u64(uint64_t a, uint64_t b) {
    return (a / b) + ((a % b) ? 1ULL : 0ULL);
}

// CRC32 IEEE 802.3 (sem tabela global mutavel, freestanding).
// [FASE2-R2 dedup Nota 7] Delega ao CRC-32/IEEE canonico
// (`hashaccel::crc32_ieee_update`, tabelas constexpr). Mesma convencao de
// estado acumulado (0 no inicio) e mesmos valores bit a bit.
inline uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    return hashaccel::crc32_ieee_update(crc, data, len);
}

// Dispositivo de bloco abstrato 64-bit (LBA48) para SSD SATA/NVMe ou disco virtual sparse
struct BlockDevice64 {
    void* ctx = nullptr;
    uint64_t total_sectors = 0;
    uint32_t sector_bytes = 512u;
    bool (*write_lba48)(void* ctx, uint64_t lba, uint32_t count, const uint8_t* buf) = nullptr;
    bool (*read_lba48)(void* ctx, uint64_t lba, uint32_t count, uint8_t* buf) = nullptr;
    bool (*flush)(void* ctx) = nullptr;

    uint64_t total_bytes() const {
        if (sector_bytes == 0) return 0;
        const uint64_t sb = static_cast<uint64_t>(sector_bytes);
        if (total_sectors > (~0ULL / sb)) return ~0ULL;
        return total_sectors * sb;
    }
};

enum class TargetFs : uint8_t { GIRAFS_64 = 0, EXFAT_64 = 1, FAT32_CHUNKED = 2 };

struct PartitionPlan64 {
    bool     valid = false;
    TargetFs data_fs = TargetFs::GIRAFS_64;
    uint64_t esp_start_lba = 0;
    uint64_t esp_sectors = 0;
    uint64_t data_start_lba = 0;
    uint64_t data_sectors = 0;      // 100% uint64_t sem teto 0xFFFFFFFF!
    uint64_t data_bytes = 0;
};

// Planeja layout GPT 64-bit sem truncamento de 32 bits.
inline PartitionPlan64 plan_gpt_64(uint64_t total_sectors, TargetFs fs = TargetFs::GIRAFS_64) {
    PartitionPlan64 p{};
    p.data_fs = fs;
    if (total_sectors > LBA48_MAX_SECTORS) total_sectors = LBA48_MAX_SECTORS;
    if (total_sectors < 2048ULL + 65536ULL + 34ULL) return p;

    const uint64_t start = 2048ULL; // alinhamento 1 MiB
    const uint64_t last_usable = total_sectors - 34ULL;
    const uint64_t avail = last_usable - start + 1ULL;

    // ESP de 512 MiB em discos >= 2 GiB
    const uint64_t esp_secs = (total_sectors >= 4194304ULL) ? (512ULL * 2048ULL) : (avail / 4ULL);
    if (avail <= esp_secs + 2048ULL) return p;

    p.valid = true;
    p.esp_start_lba = start;
    p.esp_sectors = esp_secs;
    p.data_start_lba = start + esp_secs;
    p.data_sectors = avail - esp_secs; // Sem limite 0xFFFFFFFF!
    p.data_bytes = p.data_sectors * SECTOR_BYTES;
    return p;
}

struct ChunkEntry {
    uint32_t index = 0;
    uint64_t logical_offset = 0;
    uint64_t size_bytes = 0;
    uint32_t crc32 = 0;
    char     filename[32] = "";
};

struct ChunkManifest {
    bool       valid = false;
    uint64_t   total_image_bytes = 0;
    uint64_t   chunk_limit_bytes = MAX_FAT32_CHUNK;
    uint32_t   chunk_count = 0;
    ChunkEntry chunks[MAX_CHUNKS]{};
};

// Divide automaticamente qualquer imagem (ex.: 6.5 GiB, 16 GiB, 32 GiB) em chunks < 2 GiB
inline ChunkManifest plan_chunks(uint64_t image_bytes, uint64_t chunk_limit = MAX_FAT32_CHUNK) {
    ChunkManifest m{};
    if (image_bytes == 0) return m;
    constexpr uint64_t HARD_CHUNK_CEIL = (2ULL * 1024ULL * 1024ULL * 1024ULL) - (64ULL * 1024ULL * 1024ULL);
    if (chunk_limit == 0 || chunk_limit >= (2ULL * 1024ULL * 1024ULL * 1024ULL)) {
        chunk_limit = MAX_FAT32_CHUNK;
    }
    // Se exceder MAX_CHUNKS com o chunk_limit pedido, tenta escalar automaticamente ate < 2 GiB
    if (ceil_div_u64(image_bytes, chunk_limit) > MAX_CHUNKS) {
        chunk_limit = HARD_CHUNK_CEIL;
    }
    if (ceil_div_u64(image_bytes, chunk_limit) > MAX_CHUNKS) {
        return m; // valid = false: nunca trunca silenciosamente!
    }
    m.total_image_bytes = image_bytes;
    m.chunk_limit_bytes = chunk_limit;
    uint64_t offset = 0;
    uint32_t idx = 0;
    while (offset < image_bytes && idx < MAX_CHUNKS) {
        const uint64_t rem = image_bytes - offset;
        const uint64_t sz = rem < chunk_limit ? rem : chunk_limit;
        m.chunks[idx].index = idx;
        m.chunks[idx].logical_offset = offset;
        m.chunks[idx].size_bytes = sz;
        // Nome deterministico: giraimg.000, giraimg.001, ...
        const char d0 = static_cast<char>('0' + ((idx / 100u) % 10u));
        const char d1 = static_cast<char>('0' + ((idx / 10u) % 10u));
        const char d2 = static_cast<char>('0' + (idx % 10u));
        const char* pfx = "giraimg.";
        size_t k = 0;
        for (; pfx[k]; ++k) m.chunks[idx].filename[k] = pfx[k];
        m.chunks[idx].filename[k++] = d0;
        m.chunks[idx].filename[k++] = d1;
        m.chunks[idx].filename[k++] = d2;
        m.chunks[idx].filename[k] = 0;
        offset += sz;
        ++idx;
    }
    m.chunk_count = idx;
    m.valid = (offset == image_bytes && idx > 0);
    return m;
}

struct StreamResult {
    bool     ok = false;
    uint64_t bytes_written = 0;
    uint64_t sectors_written = 0;
    uint64_t final_lba = 0;
    uint32_t stream_crc32 = 0;
    char     error[96] = "";
};

// Streaming direto 64-bit LBA48 para particao GPT (suporta imagens > 4 GiB, 6 GiB, 32 GiB+).
// O callback read_next(ctx, offset_64, buf, max_len) fornece blocos sob demanda sem precisar
// alocar toda a imagem na RAM.
class StreamInstaller64 {
public:
    using SourceReadFn = size_t (*)(void* src_ctx, uint64_t offset, uint8_t* out, size_t max_len);

    static StreamResult stream_image(BlockDevice64& dev,
                                     uint64_t partition_start_lba,
                                     uint64_t partition_sectors,
                                     uint64_t image_total_bytes,
                                     SourceReadFn src_read,
                                     void* src_ctx) {
        StreamResult r{};
        if (!dev.write_lba48 || !src_read || dev.sector_bytes != 512u || dev.total_sectors == 0) {
            copy_err(r.error, "Dispositivo ou fonte de streaming invalida");
            return r;
        }
        if (image_total_bytes == 0) {
            copy_err(r.error, "Imagem de origem vazia (0 bytes)");
            return r;
        }
        if (partition_sectors == 0) {
            copy_err(r.error, "Particao destino com 0 setores");
            return r;
        }
        // Validacao estrita contra overflow de LBA 64-bit e limite fisico LBA48 (48 bits)
        if (partition_start_lba > LBA48_MAX_SECTORS ||
            partition_sectors > (LBA48_MAX_SECTORS - partition_start_lba)) {
            copy_err(r.error, "Intervalo LBA excede limite LBA48 (48 bits)");
            return r;
        }
        if (partition_start_lba >= dev.total_sectors ||
            partition_sectors > (dev.total_sectors - partition_start_lba)) {
            copy_err(r.error, "Intervalo LBA48 excede capacidade do disco");
            return r;
        }
        const uint64_t needed_sectors = ceil_div_u64(image_total_bytes, SECTOR_BYTES);
        if (needed_sectors > partition_sectors) {
            copy_err(r.error, "Particao destino menor que a imagem 64-bit");
            return r;
        }
        const uint64_t part_end_lba = partition_start_lba + partition_sectors;

        // Buffer de streaming seguro de 4 KiB na pilha (8 setores por operacao, evita stack overflow no kernel)
        static constexpr size_t BUF_BYTES = 4u * 1024u;
        uint8_t buf[BUF_BYTES];

        uint64_t offset = 0;
        uint64_t cur_lba = partition_start_lba;
        uint32_t crc = 0;
        size_t   carry = 0;

        while (offset < image_total_bytes || carry > 0) {
            while (offset < image_total_bytes && carry < BUF_BYTES) {
                const uint64_t rem = image_total_bytes - offset;
                const size_t space = BUF_BYTES - carry;
                const size_t want = rem < space ? static_cast<size_t>(rem) : space;
                const size_t got = src_read(src_ctx, offset, buf + carry, want);
                if (got == 0 || got > want) {
                    copy_err(r.error, "Leitura prematura/invalida da imagem de origem");
                    return r;
                }
                crc = crc32_update(crc, buf + carry, got);
                offset += got;
                carry += got;
                // Evita loops extras quando ja temos setores completos suficientes
                if (carry >= SECTOR_BYTES && (carry % SECTOR_BYTES) == 0) break;
            }

            const bool at_eof = (offset == image_total_bytes);
            size_t to_write = at_eof ? carry : (carry & ~static_cast<size_t>(511u));
            if (to_write == 0) continue;

            // Pad para multiplo de 512 bytes apenas no ultimo bloco (EOF)
            const size_t padded = (to_write + 511u) & ~static_cast<size_t>(511u);
            if (padded > to_write) mem_zero(buf + to_write, padded - to_write);
            const uint32_t sec_cnt = static_cast<uint32_t>(padded / 512u);

            if (sec_cnt == 0 ||
                sec_cnt > (needed_sectors - r.sectors_written) ||
                cur_lba > part_end_lba - sec_cnt) {
                copy_err(r.error, "Escrita excederia limites da particao destino");
                return r;
            }

            if (!dev.write_lba48(dev.ctx, cur_lba, sec_cnt, buf)) {
                copy_err(r.error, "Erro de escrita LBA48 no disco destino");
                return r;
            }
            cur_lba += sec_cnt;
            r.sectors_written += sec_cnt;
            r.bytes_written += to_write;

            const size_t leftover = carry - to_write;
            if (leftover > 0) mem_copy(buf, buf + to_write, leftover);
            carry = leftover;
        }

        if (dev.flush && !dev.flush(dev.ctx)) {
            copy_err(r.error, "Falha ao sincronizar cache do disco (flush)");
            return r;
        }
        r.final_lba = cur_lba;
        r.stream_crc32 = crc;
        r.ok = true;
        return r;
    }

private:
    static void copy_err(char (&dst)[96], const char* s) {
        size_t i = 0;
        for (; s[i] && i + 1 < sizeof(dst); ++i) dst[i] = s[i];
        dst[i] = 0;
    }
};

} // namespace installer64
