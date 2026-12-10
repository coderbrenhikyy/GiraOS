#pragma once
// [v2.6] Instalacao "ao lado do Windows" (dual boot) — sem apagar nada que ja existe.
//
// O que este modulo faz, na ordem, e por que e seguro:
//  1. Le a GPT primaria (CRC do cabecalho + CRC da tabela; recusa se invalida).
//  2. Localiza a ESP existente (a do Windows, tipo C12A7328-...) e monta o FAT32 dela.
//  3. Procura o MAIOR intervalo livre (nao alocado) alinhado a 1 MiB entre as particoes.
//     O usuario cria esse espaco no Windows (Gerenciamento de Disco > Diminuir volume);
//     este modulo NUNCA redimensiona NTFS.
//  4. Acrescenta UMA entrada "GiraOS Data" numa posicao vazia da tabela, recalcula os CRCs
//     e regrava tabela primaria + backup (as outras 127 entradas ficam byte a byte iguais).
//  5. Grava o carregador em \EFI\GiraOS\ (nunca em \EFI\Microsoft nem \EFI\BOOT) e o
//     giraos.cfg em \EFI\GiraOS\giraos.cfg com dualboot=1 (o carregador mostra o menu
//     GiraOS / Windows e encadeia \EFI\Microsoft\Boot\bootmgfw.efi).
//  6. Monta a entrada de boot UEFI (EFI_LOAD_OPTION, UEFI 2.10 §3.1.3) com o caminho
//     HD(n,GPT,guid,ini,tam)/\EFI\GiraOS\BOOTX64.EFI; quem chama grava em NVRAM.
#include "installer.hpp"

namespace dualboot {

constexpr uint64_t ALIGN = 2048;                 // 1 MiB em setores de 512 B
constexpr uint64_t MIN_DATA_SECTORS = 4194304;   // 2 GiB minimos para /disco
constexpr uint64_t MIN_ESP_FREE = 4ULL << 20;    // 4 MiB livres na ESP para o carregador

struct Gap { uint64_t start = 0, sectors = 0; };

struct Gpt {
    bool     ok = false;
    uint8_t  hdr[512]{};
    uint8_t  bhdr[512]{};
    uint8_t* ent = nullptr;       // num * 128 bytes
    uint32_t num = 0;
    uint64_t entries_lba = 0, backup_entries_lba = 0, alt_lba = 0, first_usable = 0, last_usable = 0;
    void release() { if (ent) { kfree(ent); ent = nullptr; } ok = false; }
};

inline bool entry_empty(const uint8_t* e) {
    for (int k = 0; k < 16; ++k) if (e[k]) return false;
    return true;
}

inline bool gpt_load(block::Device& dev, Gpt& g) {
    g.release();
    if (!dev.active || dev.sector_bytes != 512 || dev.sector_count < 4096) return false;
    // Valida cabecalho GPT primario + CRC32 da tabela primaria
    if (!dev.read(1, 1, g.hdr) || !fat32::gpt_header_valid(dev, g.hdr, 1)) return false;
    g.entries_lba  = fat32::rd64(g.hdr + 72);
    g.num          = fat32::rd32(g.hdr + 80);
    g.alt_lba      = fat32::rd64(g.hdr + 32);
    g.first_usable = fat32::rd64(g.hdr + 40);
    g.last_usable  = fat32::rd64(g.hdr + 48);
    if (g.num == 0 || g.num > 1024 || g.alt_lba != dev.sector_count - 1 || g.last_usable >= g.alt_lba) return false;
    const uint32_t secs = (g.num * 128u + 511u) / 512u;
    if (g.entries_lba < 2 || g.entries_lba >= g.first_usable || secs > g.first_usable - g.entries_lba) return false;

    // v4.1: Valida tambem cabecalho GPT backup, CRC32 do backup e consistencia com primario
    if (!dev.read(g.alt_lba, 1, g.bhdr) || !fat32::gpt_header_valid(dev, g.bhdr, g.alt_lba)) return false;
    if (memcmp(g.hdr + 56, g.bhdr + 56, 16) != 0) return false;          // DiskGUID deve coincidir
    if (fat32::rd32(g.bhdr + 80) != g.num) return false;                 // NumEntries deve coincidir
    if (fat32::rd32(g.bhdr + 88) != fat32::rd32(g.hdr + 88)) return false; // PartEntriesCRC32 deve coincidir
    g.backup_entries_lba = fat32::rd64(g.bhdr + 72);
    if (g.backup_entries_lba <= g.last_usable || g.backup_entries_lba >= g.alt_lba ||
        secs > g.alt_lba - g.backup_entries_lba) return false;

    g.ent = static_cast<uint8_t*>(kmalloc(secs * 512u));
    if (!g.ent) return false;
    for (uint32_t s = 0; s < secs; ++s)
        if (!dev.read(g.entries_lba + s, 1, g.ent + s * 512u)) { g.release(); return false; }
    g.ok = true;
    return true;
}

// Maior intervalo livre alinhado a ALIGN dentro de [first_usable, last_usable].
inline Gap largest_gap(const Gpt& g) {
    Gap best{};
    if (!g.ok) return best;
    // Ordena faixas ocupadas (insercao; no maximo 128-1024 entradas).
    uint64_t s_[128], e_[128];
    int n = 0;
    for (uint32_t i = 0; i < g.num; ++i) {
        const uint8_t* p = g.ent + i * 128u;
        if (entry_empty(p)) continue;
        if (n >= 128) return Gap{}; // Nunca ignora particoes existentes se tabela exceder 128 ativas
        uint64_t a = fat32::rd64(p + 32), b = fat32::rd64(p + 40);
        if (b < a) continue;
        int k = n++;
        while (k > 0 && s_[k - 1] > a) { s_[k] = s_[k - 1]; e_[k] = e_[k - 1]; --k; }
        s_[k] = a; e_[k] = b;
    }
    uint64_t cur = g.first_usable;
    auto consider = [&](uint64_t from, uint64_t to_incl) {
        if (from > (~0ULL - (ALIGN - 1))) return;
        uint64_t a = (from + ALIGN - 1) / ALIGN * ALIGN;
        if (to_incl < a) return;
        uint64_t len = to_incl - a + 1;
        len -= len % ALIGN;
        if (len > best.sectors) { best.start = a; best.sectors = len; }
    };
    for (int i = 0; i < n; ++i) {
        if (s_[i] > cur) consider(cur, s_[i] - 1);
        if (e_[i] >= g.last_usable) { cur = g.last_usable + 1; break; }
        if (e_[i] + 1 > cur) cur = e_[i] + 1;
    }
    if (cur <= g.last_usable) consider(cur, g.last_usable);
    return best;
}

inline int find_esp(const Gpt& g) {
    for (uint32_t i = 0; i < g.num; ++i)
        if (memcmp(g.ent + i * 128u, fat32::GUID_ESP, 16) == 0) return static_cast<int>(i);
    return -1;
}

// Acrescenta uma entrada e regrava tabela primaria + backup com CRCs recalculados.
// Retorna o indice (0-based) da entrada, ou -1.
inline int gpt_add(block::Device& dev, Gpt& g, uint64_t start, uint64_t sectors,
                   const uint8_t type[16], const char* name, uint8_t out_guid[16]) {
    if (!g.ok || dev.read_only || sectors == 0) return -1;
    if (start < g.first_usable || start > g.last_usable || sectors > g.last_usable - start + 1) return -1;
    const uint64_t last = start + sectors - 1;
    int slot = -1;
    for (uint32_t i = 0; i < g.num; ++i) {
        const uint8_t* p = g.ent + i * 128u;
        if (entry_empty(p)) { if (slot < 0) slot = static_cast<int>(i); continue; }
        uint64_t a = fat32::rd64(p + 32), b = fat32::rd64(p + 40);
        if (!(last < a || start > b)) return -1;   // sobreposicao com particao existente (Windows/ESP/MSR): recusa
    }
    if (slot < 0) return -1;

    const uint32_t bytes = g.num * 128u, secs = (bytes + 511u) / 512u;
    // Valida cabecalho backup (e CRC32 completo) antes de qualquer escrita
    uint8_t bh[512]{};
    if (!dev.read(g.alt_lba, 1, bh) || !fat32::gpt_header_valid(dev, bh, g.alt_lba)) return -1;
    if (memcmp(g.hdr + 56, bh + 56, 16) != 0) return -1;
    const uint64_t bent = fat32::rd64(bh + 72);
    if (bent <= g.last_usable || bent >= g.alt_lba || secs > g.alt_lba - bent) return -1;

    uint8_t* e = g.ent + static_cast<uint32_t>(slot) * 128u;
    memset(e, 0, 128);
    memcpy(e, type, 16);
    fat32::random_guid_v4(e + 16);
    fat32::wr64(e + 32, start);
    fat32::wr64(e + 40, last);
    for (int i = 0; i < 35 && name[i]; ++i) fat32::wr16(e + 56 + i * 2, static_cast<uint16_t>(name[i]));
    if (out_guid) memcpy(out_guid, e + 16, 16);

    const uint32_t ecrc = fat32::crc32(g.ent, bytes);
    auto fix = [&](uint8_t* h, uint64_t lba) {
        const uint32_t hs = fat32::rd32(h + 12);
        fat32::wr32(h + 88, ecrc);
        fat32::wr32(h + 16, 0);
        fat32::wr32(h + 16, fat32::crc32(h, hs >= 92 && hs <= 512 ? hs : 92));
        return dev.write(lba, 1, h);
    };

    // Ordem segura contra queda de energia (UEFI 2.10):
    // 1. Tabela de entradas de backup + flush (primaria intacta se cair aqui)
    for (uint32_t s = 0; s < secs; ++s) {
        if (!dev.write(bent + s, 1, g.ent + s * 512u)) return -1;
    }
    if (!dev.flush()) return -1;

    // 2. Cabecalho GPT Backup + flush (backup 100% integro e duravel antes de tocar na primaria)
    if (!fix(bh, g.alt_lba) || !dev.flush()) return -1;
    memcpy(g.bhdr, bh, 512);

    // 3. Tabela de entradas primaria + flush (backup valido se cair aqui)
    for (uint32_t s = 0; s < secs; ++s) {
        if (!dev.write(g.entries_lba + s, 1, g.ent + s * 512u)) return -1;
    }
    if (!dev.flush()) return -1;

    // 4. Cabecalho GPT Primario + flush
    if (!fix(g.hdr, 1) || !dev.flush()) return -1;
    return slot;
}

// ---- EFI_LOAD_OPTION ------------------------------------------------------
// Attributes(4) FilePathListLength(2) Description(UTF-16, NUL) FilePathList
//   HD: 04 01 2A00 | PartNum(4) Start(8) Size(8) Sig(16) MBRType=2 SigType=2
//   File: 04 04 len | UTF-16 caminho NUL
//   End: 7F FF 0400
inline size_t build_load_option(uint8_t* out, size_t cap, const char* desc, uint32_t part_num,
                                uint64_t part_start, uint64_t part_size, const uint8_t part_guid[16],
                                const char* path) {
    const size_t dl = kstd::strlen(desc), pl = kstd::strlen(path);
    const size_t file_len = 4 + (pl + 1) * 2;
    const size_t list_len = 42 + file_len + 4;
    const size_t total = 6 + (dl + 1) * 2 + list_len;
    if (!out || total > cap || file_len > 0xFFFF || list_len > 0xFFFF) return 0;
    size_t o = 0;
    fat32::wr32(out + o, 1); o += 4;                                  // LOAD_OPTION_ACTIVE
    fat32::wr16(out + o, static_cast<uint16_t>(list_len)); o += 2;
    for (size_t i = 0; i < dl; ++i) { fat32::wr16(out + o, static_cast<uint8_t>(desc[i])); o += 2; }
    fat32::wr16(out + o, 0); o += 2;
    out[o] = 4; out[o + 1] = 1; fat32::wr16(out + o + 2, 42);
    fat32::wr32(out + o + 4, part_num);
    fat32::wr64(out + o + 8, part_start);
    fat32::wr64(out + o + 16, part_size);
    memcpy(out + o + 24, part_guid, 16);
    out[o + 40] = 2; out[o + 41] = 2; o += 42;
    out[o] = 4; out[o + 1] = 4; fat32::wr16(out + o + 2, static_cast<uint16_t>(file_len)); o += 4;
    for (size_t i = 0; i < pl; ++i) { fat32::wr16(out + o, static_cast<uint8_t>(path[i] == '/' ? '\\' : path[i])); o += 2; }
    fat32::wr16(out + o, 0); o += 2;
    out[o] = 0x7F; out[o + 1] = 0xFF; fat32::wr16(out + o + 2, 4); o += 4;
    return o;
}

// Quem grava a entrada em NVRAM (UEFI runtime no x86/ARM; nulo no simulador).
// Retorna o numero Boot#### usado ou -1.
using NvramFn = int (*)(void* ctx, const uint8_t* opt, size_t len, bool first_in_order);

struct Analysis {
    bool     gpt_ok = false;
    bool     has_esp = false;
    bool     esp_mounts = false;
    bool     has_windows = false;     // \EFI\Microsoft\Boot\bootmgfw.efi na ESP
    bool     already = false;         // \EFI\GiraOS ja existe (reinstalacao)
    int      esp_index = -1;
    uint64_t esp_start = 0, esp_sectors = 0, esp_free = 0;
    Gap      gap{};
    uint64_t min_sectors = MIN_DATA_SECTORS;
    // [INST-P0-02] Particao "GiraOS Data" (FAT32, com giraos_disk) ja existente: reaproveitada na reinstalacao.
    bool     data_found = false;
    int      data_index = -1;
    uint64_t data_start = 0;
    uint8_t  data_guid[16]{};
    // Com particao de dados existente nao se exige novo espaco livre (nem a GUI nem possible()).
    bool     enough_space() const { return data_found || gap.sectors >= min_sectors; }
    bool     possible() const { return gpt_ok && esp_mounts && esp_free >= MIN_ESP_FREE && enough_space(); }
    char     why[128] = "";
};

inline Analysis analyze(int block_idx, uint64_t min_data = MIN_DATA_SECTORS) {
    Analysis a{};
    a.min_sectors = min_data;
    block::Device* dev = block::manager().get(block_idx);
    if (!dev || !dev->active) { kstd::strcpy_safe(a.why, "Disco indisponivel.", sizeof(a.why)); return a; }
    Gpt g{};
    if (!gpt_load(*dev, g)) { kstd::strcpy_safe(a.why, "Disco sem GPT valida (MBR/BIOS legado nao suportado para dual boot).", sizeof(a.why)); return a; }
    a.gpt_ok = true;
    a.esp_index = find_esp(g);
    a.gap = largest_gap(g);
    if (a.esp_index >= 0) {
        a.has_esp = true;
        const uint8_t* e = g.ent + static_cast<uint32_t>(a.esp_index) * 128u;
        a.esp_start = fat32::rd64(e + 32);
        uint64_t esp_last = fat32::rd64(e + 40);
        if (a.esp_start >= g.first_usable && esp_last >= a.esp_start && esp_last <= g.last_usable) {
            a.esp_sectors = esp_last - a.esp_start + 1;
        } else {
            a.esp_sectors = 0;
        }
        if (a.esp_sectors > 0) {
            fat32::Volume v{};
            if (v.open(dev, a.esp_start)) {
                a.esp_mounts = true;
                v.recount_free();
                a.esp_free = v.free_bytes();
                a.has_windows = v.exists("EFI/Microsoft/Boot/bootmgfw.efi");
                a.already = v.exists("EFI/GiraOS");
            }
        }
    }
    for (uint32_t i = 0; a.already && i < g.num; ++i) {   // so procura se ja ha \EFI\GiraOS (reinstalacao)
        const uint8_t* e = g.ent + i * 128u;
        if (entry_empty(e) || memcmp(e, fat32::GUID_BASIC_DATA, 16) != 0) continue;
        static constexpr char NM[] = "GiraOS Data";
        bool nm = true;
        for (size_t c = 0; c <= sizeof(NM) - 1 && nm; ++c) nm = fat32::rd16(e + 56 + c * 2) == static_cast<uint16_t>(NM[c]);
        const uint64_t ds = fat32::rd64(e + 32);
        fat32::Volume dv{};
        if (nm && ds >= g.first_usable && dv.open(dev, ds) && dv.exists("giraos_disk")) {
            a.data_found = true; a.data_index = static_cast<int>(i); a.data_start = ds;
            memcpy(a.data_guid, e + 16, 16);
            break;
        }
    }
    g.release();
    if (!a.has_esp) kstd::strcpy_safe(a.why, "Nenhuma particao de sistema EFI encontrada.", sizeof(a.why));
    else if (!a.esp_mounts) kstd::strcpy_safe(a.why, "A ESP existente nao e FAT32 legivel.", sizeof(a.why));
    else if (a.esp_free < MIN_ESP_FREE) kstd::strcpy_safe(a.why, "A ESP tem menos de 4 MiB livres.", sizeof(a.why));
    else if (!a.enough_space()) kstd::strcpy_safe(a.why, "Sem espaco nao alocado: reduza o volume do Windows em pelo menos 2 GiB.", sizeof(a.why));
    return a;
}

struct Result {
    bool ok = false;
    bool gpt_added = false, data_formatted = false, efi_written = false, cfg_written = false, verified = false;
    uint64_t bytes_written = 0;       // carregador + giraos.cfg
    int  boot_num = -1;               // Boot#### criado (ou -1 se NVRAM indisponivel)
    int  data_index = -1;
    char data_guid[37] = "";
    char error[128] = "";
};

inline Result install_alongside(const installer::InstallOptions& opt, installer::ProgressFn cb, void* cb_ctx,
                                NvramFn nvram = nullptr, void* nv_ctx = nullptr,
                                uint64_t min_data = MIN_DATA_SECTORS) {
    Result r{};
    auto report = [&](int pct, const char* m) { if (cb) cb(cb_ctx, pct, m); };
    auto fail = [&](const char* m) { kstd::strcpy_safe(r.error, m, sizeof(r.error)); return r; };
    block::Device* dev = block::manager().get(opt.target_block_idx);
    if (!dev || !dev->active || dev->read_only) return fail("Disco alvo invalido ou somente leitura.");

    const uint8_t* efi = static_cast<const uint8_t*>(opt.custom_efi_payload);
    size_t efi_n = opt.custom_efi_size;
    if (!efi || !efi_n) { efi = installer::boot_image().data; efi_n = installer::boot_image().size; }
    if (!installer::is_valid_efi_native(efi, efi_n)) return fail("Carregador UEFI valido indisponivel; nada foi gravado.");

    report(5, "Lendo tabela GPT existente (Windows preservado)...");
    Analysis an = analyze(opt.target_block_idx, min_data);
    if (!an.possible()) return fail(an.why);

    if (an.data_found) {
        // [INST-P0-02] Reinstalacao: reaproveita GIRAOS_DATA existente (sem nova entrada GPT, sem format).
        report(30, "Reaproveitando particao GiraOS Data existente (dados preservados)...");
        r.data_index = an.data_index;
        fat32::guid_to_text(an.data_guid, r.data_guid);
    } else {
    Gpt g{};
    if (!gpt_load(*dev, g)) return fail("GPT mudou durante a analise.");
    report(15, "Criando particao GiraOS Data no espaco nao alocado...");
    uint8_t dguid[16]{};
    r.data_index = gpt_add(*dev, g, an.gap.start, an.gap.sectors, fat32::GUID_BASIC_DATA, "GiraOS Data", dguid);
    g.release();
    if (r.data_index < 0) return fail("Nao foi possivel acrescentar a entrada GPT.");
    r.gpt_added = true;
    fat32::guid_to_text(dguid, r.data_guid);

    report(30, "Formatando particao de dados GiraOS (/disco) em FAT32...");
    uint64_t dsec = an.gap.sectors > 0xFFFFFFFFULL ? 0xFFFFF800ULL : an.gap.sectors;
    if (!fat32::format_fat32(*dev, an.gap.start, dsec, "GIRAOS_DATA")) return fail("Falha ao formatar a particao de dados.");
    r.data_formatted = true;
    fat32::Volume dv{};
    if (!dv.open(dev, an.gap.start) || !dv.mkdir("giraos_disk")) return fail("Falha ao preparar /disco.");
    }

    report(55, "Gravando carregador em \\EFI\\GiraOS (\\EFI\\Microsoft intocado)...");
    fat32::Volume ev{};
    if (!ev.open(dev, an.esp_start)) return fail("Falha ao montar a ESP do Windows.");
    if (!ev.exists("EFI/GiraOS") && !ev.mkdir("EFI/GiraOS")) return fail("Falha ao criar \\EFI\\GiraOS.");
    char efi_path[48] = "EFI/GiraOS/";
    kstd::strcat_safe(efi_path, installer::native_boot_file(), sizeof(efi_path));
    if (!ev.write_file(efi_path, efi, efi_n)) return fail("Falha ao gravar o carregador na ESP.");
    r.efi_written = true;
    r.bytes_written += efi_n;

    report(70, "Gravando \\EFI\\GiraOS\\giraos.cfg (menu de boot)...");
    kbuf cfg;
    cfg.append("# GiraOS Elite v" GIRAOS_VERSAO " — dual boot ao lado do Windows\n");
    cfg.append("instalado=1\ndualboot=1\n");
    cfg.append("teclado="); cfg.append(opt.kb_layout == 1 ? "us\n" : "abnt2\n");
    cfg.append("modo="); cfg.append(opt.boot_mode == 1 ? "nativo\n" : opt.boot_mode == 2 ? "firmware\n" : "auto\n");
    cfg.append("hostname="); cfg.append(opt.hostname[0] ? opt.hostname : "giraos-pc"); cfg.append("\n");
    cfg.append("usuario="); cfg.append(opt.username[0] ? opt.username : "admin"); cfg.append("\n");
    installer::append_account_cfg(cfg, opt);
    cfg.append("dados="); cfg.append(r.data_guid); cfg.append("\n");
    bool cw = ev.write_file("EFI/GiraOS/giraos.cfg", cfg.c_str(), cfg.size);
    if (cw) r.bytes_written += cfg.size;
    cfg.release();
    if (!cw) return fail("Falha ao gravar giraos.cfg.");
    r.cfg_written = true;
    if (!dev->flush()) return fail("Falha ao sincronizar cache do disco (flush).");

    report(82, "Verificando SHA-256 do carregador gravado...");
    {
        uint8_t a[32], b[32];
        crypto::Sha256::hash(efi, efi_n, a);
        uint8_t* rb = static_cast<uint8_t*>(kmalloc(efi_n + 16));
        size_t got = 0;
        if (rb && ev.read_file(efi_path, rb, efi_n + 16, got) && got == efi_n) {
            crypto::Sha256::hash(rb, got, b);
            r.verified = memcmp(a, b, 32) == 0;
        }
        if (rb) kfree(rb);
        if (!r.verified) return fail("Divergencia SHA-256 no carregador gravado.");
    }

    report(92, "Registrando entrada \"GiraOS\" no firmware UEFI...");
    if (nvram) {
        uint8_t lo[512];
        char p[48] = "\\";
        kstd::strcat_safe(p, efi_path, sizeof(p));
        Gpt g2{};
        if (gpt_load(*dev, g2)) {
            if (an.esp_index >= 0 && an.esp_index < static_cast<int>(g2.num)) {
                uint8_t eguid[16]{};
                memcpy(eguid, g2.ent + static_cast<uint32_t>(an.esp_index) * 128u + 16, 16);
                size_t n = build_load_option(lo, sizeof(lo), "GiraOS", static_cast<uint32_t>(an.esp_index + 1),
                                             an.esp_start, an.esp_sectors, eguid, p);
                if (n) r.boot_num = nvram(nv_ctx, lo, n, true);
            }
            g2.release();
        }
    }
    report(100, r.boot_num >= 0 ? "Dual boot pronto: GiraOS e Windows no menu de inicializacao."
                                : "Dual boot gravado. Use F12 (Dell) e escolha GiraOS se o firmware nao listar.");
    r.ok = true;
    return r;
}

} // namespace dualboot
