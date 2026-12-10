#pragma once
#include "vfs.hpp"

// Leitor FAT12/16/32 nativo (somente leitura) com nomes longos (LFN).
// Monta imagens de disco (.img) dentro do OmniFS. Toda leitura e validada
// contra o tamanho da imagem (entrada nao confiavel).
namespace fat {

struct MountResult {
    bool     ok = false;
    bool     truncated = false;
    uint32_t fat_bits = 0;
    uint32_t files = 0, dirs = 0, skipped = 0;
    uint64_t bytes = 0;
    char     label[12] = {0};
    const char* error = nullptr;
};

class Volume {
public:
    bool open(const uint8_t* img, uint64_t size, const char*& err, bool nested = false) {
        img_ = img; size_ = size;
        if (size < 512) { err = "imagem menor que um setor"; return false; }
        if (img[510] != 0x55 || img[511] != 0xAA) { err = "assinatura 55AA ausente"; return false; }
        // Disco particionado (MBR), como um cartao SD: o setor 0 e a tabela de
        // particoes, nao um BPB. Entra na primeira particao FAT que couber na
        // imagem (tipos 01/04/06/0B/0C/0E). Um nivel so: nada de recursao sem fim.
        if (!nested) {
            uint16_t b = static_cast<uint16_t>(img[11] | (img[12] << 8));
            bool bpb = (b == 512 || b == 1024 || b == 2048 || b == 4096) && img[13] != 0 && img[16] != 0;
            if (!bpb) {
                for (int i = 0; i < 4; ++i) {
                    const uint8_t* e = img + 446 + i * 16;
                    uint8_t t = e[4];
                    if (t != 0x01 && t != 0x04 && t != 0x06 && t != 0x0B && t != 0x0C && t != 0x0E) continue;
                    uint64_t lba = static_cast<uint64_t>(e[8]) | (static_cast<uint64_t>(e[9]) << 8) | (static_cast<uint64_t>(e[10]) << 16) | (static_cast<uint64_t>(e[11]) << 24);
                    uint64_t cnt = static_cast<uint64_t>(e[12]) | (static_cast<uint64_t>(e[13]) << 8) | (static_cast<uint64_t>(e[14]) << 16) | (static_cast<uint64_t>(e[15]) << 24);
                    if (lba == 0 || cnt == 0 || lba * 512 >= size || cnt * 512 > size - lba * 512) continue;
                    return open(img + lba * 512, cnt * 512, err, true);
                }
            }
        }
        bps_ = rd16(11);
        spc_ = img[13];
        uint32_t reserved = rd16(14);
        uint32_t nfats = img[16];
        uint32_t root_ents = rd16(17);
        uint32_t total = rd16(19) ? rd16(19) : rd32(32);
        uint32_t fatsz = rd16(22) ? rd16(22) : rd32(36);
        if ((bps_ != 512 && bps_ != 1024 && bps_ != 2048 && bps_ != 4096) || spc_ == 0 || (spc_ & (spc_ - 1)) ||
            nfats == 0 || fatsz == 0 || reserved == 0) { err = "BPB invalido"; return false; }
        root_dir_sectors_ = (root_ents * 32 + bps_ - 1) / bps_;
        fat_start_ = reserved;
        fat_size_ = fatsz;
        uint64_t root_s64 = static_cast<uint64_t>(reserved) + static_cast<uint64_t>(nfats) * fatsz;
        uint64_t data_s64 = root_s64 + root_dir_sectors_;
        if (data_s64 >= total || root_s64 > 0xFFFFFFFFULL || data_s64 > 0xFFFFFFFFULL) { err = "geometria invalida"; return false; }
        data_start_ = static_cast<uint32_t>(data_s64);
        root_start_ = static_cast<uint32_t>(root_s64);
        root_entries_ = root_ents;
        clusters_ = (total - data_start_) / spc_;
        bits_ = clusters_ < 4085 ? 12 : (clusters_ < 65525 ? 16 : 32);
        root_cluster_ = bits_ == 32 ? rd32(44) : 0;
        const uint8_t* lab = img + (bits_ == 32 ? 71 : 43);
        if (static_cast<uint64_t>(lab - img) + 11 <= size) { memcpy(label_, lab, 11); label_[11] = 0; }
        trim(label_);
        return true;
    }

    uint32_t bits() const { return bits_; }
    const char* label() const { return label_; }

    static constexpr uint64_t MAX_IMPORT_BYTES = 64ULL << 20;

    // Copia toda a arvore para `dest` no OmniFS.
    void import_into(OmniFS& fs, int dest, MountResult& r) {
        r.fat_bits = bits_;
        if (!fs.is_valid(dest) || !fs.node(dest).is_dir) return;
        uint32_t seen[34]{};
        // Tabela hash aberta global para impedir grafos DAG exponenciais (ex.: 16^32 visitas em 33 clusters).
        uint32_t* visited = static_cast<uint32_t*>(kmalloc(VISIT_BUCKETS * sizeof(uint32_t)));
        if (visited) memset(visited, 0, VISIT_BUCKETS * sizeof(uint32_t));
        walk(fs, dest, bits_ == 32 ? root_cluster_ : 0, 0, seen, visited, r);
        kfree(visited);
    }

private:
    uint16_t rd16(uint64_t o) const { return o + 2 <= size_ ? static_cast<uint16_t>(img_[o] | (img_[o + 1] << 8)) : 0; }
    uint32_t rd32(uint64_t o) const {
        return o + 4 <= size_ ? static_cast<uint32_t>(img_[o] | (img_[o + 1] << 8) | (img_[o + 2] << 16) | (static_cast<uint32_t>(img_[o + 3]) << 24)) : 0;
    }
    static void trim(char* s) { size_t n = kstd::strlen(s); while (n && s[n - 1] == ' ') s[--n] = 0; }

    uint32_t next_cluster(uint32_t c) const {
        uint64_t fat = static_cast<uint64_t>(fat_start_) * bps_;
        if (bits_ == 12) {
            uint64_t o = fat + c + c / 2;
            uint16_t v = rd16(o);
            v = (c & 1) ? static_cast<uint16_t>(v >> 4) : static_cast<uint16_t>(v & 0xFFF);
            return v >= 0xFF8 ? 0xFFFFFFFF : v;
        }
        if (bits_ == 16) { uint16_t v = rd16(fat + c * 2ULL); return v >= 0xFFF8 ? 0xFFFFFFFF : v; }
        uint32_t v = rd32(fat + c * 4ULL) & 0x0FFFFFFF;
        return v >= 0x0FFFFFF8 ? 0xFFFFFFFF : v;
    }

    uint64_t cluster_offset(uint32_t c) const {
        return (static_cast<uint64_t>(data_start_) + static_cast<uint64_t>(c - 2) * spc_) * bps_;
    }

    bool valid_cluster(uint32_t c) const { return c >= 2 && c < clusters_ + 2; }

    // Le uma cadeia de clusters (ate max_bytes, limitado a size_ e OmniFS::MAX_FILE_BYTES) para o KHeap.
    uint8_t* read_chain(uint32_t first, uint64_t max_bytes, uint64_t& got) const {
        got = 0;
        uint64_t hard_cap = kstd::min_u64(size_, OmniFS::MAX_FILE_BYTES);
        if (max_bytes > hard_cap) max_bytes = hard_cap;
        uint64_t csize = static_cast<uint64_t>(spc_) * bps_;
        if (csize == 0 || csize > hard_cap) return nullptr;
        uint64_t cap = kstd::min_u64(max_bytes ? max_bytes : csize * 4, kstd::min_u64(hard_cap, csize * 4));
        if (cap < csize) cap = csize;
        uint8_t* buf = static_cast<uint8_t*>(kmalloc(cap + 1));
        if (!buf) return nullptr;
        uint32_t c = first;
        uint32_t guard = 0;
        while (valid_cluster(c) && guard++ < clusters_) {
            uint64_t off = cluster_offset(c);
            if (off > size_ || csize > size_ - off) break;
            uint64_t take = csize;
            uint64_t lim = max_bytes ? max_bytes : hard_cap;
            if (got + take > lim) take = lim - got;
            if (take == 0) break;
            if (got + take > cap) {
                uint64_t ncap = cap * 2;
                if (ncap < got + take) ncap = got + take;
                if (ncap > lim) ncap = lim;
                uint8_t* nb = static_cast<uint8_t*>(g_kheap.realloc(buf, ncap + 1));
                if (!nb) break;
                buf = nb;
                cap = ncap;
            }
            memcpy(buf + got, img_ + off, take);
            got += take;
            if (got >= lim) break;
            c = next_cluster(c);
        }
        return buf;
    }

    static constexpr uint32_t MAX_DIRS = 16384;
    static constexpr uint32_t VISIT_BUCKETS = 32768; // potencia de 2 >= 2 * MAX_DIRS

    static bool mark_visited_global(uint32_t* visited, uint32_t cluster) {
        if (!visited || cluster < 2) return true;
        uint32_t mask = VISIT_BUCKETS - 1;
        uint32_t h = (cluster * 2654435761u) & mask;
        for (uint32_t step = 0; step < VISIT_BUCKETS; ++step) {
            uint32_t slot = visited[(h + step) & mask];
            if (slot == cluster) return false; // ja visitado por outro pai (DAG)
            if (slot == 0) { visited[(h + step) & mask] = cluster; return true; }
        }
        return false;
    }

    void walk(OmniFS& fs, int dest, uint32_t cluster, int depth, uint32_t* seen, uint32_t* visited, MountResult& r) {
        if (depth > 32) { r.truncated = true; return; }
        if (r.dirs >= MAX_DIRS) { r.truncated = true; return; }
        if (cluster != 0) {
            for (int i = 0; i < depth; ++i) if (seen[i] == cluster) return; // impede ciclo de ancestrais
            if (!mark_visited_global(visited, cluster)) return;             // impede grafo DAG exponencial
            seen[depth] = cluster;
        }
        uint8_t* dir = nullptr;
        uint64_t len = 0;
        if (cluster == 0) { // raiz fixa FAT12/16
            uint64_t off = static_cast<uint64_t>(root_start_) * bps_;
            len = static_cast<uint64_t>(root_entries_) * 32;
            if (off > size_ || len > size_ - off) return;
            dir = static_cast<uint8_t*>(kmalloc(len + 1));
            if (!dir) return;
            memcpy(dir, img_ + off, len);
        } else {
            dir = read_chain(cluster, kstd::min_u64(size_, 2ULL << 20), len);
            if (!dir) return;
        }
        uint16_t lfn[260];
        int lfn_len = 0;
        bool lfn_valid = false;
        for (uint64_t o = 0; o + 32 <= len; o += 32) {
            const uint8_t* e = dir + o;
            if (e[0] == 0x00) break;
            if (e[0] == 0xE5) { lfn_valid = false; continue; }
            uint8_t attr = e[11];
            if (attr == 0x0F) { // entrada de nome longo
                int seq = e[0] & 0x1F;
                if (seq < 1 || seq > 20) { lfn_valid = false; continue; }
                if (e[0] & 0x40) { lfn_len = seq * 13; if (lfn_len > 255) lfn_len = 255; memset(lfn, 0, sizeof(lfn)); lfn_valid = true; }
                static constexpr int POS[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
                for (int k = 0; k < 13; ++k) {
                    int idx = (seq - 1) * 13 + k;
                    if (idx >= 0 && idx < 255) lfn[idx] = static_cast<uint16_t>(e[POS[k]] | (e[POS[k] + 1] << 8));
                }
                continue;
            }
            if (attr & 0x08) { lfn_valid = false; continue; } // rotulo de volume
            char name[256];
            if (lfn_valid) {
                int n = 0;
                for (int k = 0; k < lfn_len && lfn[k] && lfn[k] != 0xFFFF && n < 250; ++k)
                    n += kstd::utf8_encode(lfn[k], name + n);
                name[n] = 0;
            } else {
                char base[9], ext[4];
                memcpy(base, e, 8); base[8] = 0; trim(base);
                memcpy(ext, e + 8, 3); ext[3] = 0; trim(ext);
                if (base[0] == 0x05) base[0] = static_cast<char>(0xE5);
                bool lower_base = e[12] & 0x08, lower_ext = e[12] & 0x10;
                for (char* p = base; *p; ++p) if (lower_base) *p = kstd::to_lower(*p);
                for (char* p = ext; *p; ++p) if (lower_ext) *p = kstd::to_lower(*p);
                kstd::strcpy_safe(name, base, sizeof(name));
                if (ext[0]) { kstd::strcat_safe(name, ".", sizeof(name)); kstd::strcat_safe(name, ext, sizeof(name)); }
            }
            lfn_valid = false;
            if (kstd::streq(name, ".") || kstd::streq(name, "..") || !name[0]) continue;
            uint32_t first = static_cast<uint32_t>(e[26] | (e[27] << 8)) | (static_cast<uint32_t>(e[20] | (e[21] << 8)) << 16);
            uint32_t fsize = static_cast<uint32_t>(e[28] | (e[29] << 8) | (e[30] << 16)) | (static_cast<uint32_t>(e[31]) << 24);
            if (attr & 0x10) {
                if (r.dirs >= MAX_DIRS) { r.truncated = true; ++r.skipped; continue; }
                int d = fs.find_child(dest, name);
                if (d < 0) d = fs.create(dest, name, true);
                if (d < 0 || !fs.node(d).is_dir) { ++r.skipped; continue; }
                ++r.dirs;
                if (valid_cluster(first)) walk(fs, d, first, depth + 1, seen, visited, r);
            } else {
                // Nunca importa silenciosamente uma copia parcial de arquivo > 48 MiB.
                if (static_cast<uint64_t>(fsize) > OmniFS::MAX_FILE_BYTES) {
                    ++r.skipped;
                    r.truncated = true;
                    r.error = "arquivo acima de 48 MiB ignorado";
                    continue;
                }
                if (r.bytes >= MAX_IMPORT_BYTES || static_cast<uint64_t>(fsize) > MAX_IMPORT_BYTES - r.bytes) {
                    ++r.skipped;
                    r.truncated = true;
                    r.error = "limite total de importacao excedido";
                    continue;
                }
                uint64_t got = 0;
                uint8_t* data = nullptr;
                if (fsize && valid_cluster(first)) data = read_chain(first, fsize, got);
                if (got > MAX_IMPORT_BYTES - r.bytes) {
                    kfree(data);
                    ++r.skipped;
                    r.truncated = true;
                    r.error = "limite total de importacao excedido";
                    continue;
                }
                int f = fs.find_child(dest, name);
                bool ok = false;
                if (f < 0) {
                    f = fs.create_bin(dest, name, false, data ? data : reinterpret_cast<const uint8_t*>(""), got);
                    ok = (f >= 0);
                } else {
                    ok = (fs.write_bin(f, data ? data : reinterpret_cast<const uint8_t*>(""), got, false) == FsError::OK);
                }
                kfree(data);
                if (ok) { ++r.files; r.bytes += got; }
                else ++r.skipped;
            }
        }
        kfree(dir);
    }

    const uint8_t* img_ = nullptr;
    uint64_t size_ = 0;
    uint32_t bps_ = 512, spc_ = 1, fat_start_ = 0, fat_size_ = 0, data_start_ = 0, root_start_ = 0;
    uint32_t root_entries_ = 0, root_dir_sectors_ = 0, clusters_ = 0, bits_ = 0, root_cluster_ = 0;
    char label_[12] = {0};
};

inline MountResult mount_image(OmniFS& fs, const uint8_t* img, uint64_t size, int dest) {
    MountResult r;
    Volume v;
    if (!v.open(img, size, r.error)) return r;
    kstd::strcpy_safe(r.label, v.label(), sizeof(r.label));
    v.import_into(fs, dest, r);
    r.ok = true;
    return r;
}
} // namespace fat

// Copia a tabela DiskEntry entregue pelo bootloader para /disco.
struct DiskImportResult { uint32_t files = 0, dirs = 0, skipped = 0; uint64_t bytes = 0; };

// true se `path` comeca com `pre` (sem libc)
inline bool prefixo_de(const char* path, const char* pre) { for (; *pre; ++path, ++pre) if (*path != *pre) return false; return true; }

inline DiskImportResult import_boot_disk(const BootInfo& bi, OmniFS& fs) {
    DiskImportResult r;
    int disco = fs.resolve("/disco", OmniFS::ROOT);
    const int usuarios = fs.resolve("/usuarios", OmniFS::ROOT);   // FS-02: giraos_disk/usuarios/* volta para /usuarios
    if (disco < 0 || !bi.disk_entries) return r;
    const auto* e = reinterpret_cast<const DiskEntry*>(bi.disk_entries);
    for (uint32_t i = 0; i < bi.disk_entry_count; ++i) {
        if (e[i].path[0] == '/' || e[i].path[0] == '\\') { ++r.skipped; continue; }
        if (kstd::streq(e[i].path, "usuarios")) continue;        // a pasta /usuarios ja existe na RAM
        const bool de_usuarios = prefixo_de(e[i].path, "usuarios/");
        const int base = de_usuarios ? usuarios : disco;
        if (base < 0) { ++r.skipped; continue; }
        char dir[240], leaf[64];
        kstd::strcpy_safe(dir, de_usuarios ? e[i].path + 9 : e[i].path, sizeof(dir));
        char* slash = nullptr;
        for (char* p = dir; *p; ++p) if (*p == '/') slash = p;
        int parent = base;
        if (slash) { *slash = 0; kstd::strcpy_safe(leaf, slash + 1, sizeof(leaf)); parent = fs.mkdirs_rel(base, dir); }
        else kstd::strcpy_safe(leaf, dir, sizeof(leaf));
        if (parent < 0 || !OmniFS::valid_name(leaf)) { ++r.skipped; continue; }
        if (e[i].is_dir) {
            if (fs.find_child(parent, leaf) < 0 && fs.add_node(parent, leaf, true, false, "") >= 0) ++r.dirs;
            continue;
        }
        if (e[i].truncated) { ++r.skipped; continue; }
        if (fs.find_child(parent, leaf) >= 0) { ++r.skipped; continue; }   // ja existe na RAM: nao cria duplicata
        int f = fs.add_node_bin(parent, leaf, false, false, reinterpret_cast<const void*>(e[i].data), e[i].size);
        if (f < 0) { ++r.skipped; continue; }
        ++r.files;
        r.bytes += e[i].size;
    }
    r.skipped += bi.disk_skipped;
    return r;
}

