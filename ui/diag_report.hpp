#pragma once
// v2.6 — Relatorio de diagnostico (Markdown), pensado para testar o GiraOS em maquina real.
//
// Conteudo: resumo com semaforo (OK / ATENCAO / FALHA) de cada subsistema, o registro do
// carregador UEFI (firmware, Secure Boot, SMBIOS/BIOS, GOP, giraos.cfg sem a senha, menu
// dual boot, modo, ExitBootServices), o inventario (saida dos comandos sys, cpus, mem,
// drivers, dispositivos, usb, nvme, bateria, rede, bt, tela, teclado, fuso, discos),
// as linhas de erro/aviso e o registro completo do kernel com o instante de cada linha.
//
// Onde grava (o que estiver disponivel; cada destino e independente):
//   1. Particao "GiraOS Data" (FAT32; no Windows aparece como unidade "GIRAOS_DATA"):
//        GiraOS-Logs\diagnostico-AAAA-MM-DD_HHhMM.md  e  GiraOS-Logs\ultimo.md
//   2. Volume de boot: na ESP compartilhada com o Windows -> EFI\GiraOS\logs\ultimo.md;
//      no pendrive do instalador -> GiraOS-Logs\ (para ler em outro computador).
//   3. Dentro do GiraOS: /sistema/logs/ultimo.md (abrir com: md /sistema/logs/ultimo.md).
// O instalador .exe do Windows copia tudo para C:\GiraOS\Logs a cada logon.
#include "../kernel/diaglog.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../kernel/system.hpp"
#include "../kernel/vfs.hpp"
#include "../kernel/console.hpp"
#include "shell.hpp"
#include "shell_desempenho.hpp"

namespace diag {

struct WriteResult {
    bool data = false, boot = false, vfs = false;
    char data_path[80] = "";
    char boot_path[80] = "";
    size_t bytes = 0;
};

inline void put2(kbuf& b, uint32_t v) { if (v < 10) b.append("0"); b.append_u64(v); }

inline void stamp(const wallclock::DateTime& dt, char* out, size_t n) {
    kbuf b;
    b.append_i64(dt.year); b.append("-"); put2(b, dt.month); b.append("-"); put2(b, dt.day);
    b.append("_"); put2(b, dt.hour); b.append("h"); put2(b, dt.minute);
    kstd::strcpy_safe(out, b.c_str(), n);
    b.release();
}

// Uma linha da tabela-resumo.
inline void row(kbuf& md, const char* item, int level, const char* detail) {
    md.append("| "); md.append(item); md.append(" | ");
    md.append(level == 0 ? "OK" : level == 1 ? "ATENCAO" : "FALHA");
    md.append(" | "); md.append(detail && *detail ? detail : "-"); md.append(" |\n");
}

// Copia texto para dentro de um bloco de codigo, sem deixar ``` fechar o bloco antes.
inline void code_block(kbuf& md, const char* s, size_t n) {
    md.append("```text\n");
    for (size_t i = 0; i < n; ++i) {
        if (s[i] == '`' && i + 2 < n && s[i + 1] == '`' && s[i + 2] == '`') { md.append("'''"); i += 2; continue; }
        char c = s[i];
        if (c == '\r') continue;
        md.append(&c, 1);
    }
    if (n && s[n - 1] != '\n') md.append("\n");
    md.append("```\n\n");
}

// Linhas do registro do kernel que parecem erro ou aviso (mesma regra do contador).
inline void problem_lines(kbuf& md, const kbuf& log) {
    const char* p = log.c_str();
    const char* end = p + log.size;
    int shown = 0;
    md.append("```text\n");
    while (p < end && shown < 200) {
        const char* e = p; while (e < end && *e != '\n') ++e;
        size_t n = static_cast<size_t>(e - p);
        if (diaglog::level(p, n)) {
            md.append(p, n); md.append("\n"); ++shown;
        }
        p = e + 1;
    }
    if (!shown) md.append("(nenhuma linha de erro ou aviso)\n");
    md.append("```\n\n");
}

struct Ctx {
    const BootInfo* info = nullptr;
    Shell*   shell = nullptr;
    Console* con = nullptr;
    OmniFS*  fs = nullptr;
    int64_t  epoch_local = 0;      // agora, ja no fuso do usuario
    uint64_t uptime_ms = 0;
    const char* reason = "";
};

// Executa um comando do GiraShell capturando a saida (sem tocar na tela do Terminal).
inline void run_cmd(Ctx& c, kbuf& md, const char* title, const char* cmd) {
    md.append("### "); md.append(title); md.append(" (`"); md.append(cmd); md.append("`)\n\n");
    if (!c.shell || !c.con) { md.append("(GiraShell indisponivel)\n\n"); return; }
    kbuf out;
    kbuf* prev = c.con->capture();
    c.con->set_capture(&out, false);
    c.shell->execute(cmd);
    c.con->set_capture(prev, false);
    code_block(md, out.c_str(), out.size);
    out.release();
}

// Perfil de compatibilidade do Dell Inspiron 15 5558 (pesquisado no Guia de Referencia da Dell e
// na especificacao de servico; o estado real de cada item aparece no inventario acima).
inline void inspiron5558(kbuf& md) {
    md.append("## Perfil Dell Inspiron 15 5558\n\n| Componente | Suporte no GiraOS | Observacao |\n|---|---|---|\n");
    md.append("| CPU Broadwell-U (i3-5005U / i5-5200U / i7-5500U) | completo | SMP, `desempenho` (BD PROCHOT, PL1/PL2) |\n");
    md.append("| Intel HD Graphics 5500, tela 1366x768 ou 1920x1080 | completo (GOP) | framebuffer linear do UEFI |\n");
    md.append("| SATA AHCI (SSD 240 GB) | completo | BIOS: SATA Operation = AHCI (nao RAID) |\n");
    md.append("| USB 3.0 xHCI, teclado e touchpad PS/2 | completo | |\n");
    md.append("| Audio Realtek ALC3234 (Intel HDA) | completo | driver HDA nativo |\n");
    md.append("| Bateria e carregador (ACPI _BST/_PSR) | leitura | carga decidida pelo EC Dell; ver tools/dell_adaptador_id |\n");
    md.append("| Ethernet 10/100 Realtek RTL810xE/8168 | driver nativo v4.1 | `net/rtl8168.hpp` + fallback USB Tethering (RNDIS/CDC-ECM/NCM) |\n");
    md.append("| Wi-Fi Dell DW1707 (QCA9565) / Intel 3160 | parcial / experimental | `net/wifi_qca95xx_pcie.hpp`; depende de hardware/firmware; prefira Ethernet ou USB Tethering |\n");
    md.append("| Bluetooth 4.0 (USB) | deteccao | |\n\n");
    md.append("Carregador nao original: o EC mostra \"The AC power adapter wattage and type cannot be determined\", nao carrega a bateria e liga o PROCHOT. ");
    md.append("O GiraOS remove a limitacao da CPU (`desempenho ligar`, com vigia termico); a carga so volta com o chip de ID no carregador.\n\n");
}

inline void build(Ctx& c, kbuf& md) {
    const BootInfo& bi = *c.info;
    wallclock::DateTime dt = wallclock::from_epoch(c.epoch_local);
    char when[64]; wallclock::format_date_long(dt, when, sizeof(when));
    char hms[16]; wallclock::format_hms(dt, hms, sizeof(hms));

    md.append("# GiraOS Elite " GIRAOS_VERSAO " — relatorio de diagnostico\n\n");
    md.append("- Gerado em: "); md.append(when); md.append(" as "); md.append(hms); md.append("\n");
    md.append("- Motivo: "); md.append(c.reason); md.append("\n");
    md.append("- Tempo desde o boot: "); md.append_u64(c.uptime_ms / 1000); md.append(" s\n");
    md.append("- Arquitetura: "); md.append(hal::arch_name()); md.append("\n");
    md.append("- Maquina: "); md.append(bi.smbios_maker[0] ? bi.smbios_maker : "?"); md.append(" "); md.append(bi.smbios_product[0] ? bi.smbios_product : "?");
    if (bi.smbios_serial[0]) { md.append(" (serie/Service Tag "); md.append(bi.smbios_serial); md.append(")"); }
    md.append("\n- BIOS: "); md.append(bi.smbios_bios_vendor[0] ? bi.smbios_bios_vendor : "?"); md.append(" "); md.append(bi.smbios_bios_version[0] ? bi.smbios_bios_version : "?");
    md.append(" de "); md.append(bi.smbios_bios_date[0] ? bi.smbios_bios_date : "?"); md.append("\n\n");

    // ---------------- resumo -------------------------------------------------
    md.append("## Resumo\n\n| Item | Estado | Detalhe |\n|---|---|---|\n");
    {
        char t[160];
        kstd::strcpy_safe(t, bi.firmware_vendor[0] ? bi.firmware_vendor : "?", sizeof(t));
        kstd::strcat_safe(t, ", UEFI ", sizeof(t)); kstd::cat_u64(t, bi.uefi_revision >> 16, sizeof(t));
        kstd::strcat_safe(t, ".", sizeof(t)); kstd::cat_u64(t, (bi.uefi_revision & 0xFFFF) / 10, sizeof(t));
        row(md, "Firmware", 0, t);
        row(md, "Secure Boot", bi.secure_boot == 1 ? 2 : bi.secure_boot == 0 ? 0 : 1,
            bi.secure_boot == 1 ? "LIGADO: o GiraOS nao e assinado pela Microsoft; desligue no setup (F2 na Dell)" :
            bi.secure_boot == 0 ? "desligado" : "desconhecido (variavel SecureBoot ilegivel)");
        kstd::strcpy_safe(t, bi.boot_mode == BootMode::FIRMWARE ? "firmware — " : "nativo — ", sizeof(t));
        kstd::strcat_safe(t, boot_mode_reason_str(bi.boot_mode_reason), sizeof(t));
        row(md, "Modo de execucao", 0, t);
        t[0] = 0; kstd::cat_u64(t, bi.fb.width, sizeof(t)); kstd::strcat_safe(t, "x", sizeof(t)); kstd::cat_u64(t, bi.fb.height, sizeof(t));
        kstd::strcat_safe(t, bi.fb.base_addr ? ", framebuffer linear" : ", so GOP.Blt", sizeof(t));
        row(md, "Video (GOP)", bi.fb.width ? 0 : 2, t);
        // [GPU-HD5500] Estado do driver nativo lido de hd5500()/gpu::info().
        {
            char gt[256];
            shell_v4::gpu_status(gt, sizeof(gt));
            const auto& hg = intel_gpu::hd5500();
            row(md, "Video (driver HD 5500)", hg.ready() ? 0 : 1, gt);
        }
        t[0] = 0; kstd::cat_u64(t, bi.total_ram_bytes >> 20, sizeof(t)); kstd::strcat_safe(t, " MiB de RAM", sizeof(t));
        row(md, "Memoria", bi.total_ram_bytes >= (512ull << 20) ? 0 : 1, t);
        block::Device* bd = block::manager().boot_device();
        kstd::strcpy_safe(t, bd ? bd->name : "nao identificado", sizeof(t));
        if (bd) { kstd::strcat_safe(t, " (", sizeof(t)); kstd::strcat_safe(t, bd->model, sizeof(t)); kstd::strcat_safe(t, ")", sizeof(t)); }
        row(md, "Disco de boot", bd ? 0 : 1, t);
        if (bi.cfg_dualboot || bi.data_part_valid)
            row(md, "Particao GiraOS Data", fat32::native_data_volume().is_mounted() ? 0 : 2,
                fat32::native_data_volume().is_mounted() ? "montada (/disco e GiraOS-Logs ficam nela)" : "NAO montada: /disco ficou na memoria");
        row(md, "Persistencia", fat32::native_boot_ready() ? 0 : 1, fat32::native_boot_ready() ? "gravacao FAT32 ativa" : "sem volume gravavel (alteracoes se perdem ao desligar)");
        int t_blk = block::manager().count();
        t[0] = 0; kstd::cat_u64(t, static_cast<uint64_t>(t_blk), sizeof(t)); kstd::strcat_safe(t, " dispositivo(s) de bloco", sizeof(t));
        row(md, "Armazenamento", t_blk ? 0 : 2, t);
        const char* ns = hal::net_status();
        row(md, "Rede", (ns && (kstd::contains(ns, "nenhuma") || kstd::contains(ns, "sem "))) ? 1 : 0, ns);
        const char* as = hal::audio_status();
        row(md, "Audio", (as && kstd::contains(as, "sem ")) ? 1 : 0, as);
        row(md, "Dual boot", 0, bi.cfg_dualboot ? "ativo (menu GiraOS / Windows no carregador)" : "nao configurado");
        {
            intelpm::Manager& pm = intelpm::manager();
            if (!pm.cpu().supported) row(md, "CPU / desempenho", 0, pm.cpu().why);
            else {
                intelpm::Status ps = pm.read();
                const bool stuck = ps.bd_prochot && ps.prochot_now;
                kstd::strcpy_safe(t, stuck ? "PROCHOT externo ATIVO (CPU limitada pelo EC; carregador nao identificado?) — use: desempenho ligar" :
                                         pm.active() ? "controle do GiraOS ativo (BD PROCHOT desligado, vigia termico ligado)" : "sem limitacao externa", sizeof(t));
                row(md, "CPU / desempenho", stuck ? 1 : 0, t);
            }
        }
        t[0] = 0; kstd::cat_u64(t, diaglog::st().err, sizeof(t)); kstd::strcat_safe(t, " erro(s), ", sizeof(t));
        kstd::cat_u64(t, diaglog::st().warn, sizeof(t)); kstd::strcat_safe(t, " aviso(s) em ", sizeof(t));
        kstd::cat_u64(t, diaglog::st().lines, sizeof(t)); kstd::strcat_safe(t, " linhas", sizeof(t));
        row(md, "Registro do kernel", diaglog::st().err ? 2 : diaglog::st().warn ? 1 : 0, t);
    }
    md.append("\n");

    // ---------------- carregador --------------------------------------------
    md.append("## Carregador UEFI\n\n");
    code_block(md, bi.loader_log, bi.loader_log_len < sizeof(bi.loader_log) ? bi.loader_log_len : sizeof(bi.loader_log));

    // ---------------- inventario --------------------------------------------
    md.append("## Inventario do hardware\n\n");
    static const char* const CMDS[][2] = {
        {"Sistema", "sys"}, {"Processadores", "cpus"}, {"Memoria", "mem"},
        {"Drivers e dispositivos", "dispositivos"}, {"USB", "usb"}, {"NVMe", "nvme"}, {"Discos para instalacao", "instalar discos"},
        {"Bateria e energia", "bateria"}, {"Rede", "rede"}, {"Bluetooth", "bt"}, {"Tela", "tela"},
        {"Teclado", "teclado"}, {"Fuso horario", "fuso"}, {"Tempo ligado", "uptime"},
    };
    for (const auto& cmd : CMDS) run_cmd(c, md, cmd[0], cmd[1]);

    // ---------------- energia / Dell ---------------------------------------
    md.append("## CPU, energia e carregador\n\n");
    run_cmd(c, md, "Desempenho da CPU (PROCHOT, RAPL, motivos)", "desempenho");
    md.append("### Controlador embarcado (EC), somente leitura\n\n");
    md.append("Gere um relatorio com o carregador ligado e outro com ele desligado: os bytes que mudam mostram como o EC ve o adaptador e a carga.\n\n");
    {
        static acpiec::FieldMap fm;
        perfui::EcInfo e = perfui::ec_probe(bi.acpi_rsdp, fm);
        kbuf* mdp = &md;
        shelldrv::LineSink sink{mdp, [](void* x, const char* t, int) { kbuf& m = *static_cast<kbuf*>(x); m.append(t); m.append("\n"); }};
        perfui::ec_lines(e, fm, sink, true);
        md.append("\n");
    }
    if (kstd::contains(bi.smbios_product, "5558") || kstd::contains(bi.smbios_product, "Inspiron 15-5558")) inspiron5558(md);

    // ---------------- registro do kernel ------------------------------------
    kbuf log;
    diaglog::dump([&](const char* s, size_t n) { log.append(s, n); });
    md.append("## Linhas com erro ou aviso\n\n");
    problem_lines(md, log);
    md.append("## Caixa-Preta (Cliques, UI, Anomalias e Operacoes)\n\n");
    {
        kbuf fl_prob;
        flightlog::dump_problems([&](const char* s, size_t n) { fl_prob.append(s, n); });
        code_block(md, fl_prob.c_str(), fl_prob.size);
        fl_prob.release();
    }
    md.append("## Registro completo do kernel\n\n");
    md.append("Cada linha comeca com [segundos.milissegundos] desde o inicio do kernel.\n\n");
    code_block(md, log.c_str(), log.size);
    log.release();

    md.append("## Como usar este relatorio\n\n");
    md.append("1. No Windows, abra a unidade GIRAOS_DATA (ou C:\\GiraOS\\Logs, copiada pelo GiraOS Setup a cada logon).\n");
    md.append("2. Envie o arquivo `ultimo.md` ou o `diagnostico-*.md` da data do teste.\n");
    md.append("3. Para gerar um novo agora, no Terminal do GiraOS: `diagnostico`.\n");
}

inline bool write_vol(fat32::Volume& v, const char* dir, const char* name, const kbuf& md, char* path_out, size_t cap) {
    if (!v.is_mounted() || !v.device() || v.device()->read_only) return false;
    // cria a arvore (EFI/GiraOS/logs ou GiraOS-Logs)
    char part[80] = "";
    for (const char* p = dir;; ++p) {
        if (*p == '/' || !*p) { if (part[0] && !v.exists(part)) v.mkdir(part); if (!*p) break; }
        size_t l = kstd::strlen(part);
        if (l + 1 < sizeof(part)) { part[l] = *p; part[l + 1] = 0; }
    }
    char full[128];
    kstd::strcpy_safe(full, dir, sizeof(full)); kstd::strcat_safe(full, "/", sizeof(full)); kstd::strcat_safe(full, name, sizeof(full));
    bool ok = v.write_file(full, md.c_str(), md.size);
    char last[128];
    kstd::strcpy_safe(last, dir, sizeof(last)); kstd::strcat_safe(last, "/ultimo.md", sizeof(last));
    ok = v.write_file(last, md.c_str(), md.size) && ok;
    if (ok) kstd::strcpy_safe(path_out, full, cap);
    return ok;
}

inline int dump_acpi_tables(fat32::Volume& v, uint64_t rsdp) {
    static bool done = false;
    if (done || !v.is_mounted() || !v.device() || v.device()->read_only) return 0;
    done = true;
    if (!v.exists("GiraOS-Logs")) v.mkdir("GiraOS-Logs");
    if (!v.exists("GiraOS-Logs/acpi")) v.mkdir("GiraOS-Logs/acpi");
    int n = 0, ssdt = 0;
    auto put = [&](const uint8_t* t, uint32_t len) {
        char nm[64] = "GiraOS-Logs/acpi/";
        char sig[5] = {static_cast<char>(t[0]), static_cast<char>(t[1]), static_cast<char>(t[2]), static_cast<char>(t[3]), 0};
        for (char& ch : sig) if (ch && !((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'))) ch = '_';
        kstd::strcat_safe(nm, sig, sizeof nm);
        if (memcmp(t, "SSDT", 4) == 0) { kstd::cat_u64(nm, static_cast<uint64_t>(++ssdt), sizeof nm); }
        kstd::strcat_safe(nm, ".aml", sizeof nm);
        if (len <= (2u << 20) && v.write_file(nm, reinterpret_cast<const char*>(t), len)) ++n;
    };
    acpi::FadtPowerInfo fp = acpi::fadt_power(rsdp);
    if (fp.valid && fp.dsdt_addr) { uint32_t dl = 0; const uint8_t* d = acpi::validate_table(fp.dsdt_addr, dl); if (d) put(d, dl); }
    acpi::for_each_table(rsdp, [&](const uint8_t* t, uint32_t tl) { if (n < 40) put(t, tl); });
    char msg[96] = "[Diagnostico] tabelas ACPI salvas em GiraOS-Logs/acpi: ";
    kstd::cat_u64(msg, static_cast<uint64_t>(n), sizeof msg); kstd::strcat_safe(msg, "\n", sizeof msg);
    hal::serial_write(msg);
    return n;
}

inline WriteResult generate_and_write(Ctx& c) {
    WriteResult r{};
    kbuf md;
    build(c, md);
    r.bytes = md.size;
    char name[64] = "diagnostico-";
    char st[32]; stamp(wallclock::from_epoch(c.epoch_local), st, sizeof(st));
    kstd::strcat_safe(name, st, sizeof(name)); kstd::strcat_safe(name, ".md", sizeof(name));
    // 1. particao de dados (visivel no Windows)
    r.data = write_vol(fat32::native_data_volume(), "GiraOS-Logs", name, md, r.data_path, sizeof(r.data_path));
    // 2. volume de boot: ESP do Windows -> EFI/GiraOS/logs; pendrive -> GiraOS-Logs
    fat32::Volume& bv = fat32::native_boot_volume();
    const bool shared_esp = c.info->cfg_dualboot || bv.exists("EFI/Microsoft/Boot/bootmgfw.efi");
    if (&bv != &fat32::native_data_volume())
        r.boot = write_vol(bv, shared_esp ? "EFI/GiraOS/logs" : "GiraOS-Logs", shared_esp ? "ultimo-completo.md" : name, md, r.boot_path, sizeof(r.boot_path));
    // tabelas ACPI brutas (uma vez por boot), para analise offline com iasl -d
    if (r.data && c.info->acpi_rsdp) dump_acpi_tables(fat32::native_data_volume(), c.info->acpi_rsdp);
    // 3. dentro do GiraOS
    if (c.fs) {
        int logs = c.fs->mkdirs(OmniFS::ROOT, "/sistema/logs");
        if (logs >= 0) {
            int f = c.fs->resolve("/sistema/logs/ultimo.md", OmniFS::ROOT);
            if (f < 0) f = c.fs->create(logs, "ultimo.md", false, "");
            r.vfs = f >= 0 && c.fs->write_system(f, md.c_str(), md.size) == FsError::OK;
        }
    }
    char msg[200] = "[Diagnostico] relatorio de ";
    kstd::cat_u64(msg, r.bytes / 1024, sizeof(msg)); kstd::strcat_safe(msg, " KiB: dados=", sizeof(msg));
    kstd::strcat_safe(msg, r.data ? r.data_path : "nao", sizeof(msg)); kstd::strcat_safe(msg, " boot=", sizeof(msg));
    kstd::strcat_safe(msg, r.boot ? r.boot_path : "nao", sizeof(msg)); kstd::strcat_safe(msg, r.vfs ? " /sistema/logs/ultimo.md\n" : "\n", sizeof(msg));
    hal::serial_write(msg);
    md.release();
    return r;
}

} // namespace diag
