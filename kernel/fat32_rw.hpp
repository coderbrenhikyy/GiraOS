#pragma once
// Sistema de arquivos FAT32 Leitura/Escrita Nativo + Particionador GPT — v1.8.
// Resolve o "Split-Brain" entre Modo Nativo e Modo Firmware:
//   * Le e grava arquivos/pastas diretamente sobre block::Device (NVMe, AHCI, USB MSC, RAM);
//   * Alocacao/liberacao real de clusters em FAT1+FAT2 + atualizacao de FSInfo;
//   * Leitura sob demanda por blocos (elimina limite de copia de 48 MiB em RAM);
//   * Leitor/gravador de tabela GPT UEFI (Protective MBR + Primary/Backup GPT + CRC32);
//   * Formatador FAT32 completo para o instalador de disco x86_64.
#include "block.hpp"
#include "crypto/random.hpp"
#include "../arch/hash_accel.hpp"  // [FASE2-R2 dedup Nota 7] CRC-32/IEEE canonico

namespace fat32 {

// CRC32 IEEE 802.3 para cabecalhos e tabela de particoes GPT.
// crc32_update permite calcular o CRC de uma tabela lida setor a setor:
//   crc32(A||B) == ~crc32_update(crc32_update(0xFFFFFFFF, A), B)
// [FASE2-R2 dedup Nota 7] Delega ao CRC-32/IEEE canonico
// (`hashaccel::crc32_ieee_update`). CONVENCAO PRESERVADA: `c` aqui e o
// estado BRUTO (0xFFFFFFFF no inicio); o canonico usa o estado final
// acumulado, logo estado_bruto == ~estado_final nos dois sentidos.
inline uint32_t crc32_update(uint32_t c, const void* data, size_t len) {
    return ~hashaccel::crc32_ieee_update(~c, static_cast<const uint8_t*>(data), len);
}
inline uint32_t crc32(const void* data, size_t len) { return ~crc32_update(0xFFFFFFFFu, data, len); }

// v1.9: identificadores aleatorios (GUIDs GPT, serial de volume FAT) vindos do CSPRNG
// do kernel (RDSEED/RDRAND, RNDR, EFI_RNG + jitter). Antes eram constantes: dois discos
// instalados tinham o MESMO GUID de disco/particao, o que confunde firmwares e o Linux.
inline void random_id(uint8_t* out, size_t n) {
    uint64_t t = hal::read_ticks();
    crypto::rng().add_entropy(&t, sizeof(t));
    crypto::rng().fill_non_crypto(out, n);
}
inline void random_guid_v4(uint8_t g[16]) {
    random_id(g, 16);
    g[7] = static_cast<uint8_t>((g[7] & 0x0Fu) | 0x40u);   // versao 4 (campo time_hi, little-endian)
    g[8] = static_cast<uint8_t>((g[8] & 0x3Fu) | 0x80u);   // variante RFC 4122
}

// GUID GPT (bytes "mixed-endian" do disco) <-> texto canonico 8-4-4-4-12.
inline void guid_to_text(const uint8_t g[16], char out[37]) {
    static constexpr int order[16] = {3,2,1,0, 5,4, 7,6, 8,9, 10,11,12,13,14,15};
    static constexpr char hx[] = "0123456789ABCDEF";
    int o = 0;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out[o++] = '-';
        uint8_t b = g[order[i]];
        out[o++] = hx[b >> 4]; out[o++] = hx[b & 15];
    }
    out[o] = 0;
}
inline bool guid_from_text(const char* t, uint8_t g[16]) {
    static constexpr int order[16] = {3,2,1,0, 5,4, 7,6, 8,9, 10,11,12,13,14,15};
    int i = 0;
    for (int pos = 0; pos < 36; ++pos) {
        char c = t[pos];
        if (pos == 8 || pos == 13 || pos == 18 || pos == 23) { if (c != '-') return false; continue; }
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0) return false;
        int byte = i / 2;
        if ((i & 1) == 0) g[order[byte]] = static_cast<uint8_t>(v << 4);
        else g[order[byte]] = static_cast<uint8_t>(g[order[byte]] | v);
        ++i;
    }
    return i == 32;
}

inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
inline uint64_t rd64(const uint8_t* p) { return static_cast<uint64_t>(rd32(p)) | (static_cast<uint64_t>(rd32(p + 4)) << 32); }
inline void wr16(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v & 0xFF); p[1] = static_cast<uint8_t>(v >> 8); }
inline void wr32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF); p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF); p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}
inline void wr64(uint8_t* p, uint64_t v) { wr32(p, static_cast<uint32_t>(v)); wr32(p + 4, static_cast<uint32_t>(v >> 32)); }

// GUIDs padrao UEFI (formato mixed-endian conforme especificacao GPT)
// EFI System Partition: C12A7328-F81F-11D2-BA4B-00A0C93EC93B
inline constexpr uint8_t GUID_ESP[16] = {
    0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
    0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B
};
// Microsoft Basic Data / FAT32/NTFS Data Partition: EBD0A0A2-B9E5-4433-87C0-68B6B72699C7
inline constexpr uint8_t GUID_BASIC_DATA[16] = {
    0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
    0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7
};
// Microsoft Reserved Partition (MSR): E3C9E316-0B5C-4DB8-817D-F92DF00215AE
inline constexpr uint8_t GUID_MSR[16] = {
    0x16, 0xE3, 0xC9, 0xE3, 0x5C, 0x0B, 0xB8, 0x4D,
    0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE
};
// Windows Recovery Environment (WinRE): DE94BBA4-06D1-4D40-A16A-BFD50179D6AC
inline constexpr uint8_t GUID_WIN_RE[16] = {
    0xA4, 0xBB, 0x94, 0xDE, 0xD1, 0x06, 0x40, 0x4D,
    0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC
};

// Detecta boot sector NTFS ("NTFS    " em offset 3 + assinatura 0x55AA).
inline bool has_ntfs_boot_sector(block::Device& dev, uint64_t start_lba) {
    if (!dev.active || dev.sector_bytes != 512 || start_lba >= dev.sector_count) return false;
    uint8_t sec[512]{};
    if (!dev.read(start_lba, 1, sec)) return false;
    if (sec[510] != 0x55 || sec[511] != 0xAA) return false;
    return memcmp(sec + 3, "NTFS    ", 8) == 0 || memcmp(sec + 3, "-FVE-FS-", 8) == 0;
}

struct PartitionInfo {
    bool     valid = false;
    bool     is_gpt = false;
    bool     is_esp = false;
    uint64_t start_lba = 0;
    uint64_t sector_count = 0;
    uint8_t  type_guid[16]{};
    uint8_t  unique_guid[16]{};      // v1.9: GUID unico da particao (GPT)
    uint32_t mbr_disk_sig = 0;       // v1.9: assinatura do disco (MBR, offset 440)
    bool     from_backup_gpt = false; // v1.9: cabecalho primario invalido, usado o backup
    char     name[36] = "";
};

// v1.9: valida um cabecalho GPT (UEFI 2.10, secao 5.3.2): assinatura, revisao,
// tamanho, CRC do cabecalho, MyLBA e CRC da tabela de entradas.
inline bool gpt_header_valid(block::Device& dev, const uint8_t* h, uint64_t my_lba) {
    if (!dev.active || dev.sector_bytes != 512 || dev.sector_count < 64) return false;
    if (memcmp(h, "EFI PART", 8) != 0) return false;
    if (rd32(h + 8) < 0x00010000u) return false;
    uint32_t hsz = rd32(h + 12);
    if (hsz < 92 || hsz > 512) return false;
    uint8_t tmp[512];
    memcpy(tmp, h, 512);
    wr32(tmp + 16, 0);
    if (crc32(tmp, hsz) != rd32(h + 16)) return false;
    if (rd64(h + 24) != my_lba) return false;
    uint64_t alt_lba = rd64(h + 32);
    uint64_t first_usable = rd64(h + 40);
    uint64_t last_usable = rd64(h + 48);
    if (alt_lba == my_lba || alt_lba >= dev.sector_count) return false;
    if (first_usable < 34 || last_usable < first_usable || last_usable >= dev.sector_count) return false;
    uint64_t part_lba = rd64(h + 72);
    uint32_t num = rd32(h + 80), esz = rd32(h + 84);
    if (esz != 128 || num == 0 || num > 1024 || part_lba < 2 || part_lba >= dev.sector_count) return false;
    uint32_t secs = (num * esz + 511) / 512;
    if (secs > dev.sector_count - part_lba) return false;
    uint32_t c = 0xFFFFFFFFu;
    uint8_t sec[512];
    uint32_t left = num * esz;
    for (uint32_t s = 0; s < secs; ++s) {
        if (!dev.read(part_lba + s, 1, sec)) return false;
        uint32_t n = left < 512 ? left : 512;
        c = crc32_update(c, sec, n);
        left -= n;
    }
    return ~c == rd32(h + 88);
}

// Le particoes GPT (ou MBR fallback) de um block::Device.
inline int read_partitions(block::Device& dev, PartitionInfo* out, int max_out) {
    if (!dev.active || dev.sector_bytes != 512 || dev.sector_count < 64) return 0;
    uint8_t sec[512]{};
    int found = 0;
    // GPT primaria (LBA 1); se o CRC falhar, cabecalho de backup (ultimo LBA).
    uint8_t hdr[512]{};
    bool have_gpt = false, backup = false;
    if (dev.read(1, 1, hdr) && gpt_header_valid(dev, hdr, 1)) have_gpt = true;
    else if (dev.read(dev.sector_count - 1, 1, hdr) && gpt_header_valid(dev, hdr, dev.sector_count - 1)) { have_gpt = true; backup = true; }
    if (have_gpt) {
        uint64_t part_lba = rd64(hdr + 72);
        uint32_t num_ents = rd32(hdr + 80);
        uint64_t first_usable = rd64(hdr + 40), last_usable = rd64(hdr + 48);
        uint32_t secs = (num_ents * 128u + 511u) / 512u;
        uint32_t seen = 0;
        for (uint32_t s = 0; s < secs && found < max_out; ++s) {
            if (!dev.read(part_lba + s, 1, sec)) break;
            for (uint32_t e = 0; e < 4 && seen < num_ents && found < max_out; ++e, ++seen) {
                const uint8_t* p = sec + e * 128;
                bool zero = true;
                for (int k = 0; k < 16; ++k) if (p[k]) { zero = false; break; }
                if (zero) continue;
                uint64_t first = rd64(p + 32);
                uint64_t last  = rd64(p + 40);
                if (first < first_usable || last < first || last > last_usable || last >= dev.sector_count) continue;
                PartitionInfo& pi = out[found++];
                pi = PartitionInfo{};
                pi.valid = true;
                pi.is_gpt = true;
                pi.from_backup_gpt = backup;
                pi.start_lba = first;
                pi.sector_count = last - first + 1;
                memcpy(pi.type_guid, p, 16);
                memcpy(pi.unique_guid, p + 16, 16);
                pi.is_esp = (memcmp(p, GUID_ESP, 16) == 0);
                // Nome UTF-16LE -> UTF-8 (BMP; substitutos viram '?')
                size_t o = 0;
                for (int c = 0; c < 36 && o + 1 < sizeof(pi.name); ++c) {
                    uint16_t u = rd16(p + 56 + c * 2);
                    if (!u) break;
                    if (u < 0x80) pi.name[o++] = static_cast<char>(u);
                    else if (u < 0x800 && o + 2 < sizeof(pi.name)) { pi.name[o++] = static_cast<char>(0xC0 | (u >> 6)); pi.name[o++] = static_cast<char>(0x80 | (u & 0x3F)); }
                    else if ((u < 0xD800 || u > 0xDFFF) && o + 3 < sizeof(pi.name)) { pi.name[o++] = static_cast<char>(0xE0 | (u >> 12)); pi.name[o++] = static_cast<char>(0x80 | ((u >> 6) & 0x3F)); pi.name[o++] = static_cast<char>(0x80 | (u & 0x3F)); }
                    else pi.name[o++] = '?';
                }
                pi.name[o] = 0;
            }
        }
        if (found > 0) return found;
    }
    // Fallback MBR
    if (!dev.read(0, 1, sec)) return 0;
    if (sec[510] != 0x55 || sec[511] != 0xAA) return 0;
    uint32_t disk_sig = rd32(sec + 440);
    for (int i = 0; i < 4 && found < max_out; ++i) {
        const uint8_t* e = sec + 446 + i * 16;
        uint8_t t = e[4];
        if (t == 0 || t == 0xEE) continue;
        uint64_t start = rd32(e + 8);
        uint64_t cnt   = rd32(e + 12);
        if (start == 0 || cnt == 0 || start + cnt > dev.sector_count) continue;
        PartitionInfo& pi = out[found++];
        pi = PartitionInfo{};
        pi.valid = true;
        pi.is_gpt = false;
        pi.is_esp = (t == 0xEF);
        pi.start_lba = start;
        pi.sector_count = cnt;
        pi.mbr_disk_sig = disk_sig;
        kstd::strcpy_safe(pi.name, "MBR", sizeof(pi.name));
    }
    return found;
}

// Grava Protective MBR + GPT Primaria e Backup (ESP + Particao de Dados GiraOS).
inline bool write_gpt_layout(block::Device& dev, uint64_t esp_start, uint64_t esp_sectors,
                             uint64_t data_start, uint64_t data_sectors,
                             uint8_t out_esp_guid[16] = nullptr, uint8_t out_data_guid[16] = nullptr) {
    if (!dev.active || dev.read_only || dev.sector_bytes != 512 || dev.sector_count < 4096) return false;
    uint64_t last_lba = dev.sector_count - 1;
    uint64_t first_usable = 34;
    uint64_t last_usable = last_lba - 33;
    if (esp_sectors == 0 || esp_start < first_usable || esp_start > last_usable ||
        esp_sectors > last_usable - esp_start + 1) return false;
    if (data_sectors > 0) {
        uint64_t esp_end = esp_start + esp_sectors;
        if (data_start < esp_end || data_start > last_usable ||
            data_sectors > last_usable - data_start + 1) return false;
    }

    // Monta tabela de 128 particoes (32 setores = 16 KiB) em RAM antes de tocar no disco
    uint8_t* ptable = static_cast<uint8_t*>(kmalloc(128 * 128));
    if (!ptable) return false;
    memset(ptable, 0, 128 * 128);

    auto fill_entry = [](uint8_t* ent, const uint8_t type_guid[16],
                         uint64_t start, uint64_t count, const char* name_ascii) {
        memcpy(ent, type_guid, 16);
        random_guid_v4(ent + 16);
        wr64(ent + 32, start);
        wr64(ent + 40, start + count - 1);
        wr64(ent + 48, 0);
        for (int i = 0; i < 35 && name_ascii[i]; ++i) wr16(ent + 56 + i * 2, static_cast<uint16_t>(name_ascii[i]));
    };

    fill_entry(ptable + 0, GUID_ESP, esp_start, esp_sectors, "GiraOS EFI System");
    if (out_esp_guid) memcpy(out_esp_guid, ptable + 16, 16);
    if (data_sectors > 0) {
        fill_entry(ptable + 128, GUID_BASIC_DATA, data_start, data_sectors, "GiraOS Data");
        if (out_data_guid) memcpy(out_data_guid, ptable + 128 + 16, 16);
    }
    uint32_t ptable_crc = crc32(ptable, 128 * 128);

    uint8_t disk_guid[16];
    random_guid_v4(disk_guid);
    auto write_hdr = [&](uint64_t my_lba, uint64_t alt_lba, uint64_t entries_lba) -> bool {
        uint8_t hdr[512]{};
        memcpy(hdr, "EFI PART", 8);
        wr32(hdr + 8, 0x00010000u);  // Revision 1.0
        wr32(hdr + 12, 92);          // HeaderSize
        wr64(hdr + 24, my_lba);
        wr64(hdr + 32, alt_lba);
        wr64(hdr + 40, first_usable);
        wr64(hdr + 48, last_usable);
        memcpy(hdr + 56, disk_guid, 16);
        wr64(hdr + 72, entries_lba);
        wr32(hdr + 80, 128);
        wr32(hdr + 84, 128);
        wr32(hdr + 88, ptable_crc);
        wr32(hdr + 16, crc32(hdr, 92));
        return dev.write(my_lba, 1, hdr);
    };

    // Ordem segura contra queda de energia (UEFI 2.10):
    // 1. Tabela de entradas de backup (last_lba - 32 .. last_lba - 1) + flush
    for (uint32_t s = 0; s < 32; ++s) {
        if (!dev.write(last_lba - 32 + s, 1, ptable + s * 512)) { kfree(ptable); return false; }
    }
    if (!dev.flush()) { kfree(ptable); return false; }

    // 2. Cabecalho GPT Backup (last_lba) + flush
    if (!write_hdr(last_lba, 1, last_lba - 32) || !dev.flush()) { kfree(ptable); return false; }

    // 3. Tabela de entradas primaria (LBA 2..33) + flush
    for (uint32_t s = 0; s < 32; ++s) {
        if (!dev.write(2 + s, 1, ptable + s * 512)) { kfree(ptable); return false; }
    }
    kfree(ptable);
    if (!dev.flush()) return false;

    // 4. Cabecalho GPT Primario (LBA 1) + flush
    if (!write_hdr(1, last_lba, 2) || !dev.flush()) return false;

    // 5. Protective MBR (LBA 0) + flush
    uint8_t mbr[512]{};
    mbr[446 + 4] = 0xEE; // GPT Protective
    wr32(mbr + 446 + 8, 1);
    wr32(mbr + 446 + 12, dev.sector_count > 0xFFFFFFFFULL ? 0xFFFFFFFFu : static_cast<uint32_t>(dev.sector_count - 1));
    mbr[510] = 0x55; mbr[511] = 0xAA;
    if (!dev.write(0, 1, mbr)) return false;
    return dev.flush();
}

// Formata uma faixa de setores como FAT32 valido (BPB + FSInfo + Backup Boot + FAT1/FAT2 + Root Cluster 2).
inline bool format_fat32(block::Device& dev, uint64_t part_lba, uint64_t part_sectors, const char* label = "GIRAOS") {
    if (!dev.active || dev.read_only || dev.sector_bytes != 512) return false;
    if (part_sectors < 2048 || part_lba >= dev.sector_count || part_sectors > dev.sector_count - part_lba) return false;
    // BPB_TotSec32 tem 32 bits: particoes > 2 TiB nao cabem em FAT32 (antes eram truncadas em silencio).
    if (part_sectors > 0xFFFFFFFFULL) return false;

    // Tabela de tamanho de cluster da especificacao FAT (Microsoft fatgen103), setores de 512 B.
    uint8_t spc;
    if      (part_sectors <= 532480ULL)    spc = 1;   // <= 260 MiB: 512 B
    else if (part_sectors <= 16777216ULL)  spc = 8;   // <= 8 GiB: 4 KiB
    else if (part_sectors <= 33554432ULL)  spc = 16;  // <= 16 GiB: 8 KiB
    else if (part_sectors <= 67108864ULL)  spc = 32;  // <= 32 GiB: 16 KiB
    else                                   spc = 64;  // > 32 GiB: 32 KiB

    uint16_t reserved = 32;
    uint8_t  nfats = 2;
    uint32_t total32 = static_cast<uint32_t>(part_sectors);
    uint32_t tmp1 = total32 - reserved;
    // fatgen103: TmpVal2 = (256 * SecPerClus + NumFATs) / 2 para FAT32 (entradas de 4 bytes).
    uint32_t tmp2 = (256u * spc + nfats) / 2u;
    uint32_t fatsz = (tmp1 + tmp2 - 1) / tmp2;
    if (fatsz < 1) fatsz = 1;
    uint64_t data_start64 = static_cast<uint64_t>(reserved) + static_cast<uint64_t>(nfats) * fatsz;
    if (data_start64 + static_cast<uint64_t>(spc) * 4ULL >= total32) return false;
    uint32_t data_start = static_cast<uint32_t>(data_start64);
    uint32_t total_clusters = (total32 - data_start) / spc;
    // Pela especificacao, o tipo FAT e decidido SO pela contagem de clusters:
    // < 65525 seria FAT16 para qualquer firmware/SO; > 0x0FFFFFF5 nao cabe em FAT32.
    if (total_clusters < 65525u || total_clusters > 0x0FFFFFF5u) return false;
    if (static_cast<uint64_t>(fatsz) * 128u < static_cast<uint64_t>(total_clusters) + 2u) return false;

    // 1. Boot Sector (BPB)
    uint8_t bpb[512]{};
    bpb[0] = 0xEB; bpb[1] = 0x58; bpb[2] = 0x90;
    memcpy(bpb + 3, "GIRAOS18", 8);
    wr16(bpb + 11, 512);
    bpb[13] = spc;
    wr16(bpb + 14, reserved);
    bpb[16] = nfats;
    wr16(bpb + 17, 0);
    wr16(bpb + 19, 0);
    bpb[21] = 0xF8;
    wr16(bpb + 22, 0);
    wr16(bpb + 24, 63);
    wr16(bpb + 26, 255);
    wr32(bpb + 28, static_cast<uint32_t>(part_lba));
    wr32(bpb + 32, total32);
    wr32(bpb + 36, fatsz);
    wr16(bpb + 40, 0);
    wr16(bpb + 42, 0);
    wr32(bpb + 44, 2); // RootCluster = 2
    wr16(bpb + 48, 1); // FSInfo = sector 1
    wr16(bpb + 50, 6); // Backup Boot Sector = sector 6
    bpb[64] = 0x80;
    bpb[66] = 0x29;
    { uint8_t vs[4]; random_id(vs, 4); wr32(bpb + 67, rd32(vs)); }   // v1.9: serial aleatorio
    memset(bpb + 71, ' ', 11);
    for (int i = 0; i < 11 && label && label[i]; ++i) {
        char c = label[i];
        bpb[71 + i] = static_cast<uint8_t>((c >= 'a' && c <= 'z') ? (c - 32) : c);
    }
    memcpy(bpb + 82, "FAT32   ", 8);
    bpb[510] = 0x55; bpb[511] = 0xAA;

    // 2. FSInfo (sector 1)
    uint8_t fsi[512]{};
    wr32(fsi + 0, 0x41615252u);
    wr32(fsi + 484, 0x61417272u);
    wr32(fsi + 488, total_clusters > 1 ? total_clusters - 1 : 0);
    wr32(fsi + 492, 3); // proximo cluster livre = 3
    wr32(fsi + 508, 0xAA550000u);

    uint8_t zero[512]{};
    // 1. Limpa area reservada (invalida assinatura BPB antiga no setor 0) + flush
    for (uint32_t s = 0; s < reserved; ++s) {
        if (!dev.write(part_lba + s, 1, zero)) return false;
    }
    if (!dev.flush()) return false;

    // 2. Zera FAT1 e FAT2 e inicializa clusters 0, 1, 2 (root) + flush
    uint8_t fat0[512]{};
    wr32(fat0 + 0, 0x0FFFFFF8u);
    wr32(fat0 + 4, 0x0FFFFFFFu);
    wr32(fat0 + 8, 0x0FFFFFFFu); // cluster 2 (root dir) = EOC
    {
        constexpr uint32_t CHUNK = 128;
        uint8_t* zbuf = static_cast<uint8_t*>(kmalloc(CHUNK * 512));
        if (!zbuf) return false;
        memset(zbuf, 0, CHUNK * 512);
        for (uint8_t f = 0; f < nfats; ++f) {
            uint64_t fbase = part_lba + reserved + static_cast<uint64_t>(f) * fatsz;
            for (uint32_t s = 0; s < fatsz; s += CHUNK) {
                uint32_t n = (fatsz - s) < CHUNK ? (fatsz - s) : CHUNK;
                if (!dev.write(fbase + s, n, zbuf)) { kfree(zbuf); return false; }
            }
        }
        kfree(zbuf);
        for (uint8_t f = 0; f < nfats; ++f) {
            uint64_t fbase = part_lba + reserved + static_cast<uint64_t>(f) * fatsz;
            if (!dev.write(fbase, 1, fat0)) return false;
        }
    }
    if (!dev.flush()) return false;

    // 3. Zera o cluster raiz (cluster 2) e grava rotulo de volume + flush
    uint64_t root_lba = part_lba + data_start;
    for (uint8_t s = 0; s < spc; ++s) {
        if (!dev.write(root_lba + s, 1, zero)) return false;
    }
    {
        uint8_t vl[512]{};
        memcpy(vl, bpb + 71, 11);
        vl[11] = 0x08;
        wr16(vl + 24, 0x5B21);   // data valida (2025-09-01); campo zerado = 1980-00-00, invalido
        if (!dev.write(root_lba, 1, vl)) return false;
    }
    if (!dev.flush()) return false;

    // 4. Backup BPB + FSInfo (setores 6 e 7) + flush
    if (!dev.write(part_lba + 6, 1, bpb)) return false;
    if (!dev.write(part_lba + 7, 1, fsi)) return false;
    if (!dev.flush()) return false;

    // 5. Por ultimo, ativa BPB + FSInfo primarios (setores 0 e 1) + flush
    if (!dev.write(part_lba + 1, 1, fsi)) return false;
    if (!dev.write(part_lba + 0, 1, bpb)) return false;
    return dev.flush();
}

// ============================================================================
// v1.9: camada de diretorios FAT32 reescrita (Microsoft fatgen103 secao 7 + "Long
// File Name Specification" 1999):
//   * nomes longos em UTF-8 <-> UTF-16LE (inclui pares substitutos), ate 255 unidades;
//   * alias 8.3 com "~N" unico no diretorio e caracteres invalidos trocados por '_';
//   * nomes 8.3 exatos em minusculas usam os bits NT (byte 12) em vez de LFN;
//   * conjunto LFN validado (ordinal decrescente + checksum do alias);
//   * entradas LFN+8.3 podem atravessar setores e clusters; diretorio cresce sozinho;
//   * limite de 65536 entradas por diretorio (fatgen103) tambem detecta lacos na FAT;
//   * carimbos de data/hora validos a partir do relogio do sistema;
//   * rename (inclusive entre pastas, com atualizacao de ".."), rmdir e espaco livre.
// ============================================================================

// Hora local (segundos desde 1970) para carimbos FAT. O kernel registra a fonte em
// main.cpp; sem relogio usa 2026-01-01 00:00:00 (sempre uma data FAT valida).
inline int64_t (*g_clock_local_epoch)() = nullptr;
inline void set_clock(int64_t (*fn)()) { g_clock_local_epoch = fn; }

struct FatStamp { uint16_t date = 0x0021, time = 0; uint8_t tenth = 0; };

// Epoch -> data civil (algoritmo days_from_civil inverso de H. Hinnant), depois
// empacotada no formato FAT: data = (ano-1980)<<9 | mes<<5 | dia ; hora = h<<11 | m<<5 | s/2.
inline FatStamp fat_stamp_from_epoch(int64_t e) {
    FatStamp st{};
    if (e < 315532800 || e > 4354819199LL) e = 1767225600;   // fora de 1980..2107 -> 2026-01-01
    int64_t days = e / 86400, secs = e % 86400;
    int64_t z = days + 719468;
    int64_t era = z / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp < 10 ? mp + 3 : mp - 9;
    int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    st.date = static_cast<uint16_t>(((y - 1980) << 9) | (m << 5) | d);
    int64_t h = secs / 3600, mi = (secs / 60) % 60, s = secs % 60;
    st.time = static_cast<uint16_t>((h << 11) | (mi << 5) | (s / 2));
    st.tenth = static_cast<uint8_t>((s & 1) ? 100 : 0);
    return st;
}
inline FatStamp fat_now() { return fat_stamp_from_epoch(g_clock_local_epoch ? g_clock_local_epoch() : 0); }

// ---- UTF-8 / UTF-16 -------------------------------------------------------------
// Proximo ponto de codigo de uma string UTF-8 estrita. Retorna bytes consumidos
// (0 no fim, -1 se a sequencia for invalida: truncada, longa demais, substituto, > U+10FFFF).
inline int utf8_next(const char* s, uint32_t& cp) {
    const auto* p = reinterpret_cast<const uint8_t*>(s);
    uint8_t b = p[0];
    if (!b) return 0;
    int len;
    if (b < 0x80) { cp = b; return 1; }
    else if ((b & 0xE0) == 0xC0) { cp = b & 0x1Fu; len = 2; }
    else if ((b & 0xF0) == 0xE0) { cp = b & 0x0Fu; len = 3; }
    else if ((b & 0xF8) == 0xF0) { cp = b & 0x07u; len = 4; }
    else return -1;
    for (int i = 1; i < len; ++i) {
        if ((p[i] & 0xC0) != 0x80) return -1;         // inclui o terminador: nunca le alem dele
        cp = (cp << 6) | (p[i] & 0x3Fu);
    }
    if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
        (cp >= 0xD800 && cp <= 0xDFFF)) return -1;
    return len;
}

// UTF-8 -> UTF-16. Retorna o numero de unidades, ou -1 (invalido ou mais que max_units).
inline int utf8_to_utf16(const char* s, uint16_t* out, int max_units) {
    int n = 0;
    while (*s) {
        uint32_t cp = 0;
        int k = utf8_next(s, cp);
        if (k <= 0) return -1;
        if (cp >= 0x10000) {
            if (n + 2 > max_units) return -1;
            cp -= 0x10000;
            out[n++] = static_cast<uint16_t>(0xD800u | (cp >> 10));
            out[n++] = static_cast<uint16_t>(0xDC00u | (cp & 0x3FFu));
        } else {
            if (n + 1 > max_units) return -1;
            out[n++] = static_cast<uint16_t>(cp);
        }
        s += k;
    }
    return n;
}

// UTF-16 -> UTF-8. Substitutos isolados viram U+FFFD. Retorna false se nao coube (saida truncada
// sempre terminada em zero e sem sequencia cortada pela metade).
inline bool utf16_to_utf8(const uint16_t* u, int n, char* out, size_t cap) {
    size_t o = 0;
    if (!cap) return false;
    for (int i = 0; i < n; ++i) {
        uint32_t cp = u[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] <= 0xDFFF) {
            cp = 0x10000u + ((cp - 0xD800u) << 10) + (u[i + 1] - 0xDC00u);
            ++i;
        } else if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
        uint8_t tmp[4]; size_t k;
        if (cp < 0x80) { tmp[0] = static_cast<uint8_t>(cp); k = 1; }
        else if (cp < 0x800) { tmp[0] = static_cast<uint8_t>(0xC0 | (cp >> 6)); tmp[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F)); k = 2; }
        else if (cp < 0x10000) { tmp[0] = static_cast<uint8_t>(0xE0 | (cp >> 12)); tmp[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F)); tmp[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F)); k = 3; }
        else { tmp[0] = static_cast<uint8_t>(0xF0 | (cp >> 18)); tmp[1] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F)); tmp[2] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F)); tmp[3] = static_cast<uint8_t>(0x80 | (cp & 0x3F)); k = 4; }
        if (o + k + 1 > cap) { out[o] = 0; return false; }
        for (size_t j = 0; j < k; ++j) out[o++] = static_cast<char>(tmp[j]);
    }
    out[o] = 0;
    return true;
}

// Dobra de caixa simples e simetrica usada pelo FAT do Windows para comparacao:
// ASCII, Latin-1 (a-grave .. thorn, exceto a divisao) e Latin Extended-A (pares par/impar).
inline uint32_t fold_cp(uint32_t c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c == 0xFF) return 0x178;
    if (c >= 0x100 && c <= 0x17F) {
        bool odd_lower = (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
        if (c == 0x130 || c == 0x131 || c == 0x138 || c == 0x149 || c == 0x17F) return c;
        if (odd_lower) return (c & 1u) ? c : c - 1;   // nesta faixa a minuscula e o par
        return (c & 1u) ? c - 1 : c;
    }
    return c;
}
inline bool name_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    while (true) {
        uint32_t ca = 0, cb = 0;
        int ka = utf8_next(a, ca), kb = utf8_next(b, cb);
        if (ka < 0 || kb < 0) {                     // bytes invalidos: compara literalmente o resto
            while (*a && *b && *a == *b) { ++a; ++b; }
            return *a == *b;
        }
        if (ka == 0 || kb == 0) return ka == kb;
        if (fold_cp(ca) != fold_cp(cb)) return false;
        a += ka; b += kb;
    }
}

// Nome de arquivo aceitavel em FAT/Windows (o Linux vfat aplica as mesmas regras).
inline bool fat_name_valid(const char* name) {
    if (!name || !*name) return false;
    if ((name[0] == '.' && name[1] == 0) || (name[0] == '.' && name[1] == '.' && name[2] == 0)) return false;
    size_t len = kstd::strlen(name);
    if (len > 255) return false;                     // NAME_MAX do Linux (bytes)
    if (name[len - 1] == '.' || name[len - 1] == ' ') return false;   // Windows os removeria
    for (const char* p = name; *p; ++p) {
        uint8_t c = static_cast<uint8_t>(*p);
        if (c < 0x20 || c == 0x7F) return false;
        switch (c) { case '"': case '*': case '/': case ':': case '<': case '>': case '?': case '\\': case '|': return false; default: break; }
    }
    uint16_t tmp[256];
    return utf8_to_utf16(name, tmp, 255) > 0;
}

struct DirEntryInfo {
    char     name[256] = "";      // nome longo (UTF-8) ou 8.3 decodificado
    char     short_name[13] = ""; // alias 8.3 como esta no disco ("ARQUIV~1.TXT")
    bool     is_dir = false;
    uint8_t  attr = 0;
    uint32_t first_cluster = 0;
    uint32_t size = 0;
    uint16_t wdate = 0, wtime = 0;
    uint32_t entry_idx = 0;       // indice (no diretorio) da entrada 8.3
    uint32_t first_idx = 0;       // indice da 1a entrada LFN (== entry_idx sem LFN)
};

// Volume FAT32 leitura/escrita nativo sobre block::Device (sem copiar disco inteiro para RAM).
class Volume {
public:
    bool open(block::Device* dev, uint64_t part_lba = 0) {
        mounted_ = false;
        dev_ = dev;
        if (!dev_ || !dev_->active || dev_->sector_bytes != 512 || part_lba >= dev_->sector_count) return false;
        part_lba_ = part_lba;

        // Se part_lba == 0, verifica se LBA 0 e MBR/GPT e entra automaticamente na 1a particao valida
        uint8_t bpb[512]{};
        if (!dev_->read(part_lba_, 1, bpb)) return false;
        bool looks_bpb = (bpb[510] == 0x55 && bpb[511] == 0xAA && rd16(bpb + 11) == 512 && bpb[13] != 0 && bpb[16] != 0);
        if (!looks_bpb && part_lba_ == 0) {
            PartitionInfo parts[8]{};
            int np = read_partitions(*dev_, parts, 8);
            for (int i = 0; i < np; ++i) {
                if (parts[i].valid && dev_->read(parts[i].start_lba, 1, bpb)) {
                    if (bpb[510] == 0x55 && bpb[511] == 0xAA && rd16(bpb + 11) == 512 && bpb[13] != 0 && bpb[16] != 0) {
                        part_lba_ = parts[i].start_lba;
                        looks_bpb = true;
                        break;
                    }
                }
            }
        }
        if (!looks_bpb) return false;

        spc_ = bpb[13];
        reserved_ = rd16(bpb + 14);
        nfats_ = bpb[16];
        fatsz_ = rd32(bpb + 36);
        total_sectors_ = rd32(bpb + 32) ? rd32(bpb + 32) : rd16(bpb + 19);
        root_cluster_ = rd32(bpb + 44);
        fsinfo_sec_ = rd16(bpb + 48);
        if (rd16(bpb + 17) != 0 || rd16(bpb + 22) != 0) return false; // FAT32 exige RootEntCnt==0 e FATSz16==0
        if (spc_ == 0 || (spc_ & (spc_ - 1)) != 0 || reserved_ == 0 || nfats_ == 0 || nfats_ > 4 || fatsz_ == 0 || root_cluster_ < 2) return false;
        if (total_sectors_ == 0 || part_lba_ >= dev_->sector_count ||
            static_cast<uint64_t>(total_sectors_) > (dev_->sector_count - part_lba_)) return false;
        uint64_t data_start64 = static_cast<uint64_t>(reserved_) + static_cast<uint64_t>(nfats_) * fatsz_;
        if (data_start64 >= total_sectors_) return false;
        data_start_ = static_cast<uint32_t>(data_start64);
        total_clusters_ = (total_sectors_ - data_start_) / spc_;
        if (total_clusters_ < 2) return false;
        // Nunca enderecar clusters alem do que a FAT comporta (volumes da v1.8 tinham FAT
        // com metade do tamanho; sem este limite, get_fat/set_fat liam e gravavam na FAT2
        // e na area de dados, inclusive no diretorio raiz).
        {
            uint64_t fat_entries = static_cast<uint64_t>(fatsz_) * 128u;
            if (fat_entries < 4) return false;
            if (static_cast<uint64_t>(total_clusters_) + 2u > fat_entries)
                total_clusters_ = static_cast<uint32_t>(fat_entries - 2u);
        }
        if (root_cluster_ >= total_clusters_ + 2u) return false;

        memcpy(label_, bpb + 71, 11);
        label_[11] = '\0';
        for (int i = 10; i >= 0 && label_[i] == ' '; --i) label_[i] = '\0';

        // Le FSInfo se valido
        next_free_ = 3;
        free_clusters_ = total_clusters_ - 1;
        if (fsinfo_sec_ > 0 && fsinfo_sec_ < reserved_) {
            uint8_t fsi[512]{};
            if (dev_->read(part_lba_ + fsinfo_sec_, 1, fsi) &&
                rd32(fsi) == 0x41615252u && rd32(fsi + 484) == 0x61417272u) {
                uint32_t fc = rd32(fsi + 488);
                uint32_t nf = rd32(fsi + 492);
                if (fc != 0xFFFFFFFFu && fc <= total_clusters_) free_clusters_ = fc;
                if (nf >= 2 && nf < total_clusters_ + 2) next_free_ = nf;
            }
        }
        mounted_ = true;
        return true;
    }

    bool is_mounted() const { return mounted_; }
    const char* label() const { return label_; }
    uint32_t cluster_bytes() const { return static_cast<uint32_t>(spc_) * 512u; }
    uint64_t free_bytes() const { return static_cast<uint64_t>(free_clusters_) * cluster_bytes(); }
    uint64_t total_bytes() const { return static_cast<uint64_t>(total_clusters_) * cluster_bytes(); }
    uint64_t part_lba() const { return part_lba_; }
    block::Device* device() const { return dev_; }

    // v1.9: recontagem real dos clusters livres (o FSInfo e so uma dica pela especificacao
    // e pode estar desatualizado depois de uma queda de energia). Atualiza o FSInfo.
    bool recount_free() {
        if (!mounted_) return false;
        uint8_t sec[512]{};
        uint32_t free_n = 0, first_free = 0;
        uint64_t cur_sec = ~0ULL;
        for (uint32_t c = 2; c < total_clusters_ + 2; ++c) {
            uint64_t s = (static_cast<uint64_t>(c) * 4u) / 512u;
            if (s != cur_sec) { if (!dev_->read(part_lba_ + reserved_ + s, 1, sec)) return false; cur_sec = s; }
            if ((rd32(sec + (c * 4u) % 512u) & 0x0FFFFFFFu) == 0) { ++free_n; if (!first_free) first_free = c; }
        }
        free_clusters_ = free_n;
        next_free_ = first_free ? first_free : 2;
        if (!dev_->read_only) { write_fsinfo(); dev_->flush(); }
        return true;
    }

    // Lista entradas de um diretorio (ex.: "" ou "/" ou "EFI/BOOT"); nao inclui "." e "..".
    template <typename Fn>
    bool list_dir(const char* path, Fn&& fn) {
        if (!mounted_) return false;
        uint32_t dir_c = 0;
        if (!resolve_dir(path, dir_c, false)) return false;
        return scan_dir(dir_c, [&](const DirEntryInfo& info) {
            if (!is_dot_entry(info)) fn(info);
            return true;
        });
    }

    bool stat_file(const char* path, DirEntryInfo& out) {
        if (!mounted_ || !path) return false;
        uint32_t parent_c = 0;
        char leaf[256]{};
        if (!split_parent_leaf(path, parent_c, leaf, false)) return false;
        if (!leaf[0]) {
            out = DirEntryInfo{};
            out.is_dir = true;
            out.attr = 0x10;
            out.first_cluster = parent_c;
            kstd::strcpy_safe(out.name, "/", sizeof(out.name));
            return true;
        }
        return find_in_dir(parent_c, leaf, out);
    }

    bool exists(const char* path) { DirEntryInfo i{}; return stat_file(path, i); }

    // Leitura sob demanda por faixa (suporta arquivos > 48 MiB sem carregar tudo na RAM).
    bool read_file_range(const char* path, uint64_t offset, void* out_buf, size_t len, size_t& out_read) {
        out_read = 0;
        DirEntryInfo info{};
        if (!stat_file(path, info) || info.is_dir) return false;
        if (offset >= info.size) return true;
        size_t avail = static_cast<size_t>(info.size - offset);
        if (len > avail) len = avail;
        if (len == 0) return true;

        uint32_t cbytes = cluster_bytes();
        uint64_t skip64 = offset / cbytes;
        if (skip64 > total_clusters_) return false;
        uint32_t skip_clusters = static_cast<uint32_t>(skip64);
        uint32_t in_off = static_cast<uint32_t>(offset % cbytes);
        uint32_t c = info.first_cluster;
        for (uint32_t i = 0; i < skip_clusters && is_valid_cluster(c); ++i) c = get_fat(c);

        auto* dst = static_cast<uint8_t*>(out_buf);
        uint8_t sec[512]{};
        uint32_t guard = 0;
        while (len > 0 && is_valid_cluster(c) && guard++ <= total_clusters_) {
            uint64_t clba = cluster_lba(c);
            if (!lba_in_volume(clba, spc_)) return false;
            uint32_t s_start = in_off / 512u;
            uint32_t b_off   = in_off % 512u;
            for (uint32_t s = s_start; s < spc_ && len > 0; ++s) {
                if (b_off == 0 && len >= 512) {                // setor inteiro: direto no destino
                    if (!dev_->read(clba + s, 1, dst)) return false;
                    dst += 512; out_read += 512; len -= 512;
                    continue;
                }
                if (!dev_->read(clba + s, 1, sec)) return false;
                size_t take = 512u - b_off;
                if (take > len) take = len;
                memcpy(dst, sec + b_off, take);
                dst += take;
                out_read += take;
                len -= take;
                b_off = 0;
            }
            in_off = 0;
            c = get_fat(c);
        }
        return len == 0;   // cadeia mais curta que o tamanho declarado = volume inconsistente
    }

    bool read_file(const char* path, void* out_buf, size_t max_bytes, size_t& out_size) {
        return read_file_range(path, 0, out_buf, max_bytes, out_size);
    }

    // Cria diretorios (incluindo intermediarios) no volume FAT32.
    bool mkdir(const char* path) {
        if (!mounted_ || !path || dev_->read_only) return false;
        uint32_t dir_c = 0;
        if (!resolve_dir(path, dir_c, true)) return false;
        write_fsinfo();
        return dev_->flush();
    }

    // Grava (cria ou sobrescreve) um arquivo persistente diretamente nos blocos do volume FAT32.
    bool write_file(const char* path, const void* data, size_t size) {
        if (!mounted_ || !path || dev_->read_only) return false;
        if (static_cast<uint64_t>(size) > 0xFFFFFFFFull) return false;    // limite do FAT32 (4 GiB - 1)
        uint32_t parent_c = 0;
        char leaf[256]{};
        if (!split_parent_leaf(path, parent_c, leaf, true) || !leaf[0]) return false;

        DirEntryInfo existing{};
        bool found = find_in_dir(parent_c, leaf, existing);
        if (found && existing.is_dir) return false;
        if (!found && !fat_name_valid(leaf)) return false;
        // A cadeia antiga so e liberada DEPOIS que a nova estiver gravada e a entrada
        // apontar para ela: falta de espaco ou erro de E/S preservam o arquivo original.
        const uint32_t old_first = (found && existing.first_cluster >= 2) ? existing.first_cluster : 0;

        uint32_t first_c = 0;
        if (size > 0) {
            uint32_t cbytes = cluster_bytes();
            uint32_t needed = static_cast<uint32_t>((static_cast<uint64_t>(size) + cbytes - 1ULL) / cbytes);
            if (needed > free_clusters_ + 0u && needed > count_free_quick(needed)) return false;  // falha cedo, sem gastar E/S
            uint32_t prev_c = 0;
            const auto* src = static_cast<const uint8_t*>(data);
            size_t rem = size;
            uint8_t sec[512]{};
            for (uint32_t i = 0; i < needed; ++i) {
                uint32_t c = alloc_cluster();
                if (!c) { if (first_c) free_chain(first_c); return false; }
                if (!first_c) first_c = c;
                if (prev_c && !set_fat(prev_c, c)) { free_chain(first_c); return false; }
                if (!set_fat(c, 0x0FFFFFFFu)) { free_chain(first_c); return false; }
                prev_c = c;
                uint64_t clba = cluster_lba(c);
                if (!lba_in_volume(clba, spc_)) { free_chain(first_c); return false; }
                // Setores inteiros do cluster vao numa unica E/S multissetor.
                uint32_t full = static_cast<uint32_t>(rem / 512u);
                if (full > spc_) full = spc_;
                if (full && !dev_->write(clba, full, src)) { free_chain(first_c); return false; }
                src += static_cast<size_t>(full) * 512u; rem -= static_cast<size_t>(full) * 512u;
                for (uint32_t s = full; s < spc_; ++s) {
                    memset(sec, 0, 512);
                    if (rem > 0) { memcpy(sec, src, rem); src += rem; rem = 0; }
                    if (!dev_->write(clba + s, 1, sec)) { free_chain(first_c); return false; }
                }
            }
        }

        FatStamp now = fat_now();
        if (found) {
            // Barreira 1: dados + cadeia nova no disco ANTES de a entrada apontar para eles.
            if (!dev_->flush()) { if (first_c) free_chain(first_c); return false; }
            uint64_t lba = 0; uint32_t off = 0;
            uint8_t sec[512]{};
            if (!entry_loc(parent_c, existing.entry_idx, lba, off) || !dev_->read(lba, 1, sec)) { if (first_c) free_chain(first_c); return false; }
            uint8_t* ent = sec + off;
            ent[11] = static_cast<uint8_t>(ent[11] | 0x20u);      // arquivo modificado (Archive)
            wr16(ent + 18, now.date);
            wr16(ent + 20, static_cast<uint16_t>((first_c >> 16) & 0xFFFF));
            wr16(ent + 22, now.time);
            wr16(ent + 24, now.date);
            wr16(ent + 26, static_cast<uint16_t>(first_c & 0xFFFF));
            wr32(ent + 28, static_cast<uint32_t>(size));
            if (!dev_->write(lba, 1, sec)) { if (first_c) free_chain(first_c); return false; }
            // Barreira 2: a entrada nova esta no disco antes de a cadeia antiga ser liberada.
            if (!dev_->flush()) return false;
            if (old_first) free_chain(old_first);
        } else {
            if (!dev_->flush()) { if (first_c) free_chain(first_c); return false; }
            if (!create_dir_entry(parent_c, leaf, 0x20, first_c, static_cast<uint32_t>(size))) {
                if (first_c) free_chain(first_c);
                return false;
            }
        }
        write_fsinfo();
        return dev_->flush();
    }

    // v4.5 GiraLink L1: append real no fim do arquivo (auditoria append-only).
    // Antes so existia write_file(), que reescreve o arquivo inteiro — um log
    // que cresce viraria reescrita integral a cada linha (lento e nao atomico
    // em queda de energia; analise L1 R7). Ordem segura contra queda:
    //   1. dados novos + elos FAT no disco ANTES de a entrada apontar o
    //      tamanho novo (flush);
    //   2. entrada do diretorio com o tamanho novo;
    //   3. flush. Queda no meio deixa no maximo o tamanho antigo (o conteudo
    //      antigo sobrevive intacto; os bytes novos ficam inalcançaveis).
    // Se o arquivo nao existe, e criado vazio e o append prossegue.
    // Retorna false sem tocar o arquivo original em falta de espaco ou E/S.
    bool append_file(const char* path, const void* data, size_t size) {
        if (!mounted_ || !path || dev_->read_only) return false;
        if (size == 0) return true;
        if (static_cast<uint64_t>(size) > 0xFFFFFFFFull) return false;
        uint32_t parent_c = 0;
        char leaf[256]{};
        if (!split_parent_leaf(path, parent_c, leaf, true) || !leaf[0]) return false;
        DirEntryInfo existing{};
        bool found = find_in_dir(parent_c, leaf, existing);
        if (found && existing.is_dir) return false;
        if (!found) {
            if (!fat_name_valid(leaf)) return false;
            if (!write_file(path, nullptr, 0)) return false;
            if (!find_in_dir(parent_c, leaf, existing)) return false;
            found = true;
        }
        const uint32_t cbytes = cluster_bytes();
        const uint32_t old_size = existing.size;
        if (static_cast<uint64_t>(old_size) + size > 0xFFFFFFFFull) return false;
        // Segue a cadeia ate o ultimo cluster.
        uint32_t last = 0;
        if (existing.first_cluster >= 2) {
            uint32_t c = existing.first_cluster, guard = 0;
            while (is_valid_cluster(c) && guard++ <= total_clusters_) {
                uint32_t nxt = get_fat(c);
                if (!is_valid_cluster(nxt)) { last = c; break; }
                c = nxt;
            }
            if (!last) return false;  // cadeia quebrada: nao toca nada
        }
        const uint8_t* src = static_cast<const uint8_t*>(data);
        size_t rem = size;
        uint32_t first_new = 0, prev_new = 0;  // cadeia nova (para liberar em erro)
        // Escreve `n` bytes a partir do deslocamento `off` dentro do cluster `c`.
        // Setor parcial: le-modifica-escreve; setor inteiro: escrita direta.
        auto write_in_cluster = [&](uint32_t c, uint32_t off, const uint8_t* p, size_t n) -> bool {
            uint64_t clba = cluster_lba(c);
            if (!lba_in_volume(clba, spc_)) return false;
            uint8_t sec[512]{};
            size_t done = 0;
            while (done < n) {
                uint32_t pos = off + static_cast<uint32_t>(done);
                uint32_t s = pos / 512u;
                uint32_t bo = pos % 512u;
                size_t take = 512u - bo;
                if (take > n - done) take = n - done;
                if (bo == 0 && take == 512) {
                    if (!dev_->write(clba + s, 1, p + done)) return false;
                } else {
                    if (!dev_->read(clba + s, 1, sec)) return false;
                    memcpy(sec + bo, p + done, take);
                    if (!dev_->write(clba + s, 1, sec)) return false;
                }
                done += take;
            }
            return true;
        };
        // 1. Completa o ultimo cluster, se houver espaco livre nele.
        if (last) {
            uint32_t used = old_size % cbytes;  // 0 = cluster cheio
            if (used != 0) {
                uint32_t free_in = cbytes - used;
                size_t take = rem < free_in ? rem : free_in;
                if (!write_in_cluster(last, used, src, take)) return false;
                src += take;
                rem -= take;
            }
        }
        // 2. Aloca clusters novos para o resto.
        while (rem > 0) {
            uint32_t c = alloc_cluster();
            if (!c) {
                if (first_new) free_chain(first_new);
                return false;
            }
            if (!first_new) first_new = c;
            if (prev_new) {
                if (!set_fat(prev_new, c)) { free_chain(first_new); return false; }
            } else if (last) {
                if (!set_fat(last, c)) { free_chain(first_new); return false; }
            }
            prev_new = c;
            size_t take = rem < cbytes ? rem : cbytes;
            if (!write_in_cluster(c, 0, src, take)) { free_chain(first_new); return false; }
            src += take;
            rem -= take;
        }
        // Barreira 1: dados + elos no disco ANTES do tamanho novo.
        if (!dev_->flush()) {
            if (first_new) free_chain(first_new);
            return false;
        }
        // 4. Atualiza a entrada: primeiro cluster (se era vazio) + tamanho.
        {
            uint64_t lba = 0;
            uint32_t off = 0;
            uint8_t sec[512]{};
            if (!entry_loc(parent_c, existing.entry_idx, lba, off) || !dev_->read(lba, 1, sec)) {
                if (first_new) free_chain(first_new);
                return false;
            }
            uint8_t* ent = sec + off;
            FatStamp now = fat_now();
            ent[11] = static_cast<uint8_t>(ent[11] | 0x20u);
            wr16(ent + 18, now.date);
            wr16(ent + 20, static_cast<uint16_t>(((first_new && existing.first_cluster < 2 ? first_new : existing.first_cluster) >> 16) & 0xFFFF));
            wr16(ent + 22, now.time);
            wr16(ent + 24, now.date);
            wr16(ent + 26, static_cast<uint16_t>((first_new && existing.first_cluster < 2 ? first_new : existing.first_cluster) & 0xFFFF));
            wr32(ent + 28, static_cast<uint32_t>(old_size + size));
            if (!dev_->write(lba, 1, sec)) {
                if (first_new) free_chain(first_new);
                return false;
            }
        }
        // Barreira 2: entrada nova no disco antes de qualquer outra coisa.
        if (!dev_->flush()) return false;
        write_fsinfo();
        return dev_->flush();
    }

    // Remove arquivo. Ordem segura: entradas removidas e gravadas ANTES de liberar os
    // clusters (queda no meio deixa no maximo clusters perdidos, nunca cadeia cruzada).
    bool delete_file(const char* path) {
        if (!mounted_ || !path || dev_->read_only) return false;
        uint32_t parent_c = 0;
        char leaf[256]{};
        if (!split_parent_leaf(path, parent_c, leaf, false) || !leaf[0]) return false;
        DirEntryInfo hit{};
        if (!find_in_dir(parent_c, leaf, hit) || hit.is_dir) return false;
        if (!remove_entries(parent_c, hit)) return false;
        if (!dev_->flush()) return false;
        if (hit.first_cluster >= 2) free_chain(hit.first_cluster);
        write_fsinfo();
        return dev_->flush();
    }

    // v1.9: remove diretorio vazio (so "." e "..").
    bool rmdir(const char* path) {
        if (!mounted_ || !path || dev_->read_only) return false;
        uint32_t parent_c = 0;
        char leaf[256]{};
        if (!split_parent_leaf(path, parent_c, leaf, false) || !leaf[0]) return false;
        DirEntryInfo hit{};
        if (!find_in_dir(parent_c, leaf, hit) || !hit.is_dir || is_dot_entry(hit)) return false;
        if (hit.first_cluster < 2 || hit.first_cluster == root_cluster_) return false;
        bool empty = true;
        if (!scan_dir(hit.first_cluster, [&](const DirEntryInfo& e) {
                if (!is_dot_entry(e)) { empty = false; return false; }
                return true;
            })) return false;
        if (!empty) return false;
        if (!remove_entries(parent_c, hit)) return false;
        if (!dev_->flush()) return false;
        free_chain(hit.first_cluster);
        write_fsinfo();
        return dev_->flush();
    }

    // v1.9: renomeia/move arquivo ou pasta. Nao sobrescreve destino existente (exceto
    // troca so de maiusculas/minusculas do proprio nome). Recusa mover pasta para dentro
    // de si mesma. Ordem: cria a entrada nova, grava, remove a antiga (queda = no pior
    // caso duas entradas para os mesmos dados, que o fsck resolve sem perda).
    bool rename(const char* from, const char* to) {
        if (!mounted_ || !from || !to || dev_->read_only) return false;
        uint32_t src_parent = 0, dst_parent = 0;
        char src_leaf[256]{}, dst_leaf[256]{};
        if (!split_parent_leaf(from, src_parent, src_leaf, false) || !src_leaf[0]) return false;
        if (!split_parent_leaf(to, dst_parent, dst_leaf, false) || !dst_leaf[0]) return false;
        if (!fat_name_valid(dst_leaf)) return false;
        DirEntryInfo src{};
        if (!find_in_dir(src_parent, src_leaf, src) || is_dot_entry(src)) return false;
        DirEntryInfo clash{};
        if (find_in_dir(dst_parent, dst_leaf, clash)) {
            bool same = clash.entry_idx == src.entry_idx && dst_parent == src_parent;
            if (!same) return false;
            if (kstd::streq(src.name, dst_leaf)) return true;   // nada a fazer
        }
        if (src.is_dir) {
            // dst_parent nao pode ser a propria pasta nem descendente dela
            uint32_t c = dst_parent;
            for (int depth = 0; depth < 4096; ++depth) {
                if (c == src.first_cluster) return false;
                if (c == root_cluster_ || c < 2) break;
                DirEntryInfo up{};
                if (!find_in_dir(c, "..", up)) return false;
                c = up.first_cluster ? up.first_cluster : root_cluster_;
            }
        }
        if (!create_dir_entry(dst_parent, dst_leaf, src.attr, src.first_cluster, src.size, &src)) return false;
        if (!dev_->flush()) return false;
        if (!remove_entries(src_parent, src)) return false;
        if (src.is_dir && dst_parent != src_parent && src.first_cluster >= 2) {
            // ".." e sempre a 2a entrada (indice 1) do diretorio movido
            uint64_t lba = 0; uint32_t off = 0;
            uint8_t sec[512]{};
            if (entry_loc(src.first_cluster, 1, lba, off) && dev_->read(lba, 1, sec) &&
                sec[off] == '.' && sec[off + 1] == '.') {
                uint32_t par = (dst_parent == root_cluster_) ? 0 : dst_parent;
                wr16(sec + off + 20, static_cast<uint16_t>(par >> 16));
                wr16(sec + off + 26, static_cast<uint16_t>(par & 0xFFFF));
                if (!dev_->write(lba, 1, sec)) return false;
            }
        }
        return dev_->flush();
    }

private:
    static constexpr uint32_t MAX_DIR_ENTRIES = 65536;   // fatgen103: diretorio <= 2 MiB

    bool is_valid_cluster(uint32_t c) const { return c >= 2 && c < total_clusters_ + 2; }
    uint64_t cluster_lba(uint32_t c) const { return part_lba_ + data_start_ + static_cast<uint64_t>(c - 2) * spc_; }
    bool lba_in_volume(uint64_t lba, uint32_t count) const {
        if (!mounted_ || !dev_ || count == 0) return false;
        const uint64_t vol_end = part_lba_ + total_sectors_;
        if (lba < part_lba_ || lba >= vol_end || count > vol_end - lba) return false;
        return lba < dev_->sector_count && count <= dev_->sector_count - lba;
    }
    uint32_t entries_per_cluster() const { return static_cast<uint32_t>(spc_) * 16u; }

    static bool is_dot_entry(const DirEntryInfo& e) {
        return (e.short_name[0] == '.' && e.short_name[1] == 0) ||
               (e.short_name[0] == '.' && e.short_name[1] == '.' && e.short_name[2] == 0);
    }

    // Conta clusters livres ate `want` (verificacao barata antes de uma gravacao grande).
    uint32_t count_free_quick(uint32_t want) {
        uint32_t n = 0;
        for (uint32_t c = 2; c < total_clusters_ + 2 && n < want; ++c) if (get_fat(c) == 0) ++n;
        return n;
    }

    uint32_t get_fat(uint32_t c) {
        if (!is_valid_cluster(c)) return 0x0FFFFFFFu;
        uint64_t fat_off = static_cast<uint64_t>(c) * 4ULL;
        uint64_t sec_idx = fat_off / 512ULL;
        if (sec_idx >= fatsz_) return 0x0FFFFFFFu;
        uint64_t sec_lba = part_lba_ + reserved_ + sec_idx;
        if (!lba_in_volume(sec_lba, 1)) return 0x0FFFFFFFu;
        uint32_t in_sec  = static_cast<uint32_t>(fat_off % 512ULL);
        uint8_t sec[512]{};
        if (!dev_->read(sec_lba, 1, sec)) return 0x0FFFFFFFu;
        uint32_t v = rd32(sec + in_sec) & 0x0FFFFFFFu;
        return v >= 0x0FFFFFF8u ? 0x0FFFFFFFu : v;
    }

    bool set_fat(uint32_t c, uint32_t val) {
        if (!is_valid_cluster(c)) return false;
        uint64_t fat_off = static_cast<uint64_t>(c) * 4ULL;
        uint64_t sec_idx = fat_off / 512ULL;
        if (sec_idx >= fatsz_) return false;
        uint32_t in_sec  = static_cast<uint32_t>(fat_off % 512ULL);
        uint8_t sec[512]{};
        for (uint8_t f = 0; f < nfats_; ++f) {
            uint64_t lba = part_lba_ + reserved_ + static_cast<uint64_t>(f) * fatsz_ + sec_idx;
            if (!lba_in_volume(lba, 1)) return false;
            if (!dev_->read(lba, 1, sec)) return false;
            uint32_t cur = rd32(sec + in_sec);
            wr32(sec + in_sec, (cur & 0xF0000000u) | (val & 0x0FFFFFFFu));
            if (!dev_->write(lba, 1, sec)) return false;
        }
        return true;
    }

    uint32_t alloc_cluster() {
        uint32_t start = is_valid_cluster(next_free_) ? next_free_ : 2;
        uint32_t limit = total_clusters_ + 2;
        for (uint32_t pass = 0; pass < 2; ++pass) {
            uint32_t begin = (pass == 0) ? start : 2;
            uint32_t end   = (pass == 0) ? limit : start;
            for (uint32_t c = begin; c < end; ++c) {
                if (get_fat(c) == 0) {
                    if (!set_fat(c, 0x0FFFFFFFu)) return 0;
                    next_free_ = (c + 1 < limit) ? c + 1 : 2;
                    if (free_clusters_ > 0) --free_clusters_;
                    return c;
                }
            }
        }
        return 0;
    }

    void free_chain(uint32_t first) {
        uint32_t c = first;
        uint32_t guard = 0;
        while (is_valid_cluster(c) && guard++ < total_clusters_) {
            uint32_t nxt = get_fat(c);
            set_fat(c, 0);
            if (free_clusters_ < total_clusters_) ++free_clusters_;
            if (c < next_free_) next_free_ = c;
            if (nxt >= 0x0FFFFFF8u || nxt == 0) break;
            c = nxt;
        }
    }

    void write_fsinfo() {
        if (fsinfo_sec_ == 0 || fsinfo_sec_ >= reserved_) return;
        uint8_t fsi[512]{};
        if (!dev_->read(part_lba_ + fsinfo_sec_, 1, fsi)) return;
        if (rd32(fsi) != 0x41615252u) return;
        wr32(fsi + 488, free_clusters_);
        wr32(fsi + 492, next_free_);
        dev_->write(part_lba_ + fsinfo_sec_, 1, fsi);
    }


    static uint8_t lfn_checksum(const uint8_t short11[11]) {
        uint8_t sum = 0;
        for (int i = 0; i < 11; ++i) sum = static_cast<uint8_t>(((sum & 1) ? 0x80 : 0) + (sum >> 1) + short11[i]);
        return sum;
    }

    // 8.3 -> texto; nt_case: bit 0x08 = nome em minusculas, 0x10 = extensao em minusculas.
    static void decode_83(const uint8_t ent[11], uint8_t nt_case, char* out, bool apply_case) {
        size_t k = 0;
        for (int i = 0; i < 8 && ent[i] != ' '; ++i) {
            char c = static_cast<char>((i == 0 && ent[0] == 0x05) ? 0xE5 : ent[i]);
            if (apply_case && (nt_case & 0x08) && c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            out[k++] = c;
        }
        if (ent[8] != ' ') {
            out[k++] = '.';
            for (int i = 8; i < 11 && ent[i] != ' '; ++i) {
                char c = static_cast<char>(ent[i]);
                if (apply_case && (nt_case & 0x10) && c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
                out[k++] = c;
            }
        }
        out[k] = '\0';
    }

    // Localiza a entrada `idx` de um diretorio (percorre a cadeia de clusters).
    bool entry_loc(uint32_t dir_c, uint32_t idx, uint64_t& lba, uint32_t& off) {
        uint32_t epc = entries_per_cluster();
        uint32_t c = dir_c;
        for (uint32_t k = idx / epc; k > 0; --k) {
            c = get_fat(c);
            if (!is_valid_cluster(c)) return false;
        }
        if (!is_valid_cluster(c)) return false;
        uint32_t in = idx % epc;
        lba = cluster_lba(c) + in / 16u;
        off = (in % 16u) * 32u;
        return true;
    }

    // Varre um diretorio entregando cada entrada viva (com nome longo validado) a fn.
    // fn retorna false para parar. Retorna false so em erro de E/S.
    template <typename Fn>
    bool scan_dir(uint32_t first_c, Fn&& fn) {
        uint32_t c = first_c;
        uint8_t sec[512];
        uint16_t units[20 * 13 + 1];
        uint8_t lfn_chk = 0, lfn_total = 0, lfn_next = 0;
        bool lfn_done = false;
        uint32_t lfn_first = 0, idx = 0;
        DirEntryInfo info{};
        uint32_t cguard = 0;
        while (is_valid_cluster(c) && idx < MAX_DIR_ENTRIES && cguard++ <= total_clusters_) {
            uint64_t clba = cluster_lba(c);
            if (!lba_in_volume(clba, spc_)) return false;
            for (uint32_t s = 0; s < spc_; ++s) {
                if (!dev_->read(clba + s, 1, sec)) return false;
                for (uint32_t off = 0; off < 512; off += 32, ++idx) {
                    const uint8_t* ent = sec + off;
                    if (ent[0] == 0x00) return true;                  // fim do diretorio
                    if (ent[0] == 0xE5) { lfn_next = 0; lfn_done = false; continue; }
                    if ((ent[11] & 0x3Fu) == 0x0Fu) {                 // entrada LFN
                        uint8_t seq = ent[0] & 0x1Fu;
                        if (ent[0] & 0x40u) {
                            if (seq < 1 || seq > 20) { lfn_next = 0; lfn_done = false; continue; }
                            lfn_total = seq; lfn_chk = ent[13]; lfn_first = idx; lfn_done = false;
                            for (auto& u : units) u = 0xFFFF;
                        } else if (lfn_next == 0 || seq != lfn_next || ent[13] != lfn_chk) {
                            lfn_next = 0; lfn_done = false; continue;  // conjunto quebrado: ignora
                        }
                        static constexpr uint8_t pos[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
                        for (int k = 0; k < 13; ++k) units[(seq - 1) * 13 + k] = rd16(ent + pos[k]);
                        lfn_next = static_cast<uint8_t>(seq - 1);
                        if (lfn_next == 0) lfn_done = true;
                        continue;
                    }
                    if (ent[11] & 0x08u) { lfn_next = 0; lfn_done = false; continue; }   // rotulo de volume
                    info = DirEntryInfo{};
                    decode_83(ent, 0, info.short_name, false);
                    bool named = false;
                    if (lfn_done && lfn_next == 0 && lfn_checksum(ent) == lfn_chk) {
                        int n = 0;
                        while (n < lfn_total * 13 && units[n] != 0x0000) ++n;
                        if (n > 0 && utf16_to_utf8(units, n, info.name, sizeof(info.name))) { named = true; info.first_idx = lfn_first; }
                    }
                    if (!named) { decode_83(ent, ent[12], info.name, true); info.first_idx = idx; }
                    lfn_done = false; lfn_next = 0;
                    info.attr = ent[11];
                    info.is_dir = (ent[11] & 0x10u) != 0;
                    info.first_cluster = (static_cast<uint32_t>(rd16(ent + 20)) << 16) | rd16(ent + 26);
                    info.size = rd32(ent + 28);
                    info.wtime = rd16(ent + 22);
                    info.wdate = rd16(ent + 24);
                    info.entry_idx = idx;
                    if (!fn(static_cast<const DirEntryInfo&>(info))) return true;
                }
            }
            c = get_fat(c);
        }
        return true;
    }

    // Procura por nome longo OU alias 8.3 (sem diferenciar maiusculas, como o Windows).
    bool find_in_dir(uint32_t dir_c, const char* leaf, DirEntryInfo& out) {
        bool found = false;
        scan_dir(dir_c, [&](const DirEntryInfo& e) {
            if (name_eq(e.name, leaf) || name_eq(e.short_name, leaf)) { out = e; found = true; return false; }
            return true;
        });
        return found;
    }

    // Marca como apagadas a entrada 8.3 (primeiro) e todas as LFN dela, mesmo em outros setores/clusters.
    bool remove_entries(uint32_t dir_c, const DirEntryInfo& e) {
        for (int64_t i = e.entry_idx; i >= static_cast<int64_t>(e.first_idx); --i) {
            uint64_t lba = 0; uint32_t off = 0;
            uint8_t sec[512]{};
            if (!entry_loc(dir_c, static_cast<uint32_t>(i), lba, off) || !dev_->read(lba, 1, sec)) return false;
            sec[off] = 0xE5;
            if (!dev_->write(lba, 1, sec)) return false;
        }
        return true;
    }

    static bool sfn_char_ok(uint16_t c) {
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
        switch (c) { case '!': case '#': case '$': case '%': case '&': case '\'': case '(': case ')':
                     case '-': case '@': case '^': case '_': case '`': case '{': case '}': case '~': return true;
                     default: return false; }
    }

    // O nome cabe exatamente em 8.3? Aceita partes todas maiusculas ou todas minusculas
    // (nt_case recebe os bits NT); caixa mista exige LFN.
    static bool fits_83(const char* name, uint8_t out11[11], uint8_t& nt_case) {
        memset(out11, ' ', 11);
        nt_case = 0;
        size_t len = kstd::strlen(name);
        if (len == 0 || len > 12 || name[0] == '.') return false;
        int dot = -1;
        for (size_t i = 0; i < len; ++i) if (name[i] == '.') { if (dot >= 0) return false; dot = static_cast<int>(i); }
        size_t blen = dot >= 0 ? static_cast<size_t>(dot) : len;
        size_t elen = dot >= 0 ? len - blen - 1 : 0;
        if (blen < 1 || blen > 8 || elen > 3 || (dot >= 0 && elen == 0)) return false;
        auto part = [&](const char* p, size_t n, uint8_t* dst, uint8_t lower_bit) -> bool {
            bool up = false, lo = false;
            for (size_t i = 0; i < n; ++i) {
                char c = p[i];
                if (c >= 'a' && c <= 'z') { lo = true; c = static_cast<char>(c - 32); }
                else if (c >= 'A' && c <= 'Z') up = true;
                if (!sfn_char_ok(static_cast<uint8_t>(c))) return false;
                dst[i] = static_cast<uint8_t>(c);
            }
            if (up && lo) return false;
            if (lo) nt_case = static_cast<uint8_t>(nt_case | lower_bit);
            return true;
        };
        if (!part(name, blen, out11, 0x08)) return false;
        if (elen && !part(name + blen + 1, elen, out11 + 8, 0x10)) return false;
        if (out11[0] == 0xE5) out11[0] = 0x05;
        return true;
    }

    bool short_exists(uint32_t dir_c, const uint8_t s11[11]) {
        char want[13];
        decode_83(s11, 0, want, false);
        bool hit = false;
        scan_dir(dir_c, [&](const DirEntryInfo& e) {
            if (kstd::streq(e.short_name, want)) { hit = true; return false; }
            return true;
        });
        return hit;
    }

    // Alias 8.3 no estilo do Windows: maiusculas, sem espacos/pontos internos, invalidos -> '_',
    // base cortada para caber "~N" (N = 1, 2, ... ate ficar unico no diretorio).
    bool make_alias(uint32_t dir_c, const uint16_t* u, int n, uint8_t out11[11]) {
        int last_dot = -1;
        for (int i = 0; i < n; ++i) if (u[i] == '.') last_dot = i;
        if (last_dot == 0) last_dot = -1;                 // ".bashrc": tudo e nome
        char base[9]{}, ext[4]{};
        int bl = 0, el = 0;
        int bend = last_dot >= 0 ? last_dot : n;
        for (int i = 0; i < bend && bl < 8; ++i) {
            uint16_t c = u[i];
            if (c == ' ' || c == '.') continue;
            if (c >= 0xDC00 && c <= 0xDFFF) continue;     // 2a metade de par substituto
            if (c >= 'a' && c <= 'z') c = static_cast<uint16_t>(c - 32);
            base[bl++] = sfn_char_ok(c) ? static_cast<char>(c) : '_';
        }
        if (last_dot >= 0) {
            for (int i = last_dot + 1; i < n && el < 3; ++i) {
                uint16_t c = u[i];
                if (c == ' ' || c == '.') continue;
                if (c >= 0xDC00 && c <= 0xDFFF) continue;
                if (c >= 'a' && c <= 'z') c = static_cast<uint16_t>(c - 32);
                ext[el++] = sfn_char_ok(c) ? static_cast<char>(c) : '_';
            }
        }
        if (bl == 0) base[bl++] = '_';
        for (uint32_t num = 1; num <= 999999u; ++num) {
            char tail[8]; int tl = 0;
            char digits[7]; int dl = 0;
            for (uint32_t v = num; v; v /= 10) digits[dl++] = static_cast<char>('0' + v % 10);
            tail[tl++] = '~';
            while (dl) tail[tl++] = digits[--dl];
            int keep = bl < 8 - tl ? bl : 8 - tl;
            memset(out11, ' ', 11);
            for (int i = 0; i < keep; ++i) out11[i] = static_cast<uint8_t>(base[i]);
            for (int i = 0; i < tl; ++i) out11[keep + i] = static_cast<uint8_t>(tail[i]);
            for (int i = 0; i < el; ++i) out11[8 + i] = static_cast<uint8_t>(ext[i]);
            if (!short_exists(dir_c, out11)) return true;
        }
        return false;
    }

    // Cria entrada (LFN + 8.3) em `dir_c`. `like` (opcional) preserva datas de criacao
    // num rename. As entradas podem atravessar setores e clusters.
    bool create_dir_entry(uint32_t dir_c, const char* name, uint8_t attr, uint32_t first_c, uint32_t size,
                          const DirEntryInfo* like = nullptr) {
        (void)like;
        if (!fat_name_valid(name)) return false;
        uint16_t units[256];
        int nunits = utf8_to_utf16(name, units, 255);
        if (nunits <= 0) return false;
        uint8_t short11[11];
        uint8_t nt_case = 0;
        bool use_lfn = !fits_83(name, short11, nt_case);
        if (!use_lfn && short_exists(dir_c, short11)) use_lfn = true;   // conflito com alias existente
        if (use_lfn) { nt_case = 0; if (!make_alias(dir_c, units, nunits, short11)) return false; }
        uint32_t lfn_slots = use_lfn ? static_cast<uint32_t>((nunits + 12) / 13) : 0;
        uint32_t need = lfn_slots + 1;

        // 1. Encontra `need` entradas livres consecutivas (0xE5 ou alem do marcador 0x00).
        uint32_t epc = entries_per_cluster();
        uint32_t c = dir_c, last_c = dir_c, idx = 0, run = 0, start = 0;
        bool at_end = false, found = false;
        uint8_t sec[512];
        uint32_t chain_len = 0;
        while (is_valid_cluster(c) && !found) {
            ++chain_len;
            if (chain_len > MAX_DIR_ENTRIES / epc + 1) return false;      // laco na FAT
            uint64_t clba = cluster_lba(c);
            for (uint32_t s = 0; s < spc_ && !found; ++s) {
                if (!dev_->read(clba + s, 1, sec)) return false;
                for (uint32_t off = 0; off < 512; off += 32, ++idx) {
                    uint8_t b0 = sec[off];
                    if (b0 == 0x00) at_end = true;
                    if (at_end || b0 == 0xE5) {
                        if (run++ == 0) start = idx;
                        if (run == need) { found = true; break; }
                    } else run = 0;
                }
            }
            last_c = c;
            if (!found) c = get_fat(c);
        }
        if (!found) {
            // 2. Diretorio cheio: acrescenta clusters zerados (gravados antes de serem ligados).
            uint32_t missing = need - run;
            if (run == 0) start = idx;
            uint32_t add = (missing + epc - 1) / epc;
            if (static_cast<uint64_t>(start) + need > MAX_DIR_ENTRIES) return false;
            uint8_t zero[512]{};
            uint32_t prev = last_c;
            for (uint32_t k = 0; k < add; ++k) {
                uint32_t nc = alloc_cluster();
                if (!nc) return false;
                uint64_t nlba = cluster_lba(nc);
                for (uint32_t s = 0; s < spc_; ++s) if (!dev_->write(nlba + s, 1, zero)) { free_chain(nc); return false; }
                if (!set_fat(nc, 0x0FFFFFFFu) || !set_fat(prev, nc)) { free_chain(nc); return false; }
                prev = nc;
            }
        }

        // 3. Grava LFN (ordinal decrescente) e por ultimo a 8.3.
        uint8_t chk = lfn_checksum(short11);
        FatStamp now = fat_now();
        static constexpr uint8_t pos[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
        for (uint32_t k = 0; k < need; ++k) {
            uint64_t lba = 0; uint32_t off = 0;
            if (!entry_loc(dir_c, start + k, lba, off) || !dev_->read(lba, 1, sec)) return false;
            uint8_t* ent = sec + off;
            if (k < lfn_slots) {
                uint32_t seq = lfn_slots - k;
                memset(ent, 0, 32);
                ent[0] = static_cast<uint8_t>(seq | (k == 0 ? 0x40u : 0u));
                ent[11] = 0x0F; ent[12] = 0; ent[13] = chk;
                for (int j = 0; j < 13; ++j) {
                    int p = static_cast<int>(seq - 1) * 13 + j;
                    uint16_t ch = p < nunits ? units[p] : (p == nunits ? 0x0000 : 0xFFFF);
                    wr16(ent + pos[j], ch);
                }
            } else {
                memset(ent, 0, 32);
                memcpy(ent, short11, 11);
                ent[11] = attr;
                ent[12] = nt_case;
                ent[13] = now.tenth;
                wr16(ent + 14, now.time);
                wr16(ent + 16, now.date);
                wr16(ent + 18, now.date);
                wr16(ent + 20, static_cast<uint16_t>((first_c >> 16) & 0xFFFF));
                wr16(ent + 22, now.time);
                wr16(ent + 24, now.date);
                wr16(ent + 26, static_cast<uint16_t>(first_c & 0xFFFF));
                wr32(ent + 28, size);
            }
            if (!dev_->write(lba, 1, sec)) return false;
        }
        return true;
    }

    bool resolve_dir(const char* path, uint32_t& out_c, bool create_missing) {
        uint32_t cur = root_cluster_;
        if (!path || !*path) { out_c = cur; return true; }
        const char* p = path;
        while (*p == '/' || *p == '\\') ++p;
        while (*p) {
            char seg[256]{};
            size_t k = 0;
            while (*p && *p != '/' && *p != '\\') { if (k + 1 >= sizeof(seg)) return false; seg[k++] = *p++; }
            while (*p == '/' || *p == '\\') ++p;
            if (!seg[0] || kstd::streq(seg, ".")) continue;
            if (kstd::streq(seg, "..") && cur == root_cluster_) continue;

            DirEntryInfo hit{};
            if (find_in_dir(cur, seg, hit)) {
                if (!hit.is_dir) return false;
                cur = hit.first_cluster ? hit.first_cluster : root_cluster_;
            } else if (create_missing) {
                if (!fat_name_valid(seg)) return false;
                uint32_t nc = alloc_cluster();
                if (!nc) return false;
                FatStamp now = fat_now();
                uint8_t sec[512]{};
                auto dot = [&](uint8_t* e, int dots, uint32_t cl) {
                    memset(e, ' ', 11);
                    for (int i = 0; i < dots; ++i) e[i] = '.';
                    e[11] = 0x10;
                    wr16(e + 14, now.time); wr16(e + 16, now.date); wr16(e + 18, now.date);
                    wr16(e + 20, static_cast<uint16_t>((cl >> 16) & 0xFFFF));
                    wr16(e + 22, now.time); wr16(e + 24, now.date);
                    wr16(e + 26, static_cast<uint16_t>(cl & 0xFFFF));
                };
                dot(sec, 1, nc);
                dot(sec + 32, 2, (cur == root_cluster_) ? 0 : cur);
                uint64_t nlba = cluster_lba(nc);
                if (!dev_->write(nlba, 1, sec)) { free_chain(nc); return false; }
                memset(sec, 0, 512);
                for (uint32_t s = 1; s < spc_; ++s) if (!dev_->write(nlba + s, 1, sec)) { free_chain(nc); return false; }
                if (!dev_->flush() || !create_dir_entry(cur, seg, 0x10, nc, 0)) { free_chain(nc); return false; }
                cur = nc;
            } else {
                return false;
            }
        }
        out_c = cur;
        return true;
    }

    bool split_parent_leaf(const char* path, uint32_t& parent_c, char leaf[256], bool create_dirs) {
        leaf[0] = '\0';
        const char* p = path;
        while (*p == '/' || *p == '\\') ++p;
        const char* last_sep = nullptr;
        for (const char* q = p; *q; ++q) if (*q == '/' || *q == '\\') last_sep = q;
        const char* lp = last_sep ? last_sep + 1 : p;
        if (kstd::strlen(lp) > 255) return false;
        if (!last_sep) {
            parent_c = root_cluster_;
            kstd::strcpy_safe(leaf, p, 256);
            return true;
        }
        char dir_path[1024]{};
        size_t dlen = static_cast<size_t>(last_sep - p);
        if (dlen >= sizeof(dir_path)) return false;
        memcpy(dir_path, p, dlen);
        dir_path[dlen] = '\0';
        if (!resolve_dir(dir_path, parent_c, create_dirs)) return false;
        kstd::strcpy_safe(leaf, lp, 256);
        return true;
    }

    block::Device* dev_ = nullptr;
    bool     mounted_ = false;
    uint64_t part_lba_ = 0;
    uint8_t  spc_ = 1;
    uint16_t reserved_ = 32;
    uint8_t  nfats_ = 2;
    uint32_t fatsz_ = 0;
    uint32_t total_sectors_ = 0;
    uint32_t data_start_ = 0;
    uint32_t total_clusters_ = 0;
    uint32_t root_cluster_ = 2;
    uint16_t fsinfo_sec_ = 1;
    uint32_t free_clusters_ = 0;
    uint32_t next_free_ = 3;
    char     label_[12] = "";
};

// Identifica particoes Windows existentes (MSR, WinRE, NTFS Basic Data ou ESP com bootmgfw.efi).
inline bool is_windows_partition(block::Device& dev, const PartitionInfo& p) {
    if (!p.valid) return false;
    if (p.is_gpt) {
        if (memcmp(p.type_guid, GUID_MSR, 16) == 0) return true;
        if (memcmp(p.type_guid, GUID_WIN_RE, 16) == 0) return true;
        if (memcmp(p.type_guid, GUID_BASIC_DATA, 16) == 0 && has_ntfs_boot_sector(dev, p.start_lba)) return true;
    } else {
        if (has_ntfs_boot_sector(dev, p.start_lba)) return true;
    }
    if (p.is_esp) {
        Volume v{};
        if (v.open(&dev, p.start_lba) && v.exists("EFI/Microsoft/Boot/bootmgfw.efi")) return true;
    }
    return false;
}

inline bool disk_has_windows(block::Device& dev) {
    PartitionInfo parts[64]{};
    int np = read_partitions(dev, parts, 64);
    for (int i = 0; i < np; ++i) {
        if (is_windows_partition(dev, parts[i])) return true;
    }
    return false;
}

// Volume de boot nativo global (unifica persistencia no Modo Nativo sem g_fw_mode).
inline Volume& native_boot_volume() {
    static Volume v;
    return v;
}

// v1.9: particao "GiraOS Data" (quando o instalador a criou). /disco vive nela.
inline Volume& native_data_volume() {
    static Volume v;
    return v;
}
// Volume que guarda /disco: Dados quando montada, senao a ESP de boot.
inline Volume& native_disk_volume() {
    return native_data_volume().is_mounted() ? native_data_volume() : native_boot_volume();
}

inline bool native_boot_ready() {
    Volume& v = native_disk_volume();
    return v.is_mounted() && v.device() && !v.device()->read_only;
}

inline bool native_boot_write(const char* path, const void* data, size_t size) {
    return native_boot_ready() && native_disk_volume().write_file(path, data, size);
}

inline bool native_boot_delete(const char* path) {
    return native_boot_ready() && native_disk_volume().delete_file(path);
}

// Monta automaticamente o primeiro dispositivo de bloco com particao FAT32 valida.
// v1.9: monta a ESP do disco de onde o firmware carregou o GiraOS.
// sig_type: 2 = GUID GPT da particao, 1 = assinatura MBR (4 bytes), 0 = desconhecido.
// Com identificacao, so aceita a particao com a mesma identidade (e mesmo LBA inicial,
// quando informado): nunca grava num disco diferente do de boot. Sem identificacao
// (firmware antigo), so monta se houver exatamente UM candidato FAT gravavel.
struct BootPartId {
    uint8_t  sig_type = 0;
    uint8_t  sig[16]{};
    uint64_t start_lba = 0;
    uint64_t size_sectors = 0;   // [v2.5] tamanho do no HD() do firmware (0 = desconhecido)
};

inline bool partition_matches(const PartitionInfo& p, const BootPartId& id) {
    if (id.sig_type == 2) {
        if (!p.is_gpt || memcmp(p.unique_guid, id.sig, 16) != 0) return false;
    } else if (id.sig_type == 1) {
        if (p.is_gpt || p.mbr_disk_sig != rd32(id.sig)) return false;
    } else return false;
    return id.start_lba == 0 || p.start_lba == id.start_lba;
}

// Monta em `vol` a particao com a identidade `id`; devolve o indice do dispositivo ou -1.
inline int mount_partition_by_id(Volume& vol, const BootPartId& id) {
    auto& bm = block::manager();
    for (int i = 0; i < bm.count(); ++i) {
        block::Device* d = bm.get(i);
        if (!d || !d->active || d->read_only) continue;
        PartitionInfo parts[16]{};
        int np = read_partitions(*d, parts, 16);
        for (int k = 0; k < np; ++k) {
            if (!partition_matches(parts[k], id)) continue;
            return vol.open(d, parts[k].start_lba) ? i : -1;  // particao certa, FAT ilegivel: nao cai para outro disco
        }
    }
    return -1;
}

// v1.9: monta a particao de dados indicada pelo carregador (dados=<GUID> no giraos.cfg).
inline bool auto_mount_native_data(const uint8_t guid[16]) {
    BootPartId id{};
    id.sig_type = 2;
    memcpy(id.sig, guid, 16);
    return mount_partition_by_id(native_data_volume(), id) >= 0;
}

// [v2.5] Identifica o disco de boot SEM depender de conseguir montar a FAT32.
// A v2.4 so marcava o disco de boot quando a montagem FAT32 dava certo; com um
// ESP FAT16 (mtools/QEMU, varios pendrives) ou "superfloppy" (sem tabela de
// particoes) o disco ficava sem marca e o Instalador o oferecia como destino.
inline bool looks_like_fat_bpb(const uint8_t* s) {
    if (s[510] != 0x55 || s[511] != 0xAA) return false;
    if (s[0] != 0xEB && s[0] != 0xE9) return false;
    uint16_t bps = rd16(s + 11);
    return (bps == 512 || bps == 1024 || bps == 2048 || bps == 4096) && s[13] != 0 && rd16(s + 14) != 0 && s[16] != 0;
}

inline int find_boot_device(const BootPartId& id, uint64_t* part_start = nullptr) {
    auto& bm = block::manager();
    if (id.sig_type == 1 || id.sig_type == 2) {
        for (int i = 0; i < bm.count(); ++i) {
            block::Device* d = bm.get(i);
            if (!d || !d->active) continue;
            PartitionInfo parts[16]{};
            int np = read_partitions(*d, parts, 16);
            for (int k = 0; k < np; ++k)
                if (partition_matches(parts[k], id)) { if (part_start) *part_start = parts[k].start_lba; return i; }
        }
    }
    // Superfloppy: o firmware descreve HD(1,MBR,...,inicio 0, tamanho = disco inteiro).
    if (id.sig_type && id.start_lba == 0) {
        int cand = -1, n = 0;
        uint8_t sec[512];
        for (int i = 0; i < bm.count(); ++i) {
            block::Device* d = bm.get(i);
            if (!d || !d->active || d->sector_bytes != 512) continue;
            if (id.size_sectors && d->sector_count != id.size_sectors) continue;
            if (!d->read(0, 1, sec) || !looks_like_fat_bpb(sec)) continue;
            cand = i; ++n;
        }
        if (n == 1) { if (part_start) *part_start = 0; return cand; }
    }
    return -1;
}

inline bool auto_mount_native_boot(const BootPartId& id = BootPartId{}) {
    auto& bm = block::manager();
    uint64_t start = 0;
    int idx = find_boot_device(id, &start);
    if (idx >= 0) {
        bm.set_boot_device(idx);   // protege o disco de boot mesmo que a FAT nao seja FAT32
        block::Device* d = bm.get(idx);
        return d && !d->read_only && native_boot_volume().open(d, start);
    }
    // Sem identidade do firmware (ex.: pendrive sem tabela de particoes: o firmware nao cria
    // no HD() no caminho da imagem). v2.6: antes valia "o unico volume FAT32 com EFI/BOOT", mas
    // Volume::open(d, 0) entra sozinho na 1a particao de discos GPT/MBR — num notebook com
    // Windows a ESP do Windows (\EFI\Boot\bootx64.efi) vencia, o GiraOS gravava nela e o
    // pendrive de boot aparecia como destino da instalacao (achado no teste de dual boot no QEMU).
    // 1) Volume FAT "superfloppy" (BPB no setor 0, sem tabela): se for unico, E o disco de boot,
    //    e fica protegido mesmo que seja FAT12/16 (que nao montamos para gravar).
    int sf = -1, nsf = 0;
    uint8_t sec[512];
    for (int i = 0; i < bm.count(); ++i) {
        block::Device* d = bm.get(i);
        if (!d || !d->active || d->sector_bytes != 512) continue;
        if (d->read(0, 1, sec) && looks_like_fat_bpb(sec)) { sf = i; ++nsf; }
    }
    if (nsf == 1) {
        bm.set_boot_device(sf);
        block::Device* d = bm.get(sf);
        return d && !d->read_only && native_boot_volume().open(d, 0) && native_boot_volume().exists("EFI/BOOT");
    }
    // 2) Discos particionados: EFI/BOOT unico e que nao seja a ESP do Windows.
    int candidate = -1, n = 0;
    for (int i = 0; i < bm.count(); ++i) {
        block::Device* d = bm.get(i);
        if (!d || !d->active || d->read_only) continue;
        Volume probe;
        if (probe.open(d, 0) && probe.exists("EFI/BOOT") && !probe.exists("EFI/Microsoft/Boot/bootmgfw.efi")) { candidate = i; ++n; }
    }
    if (n != 1) return false;    // ambiguo: prefere nao persistir a gravar no disco errado
    if (!native_boot_volume().open(bm.get(candidate), 0)) return false;
    bm.set_boot_device(candidate);
    return true;
}

} // namespace fat32

