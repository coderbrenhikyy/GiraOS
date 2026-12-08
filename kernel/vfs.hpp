#pragma once
#include "../include/boot_info.hpp"
#include "heap.hpp"

// OmniFS 1.0 — sistema de arquivos hierarquico dinamico em RAM.
//  * nos ilimitados (blocos de 256 nos alocados sob demanda no KHeap; os
//    enderecos nunca mudam, entao referencias a nos continuam validas);
//  * conteudo binario de qualquer tamanho (limitado apenas pela RAM);
//  * caminhos absolutos/relativos, mkdir/rmdir, escrita/anexo, renomear,
//    listagem ordenada (pastas primeiro) e protecao contra ciclos.
struct OmniNode {
    bool     used;
    bool     is_dir;
    bool     system_protected;
    int32_t  parent_idx;
    int32_t  first_child;
    int32_t  next_sibling;
    int32_t  prev_sibling;
    char     name[64];
    char*    content;       // sempre terminado em NUL (texto pode ser lido como C string)
    uint64_t size_bytes;
    uint64_t cap;           // 0 = buffer vazio estatico (nao alocado)
    uint64_t mtime;
    bool     backed_by_disk; // v1.8: leitura sob demanda no disco (sem limite de 48 MiB em RAM)
    char     disk_path[128]; // caminho relativo no volume FAT32/bloco
};

enum class FsError : int8_t {
    OK = 0, NOT_FOUND = -1, EXISTS = -2, FULL = -3, INVALID_NAME = -4,
    NOT_DIR = -5, IS_DIR = -6, PROTECTED = -7, NOT_EMPTY = -8, TOO_LARGE = -9
};

inline const char* fs_error_str(FsError e) {
    switch (e) {
        case FsError::OK:           return "ok";
        case FsError::NOT_FOUND:    return "nao encontrado";
        case FsError::EXISTS:       return "ja existe";
        case FsError::FULL:         return "memoria insuficiente";
        case FsError::INVALID_NAME: return "nome invalido";
        case FsError::NOT_DIR:      return "nao e uma pasta";
        case FsError::IS_DIR:       return "e uma pasta";
        case FsError::PROTECTED:    return "protegido pelo sistema";
        case FsError::NOT_EMPTY:    return "pasta nao esta vazia";
        case FsError::TOO_LARGE:    return "arquivo grande demais";
    }
    return "erro";
}

class OmniFS {
public:
    static constexpr int ROOT = 0;
    static constexpr size_t CHUNK = 256;
    static constexpr size_t MAX_NODES = 65536;
    static constexpr uint64_t MAX_FILE_BYTES = 48ULL << 20;       // limite em RAM: 48 MiB
    static constexpr uint64_t MAX_DISK_FILE_BYTES = 0xFFFFFFFFULL; // limite sob demanda em disco (FAT32: 4 GiB - 1)

    using DiskReadRangeFn = bool (*)(void* ctx, const char* path, uint64_t offset, void* out_buf, size_t len, size_t& out_read);
    using DiskWriteFileFn = bool (*)(void* ctx, const char* path, const void* data, size_t len);
    void mount_disk_backend(void* ctx, DiskReadRangeFn rd, DiskWriteFileFn wr = nullptr) {
        disk_ctx_ = ctx; disk_rd_ = rd; disk_wr_ = wr;
    }
    bool has_disk_backend() const { return disk_ctx_ != nullptr && disk_rd_ != nullptr; }

    // Registra arquivo grande sob demanda (zero copia para RAM; suporta > 48 MiB ate 4 GiB).
    int register_disk_file(int parent, const char* name, const char* disk_rel_path, uint64_t file_size) {
        if (!is_valid(parent) || !at(parent).is_dir || !valid_name(name) || !disk_rel_path) return -1;
        if (file_size > MAX_DISK_FILE_BYTES) return -1;
        int existing = find_child(parent, name);
        if (existing >= 0) {
            OmniNode& en = at(existing);
            if (!en.backed_by_disk) used_bytes_ -= en.size_bytes;
            if (en.cap) { kfree(en.content); en.content = empty_buf(); en.cap = 0; }
            en.backed_by_disk = true;
            kstd::strcpy_safe(en.disk_path, disk_rel_path, sizeof(en.disk_path));
            en.size_bytes = file_size;
            en.mtime = now_;
            ++version_;
            return existing;
        }
        int id = add_node_bin(parent, name, false, false, "", 0);
        if (id < 0) return -1;
        OmniNode& n = at(id);
        n.backed_by_disk = true;
        kstd::strcpy_safe(n.disk_path, disk_rel_path, sizeof(n.disk_path));
        n.size_bytes = file_size;
        return id;
    }

    // Leitura por janela (streaming): atende arquivos em RAM e arquivos > 48 MiB em disco.
    bool read_stream(int idx, uint64_t offset, void* dst, size_t len, size_t& out_read) const {
        out_read = 0;
        if (!is_valid(idx) || !dst || at(idx).is_dir) return false;
        const OmniNode& n = at(idx);
        if (offset >= n.size_bytes) return true;
        if (n.backed_by_disk) {
            return disk_rd_ ? disk_rd_(disk_ctx_, n.disk_path, offset, dst, len, out_read) : false;
        }
        uint64_t avail = n.size_bytes - offset;
        size_t take = (len < avail) ? len : static_cast<size_t>(avail);
        if (take > 0) memcpy(dst, n.content + offset, take);
        out_read = take;
        return true;
    }

    void init(const BootInfo& info, const char* arch_str, const char* bus_str) {
        reset();
        now_ = 0;
        int root = add_node(-1, "/", true, true, "");
        int sys  = add_node(root, "sistema", true, true, "");
        int nuc  = add_node(sys, "nucleo", true, true, "");
        int dev  = add_node(root, "dispositivos", true, true, "");
        int usr  = add_node(root, "usuarios", true, true, "");
        int adm  = add_node(usr, "admin", true, false, "");
        add_node(root, "tmp", true, false, "");
        add_node(root, "disco", true, true, "");
        add_node(root, "apps", true, false, "");

        kbuf hw;
        hw.append("Arquitetura: "); hw.append(arch_str);
        hw.append("\nCPU: "); hw.append(info.cpu_vendor);
        hw.append("\nFirmware: "); hw.append(info.firmware_vendor);
        hw.append("\nBarramento: "); hw.append(bus_str);
        hw.append("\nRAM livre/total: "); hw.append_u64(info.usable_ram_bytes >> 20);
        hw.append("/"); hw.append_u64(info.total_ram_bytes >> 20);
        hw.append(" MB\nVídeo GOP: "); hw.append_u64(info.fb.width); hw.append("x"); hw.append_u64(info.fb.height);
        hw.append(info.fb.pixel_order == PixelOrder::RGBX ? " RGBX" : " BGRX");
        add_node(nuc, "hardware.inf", false, true, hw.c_str());
        hw.release();
        add_node(nuc, "giraos.bin", false, true, "Imagem PE32+ bare-metal " GIRAOS_NOME " (x86_64 / ARM64)");
        add_node(sys, "boot.log", false, true,
                 info.boot_mode == BootMode::FIRMWARE
                     ? "[OK] Modo firmware: Boot Services do UEFI mantidos\n[OK] Volume de boot importado em /disco\n[OK] KHeap dinamico\n"
                       "[OK] Compositor com present por linhas alteradas\n[OK] OmniFS dinamico montado\n[OK] GiraShell pronto"
                     : "[OK] UEFI ExitBootServices\n[OK] Volume de boot importado em /disco\n[OK] KHeap dinamico\n"
                       "[OK] Compositor com present por linhas alteradas\n[OK] OmniFS dinamico montado\n[OK] GiraShell pronto");
        add_node(dev, "framebuffer0", false, true, info.fb.base_addr == 0 && info.fb.blt_gop
                     ? "GOP so com Blt (sem framebuffer linear, ex.: virtio-gpu): imagem copiada por GOP.Blt"
                     : "Framebuffer linear GOP (32 bits por pixel)");
        add_node(dev, "uart0", false, true, bus_str);
        add_node(adm, "boas_vindas.txt", false, false,
                 "Bem-vindo ao " GIRAOS_NOME "!\nSistema operacional construído do zero.\n"
                 "F1 ajuda, F4 terminal, F6 GiraStudio, F7 GiraAudio. Arquivos do pendrive ficam em /disco.");
        add_node(adm, "LEIA-ME.md", false, false,
                 "# " GIRAOS_NOME "\n\n## Novidades\n- **GiraStudio IDE** com perfis de fluxo\n- **GiraForge**: Python, JavaScript, shell e C nativo\n"
                 "- **GiraAudio**: WAV, FLAC, MP3 e Ogg Vorbis\n- **GiraCompat**: ELF, PE, Mach-O e DEX\n\n## Atalhos\n1. `F6` abre a IDE\n2. `F7` abre o player\n\n```\ngira run projeto/\n```\n");
    }

    void set_time(uint64_t now) { now_ = now; }

    // ---------- operacoes basicas ----------
    int add_node(int32_t parent, const char* name, bool is_dir, bool sys_prot, const char* content) {
        return add_node_bin(parent, name, is_dir, sys_prot, content, kstd::strlen(content));
    }

    int add_node_bin(int32_t parent, const char* name, bool is_dir, bool sys_prot, const void* data, size_t len) {
        int idx = alloc_index();
        if (idx < 0) return -1;
        OmniNode& n = at(idx);
        memset(&n, 0, sizeof(n));
        n.used = true;
        n.is_dir = is_dir;
        n.system_protected = sys_prot;
        n.parent_idx = parent;
        n.first_child = -1;
        n.next_sibling = -1;
        n.prev_sibling = -1;
        kstd::strcpy_safe(n.name, name, sizeof(n.name));
        n.content = empty_buf();
        n.mtime = now_;
        if (!is_dir && len > 0 && !set_content(n, data, len, false)) { n.used = false; return -1; }
        if (parent >= 0 && parent != idx && is_valid(parent)) {
            OmniNode& p = at(parent);
            int32_t old_first = p.first_child;
            n.next_sibling = old_first;
            n.prev_sibling = -1;
            if (old_first >= 0) at(old_first).prev_sibling = idx;
            p.first_child = idx;
        }
        ++used_count_;
        ++version_;
        return idx;
    }

    static bool valid_name(const char* name) {
        size_t len = kstd::strlen(name);
        if (len == 0 || len >= 64) return false;
        if (kstd::streq(name, ".") || kstd::streq(name, "..")) return false;
        for (size_t i = 0; i < len; ++i) {
            char c = name[i];
            if (c == '/' || c == '\\' || static_cast<uint8_t>(c) < 0x20) return false;
        }
        return true;
    }

    int find_child(int parent, const char* name) const {
        if (!is_valid(parent) || !name) return -1;
        for (int cur = at(parent).first_child; cur >= 0; ) {
            const OmniNode& n = at(cur);
            if (n.used && kstd::streq(n.name, name)) return cur;
            cur = n.next_sibling;
        }
        return -1;
    }

    int create(int parent, const char* name, bool is_dir, const char* content = "") {
        return create_bin(parent, name, is_dir, content, kstd::strlen(content));
    }

    int create_bin(int parent, const char* name, bool is_dir, const void* data, size_t len) {
        if (!is_valid(parent) || !at(parent).is_dir) return static_cast<int>(FsError::NOT_DIR);
        if (!valid_name(name)) return static_cast<int>(FsError::INVALID_NAME);
        if (find_child(parent, name) >= 0) return static_cast<int>(FsError::EXISTS);
        if (!is_dir && len > MAX_FILE_BYTES) return static_cast<int>(FsError::TOO_LARGE);
        int id = add_node_bin(parent, name, is_dir, false, data, len);
        return id >= 0 ? id : static_cast<int>(FsError::FULL);
    }

    // Cria (se preciso) todas as pastas de um caminho (absoluto ou relativo a `base`);
    // valida cada segmento com valid_name() (rejeita `..`, caracteres de controle, etc.).
    int mkdirs(int base, const char* path) {
        if (!path) return -1;
        int cur = path[0] == '/' ? ROOT : base;
        if (!is_valid(cur) || !at(cur).is_dir) return -1;
        char part[64];
        const char* p = path;
        while (*p) {
            while (*p == '/') ++p;
            if (!*p) break;
            size_t len = 0;
            while (p[len] && p[len] != '/') ++len;
            if (len >= sizeof(part)) return -1;
            memcpy(part, p, len);
            part[len] = '\0';
            p += len;
            if (kstd::streq(part, ".")) continue;
            if (!valid_name(part)) return -1;
            int nx = find_child(cur, part);
            if (nx < 0) nx = add_node(cur, part, true, false, "");
            if (nx < 0 || !at(nx).is_dir) return -1;
            cur = nx;
        }
        return cur;
    }

    // Versao estritamente relativa (para extracao de arquivos compactados): nunca escapa
    // de `base`, rejeita barra inicial, barra invertida, `..` e nomes invalidos.
    int mkdirs_rel(int base, const char* path) {
        if (!path || !is_valid(base) || !at(base).is_dir) return -1;
        if (path[0] == '/' || path[0] == '\\') return -1;
        int cur = base;
        char part[64];
        const char* p = path;
        while (*p) {
            while (*p == '/') ++p;
            if (!*p) break;
            size_t len = 0;
            while (p[len] && p[len] != '/') ++len;
            if (len >= sizeof(part)) return -1;
            memcpy(part, p, len);
            part[len] = '\0';
            p += len;
            if (!valid_name(part)) return -1;
            int nx = find_child(cur, part);
            if (nx < 0) nx = add_node(cur, part, true, false, "");
            if (nx < 0 || !at(nx).is_dir) return -1;
            cur = nx;
        }
        return cur;
    }

    FsError write(int idx, const char* text, bool append) { return write_bin(idx, text, kstd::strlen(text), append); }

    FsError write_bin(int idx, const void* data, size_t len, bool append) {
        if (!is_valid(idx)) return FsError::NOT_FOUND;
        OmniNode& n = at(idx);
        if (n.is_dir) return FsError::IS_DIR;
        if (n.system_protected) return FsError::PROTECTED;
        if (n.backed_by_disk && append) return FsError::PROTECTED;
        if (len > MAX_FILE_BYTES) return FsError::TOO_LARGE;
        uint64_t total = (append ? n.size_bytes : 0) + len;
        if (total > MAX_FILE_BYTES) return FsError::TOO_LARGE;
        if (!set_content(n, data, len, append)) return FsError::FULL;
        n.mtime = now_;
        ++version_;
        return FsError::OK;
    }

    // Escrita interna que ignora a protecao (importacao do volume de boot, extracao).
    FsError write_system(int idx, const void* data, size_t len) {
        if (!is_valid(idx) || at(idx).is_dir) return FsError::NOT_FOUND;
        if (!set_content(at(idx), data, len, false)) return FsError::FULL;
        ++version_;
        return FsError::OK;
    }

    FsError remove(int idx) {
        if (!is_valid(idx) || idx == ROOT) return FsError::NOT_FOUND;
        OmniNode& n = at(idx);
        if (n.system_protected) return FsError::PROTECTED;
        if (n.is_dir && n.first_child >= 0) return FsError::NOT_EMPTY;
        if (n.parent_idx >= 0 && is_valid(n.parent_idx)) {
            if (n.prev_sibling >= 0) at(n.prev_sibling).next_sibling = n.next_sibling;
            else at(n.parent_idx).first_child = n.next_sibling;
            if (n.next_sibling >= 0) at(n.next_sibling).prev_sibling = n.prev_sibling;
        }
        if (!n.backed_by_disk) used_bytes_ -= n.size_bytes;
        if (n.cap) kfree(n.content);
        n.content = empty_buf();
        n.size_bytes = 0;
        n.cap = 0;
        n.backed_by_disk = false;
        n.disk_path[0] = '\0';
        n.first_child = n.next_sibling = n.prev_sibling = -1;
        n.used = false;
        --used_count_;
        ++version_;
        if (static_cast<size_t>(idx) < free_hint_) free_hint_ = static_cast<size_t>(idx);
        return FsError::OK;
    }

    // Remove iterativamente em pos-ordem (pastas nao protegidas, anti-stack-overflow).
    FsError remove_tree(int idx) {
        if (!is_valid(idx) || idx == ROOT) return FsError::NOT_FOUND;
        if (at(idx).system_protected) return FsError::PROTECTED;
        if (!at(idx).is_dir) return remove(idx);
        kvec<int> stack;
        if (!stack.push(idx)) return FsError::FULL;
        FsError err = FsError::OK;
        while (!stack.empty()) {
            int cur = stack.back();
            if (!is_valid(cur)) { --stack.size; continue; }
            const OmniNode& n = at(cur);
            if (n.system_protected) { err = FsError::PROTECTED; break; }
            if (n.is_dir && n.first_child >= 0) {
                if (stack.size >= MAX_NODES || !stack.push(n.first_child)) { err = FsError::FULL; break; }
            } else {
                --stack.size;
                err = remove(cur);
                if (err != FsError::OK) break;
            }
        }
        stack.release();
        return err;
    }

    FsError rename(int idx, const char* new_name) {
        if (!is_valid(idx) || idx == ROOT) return FsError::NOT_FOUND;
        if (at(idx).system_protected) return FsError::PROTECTED;
        if (!valid_name(new_name)) return FsError::INVALID_NAME;
        int other = find_child(at(idx).parent_idx, new_name);
        if (other >= 0 && other != idx) return FsError::EXISTS;
        kstd::strcpy_safe(at(idx).name, new_name, sizeof(at(idx).name));
        at(idx).mtime = now_;
        ++version_;
        return FsError::OK;
    }

    int resolve(const char* path, int cwd) const {
        if (!path || !*path) return cwd;
        int cur = (path[0] == '/') ? ROOT : cwd;
        char part[64];
        const char* p = path;
        while (*p) {
            while (*p == '/') ++p;
            if (!*p) break;
            size_t len = 0;
            while (p[len] && p[len] != '/') ++len;
            if (len >= sizeof(part)) return -1;
            memcpy(part, p, len);
            part[len] = '\0';
            p += len;
            if (kstd::streq(part, ".")) continue;
            if (kstd::streq(part, "..")) { cur = parent_of(cur); continue; }
            if (!is_valid(cur) || !at(cur).is_dir) return -1;
            cur = find_child(cur, part);
            if (cur < 0) return -1;
        }
        return cur;
    }

    int resolve_parent(const char* path, int cwd, char* leaf, size_t leaf_len) const {
        size_t len = kstd::strlen(path);
        while (len > 1 && path[len - 1] == '/') --len;
        size_t slash = len;
        while (slash > 0 && path[slash - 1] != '/') --slash;
        size_t leaf_n = len - slash;
        if (leaf_n == 0 || leaf_n >= leaf_len) { if (leaf_len) leaf[0] = '\0'; return -1; }
        memcpy(leaf, path + slash, leaf_n);
        leaf[leaf_n] = '\0';
        if (slash == 0) return cwd;
        char dir[512];
        size_t dlen = (slash == 1) ? 1 : slash - 1;
        if (dlen >= sizeof(dir)) return -1;
        memcpy(dir, path, dlen);
        dir[dlen] = '\0';
        int d = resolve(dir, cwd);
        return (is_valid(d) && at(d).is_dir) ? d : -1;
    }

    // ---------- consultas ----------
    bool is_valid(int idx) const { return idx >= 0 && static_cast<size_t>(idx) < count_ && at(idx).used; }

    const OmniNode& node(int idx) const {
        static const OmniNode EMPTY{false, false, false, -1, -1, -1, -1, {0}, const_cast<char*>(""), 0, 0, 0, false, {0}};
        return is_valid(idx) ? at(idx) : EMPTY;
    }

    int parent_of(int idx) const {
        if (!is_valid(idx) || idx == ROOT) return ROOT;
        int p = at(idx).parent_idx;
        return is_valid(p) ? p : ROOT;
    }

    size_t child_count(int parent) const {
        if (!is_valid(parent)) return 0;
        size_t c = 0;
        for (int cur = at(parent).first_child; cur >= 0; cur = at(cur).next_sibling) {
            if (at(cur).used) ++c;
        }
        return c;
    }

    // Lista ordenada: pastas primeiro, depois ordem alfabetica (sem limite).
    void children_of(int parent, kvec<int>& out) const {
        out.clear();
        if (!is_valid(parent)) return;
        for (int cur = at(parent).first_child; cur >= 0; cur = at(cur).next_sibling) {
            if (at(cur).used) out.push(cur);
        }
        for (size_t i = 1; i < out.size; ++i) {
            int v = out[i];
            size_t j = i;
            while (j > 0 && before(v, out[j - 1])) { out[j] = out[j - 1]; --j; }
            out[j] = v;
        }
    }

    void build_path(int idx, char* out, size_t max_len) const {
        if (!is_valid(idx) || idx == ROOT) { kstd::strcpy_safe(out, "/", max_len); return; }
        int stack[64];
        int depth = 0;
        int cur = idx;
        while (cur > 0 && depth < 64) {
            for (int k = 0; k < depth; ++k) if (stack[k] == cur) { cur = -1; break; } // ciclo
            if (cur < 0 || !is_valid(cur)) break;
            stack[depth++] = cur;
            cur = at(cur).parent_idx;
        }
        out[0] = '\0';
        for (int i = depth - 1; i >= 0; --i) {
            kstd::strcat_safe(out, "/", max_len);
            kstd::strcat_safe(out, at(stack[i]).name, max_len);
        }
    }

    size_t used_nodes() const { return used_count_; }
    size_t node_capacity() const { return count_; }
    uint64_t used_bytes() const { return used_bytes_; }
    uint32_t version() const { return version_; }

    struct StressResult { bool ok = false; bool skipped = false; uint32_t ops = 0; };

    // Cria/escreve/verifica/renomeia/remove em /tmp, inclusive um arquivo de 1 MiB.
    StressResult run_stress_test() {
        StressResult r;
        size_t before_n = used_nodes();
        int tmp = resolve("/tmp", ROOT);
        if (tmp < 0) tmp = ROOT;
        int dir = create(tmp, ".stress", true);
        if (dir < 0) { r.skipped = true; return r; }
        static constexpr char PAYLOAD[] = "PAYLOAD_VERIFICACAO_OMNIFS_V041";
        for (int i = 0; i < 16; ++i) {
            int f = create(dir, "s.dat", false);
            if (f < 0) { remove_tree(dir); return r; }
            if (write(f, PAYLOAD, false) != FsError::OK || write(f, "+", true) != FsError::OK) { remove_tree(dir); return r; }
            if (memcmp(at(f).content, PAYLOAD, sizeof(PAYLOAD) - 1) != 0 || at(f).size_bytes != sizeof(PAYLOAD)) { remove_tree(dir); return r; }
            if (rename(f, "t.dat") != FsError::OK || resolve("/tmp/.stress/t.dat", ROOT) != f) { remove_tree(dir); return r; }
            if (remove(dir) != FsError::NOT_EMPTY) { remove_tree(dir); return r; }
            if (remove(f) != FsError::OK) { remove_tree(dir); return r; }
            r.ops += 7;
        }
        // Arquivo grande (1 MiB) com padrao verificavel.
        int big = create(dir, "grande.bin", false);
        uint8_t* blk = static_cast<uint8_t*>(kmalloc(1 << 20));
        if (big >= 0 && blk) {
            for (size_t i = 0; i < (1u << 20); ++i) blk[i] = static_cast<uint8_t>(i * 31 + 7);
            bool ok = write_bin(big, blk, 1 << 20, false) == FsError::OK && at(big).size_bytes == (1u << 20) &&
                      memcmp(at(big).content, blk, 1 << 20) == 0;
            r.ops += 2;
            kfree(blk);
            if (!ok) { remove_tree(dir); return r; }
        } else { kfree(blk); remove_tree(dir); r.skipped = true; return r; }
        if (remove_tree(dir) != FsError::OK) return r;
        r.ok = (used_nodes() == before_n);
        return r;
    }

private:
    static char* empty_buf() { static char e[1] = {0}; e[0] = 0; return e; }

    OmniNode& at(int idx) { return chunks_[static_cast<size_t>(idx) / CHUNK][static_cast<size_t>(idx) % CHUNK]; }
    const OmniNode& at(int idx) const { return chunks_[static_cast<size_t>(idx) / CHUNK][static_cast<size_t>(idx) % CHUNK]; }

    int alloc_index() {
        for (size_t i = free_hint_; i < count_; ++i) {
            if (!at(static_cast<int>(i)).used) { free_hint_ = i + 1; return static_cast<int>(i); }
        }
        if (count_ >= MAX_NODES) return -1;
        if (count_ % CHUNK == 0) {
            auto* c = static_cast<OmniNode*>(kmalloc(sizeof(OmniNode) * CHUNK));
            if (!c || !chunks_.push(c)) { if (c) kfree(c); return -1; }
        }
        free_hint_ = count_ + 1;
        return static_cast<int>(count_++);
    }

    bool set_content(OmniNode& n, const void* data, size_t len, bool append) {
        if (n.backed_by_disk && append) return false;
        uint64_t old_sz = n.backed_by_disk ? 0 : n.size_bytes;
        uint64_t base = append ? old_sz : 0;
        if (static_cast<uint64_t>(len) > (1ULL << 30) || base > (1ULL << 30)) return false;
        uint64_t total = base + static_cast<uint64_t>(len);
        if (total + 1 > n.cap) {
            uint64_t nc = n.cap ? n.cap : 32;
            while (nc < total + 1) {
                if (nc > (1ULL << 30)) { nc = total + 1; break; }
                nc *= 2;
            }
            char* nb = static_cast<char*>(kmalloc(static_cast<size_t>(nc)));
            if (!nb) return false;
            if (base) memcpy(nb, n.content, static_cast<size_t>(base));
            if (n.cap) kfree(n.content);
            n.content = nb;
            n.cap = nc;
        }
        if (len) memmove(n.content + base, data, len);
        n.content[total] = '\0';
        n.size_bytes = total;
        n.backed_by_disk = false;
        n.disk_path[0] = '\0';
        used_bytes_ = used_bytes_ - old_sz + total;
        return true;
    }

    void reset() {
        for (size_t i = 0; i < count_; ++i) if (at(static_cast<int>(i)).cap) kfree(at(static_cast<int>(i)).content);
        for (size_t i = 0; i < chunks_.size; ++i) kfree(chunks_[i]);
        chunks_.release();
        count_ = used_count_ = free_hint_ = 0;
        used_bytes_ = 0;
        ++version_;
    }

    bool before(int a, int b) const {
        if (at(a).is_dir != at(b).is_dir) return at(a).is_dir;
        return kstd::strcasecmp(at(a).name, at(b).name) < 0;
    }

    kvec<OmniNode*> chunks_{};
    size_t   count_ = 0, used_count_ = 0, free_hint_ = 0;
    uint64_t used_bytes_ = 0;
    uint32_t version_ = 0;
    uint64_t now_ = 0;
    void* disk_ctx_ = nullptr;
    DiskReadRangeFn disk_rd_ = nullptr;
    DiskWriteFileFn disk_wr_ = nullptr;
};

