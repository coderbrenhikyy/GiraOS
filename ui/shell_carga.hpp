#pragma once
// GiraOS v3.0 — comando `carga` (Carga por Evidencia, arch/ec_charge.hpp).
// Interface de texto + configuracao persistida (/disco/config/carga.cfg) + aplicacao no boot.
// Padrao: ativar uma vez ("carga ativar") liga "carga boot on": a cada inicializacao o GiraOS tenta liberar a
// carga sozinho (somente se a assinatura do EC bater; senao fica so leitura). Tudo e reversivel.
#include "../include/types.hpp"
#include "../arch/ec_charge.hpp"
#include "../arch/acpi.hpp"
#include "../arch/power.hpp"
#if defined(__x86_64__)
#include "../arch/pci_access.hpp"
#endif
#include "shell_drivers.hpp"
#include "app_base.hpp"

namespace chargeui {
using shelldrv::LineSink;

inline uint32_t pci_rd32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) {
#if defined(__x86_64__)
    static pci::PortAccess pa; return pa.read32(b, d, f, o);
#else
    (void)b; (void)d; (void)f; (void)o; return 0xFFFFFFFFu;
#endif
}
inline bool s_ac() { return power::manager().snapshot().ac_online; }
inline int  s_pct() { return power::manager().snapshot().has_battery ? power::manager().snapshot().pct : -1; }
inline int32_t s_ma() { return power::manager().snapshot().current_ma; }
inline int  s_temp() { return power::manager().snapshot().cpu_temp_c; }

inline bool hypervisor() {
#if defined(__x86_64__)
    uint32_t a = 1, b = 0, c = 0, d = 0; asm volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d)); return (c >> 31) & 1;
#else
    return false;
#endif
}

inline bool& probed() { static bool p = false; return p; }
inline bool ensure_probe(const BootInfo* info) {
    ecchg::Manager& m = ecchg::manager();
    if (probed()) return m.allowed();
    probed() = true;
    ecchg::Ops o{}; o.inb = acpiec::ops().inb; o.outb = acpiec::ops().outb; o.pci_read32 = pci_rd32;
    ecchg::Sensors s{}; s.ac_present = s_ac; s.battery_pct = s_pct; s.charge_ma = s_ma; s.temp_c = s_temp;
    m.set_backends(o, s);
    bool has_ec = false;
    if (info && info->acpi_rsdp) {
        has_ec = acpi::scan_power_devices(info->acpi_rsdp).has_ec;
        acpi::EcdtInfo ec = acpi::ecdt(info->acpi_rsdp);
        if (ec.valid && ec.cmd_space == 1 && ec.data_space == 1 && ec.cmd_addr && ec.cmd_addr < 0x10000 && ec.data_addr < 0x10000) {
            acpiec::Ports p; p.cmd = static_cast<uint16_t>(ec.cmd_addr); p.data = static_cast<uint16_t>(ec.data_addr); m.set_ec_ports(p);
        }
    }
    const bool machine = info && kstd::contains(info->smbios_product, "5558");
    return m.probe(machine, hypervisor(), has_ec);
}

// ---------- configuracao ----------
inline void cfg_serialize(const ecchg::Config& c, kbuf& b) {
    char l[64];
    auto kv = [&](const char* k, int64_t v) { kstd::strcpy_safe(l, k, sizeof l); kstd::strcat_safe(l, "=", sizeof l); kstd::cat_i64(l, v, sizeof l); kstd::strcat_safe(l, "\n", sizeof l); b.append(l, kstd::strlen(l)); };
    const char* h = "GIRAOS-CARGA 1\n"; b.append(h, kstd::strlen(h));
    kv("ativo", c.enabled); kv("corrente_ma", c.target_ma); kv("bq_id", c.bq_id); kv("temp_max", c.temp_limit_c); kv("prova_ms", c.prove_ms);
}
inline bool cfg_parse(const char* s, size_t n, ecchg::Config& c) {
    if (!s || n < 15 || !kstd::starts_with(s, "GIRAOS-CARGA 1")) return false;
    ecchg::Config o{}; size_t i = 0;
    while (i < n) {
        size_t e = i; while (e < n && s[e] != '\n') ++e;
        char line[64]; size_t L = e - i < 63 ? e - i : 63; for (size_t k = 0; k < L; ++k) line[k] = s[i + k]; line[L] = 0;
        char* eq = nullptr; for (char* p = line; *p; ++p) if (*p == '=') { eq = p; break; }
        if (eq) {
            *eq = 0; int64_t x = 0; for (const char* v = eq + 1; *v >= '0' && *v <= '9'; ++v) { x = x * 10 + (*v - '0'); if (x > 10000000) break; }
            if (kstd::streq(line, "ativo")) o.enabled = x != 0;
            else if (kstd::streq(line, "corrente_ma")) o.target_ma = (x >= 128 && x <= ecchg::MAX_CHARGE_MA) ? static_cast<uint32_t>(x) : 1024;
            else if (kstd::streq(line, "bq_id")) o.bq_id = static_cast<uint32_t>(x & 0xFFFF);
            else if (kstd::streq(line, "temp_max")) o.temp_limit_c = (x >= 50 && x <= 95) ? static_cast<int>(x) : 85;
            else if (kstd::streq(line, "prova_ms")) o.prove_ms = (x >= 5000 && x <= 120000) ? static_cast<uint32_t>(x) : 20000;
        }
        i = e + 1;
    }
    c = o; return true;
}
inline bool cfg_load(OmniFS& fs, ecchg::Config& c) {
    int f = fs.resolve("/disco/config/carga.cfg", OmniFS::ROOT);
    if (f < 0) return false;
    return cfg_parse(fs.node(f).content, static_cast<size_t>(fs.node(f).size_bytes), c);
}
inline bool cfg_save(OmniFS& fs, const ecchg::Config& c, const BootInfo* info) {
    kbuf b; cfg_serialize(c, b);
    int d = fs.mkdirs(OmniFS::ROOT, "/disco/config"); bool ok = d >= 0;
    int f = ok ? fs.find_child(d, "carga.cfg") : -1;
    if (ok && f < 0) f = fs.create(d, "carga.cfg", false, "");
    ok = f >= 0 && fs.write_bin(f, b.data, b.size, false) == FsError::OK;
    if (ok) persist_to_boot_volume(fs, info, f);
    b.release(); return ok;
}

inline void hex4(char* d, uint32_t v, size_t cap) {
    const char* H = "0123456789ABCDEF"; char t[8] = {'0', 'x', H[(v >> 12) & 15], H[(v >> 8) & 15], H[(v >> 4) & 15], H[v & 15], 0, 0};
    kstd::strcat_safe(d, t, cap);
}

// ---------- relatorio: "Verificar meu notebook" (somente leitura) ----------
inline void verify(const BootInfo* info, const LineSink& out) {
    ensure_probe(info); ecchg::Manager& m = ecchg::manager(); char l[200];
    auto row = [&](bool ok, const char* t) { kstd::strcpy_safe(l, ok ? "[OK]  " : "[--]  ", sizeof l); kstd::strcat_safe(l, t, sizeof l); out.out(l, ok ? 1 : 2); };
    row(m.allowed(), m.allowed() ? "Inspiron 5558 real, com EC (escrita permitida so nos offsets da lista)" : m.last());
    if (!m.allowed()) return;
    row(s_ac(), "Adaptador conectado");
    kstd::strcpy_safe(l, "Bateria: ", sizeof l); if (s_pct() >= 0) { kstd::cat_i64(l, s_pct(), sizeof l); kstd::strcat_safe(l, "%", sizeof l); } else kstd::strcat_safe(l, "ausente/desconhecida", sizeof l);
    row(s_pct() >= 0, l);
    ecchg::Snapshot s = m.read();
    kstd::strcpy_safe(l, "EC: 0x07=", sizeof l); hex4(l, s.ec07, sizeof l); kstd::strcat_safe(l, " 0x3B=", sizeof l); hex4(l, s.ec3b, sizeof l);
    kstd::strcat_safe(l, s.signature_blocked ? " (assinatura de carga BLOQUEADA, a esperada)" : (s.signature_open ? " (carga ja liberada)" : " (assinatura diferente da esperada: nada sera escrito)"), sizeof l);
    row(s.ec_ok && (s.signature_blocked || s.signature_open), l);
    kstd::strcpy_safe(l, "Carregador BQ (SMBus 0x09): ", sizeof l);
    if (!m.smbus().ok) { kstd::strcat_safe(l, m.smbus().why, sizeof l); row(false, l); }
    else { kstd::strcat_safe(l, "ID lido ", sizeof l); hex4(l, s.bq_id, sizeof l); kstd::strcat_safe(l, s.bq_ok ? " (reconhecido)" : " (diferente do esperado: nao escreve)", sizeof l); row(s.bq_ok, l); }
    if (s.bq_ok) { kstd::strcpy_safe(l, "BQ: ChargeOption=", sizeof l); hex4(l, s.bq_opt, sizeof l); kstd::strcat_safe(l, " ChargeCurrent=", sizeof l); kstd::cat_u64(l, ecchg::decode_ma(s.bq_cur), sizeof l); kstd::strcat_safe(l, " mA", sizeof l); out.out(l); }
}

inline void status(const BootInfo* info, const LineSink& out) {
    ensure_probe(info); ecchg::Manager& m = ecchg::manager(); char l[200];
    kstd::strcpy_safe(l, "Carga: ", sizeof l); kstd::strcat_safe(l, ecchg::state_name(m.state()), sizeof l);
    kstd::strcat_safe(l, " — ", sizeof l); kstd::strcat_safe(l, m.last()[0] ? m.last() : "pronto", sizeof l); out.out(l, m.state() == ecchg::State::HOLD ? 1 : 0);
    kstd::strcpy_safe(l, "Bateria ", sizeof l); if (s_pct() >= 0) { kstd::cat_i64(l, s_pct(), sizeof l); kstd::strcat_safe(l, "%", sizeof l); } else kstd::strcat_safe(l, "?", sizeof l);
    kstd::strcat_safe(l, ", corrente ", sizeof l); kstd::cat_i64(l, s_ma(), sizeof l); kstd::strcat_safe(l, " mA (+ carregando), reaplicacoes ", sizeof l); kstd::cat_u64(l, static_cast<uint64_t>(m.reapplied()), sizeof l); out.out(l);
}

inline void help(const LineSink& out) {
    out.out("carga                       estado da carga (corrente real, degrau, reaplicacoes)");
    out.out("carga verificar             SOMENTE LEITURA: confere modelo, adaptador, bateria, assinatura do EC e ID do BQ");
    out.out("carga ativar [mA]           tenta liberar a carga (degraus EC -> BQ), so se a assinatura bater; liga o boot automatico");
    out.out("carga desativar             restaura EXATAMENTE os valores originais e desliga o boot automatico");
    out.out("carga boot on|off           aplicar sozinho em todo boot (padrao: on depois de um 'ativar' que funcionou)");
    out.out("carga corrente <128..3008>  corrente de carga pedida ao BQ (padrao 1024 mA; arredonda a 64 mA)");
    out.out("carga bqid <0xNNNN>         ID esperado do BQ em 0xFE (conferir no datasheet; so apos 'carga verificar')");
    out.out("Nunca altera tensao de carga. Sem assinatura do EC o comando so le. Teste real: docs/CARGA-INSPIRON-5558.md", 2);
}

inline uint32_t parse_num(const char* s, uint32_t def) {
    if (!s || !*s) return def;
    uint32_t v = 0;
    const bool hx = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    if (hx) s += 2;
    for (; *s; ++s) { int d = (*s >= '0' && *s <= '9') ? *s - '0' : (hx && *s >= 'a' && *s <= 'f') ? *s - 'a' + 10 : (hx && *s >= 'A' && *s <= 'F') ? *s - 'A' + 10 : -1; if (d < 0) return def; v = v * (hx ? 16u : 10u) + static_cast<uint32_t>(d); if (v > 0xFFFFFF) return def; }
    return v;
}

// Boot: aplica a configuracao salva (uma vez) quando "ativo".
inline bool apply_saved(OmniFS& fs, const BootInfo* info, uint32_t now_ms, const LineSink& out) {
    // Padrao "ja liga carregando": sem cfg salvo, o Inspiron 5558 tenta sozinho (assinatura do EC + adaptador +
    // bateria + corrente medida). `carga boot off` desliga; um cfg com ativo=0 e respeitado.
    ecchg::Config c{}; const bool has_cfg = cfg_load(fs, c);
    if (!ensure_probe(info)) { if (has_cfg && c.enabled) out.out("[carga] boot: indisponivel nesta maquina", 0); return false; }
    if (!has_cfg) c.enabled = true;
    if (!c.enabled) return false;
    ecchg::manager().enable(c, now_ms);
    char l[200]; kstd::strcpy_safe(l, "[carga] boot: ", sizeof l); kstd::strcat_safe(l, ecchg::manager().last(), sizeof l); out.out(l, ecchg::manager().state() == ecchg::State::FAILED ? 2 : 1);
    return true;
}

inline void cmd(int argc, char** argv, OmniFS* fs, const BootInfo* info, uint32_t now_ms, const LineSink& out) {
    ecchg::Manager& m = ecchg::manager();
    if (argc < 2 || shelldrv::arg_is(argv[1], "status")) { status(info, out); return; }
    const char* sub = argv[1]; const char* arg = argc >= 3 ? argv[2] : "";
    if (shelldrv::arg_is(sub, "ajuda") || shelldrv::arg_is(sub, "help")) { help(out); return; }
    if (shelldrv::arg_is(sub, "verificar") || shelldrv::arg_is(sub, "verify")) { verify(info, out); return; }
    ecchg::Config c = m.config(); if (fs) { ecchg::Config sv{}; if (cfg_load(*fs, sv)) c = sv; }
    bool save = false;
    if (shelldrv::arg_is(sub, "ativar") || shelldrv::arg_is(sub, "on")) {
        if (*arg) { uint32_t ma = parse_num(arg, 0); if (ma < 128 || ma > ecchg::MAX_CHARGE_MA) { out.out("uso: carga ativar [128..3008 mA]", 2); return; } c.target_ma = ma; }
        ensure_probe(info);
        if (m.enable(c, now_ms)) { c.enabled = true; save = true; out.out("Degrau 1 aplicado; medindo a corrente de carga (ate ~40 s). Use `carga` para acompanhar.", 1); }
        else { char l[200]; kstd::strcpy_safe(l, "Nao ativado: ", sizeof l); kstd::strcat_safe(l, m.last(), sizeof l); out.out(l, 2); return; }
    } else if (shelldrv::arg_is(sub, "desativar") || shelldrv::arg_is(sub, "off") || shelldrv::arg_is(sub, "restaurar")) {
        ensure_probe(info); m.disable(); c.enabled = false; save = true; out.out("Valores originais do EC/BQ restaurados; boot automatico desligado.", 1);
    } else if (shelldrv::arg_is(sub, "boot")) {
        if (shelldrv::arg_is(arg, "on")) c.enabled = true; else if (shelldrv::arg_is(arg, "off")) c.enabled = false; else { out.out("uso: carga boot on|off", 2); return; }
        save = true;
    } else if (shelldrv::arg_is(sub, "corrente")) {
        uint32_t ma = parse_num(arg, 0); if (ma < 128 || ma > ecchg::MAX_CHARGE_MA) { out.out("uso: carga corrente <128..3008>", 2); return; } c.target_ma = ma; save = true;
    } else if (shelldrv::arg_is(sub, "bqid")) {
        uint32_t id = parse_num(arg, 0xFFFFFFFF); if (id > 0xFFFF) { out.out("uso: carga bqid 0x0040", 2); return; } c.bq_id = id; save = true;
    } else { help(out); return; }
    if (save && fs) { const bool ok = cfg_save(*fs, c, info); out.out(ok ? "Configuracao salva em /disco/config/carga.cfg." : "AVISO: nao foi possivel salvar /disco/config/carga.cfg", ok ? 0 : 2); }
}

} // namespace chargeui
