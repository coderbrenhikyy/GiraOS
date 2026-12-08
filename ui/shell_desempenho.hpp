#pragma once
// GiraOS Elite v2.6 — comandos `desempenho` (estilo ThrottleStop) e `ec` (leitura do EC).
// A logica de hardware esta em arch/intel_pm.hpp e arch/acpi_ec.hpp; aqui ficam a interface de
// texto, a configuracao persistida (/disco/config/desempenho.cfg) e o relatorio do EC.
#include "../include/types.hpp"
#include "../arch/intel_pm.hpp"
#include "../arch/acpi_ec.hpp"
#include "../arch/acpi.hpp"
#include "shell_drivers.hpp"
#include "app_base.hpp"

namespace perfui {
using shelldrv::LineSink;

inline constexpr const char* CFG_DIR = "/disco/config";
inline constexpr const char* CFG_NAME = "desempenho.cfg";

inline void cat_w(char* d, double w, size_t cap) {        // "12.5"
    if (w < 0) { kstd::strcat_safe(d, "-", cap); w = -w; }
    const uint64_t t = static_cast<uint64_t>(w * 10.0 + 0.5);
    kstd::cat_u64(d, t / 10, cap); kstd::strcat_safe(d, ".", cap); kstd::cat_u64(d, t % 10, cap);
}
inline void cat_hex(char* d, uint64_t v, int digits, size_t cap) {
    char t[20]; int n = 0;
    for (int i = digits - 1; i >= 0; --i) { const int x = static_cast<int>((v >> (i * 4)) & 0xF); t[n++] = static_cast<char>(x < 10 ? '0' + x : 'A' + x - 10); }
    t[n] = 0; kstd::strcat_safe(d, t, cap);
}

// ---------- configuracao ----------
inline void cfg_serialize(const intelpm::Config& c, kbuf& b) {
    char l[64];
    auto kv = [&](const char* k, int64_t v) { kstd::strcpy_safe(l, k, sizeof l); kstd::strcat_safe(l, "=", sizeof l); kstd::cat_i64(l, v, sizeof l); kstd::strcat_safe(l, "\n", sizeof l); b.append(l, kstd::strlen(l)); };
    const char* h = "GIRAOS-DESEMPENHO 1\n"; b.append(h, kstd::strlen(h));
    kv("ativo", c.enabled); kv("auto", c.auto_boot); kv("bd_prochot_off", c.bd_prochot_off); kv("modulacao_off", c.clock_mod_off);
    kv("turbo", c.turbo_on); kv("pl1_dw", static_cast<int64_t>(c.pl1_w * 10 + 0.5)); kv("pl2_dw", static_cast<int64_t>(c.pl2_w * 10 + 0.5));
    kv("margem_c", c.guard_margin_c); kv("carregador_w", c.adapter_w);
}
inline bool cfg_parse(const char* s, size_t n, intelpm::Config& c) {
    if (!s || n < 19 || !kstd::starts_with(s, "GIRAOS-DESEMPENHO 1")) return false;
    intelpm::Config o{};
    size_t i = 0;
    while (i < n) {
        size_t e = i; while (e < n && s[e] != '\n') ++e;
        char line[64]; size_t L = e - i < 63 ? e - i : 63;
        for (size_t k = 0; k < L; ++k) line[k] = s[i + k];
        line[L] = 0;
        char* eq = nullptr; for (char* p = line; *p; ++p) if (*p == '=') { eq = p; break; }
        if (eq) {
            *eq = 0; const char* v = eq + 1; int64_t x = 0; bool neg = false;
            if (*v == '-') { neg = true; ++v; }
            while (*v >= '0' && *v <= '9') { x = x * 10 + (*v - '0'); if (x > 100000) break; ++v; }
            if (neg) x = -x;
            if (kstd::streq(line, "ativo")) o.enabled = x != 0;
            else if (kstd::streq(line, "auto")) o.auto_boot = x != 0;
            else if (kstd::streq(line, "bd_prochot_off")) o.bd_prochot_off = x != 0;
            else if (kstd::streq(line, "modulacao_off")) o.clock_mod_off = x != 0;
            else if (kstd::streq(line, "turbo")) o.turbo_on = x != 0;
            else if (kstd::streq(line, "pl1_dw")) o.pl1_w = x > 0 ? static_cast<double>(x) / 10.0 : 0;
            else if (kstd::streq(line, "pl2_dw")) o.pl2_w = x > 0 ? static_cast<double>(x) / 10.0 : 0;
            else if (kstd::streq(line, "margem_c")) o.guard_margin_c = (x >= 2 && x <= 30) ? static_cast<int>(x) : 5;
            else if (kstd::streq(line, "carregador_w")) o.adapter_w = (x >= 0 && x <= 330) ? static_cast<int>(x) : 0;
        }
        i = e + 1;
    }
    c = o;
    return true;
}
inline bool cfg_load(OmniFS& fs, intelpm::Config& c) {
    int f = fs.resolve("/disco/config/desempenho.cfg", OmniFS::ROOT);
    if (f < 0) return false;
    return cfg_parse(fs.node(f).content, static_cast<size_t>(fs.node(f).size_bytes), c);
}
inline bool cfg_save(OmniFS& fs, const intelpm::Config& c, const BootInfo* info) {
    kbuf b; cfg_serialize(c, b);
    int d = fs.mkdirs(OmniFS::ROOT, CFG_DIR);
    bool ok = d >= 0;
    int f = ok ? fs.find_child(d, CFG_NAME) : -1;
    if (ok && f < 0) f = fs.create(d, CFG_NAME, false, "");
    ok = f >= 0 && fs.write_bin(f, b.data, b.size, false) == FsError::OK;
    if (ok) persist_to_boot_volume(fs, info, f);
    b.release();
    return ok;
}

// P2-11 (definidas abaixo, declaradas aqui porque status() as usa): inibicao do automatico
// em memoria para a sessao, quando o cfg_save falha.
inline bool& session_inhibit();
inline bool& session_inhibit_unsaved();

// ---------- estado ----------
inline void status(const LineSink& out) {
    intelpm::Manager& m = intelpm::manager();
    char l[200];
    if (!m.cpu().supported) {
        kstd::strcpy_safe(l, "Desempenho: indisponivel nesta maquina — ", sizeof l); kstd::strcat_safe(l, m.cpu().why, sizeof l);
        out.out(l, 2); return;
    }
    intelpm::Status s = m.read();
    kstd::strcpy_safe(l, "CPU Intel ", sizeof l); kstd::strcat_safe(l, m.cpu().gen, sizeof l);
    kstd::strcat_safe(l, " (modelo 0x", sizeof l); cat_hex(l, m.cpu().model, 2, sizeof l); kstd::strcat_safe(l, "), TjMax ", sizeof l);
    kstd::cat_i64(l, s.tjmax, sizeof l); kstd::strcat_safe(l, " C", sizeof l); out.out(l);
    kstd::strcpy_safe(l, "Temperatura: nucleo 0 ", sizeof l); kstd::cat_i64(l, s.temp_c, sizeof l);
    kstd::strcat_safe(l, " C, pacote ", sizeof l); kstd::cat_i64(l, s.pkg_temp_c, sizeof l); kstd::strcat_safe(l, " C", sizeof l);
    out.out(l, s.temp_c >= s.tjmax - 10 ? 2 : 0);
    kstd::strcpy_safe(l, "Frequencia: razao atual ", sizeof l); kstd::cat_u64(l, s.ratio_now, sizeof l);
    kstd::strcat_safe(l, " (", sizeof l); kstd::cat_u64(l, s.ratio_now * 100ull, sizeof l); kstd::strcat_safe(l, " MHz), base ", sizeof l);
    kstd::cat_u64(l, s.ratio_base * 100ull, sizeof l); kstd::strcat_safe(l, " MHz, minima ", sizeof l); kstd::cat_u64(l, s.ratio_min * 100ull, sizeof l);
    kstd::strcat_safe(l, " MHz", sizeof l);
    if (s.freq_eff_mhz > 0) { kstd::strcat_safe(l, ", efetiva ", sizeof l); kstd::cat_u64(l, static_cast<uint64_t>(s.freq_eff_mhz), sizeof l); kstd::strcat_safe(l, " MHz", sizeof l); }
    if (s.c0_pct >= 0) { kstd::strcat_safe(l, ", C0% ", sizeof l); kstd::cat_u64(l, static_cast<uint64_t>(s.c0_pct + 0.5), sizeof l); }
    kstd::strcat_safe(l, " (FID ", sizeof l); kstd::cat_u64(l, s.ratio_now, sizeof l); kstd::strcat_safe(l, ")", sizeof l);
    const bool stuck = s.ratio_base && s.ratio_now && s.ratio_now <= s.ratio_min + 1 && s.prochot_now;
    out.out(l, stuck ? 2 : 0);
    kstd::strcpy_safe(l, "BD PROCHOT: ", sizeof l); kstd::strcat_safe(l, s.bd_prochot ? "LIGADO (a CPU obedece o sinal externo do EC)" : "desligado (sinal externo ignorado)", sizeof l);
    kstd::strcat_safe(l, "; PROCHOT agora: ", sizeof l); kstd::strcat_safe(l, s.prochot_now ? "ATIVO" : "inativo", sizeof l);
    out.out(l, s.bd_prochot && s.prochot_now ? 2 : 1);
    kstd::strcpy_safe(l, "Modulacao de clock: ", sizeof l); kstd::strcat_safe(l, s.clock_mod ? "LIGADA" : "desligada", sizeof l);
    if (s.clock_mod) { kstd::strcat_safe(l, " (Mod ", sizeof l); kstd::cat_i64(l, s.clock_mod_pct, sizeof l); kstd::strcat_safe(l, "%)", sizeof l); }
    else kstd::strcat_safe(l, " (Mod 100%)", sizeof l);
    kstd::strcat_safe(l, "; turbo: ", sizeof l); kstd::strcat_safe(l, s.turbo_disabled ? "BLOQUEADO" : "liberado", sizeof l); out.out(l, s.clock_mod || s.turbo_disabled ? 2 : 0);
    if (s.rapl.ok) {
        kstd::strcpy_safe(l, "RAPL: TDP ", sizeof l); cat_w(l, s.rapl.tdp_w, sizeof l); kstd::strcat_safe(l, " W, PL1 ", sizeof l); cat_w(l, s.rapl.pl1_w, sizeof l);
        kstd::strcat_safe(l, " W, PL2 ", sizeof l); cat_w(l, s.rapl.pl2_w, sizeof l); kstd::strcat_safe(l, " W", sizeof l);
        if (s.rapl.locked) kstd::strcat_safe(l, " (travado pelo BIOS)", sizeof l);
        if (s.pkg_power_w >= 0) { kstd::strcat_safe(l, "; consumo do pacote ", sizeof l); cat_w(l, s.pkg_power_w, sizeof l); kstd::strcat_safe(l, " W", sizeof l); }
        out.out(l);
    }
    kstd::strcpy_safe(l, "Motivos de limitacao:", sizeof l);
    const intelpm::Reasons& r = s.reasons;
    if (r.prochot) kstd::strcat_safe(l, " PROCHOT", sizeof l);
    if (r.thermal) kstd::strcat_safe(l, " termico", sizeof l);
    if (r.pl1) kstd::strcat_safe(l, " PL1", sizeof l);
    if (r.pl2) kstd::strcat_safe(l, " PL2", sizeof l);
    if (r.vr) kstd::strcat_safe(l, " regulador(VR)", sizeof l);
    if (r.edp) kstd::strcat_safe(l, " EDP", sizeof l);
    if (!(r.prochot || r.thermal || r.pl1 || r.pl2 || r.vr || r.edp)) kstd::strcat_safe(l, " nenhum", sizeof l);
    if (r.prochot_log) kstd::strcat_safe(l, " (PROCHOT ja ocorreu desde o boot)", sizeof l);
    out.out(l, r.prochot ? 2 : 0);
    kstd::strcpy_safe(l, "Controle do GiraOS: ", sizeof l);
    kstd::strcat_safe(l, m.active() ? "ATIVO, vigia termico ligado (restaura em TjMax-" : "inativo (valores do firmware)", sizeof l);
    if (m.active()) { kstd::cat_i64(l, m.config().guard_margin_c, sizeof l); kstd::strcat_safe(l, " C)", sizeof l); }
    out.out(l, m.active() ? 1 : 0);
    // P1-5: contador de "ultima guarda" visivel. Sem desktop nao ha guarda por software
    // garantida (o cao-de-guarda roda no laco ocioso do kernel; sem nucleo ocioso, so o TCC).
    if (m.active()) {
        const int64_t age = m.last_guard_age_ms();
        kstd::strcpy_safe(l, "Ultima guarda termica: ", sizeof l);
        if (age >= 0) { kstd::strcat_safe(l, "ha ", sizeof l); kstd::cat_i64(l, age, sizeof l); kstd::strcat_safe(l, " ms (cao-de-guarda restaura se > 2 s sem guarda)", sizeof l); }
        else kstd::strcat_safe(l, "ainda nao rodada nesta sessao", sizeof l);
        out.out(l, age > 2000 ? 2 : 0);
    }
    if (session_inhibit_unsaved()) out.out("AVISO: o automatico foi desligado nesta sessao, mas a inibicao NAO foi salva em /disco/config/desempenho.cfg (vale so ate o desligamento).", 2);
    if (m.last_event()[0]) { kstd::strcpy_safe(l, "Ultimo evento: ", sizeof l); kstd::strcat_safe(l, m.last_event(), sizeof l); out.out(l, m.guard_tripped() ? 2 : 0); }
    if (stuck && !m.active())
        out.out("Diagnostico: CPU presa na frequencia minima por PROCHOT externo — tipico de carregador Dell nao identificado. Use: desempenho ligar", 2);
}

inline void help(const LineSink& out) {
    out.out("desempenho                     estado (frequencia, temperatura, PROCHOT, PL1/PL2, motivos)");
    out.out("desempenho ligar               desliga BD PROCHOT e modulacao, libera turbo; vigia termico ativo; passa a aplicar em todo boot");
    out.out("desempenho desligar|restaurar  volta exatamente aos valores do firmware e inibe o automatico ate `desempenho boot on`");
    out.out("desempenho prochot on|off      so o BD PROCHOT");
    out.out("desempenho pl1 <W> | pl2 <W>   limites de potencia (0 = firmware); limitados pela fisica");
    out.out("desempenho carregador <W>      potencia real do carregador (protege PL2: W x 0,85 - 10)");
    out.out("desempenho boot on|off         aplicar automaticamente ao iniciar (salvo em /disco/config); `boot off` tambem inibe o automatico do 5558");
    out.out("desempenho margem <C>          margem do vigia termico (2..30, padrao 5)");
    out.out("Nao faz a bateria carregar: isso e decidido pelo EC da Dell (ver tools/dell_adaptador_id).", 2);
}

inline int parse_int(const char* s, int def) {
    if (!s || !*s) return def;
    int v = 0; bool any = false;
    for (; *s >= '0' && *s <= '9'; ++s) { v = v * 10 + (*s - '0'); any = true; if (v > 100000) return def; }
    return any && !*s ? v : def;
}

// Decisao pura do automatico (A1, testavel): o auto so dispara no Inspiron 5558, quando o
// diagnostico diz que o EC esta limitando a CPU, e nunca quando o usuario inibiu (auto=0).
inline bool auto_wanted(bool has_cfg, bool cfg_enabled, bool auto_boot, bool is_5558, bool suspected) {
    if (has_cfg && cfg_enabled) return false;   // caminho do cfg salvo, nao do auto
    if (has_cfg && !auto_boot) return false;    // `desempenho boot off` inibe o automatico
    return is_5558 && suspected;
}

// P2-9: porta de identidade ancorada — fabricante Dell (SMBIOS tipo 1) + produto exato
// "Inspiron 5558". Uma substring solta "5558" nao basta.
inline bool is_inspiron_5558(const BootInfo* info) {
    if (!info) return false;
    return kstd::contains(info->smbios_maker, "Dell") && kstd::contains(info->smbios_product, "Inspiron 5558");
}

// P2-11: inibicao do automatico em memoria para a sessao. Se o cfg_save falhar (volume
// so-leitura), o opt-out do usuario continua valendo ate o desligamento, e o status avisa.
inline bool& session_inhibit() { static bool v = false; return v; }
inline bool& session_inhibit_unsaved() { static bool v = false; return v; }

// Aplica a configuracao salva (chamado uma vez no boot). Devolve true se aplicou.
// A1 — sem cfg, ou com ativo=0 e auto permitido, no Inspiron 5558 com ec_throttle_suspected:
// aplica EM MEMORIA (sem gravar cfg — deteccao nao vira persistencia silenciosa) e registra
// no serial. `desempenho boot off` (auto=0) inibe o automatico; `desempenho desligar` tambem.
inline bool apply_saved(OmniFS& fs, const LineSink& out, const BootInfo* info = nullptr) {
    if (session_inhibit()) return false;   // P2-11: inibicao em memoria vale mesmo sem cfg
    intelpm::Config c{};
    const bool has_cfg = cfg_load(fs, c);
    if (has_cfg && c.enabled) {
        char msg[200] = "";
        const bool ok = intelpm::manager().configure(c, msg, sizeof msg);
        char l[240]; kstd::strcpy_safe(l, "[desempenho] boot: ", sizeof l); kstd::strcat_safe(l, msg, sizeof l);
        out.out(l, ok ? 1 : 3);
        return ok;
    }
    const bool is_5558 = is_inspiron_5558(info);
    const bool suspected = intelpm::manager().cpu().supported &&
                           intelpm::manager().diagnose_bd_prochot().ec_throttle_suspected;
    if (!auto_wanted(has_cfg, has_cfg && c.enabled, c.auto_boot, is_5558, suspected)) return false;
    intelpm::Config a{};
    a.enabled = true; a.bd_prochot_off = true; a.clock_mod_off = true; a.turbo_on = true;
    a.guard_margin_c = has_cfg ? c.guard_margin_c : 5;
    a.adapter_w = has_cfg ? c.adapter_w : 0;
    char msg[200] = "";
    const bool ok = intelpm::manager().configure(a, msg, sizeof msg);
    char l[240]; kstd::strcpy_safe(l, "[desempenho] auto: EC limitando a CPU no ", sizeof l);
    if (info) { kstd::strcat_safe(l, info->smbios_maker, sizeof l); kstd::strcat_safe(l, " ", sizeof l); kstd::strcat_safe(l, info->smbios_product, sizeof l); }
    kstd::strcat_safe(l, "; ", sizeof l);
    kstd::strcat_safe(l, msg, sizeof l);
    kstd::strcat_safe(l, " (em memoria; `desempenho boot off` inibe, `desempenho desligar` restaura)", sizeof l);
    out.out(l, ok ? 1 : 3);
    return ok;
}

inline void cmd(int argc, char** argv, OmniFS* fs, const BootInfo* info, const LineSink& out) {
    intelpm::Manager& m = intelpm::manager();
    if (argc < 2 || shelldrv::arg_is(argv[1], "status")) { status(out); return; }
    if (shelldrv::arg_is(argv[1], "ajuda") || shelldrv::arg_is(argv[1], "help")) { help(out); return; }
    intelpm::Config c = m.config();
    if (fs) { intelpm::Config saved{}; if (cfg_load(*fs, saved)) c = saved; }
    const char* sub = argv[1];
    const char* arg = argc >= 3 ? argv[2] : "";
    bool apply = false, restore = false;
    // A2 — `desempenho ligar` passa a implicar boot: quem liga quer o desbloqueio em todo boot.
    if (shelldrv::arg_is(sub, "ligar") || shelldrv::arg_is(sub, "on")) { c.bd_prochot_off = true; c.clock_mod_off = true; c.turbo_on = true; c.enabled = true; c.auto_boot = true; apply = true; }
    else if (shelldrv::arg_is(sub, "desligar") || shelldrv::arg_is(sub, "restaurar") || shelldrv::arg_is(sub, "off")) { restore = true; }
    else if (shelldrv::arg_is(sub, "prochot")) {
        if (shelldrv::arg_is(arg, "off")) { c.bd_prochot_off = true; apply = true; }
        else if (shelldrv::arg_is(arg, "on")) { c.bd_prochot_off = false; apply = true; }
        else { out.out("uso: desempenho prochot on|off", 2); return; }
    } else if (shelldrv::arg_is(sub, "pl1") || shelldrv::arg_is(sub, "pl2")) {
        const int w = parse_int(arg, -1);
        if (w < 0 || w > 200) { out.out("uso: desempenho pl1|pl2 <watts 0..200>", 2); return; }
        if (sub[2] == '1') c.pl1_w = w; else c.pl2_w = w;
        apply = true;
    } else if (shelldrv::arg_is(sub, "carregador")) {
        const int w = parse_int(arg, -1);
        if (w < 0 || w > 330) { out.out("uso: desempenho carregador <watts da etiqueta, ex. 65>", 2); return; }
        c.adapter_w = w; apply = m.active();
    } else if (shelldrv::arg_is(sub, "margem")) {
        const int g = parse_int(arg, -1);
        if (g < 2 || g > 30) { out.out("uso: desempenho margem <2..30>", 2); return; }
        c.guard_margin_c = g; apply = m.active();
    } else if (shelldrv::arg_is(sub, "boot")) {
        if (shelldrv::arg_is(arg, "on")) { c.enabled = true; c.auto_boot = true; }
        else if (shelldrv::arg_is(arg, "off")) { c.enabled = false; c.auto_boot = false; }
        else { out.out("uso: desempenho boot on|off", 2); return; }
    } else { help(out); return; }

    if (!m.cpu().supported && (apply || restore)) {
        char l[160]; kstd::strcpy_safe(l, "Nao aplicado: ", sizeof l); kstd::strcat_safe(l, m.cpu().why, sizeof l); out.out(l, 2);
    } else if (restore) {
        m.restore_firmware("restaurado pelo usuario");
        out.out("Valores do firmware restaurados (BD PROCHOT, modulacao, turbo e PL1/PL2 originais).", 1);
    } else if (apply) {
        char msg[200] = "";
        const bool ok = m.configure(c, msg, sizeof msg);
        out.out(msg, ok ? 1 : 3);
        if (c.adapter_w == 0) out.out("Dica: informe a potencia do carregador (desempenho carregador 65) para limitar o PL2 com seguranca.", 0);
    }
    if (fs) {
        // `desligar`/`restaurar` e uma decisao explicita do usuario: inibe tambem o automatico
        // ate um `desempenho boot on` (senao o auto desfaria o restore no proximo boot).
        // P2-11: a inibicao vale em memoria mesmo que o cfg_save falhe.
        if (restore) { c.enabled = false; c.auto_boot = false; session_inhibit() = true; }
        else if (shelldrv::arg_is(sub, "boot")) session_inhibit() = !c.auto_boot;
        else if (shelldrv::arg_is(sub, "ligar") || shelldrv::arg_is(sub, "on")) session_inhibit() = false;
        const bool saved = cfg_save(*fs, c, info);
        if (!saved) session_inhibit_unsaved() = true;
        out.out(saved ? (c.enabled ? "Configuracao salva; sera aplicada em todo boot." : "Configuracao salva (nao aplica no boot; use: desempenho boot on).")
                      : "AVISO: nao foi possivel salvar /disco/config/desempenho.cfg (a inibicao do automatico vale so nesta sessao)", saved ? 0 : 2);
    } else if (restore || (shelldrv::arg_is(sub, "boot") && shelldrv::arg_is(arg, "off"))) {
        session_inhibit() = true; session_inhibit_unsaved() = true;   // sem fs nao ha onde persistir
    }
}

// ---------- EC ----------
struct EcInfo {
    bool acpi_has_ec = false, ecdt = false, read = false;
    acpiec::Ports ports{};
    acpiec::Dump dump{};
    int fields = 0, tables = 0, regions = 0;
};

// Monta o mapa de campos (DSDT + SSDTs) e le o EC. `fm` precisa ser estatico (e grande).
inline EcInfo ec_probe(uint64_t rsdp, acpiec::FieldMap& fm) {
    EcInfo e{};
    fm = acpiec::FieldMap{};
    if (!rsdp) return e;
    acpi::PowerDevices pd = acpi::scan_power_devices(rsdp);
    e.acpi_has_ec = pd.has_ec;
    acpi::EcdtInfo ec = acpi::ecdt(rsdp);
    if (ec.valid && ec.cmd_space == 1 && ec.data_space == 1 && ec.cmd_addr && ec.cmd_addr < 0x10000 && ec.data_addr < 0x10000) {
        e.ecdt = true; e.ports.cmd = static_cast<uint16_t>(ec.cmd_addr); e.ports.data = static_cast<uint16_t>(ec.data_addr);
    }
    acpi::FadtPowerInfo fp = acpi::fadt_power(rsdp);
    if (fp.valid && fp.dsdt_addr) {
        uint32_t dl = 0; const uint8_t* d = acpi::validate_table(fp.dsdt_addr, dl);
        if (d && dl > 36) acpiec::parse_fields(d + 36, dl - 36, fm);
    }
    acpi::for_each_table(rsdp, [&](const uint8_t* t, uint32_t tl) { if (memcmp(t, "SSDT", 4) == 0 && tl > 36) acpiec::parse_fields(t + 36, tl - 36, fm); });
    e.fields = fm.n; e.tables = fm.tables; e.regions = fm.nregions;
    if (e.acpi_has_ec) { e.dump = acpiec::dump(e.ports); e.read = e.dump.ok; }
    return e;
}

// Escreve o relatorio (linhas Markdown). `md` = formato de tabela.
inline void ec_lines(const EcInfo& e, const acpiec::FieldMap& fm, const LineSink& out, bool md) {
    char l[200];
    if (!e.acpi_has_ec) { out.out("EC: o ACPI nao declara controlador embarcado (PNP0C09/ECDT) — normal em maquina virtual e desktop.", 0); return; }
    kstd::strcpy_safe(l, "EC: portas dados 0x", sizeof l); cat_hex(l, e.ports.data, 2, sizeof l); kstd::strcat_safe(l, " / comando 0x", sizeof l);
    cat_hex(l, e.ports.cmd, 2, sizeof l); kstd::strcat_safe(l, e.ecdt ? " (da ECDT)" : " (padrao ACPI)", sizeof l);
    kstd::strcat_safe(l, "; status 0x", sizeof l); cat_hex(l, e.dump.status, 2, sizeof l);
    kstd::strcat_safe(l, "; bytes lidos ", sizeof l); kstd::cat_u64(l, static_cast<uint64_t>(e.dump.read_ok), sizeof l); kstd::strcat_safe(l, "/256 (somente leitura)", sizeof l);
    out.out(l, e.read ? 1 : 2);
    kstd::strcpy_safe(l, "Mapa AML: ", sizeof l); kstd::cat_u64(l, static_cast<uint64_t>(e.regions), sizeof l); kstd::strcat_safe(l, " regiao(oes) EmbeddedControl, ", sizeof l);
    kstd::cat_u64(l, static_cast<uint64_t>(e.fields), sizeof l); kstd::strcat_safe(l, " campos em ", sizeof l); kstd::cat_u64(l, static_cast<uint64_t>(e.tables), sizeof l); kstd::strcat_safe(l, " tabela(s)", sizeof l);
    out.out(l);
    if (e.dump.read_ok == 0) return;
    out.out(md ? "```" : "Dump da RAM do EC:");
    for (int row = 0; row < 16; ++row) {
        kstd::strcpy_safe(l, "", sizeof l); cat_hex(l, static_cast<uint64_t>(row * 16), 2, sizeof l); kstd::strcat_safe(l, ":", sizeof l);
        for (int c = 0; c < 16; ++c) { kstd::strcat_safe(l, " ", sizeof l); cat_hex(l, e.dump.ram[row * 16 + c], 2, sizeof l); }
        out.out(l);
    }
    if (md) out.out("```");
    if (!fm.n) return;
    out.out(md ? "| Campo | Byte.bit | Bits | Valor |" : "Campos (nome  byte.bit  bits  valor):");
    if (md) out.out("|---|---|---|---|");
    for (int i = 0; i < fm.n; ++i) {
        const acpiec::Field& f = fm.f[i];
        uint32_t v = 0; const bool has = acpiec::field_value(f, e.dump.ram, v);
        kstd::strcpy_safe(l, md ? "| " : "  ", sizeof l); kstd::strcat_safe(l, f.name, sizeof l); kstd::strcat_safe(l, md ? " | 0x" : "  0x", sizeof l);
        cat_hex(l, f.bit_off / 8, 2, sizeof l); kstd::strcat_safe(l, ".", sizeof l); kstd::cat_u64(l, f.bit_off % 8, sizeof l);
        kstd::strcat_safe(l, md ? " | " : "  ", sizeof l); kstd::cat_u64(l, f.bits, sizeof l); kstd::strcat_safe(l, md ? " | " : "  ", sizeof l);
        if (has) { kstd::strcat_safe(l, "0x", sizeof l); cat_hex(l, v, f.bits > 16 ? 8 : (f.bits > 8 ? 4 : 2), sizeof l); kstd::strcat_safe(l, " (", sizeof l); kstd::cat_u64(l, v, sizeof l); kstd::strcat_safe(l, ")", sizeof l); }
        else kstd::strcat_safe(l, "-", sizeof l);
        if (md) kstd::strcat_safe(l, " |", sizeof l);
        out.out(l);
    }
}

} // namespace perfui
