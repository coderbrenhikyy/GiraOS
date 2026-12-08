#include "../arch/efi_fw.hpp"

extern "C" int printf(const char*, ...);

// Simulador de volume FAT em memoria (sem STL) com injecao de corte de energia em cada passo.
struct MockFatFs {
    struct Entry {
        bool used = false;
        char path[280]{};
        uint8_t data[256]{};
        size_t size = 0;
    };
    Entry files[16]{};
    int fail_on_op = -1;
    int op_count = 0;

    int find(const char* p) const {
        for (int i = 0; i < 16; ++i)
            if (files[i].used && kstd::strcmp(files[i].path, p) == 0) return i;
        return -1;
    }
    bool check_power() {
        ++op_count;
        return (fail_on_op >= 0 && op_count == fail_on_op);
    }
    bool exists(const char* p) const { return find(p) >= 0; }
    bool remove_file(const char* p) {
        if (check_power()) return false;
        int i = find(p);
        if (i >= 0) files[i].used = false;
        return true;
    }
    bool write_new_and_flush(const char* p, const void* data, size_t sz) {
        if (sz > 256) return false;
        int i = find(p);
        if (i < 0) {
            for (int k = 0; k < 16; ++k) if (!files[k].used) { i = k; break; }
        }
        if (i < 0) return false;
        if (check_power()) {
            // Queda no meio da escrita de .tmp: arquivo truncado/parcial
            files[i].used = true;
            kstd::strcpy_safe(files[i].path, p, sizeof(files[i].path));
            files[i].size = sz / 2;
            memcpy(files[i].data, data, sz / 2);
            return false;
        }
        files[i].used = true;
        kstd::strcpy_safe(files[i].path, p, sizeof(files[i].path));
        files[i].size = sz;
        memcpy(files[i].data, data, sz);
        return true;
    }
    bool rename_file(const char* a, const char* b) {
        if (check_power()) return false;
        int ia = find(a);
        if (ia < 0) return false;
        int ib = find(b);
        if (ib >= 0 && ib != ia) files[ib].used = false;
        kstd::strcpy_safe(files[ia].path, b, sizeof(files[ia].path));
        return true;
    }
};

int main() {
    // (a) Caminhos proibidos: traversal, deny-list case-insensitive, chars invalidos, nomes DOS
    const char* bad_paths[] = {
        "../x", "a/../b", "/EFI/BOOT/BOOTX64.EFI", "\\EFI\\BOOT\\BOOTX64.EFI",
        "EFI/BOOT/BOOTX64.EFI", "efi/boot/bootx64.efi", "EfI/Boot/BootAA64.efi",
        "giraos.cfg", "GIRAOS.CFG", "sub/giraos.cfg", "malware.efi", "sub/BOOT.EFI",
        "a:b", "a*b", "a?b", "a\"b", "a<b", "a>b", "a|b", "CON", "nul.txt", "COM1", "LPT9"
    };
    for (const char* p : bad_paths) {
        bool allowed = fw::is_safe_boot_relpath(p) && !fw::is_reserved_boot_path(p);
        if (allowed) {
            printf("FAIL: caminho proibido aceito: %s\n", p);
            return 1;
        }
    }
    const char* good_paths[] = { "giraos_disk/notas.txt", "dados/config.json", "docs/relatorio.md" };
    for (const char* p : good_paths) {
        if (!fw::is_safe_boot_relpath(p) || fw::is_reserved_boot_path(p)) {
            printf("FAIL: caminho valido rejeitado: %s\n", p);
            return 1;
        }
    }

    // (b) Corte de energia simulado em CADA passo da escrita atomica (ops 1..6)
    const char* v_old = "CONTEUDO_ANTIGO_INTEGRO_V1";
    const char* v_new = "CONTEUDO_NOVO_INTEGRO_V2_ATUALIZADO";
    size_t old_len = kstd::strlen(v_old);
    size_t new_len = kstd::strlen(v_new);
    for (int cut = 1; cut <= 6; ++cut) {
        MockFatFs fs{};
        fs.write_new_and_flush("giraos_disk/dados.txt", v_old, old_len);
        fs.op_count = 0;
        fs.fail_on_op = cut;
        (void)fw::atomic_io::write_atomic(fs, "giraos_disk/dados.txt", v_new, new_len);
        fs.fail_on_op = -1;
        fw::atomic_io::recover_orphans(fs, "giraos_disk/dados.txt");
        int idx = fs.find("giraos_disk/dados.txt");
        if (idx < 0) {
            printf("FAIL: corte no passo %d deixou arquivo ausente!\n", cut);
            return 1;
        }
        bool is_old = (fs.files[idx].size == old_len && memcmp(fs.files[idx].data, v_old, old_len) == 0);
        bool is_new = (fs.files[idx].size == new_len && memcmp(fs.files[idx].data, v_new, new_len) == 0);
        if (!is_old && !is_new) {
            printf("FAIL: corte no passo %d corrompeu arquivo!\n", cut);
            return 1;
        }
    }
    {
        MockFatFs fs{};
        fs.write_new_and_flush("giraos_disk/dados.txt", v_old, old_len);
        if (!fw::atomic_io::write_atomic(fs, "giraos_disk/dados.txt", v_new, new_len)) {
            printf("FAIL: escrita atomica normal falhou\n");
            return 1;
        }
        int idx = fs.find("giraos_disk/dados.txt");
        if (idx < 0 || fs.files[idx].size != new_len || memcmp(fs.files[idx].data, v_new, new_len) != 0) {
            printf("FAIL: conteudo final incorreto\n");
            return 1;
        }
    }

    // (c) Dois nomes com emojis distintos (U+1F600 vs U+1F601) NAO colidem em UTF-16!
    uint16_t u1[64]{}, u2[64]{};
    const char* e1 = "notas/\xF0\x9F\x98\x80.txt";
    const char* e2 = "notas/\xF0\x9F\x98\x81.txt";
    if (!fw::utf8_to_utf16_path(e1, u1, 64) || !fw::utf8_to_utf16_path(e2, u2, 64)) {
        printf("FAIL: utf8_to_utf16_path rejeitou emoji valido\n");
        return 1;
    }
    bool same = true;
    for (int i = 0; i < 64; ++i) {
        if (u1[i] != u2[i]) { same = false; break; }
        if (u1[i] == 0 && u2[i] == 0) break;
    }
    if (same) {
        printf("FAIL: colisao UTF-16 entre dois emojis distintos!\n");
        return 1;
    }
    if (u1[6] != 0xD83D || u1[7] != 0xDE00) {
        printf("FAIL: par substituto incorreto: %04X %04X\n", u1[6], u1[7]);
        return 1;
    }

    printf("PASS: T-07 efi_fw security/atomic/surrogates ok (23 bad paths rejected, 6/6 power-cut intact, emoji UTF-16 distinct)\n");
    return 0;
}
