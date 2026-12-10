#pragma once
// Instalador Nativo de Sistema Operacional GiraOS Elite (x86_64, ARM64, ARMv7, RISC-V) — v2.5.
// Detecta discos reais (NVMe PCIe, SATA AHCI, USB MSC), particiona com GPT UEFI,
// formata ESP em FAT32, grava EFI/BOOT/BOOTX64.EFI + giraos.cfg + /disco e verifica
// integridade bit a bit via SHA-256 pos-escrita.
#include "block.hpp"
#include "fat32_rw.hpp"
#include "vfs.hpp"
#include "crypto/sha2.hpp"
#include "../include/versao.hpp"

namespace installer {

struct DiskSummary {
    int            block_idx = -1;
    char           name[24] = "";
    char           model[48] = "";
    char           bus_name[24] = "";
    block::BusType bus = block::BusType::UNKNOWN;
    uint64_t       total_bytes = 0;
    uint64_t       total_mib = 0;
    uint32_t       sector_bytes = 512;
    bool           removable = false;
    bool           has_gpt = false;
    bool           has_esp = false;
    bool           has_windows = false;
    int            existing_parts = 0;
};

struct PartitionPlan {
    bool     valid = false;
    uint64_t esp_start_lba = 2048;
    uint64_t esp_sectors = 0;
    uint64_t esp_mib = 0;
    uint64_t data_start_lba = 0;
    uint64_t data_sectors = 0;
    uint64_t data_mib = 0;
};

struct InstallOptions {
    int         target_block_idx = -1;
    bool        copy_user_files = true;
    bool        verify_sha256 = true;
    uint8_t     kb_layout = 0;         // 0 = ABNT2, 1 = US
    uint8_t     boot_mode = 0;         // 0 = auto (nativo preferido), 1 = nativo, 2 = firmware
    char        hostname[32] = "giraos-pc";
    char        username[32] = "admin";
    char        fullname[48] = "";         // v2.6: nome exibido na tela de bloqueio
    char        pw_record[128] = "";       // v2.6: pbkdf2-sha256$... (vazio = sem senha)
    int16_t     tz_min = -180;             // v2.6: fuso escolhido (minutos)
    bool        tz_valid = false;
    const void* custom_efi_payload = nullptr;
    size_t      custom_efi_size = 0;
    bool        allow_overwrite_windows = false; // v4.1: protege particoes Windows (ESP/MSR/NTFS) por padrao
    bool        dry_run = false;                 // [GIRA-35] valida disco/plano/EFI sem gravar nenhum setor
    int         boot_block_idx = -1;             // [GIRA-35] indice do disco de boot para impedir auto-sobrescrita
    // [INST-P0-01/FS-01] Padrao (false): se o disco ja tem um GiraOS instalado (ESP com giraos.cfg),
    // NAO reescreve a GPT nem formata nada; so atualiza carregador + giraos.cfg e mantem /disco.
    // true = reinstalacao destrutiva (GPT nova + formata ESP e dados); quem chama deve exigir confirmacao.
    bool        erase_existing = false;
};

struct InstallResult {
    bool     ok = false;
    bool     gpt_written = false;
    bool     esp_formatted = false;
    bool     efi_written = false;
    bool     cfg_written = false;
    bool     sha256_verified = false;
    bool     data_partition = false;   // v1.9: /disco na particao "GiraOS Data"
    char     data_guid[37] = "";       // GUID unico da particao de dados (texto)
    uint32_t files_copied = 0;
    uint32_t files_skipped = 0;        // v1.9: arquivos que nao couberam/nome invalido
    uint64_t bytes_written = 0;
    char     efi_sha256_hex[65] = "";
    char     error[128] = "";
};

using ProgressFn = void (*)(void* ctx, int percent, const char* stage);

inline void hex_encode32(const uint8_t hash[32], char out[65]) {
    static constexpr char HEX[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[i * 2]     = HEX[(hash[i] >> 4) & 0xF];
        out[i * 2 + 1] = HEX[hash[i] & 0xF];
    }
    out[64] = '\0';
}

// v1.8.1: copia do BOOTX64.EFI em execucao (preenchida pelo kernel a partir do BootInfo).
struct BootImage {
    const uint8_t* data = nullptr;
    size_t         size = 0;
};
inline BootImage& boot_image() {
    static BootImage img;
    return img;
}

// [v2.5] Instalador multiarquitetura. A v2.4 so aceitava PE x86_64 e
// gravava sempre EFI/BOOT/BOOTX64.EFI: no ARM64/ARMv7 a instalacao era
// recusada ("carregador invalido") mesmo com o binario certo em execucao.
// IMAGE_FILE_MACHINE_* do carregador da arquitetura em execucao.
inline constexpr uint16_t native_pe_machine() {
#if defined(__aarch64__)
    return 0xAA64;
#elif defined(__arm__)
    return 0x01C2;   // build.sh grava 0x01C2 (Thumb/ARM UEFI)
#elif defined(__riscv) && __riscv_xlen == 64
    return 0x5064;
#else
    return 0x8664;
#endif
}
// Nome do carregador removivel padrao (UEFI 2.x, secao 3.5.1.1).
inline constexpr const char* boot_file_for(uint16_t machine) {
    return machine == 0xAA64 ? "BOOTAA64.EFI"
         : (machine == 0x01C2 || machine == 0x01C4) ? "BOOTARM.EFI"
         : machine == 0x5064 ? "BOOTRISCV64.EFI"
         : "BOOTX64.EFI";
}
inline constexpr const char* native_boot_file() { return boot_file_for(native_pe_machine()); }

// Valida um carregador UEFI: MZ + PE\0\0 + Machine + PE32/PE32+ + subsistema EFI.
inline bool is_valid_efi_for(const uint8_t* d, size_t n, uint16_t machine) {
    if (!d || n < 0x200 || d[0] != 'M' || d[1] != 'Z') return false;
    uint32_t lfa = fat32::rd32(d + 0x3C);
    if (lfa < 0x40 || lfa > n - 24 - 70) return false;
    if (memcmp(d + lfa, "PE\0\0", 4) != 0) return false;
    uint16_t m = fat32::rd16(d + lfa + 4);
    bool arm32 = (machine == 0x01C2 || machine == 0x01C4);
    if (arm32 ? (m != 0x01C2 && m != 0x01C4) : m != machine) return false;
    const uint8_t* opt = d + lfa + 24;
    uint16_t magic = fat32::rd16(opt);
    if (magic != (arm32 ? 0x10B : 0x20B)) return false;              // PE32 (ARMv7) / PE32+ (64 bits)
    uint16_t subsys = fat32::rd16(opt + 68);                         // mesmo deslocamento em PE32 e PE32+
    return subsys == 10 || subsys == 11 || subsys == 12;             // EFI app / boot / runtime driver
}
inline bool is_valid_efi_x64(const uint8_t* d, size_t n) { return is_valid_efi_for(d, n, 0x8664); }
inline bool is_valid_efi_native(const uint8_t* d, size_t n) { return is_valid_efi_for(d, n, native_pe_machine()); }

// Enumera discos fisicos elegiveis para instalacao.
inline int scan_disks(DiskSummary* out, int max_out) {
    auto& bm = block::manager();
    int indices[block::Manager::MAX_DEVS]{};
    int n = bm.list_install_targets(indices, max_out < block::Manager::MAX_DEVS ? max_out : block::Manager::MAX_DEVS);
    int res = 0;
    for (int i = 0; i < n && res < max_out; ++i) {
        block::Device* d = bm.get(indices[i]);
        if (!d) continue;
        DiskSummary& ds = out[res++];
        ds = DiskSummary{};
        ds.block_idx = indices[i];
        kstd::strcpy_safe(ds.name, d->name, sizeof(ds.name));
        kstd::strcpy_safe(ds.model, d->model, sizeof(ds.model));
        kstd::strcpy_safe(ds.bus_name, block::bus_type_str(d->bus), sizeof(ds.bus_name));
        ds.bus = d->bus;
        ds.total_bytes = d->total_bytes();
        ds.total_mib = d->size_mib();
        ds.sector_bytes = d->sector_bytes;
        ds.removable = d->removable;
        fat32::PartitionInfo parts[8]{};
        int np = fat32::read_partitions(*d, parts, 8);
        ds.existing_parts = np;
        for (int p = 0; p < np; ++p) {
            if (parts[p].is_gpt) ds.has_gpt = true;
            if (parts[p].is_esp) ds.has_esp = true;
            if (fat32::is_windows_partition(*d, parts[p])) ds.has_windows = true;
        }
    }
    return res;
}

// Calcula layout GPT alinhado em 1 MiB (LBA 2048) para ESP + Dados.
inline PartitionPlan compute_plan(const block::Device& dev) {
    PartitionPlan plan{};
    // FAT32 exige >= 65525 clusters: com clusters de 512 B a ESP minima fica em ~34 MiB.
    if (!dev.active || dev.read_only || dev.sector_bytes != 512 || dev.sector_count < 36ULL * 2048ULL) return plan;
    uint64_t last_usable = dev.sector_count - 34;
    uint64_t start = 2048; // alinhamento 1 MiB
    if (last_usable <= start + 16384) return plan;
    uint64_t avail = last_usable - start + 1;

    // ESP: 512 MiB em discos >= 2 GiB; metade do disco em discos medios; tudo em discos compactos (< 128 MiB).
    uint64_t total_mib = dev.size_mib();
    uint64_t esp_secs = 0;
    if (total_mib >= 2048) {
        esp_secs = 512ULL * 2048ULL;
    } else if (total_mib >= 128) {
        esp_secs = (avail / 3) & ~2047ULL;
        if (esp_secs < 34ULL * 2048ULL) esp_secs = 34ULL * 2048ULL;
    } else {
        // Disco compacto (ex.: teste unitario ou SSD embarcado): ESP unificada
        esp_secs = avail;
    }
    if (esp_secs > avail) esp_secs = avail;

    plan.valid = true;
    plan.esp_start_lba = start;
    plan.esp_sectors = esp_secs;
    plan.esp_mib = esp_secs >> 11;

    if (avail > esp_secs + 34ULL * 2048ULL) {
        plan.data_start_lba = start + esp_secs;
        plan.data_sectors = avail - esp_secs;
        // v4.0: Enderecamento 64-bit LBA48 nativo (GiraFS/exFAT-64 via installer_stream64.hpp).
        // Limita apenas ao teto fisico LBA48 (2^48 - 1), sem truncamento em 32 bits.
        if (plan.data_sectors > ((1ULL << 48) - 1ULL)) plan.data_sectors = ((1ULL << 48) - 1ULL) & ~2047ULL;
        plan.data_mib = plan.data_sectors >> 11;
    } else {
        plan.data_start_lba = 0;
        plan.data_sectors = 0;
        plan.data_mib = 0;
    }
    return plan;
}

// v2.6: conta e regiao no giraos.cfg (lidos pelo carregador -> BootInfo::cfg_*).
// Valores com quebra de linha sao recusados para nao injetar chaves.
inline void append_account_cfg(kbuf& cfg, const InstallOptions& opt) {
    auto safe = [](const char* v) { for (const char* p = v; *p; ++p) if (*p == '\n' || *p == '\r') return false; return true; };
    if (opt.fullname[0] && safe(opt.fullname)) { cfg.append("nome="); cfg.append(opt.fullname); cfg.append("\n"); }
    if (opt.pw_record[0] && safe(opt.pw_record)) { cfg.append("senha="); cfg.append(opt.pw_record); cfg.append("\n"); }
    if (opt.tz_valid) { cfg.append("fuso="); cfg.append_i64(opt.tz_min); cfg.append("\n"); }
}

// Executa instalacao completa e persistente no disco alvo.
inline InstallResult install_to_disk(const InstallOptions& opt, const OmniFS* fs,
                                     ProgressFn cb = nullptr, void* cb_ctx = nullptr) {
    InstallResult res{};
    auto report = [&](int pct, const char* msg) {
        if (cb) cb(cb_ctx, pct, msg);
    };

    // [GIRA-35] Impede gravacao sobre o proprio dispositivo de boot / Live USB
    if (opt.boot_block_idx >= 0 && opt.target_block_idx == opt.boot_block_idx) {
        kstd::strcpy_safe(res.error, "Recusado: o disco alvo e o proprio dispositivo de boot.", sizeof(res.error));
        return res;
    }
    block::Device* dev = block::manager().get(opt.target_block_idx);
    if (!dev || !dev->active || dev->read_only) {
        kstd::strcpy_safe(res.error, "Disco alvo invalido ou somente leitura.", sizeof(res.error));
        return res;
    }

    if (dev->sector_bytes != 512) {
        kstd::strcpy_safe(res.error, "Disco com setor de 4096 bytes (4Kn) ainda nao suportado.", sizeof(res.error));
        return res;
    }

    // v4.1: Nunca sobrescreve particoes Windows (ESP/MSR/NTFS) sem autorizacao explicita.
    if (!opt.allow_overwrite_windows && fat32::disk_has_windows(*dev)) {
        kstd::strcpy_safe(res.error, "Particoes Windows (ESP/MSR/NTFS) detectadas; use Dual Boot para preserva-las.", sizeof(res.error));
        return res;
    }

    // Determina e valida o payload do BOOTX64.EFI ANTES de tocar no disco.
    const uint8_t* efi_data = static_cast<const uint8_t*>(opt.custom_efi_payload);
    size_t efi_size = opt.custom_efi_size;
    if (!efi_data || !efi_size) {
        efi_data = boot_image().data;
        efi_size = boot_image().size;
    }
    if ((!efi_data || !efi_size) && fs) {
        char src[48] = "/disco/EFI/BOOT/";
        kstd::strcat_safe(src, native_boot_file(), sizeof(src));
        int node = fs->resolve(src, OmniFS::ROOT);
        if (node >= 0 && !fs->node(node).is_dir && fs->node(node).size_bytes > 0) {
            efi_data = reinterpret_cast<const uint8_t*>(fs->node(node).content);
            efi_size = static_cast<size_t>(fs->node(node).size_bytes);
        }
    }
    if (!is_valid_efi_native(efi_data, efi_size)) {
        kstd::strcpy_safe(res.error, "Carregador ", sizeof(res.error));
        kstd::strcat_safe(res.error, native_boot_file(), sizeof(res.error));
        kstd::strcat_safe(res.error, " valido indisponivel; nada foi gravado no disco.", sizeof(res.error));
        return res;
    }

    report(5, "Calculando tabela de particoes GPT UEFI...");
    PartitionPlan plan = compute_plan(*dev);
    if (!plan.valid) {
        kstd::strcpy_safe(res.error, "Disco muito pequeno (minimo 36 MiB para GPT + FAT32).", sizeof(res.error));
        return res;
    }
    if (opt.dry_run) {
        report(100, "Simulacao (dry-run) concluida: plano GPT/FAT32 e carregador EFI validados sem gravar.");
        res.ok = true;
        return res;
    }

    // [INST-P0-01/FS-01] GiraOS ja instalado (ESP GPT com giraos.cfg na raiz) e sem erase_existing:
    // modo preservar. Usa as particoes existentes e pula GPT + format (CRC de GPT intacto, dados mantidos).
    uint8_t data_guid[16]{};
    bool keep = false, keep_data = false;
    if (!opt.erase_existing) {
        fat32::PartitionInfo parts[16]{};
        int np = fat32::read_partitions(*dev, parts, 16);
        for (int i = 0; i < np && !keep; ++i) {
            fat32::Volume ev{};
            if (parts[i].valid && parts[i].is_gpt && parts[i].is_esp && ev.open(dev, parts[i].start_lba) && ev.exists("giraos.cfg")) {
                keep = true;
                plan.esp_start_lba = parts[i].start_lba;
                plan.esp_sectors = parts[i].sector_count;
            }
        }
        for (int i = 0; keep && i < np; ++i) {
            if (parts[i].valid && parts[i].is_gpt && !parts[i].is_esp && kstd::streq(parts[i].name, "GiraOS Data")) {
                keep_data = true;
                plan.data_start_lba = parts[i].start_lba;
                plan.data_sectors = parts[i].sector_count;
                memcpy(data_guid, parts[i].unique_guid, 16);
            }
        }
    }
    const bool want_data = keep ? keep_data : plan.data_sectors >= 65536;
    if (!keep) {
    if (want_data && plan.data_sectors > 0xFFFFFFFFULL) {
        // Evita destruir a GPT de discos > 2 TiB antes de format_fat32() rejeitar o volume
        plan.data_sectors = 0xFFFFFFF0ULL & ~2047ULL;
        plan.data_mib = plan.data_sectors >> 11;
    }
    report(15, "Gravando Protective MBR e cabecalhos GPT (Primario + Backup)...");
    if (!fat32::write_gpt_layout(*dev, plan.esp_start_lba, plan.esp_sectors,
                                 want_data ? plan.data_start_lba : 0, want_data ? plan.data_sectors : 0,
                                 nullptr, data_guid)) {
        kstd::strcpy_safe(res.error, "Falha ao gravar tabela GPT no disco.", sizeof(res.error));
        return res;
    }
    res.gpt_written = true;

    report(30, "Formatando EFI System Partition (FAT32 + FSInfo + FAT1/FAT2)...");
    if (!fat32::format_fat32(*dev, plan.esp_start_lba, plan.esp_sectors, "GIRAOS_EFI")) {
        kstd::strcpy_safe(res.error, "Falha ao formatar particao ESP em FAT32.", sizeof(res.error));
        return res;
    }
    res.esp_formatted = true;

    if (want_data) {
        report(42, "Formatando particao de dados GiraOS (/disco) em FAT32...");
        if (!fat32::format_fat32(*dev, plan.data_start_lba, plan.data_sectors, "GIRAOS_DATA")) {
            kstd::strcpy_safe(res.error, "Falha ao formatar a particao de dados em FAT32.", sizeof(res.error));
            return res;
        }
    }
    } else {
        report(30, "GiraOS ja instalado: preservando GPT e dados (so carregador e giraos.cfg serao atualizados)...");
    }

    report(50, "Montando volume EFI recem-formatado...");
    fat32::Volume vol{};
    if (!vol.open(dev, plan.esp_start_lba)) {
        kstd::strcpy_safe(res.error, "Falha ao montar volume FAT32 apos formatacao.", sizeof(res.error));
        return res;
    }

    // v1.9: /disco = pasta giraos_disk da particao de dados (ou da ESP, em discos pequenos).
    // O carregador importa giraos_disk/ para /disco e as gravacoes voltam para la: antes a
    // pasta "disco" da ESP aparecia como /disco/disco e a particao Dados ficava vazia.
    fat32::Volume dvol{};
    fat32::Volume* disk_vol = &vol;
    if (want_data) {
        if (!dvol.open(dev, plan.data_start_lba)) {
            kstd::strcpy_safe(res.error, "Falha ao montar a particao de dados apos formatacao.", sizeof(res.error));
            return res;
        }
        disk_vol = &dvol;
        res.data_partition = true;
        fat32::guid_to_text(data_guid, res.data_guid);
    }
    report(58, "Criando hierarquia UEFI (/EFI/BOOT) e /disco (giraos_disk)...");
    // mkdir so se ainda nao existe (em modo preservar os diretorios ja existem).
    if ((!vol.exists("EFI") && !vol.mkdir("EFI")) || (!vol.exists("EFI/BOOT") && !vol.mkdir("EFI/BOOT")) ||
        (!disk_vol->exists("giraos_disk") && !disk_vol->mkdir("giraos_disk"))) {
        kstd::strcpy_safe(res.error, "Falha ao criar diretorios /EFI/BOOT e /disco.", sizeof(res.error));
        return res;
    }

    char efi_path[40] = "EFI/BOOT/";
    kstd::strcat_safe(efi_path, native_boot_file(), sizeof(efi_path));
    {
        char m[80] = "Gravando carregador ";
        kstd::strcat_safe(m, efi_path, sizeof(m));
        kstd::strcat_safe(m, "...", sizeof(m));
        report(68, m);
    }
    if (!vol.write_file(efi_path, efi_data, efi_size)) {
        kstd::strcpy_safe(res.error, "Falha ao gravar ", sizeof(res.error));
        kstd::strcat_safe(res.error, efi_path, sizeof(res.error));
        return res;
    }
    res.efi_written = true;
    res.files_copied++;
    res.bytes_written += efi_size;

    // Gera giraos.cfg
    report(76, "Gravando configuracao giraos.cfg...");
    kbuf cfg;
    cfg.append("# GiraOS Elite v" GIRAOS_VERSAO " — Instalacao Persistente em Disco\n");
    cfg.append("instalado=1\n");
    cfg.append("teclado="); cfg.append(opt.kb_layout == 1 ? "us\n" : "abnt2\n");
    cfg.append("modo=");
    if (opt.boot_mode == 1) cfg.append("nativo\n");
    else if (opt.boot_mode == 2) cfg.append("firmware\n");
    else cfg.append("auto\n");
    cfg.append("hostname="); cfg.append(opt.hostname[0] ? opt.hostname : "giraos-pc"); cfg.append("\n");
    cfg.append("usuario="); cfg.append(opt.username[0] ? opt.username : "admin"); cfg.append("\n");
    append_account_cfg(cfg, opt);
    if (res.data_partition) { cfg.append("dados="); cfg.append(res.data_guid); cfg.append("\n"); }
    if (!vol.write_file("giraos.cfg", cfg.c_str(), cfg.size)) {
        cfg.release();
        kstd::strcpy_safe(res.error, "Falha ao gravar giraos.cfg.", sizeof(res.error));
        return res;
    }
    res.cfg_written = true;
    res.files_copied++;
    res.bytes_written += cfg.size;
    cfg.release();

    // Copia arquivos do usuario (/usuarios/admin) para /disco
    if (opt.copy_user_files && fs && !keep) {   // modo preservar: nao sobrescreve arquivos do usuario em /disco
        report(84, "Copiando arquivos iniciais para /disco...");
        int adm = fs->resolve("/usuarios/admin", OmniFS::ROOT);
        if (adm >= 0) {
            kvec<int> kids;
            fs->children_of(adm, kids);
            for (size_t i = 0; i < kids.size; ++i) {
                const OmniNode& n = fs->node(kids[i]);
                if (n.is_dir || n.size_bytes == 0 || n.size_bytes > (4ULL << 20)) continue;
                char dst[300] = "giraos_disk/";
                kstd::strcat_safe(dst, n.name, sizeof(dst));
                if (disk_vol->write_file(dst, n.content, static_cast<size_t>(n.size_bytes))) {
                    res.files_copied++;
                    res.bytes_written += n.size_bytes;
                } else {
                    res.files_skipped++;
                }
            }
            kids.release();
        }
    }

    if (!dev->flush()) {
        kstd::strcpy_safe(res.error, "Falha ao sincronizar cache do disco (flush).", sizeof(res.error));
        return res;
    }

    // Verificacao criptografica SHA-256 pos-gravacao (invalida SectorCache para ler da midia real)
    if (opt.verify_sha256) {
        dev->invalidate_cache();
        report(92, "Verificando integridade SHA-256 do carregador no disco...");
        uint8_t expected[32]{}, actual[32]{};
        crypto::Sha256::hash(efi_data, efi_size, expected);
        uint8_t* readback = static_cast<uint8_t*>(kmalloc(efi_size + 16));
        if (!readback) {
            kstd::strcpy_safe(res.error, "Sem memoria para verificacao SHA-256.", sizeof(res.error));
            return res;
        }
        size_t got = 0;
        bool rd_ok = vol.read_file(efi_path, readback, efi_size + 16, got);
        if (rd_ok && got == efi_size) {
            crypto::Sha256::hash(readback, got, actual);
            res.sha256_verified = (memcmp(expected, actual, 32) == 0);
        }
        kfree(readback);
        hex_encode32(expected, res.efi_sha256_hex);
        if (!res.sha256_verified) {
            kstd::strcpy_safe(res.error, "Divergencia SHA-256 na verificacao pos-instalacao!", sizeof(res.error));
            return res;
        }
    }

    report(100, "Instalacao concluida! Voce ja pode remover o pendrive e reiniciar.");
    res.ok = true;
    return res;
}

} // namespace installer

