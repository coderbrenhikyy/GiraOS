#pragma once
// v2.6 — "desempenho" (intel_pm.hpp), EC somente leitura (acpi_ec.hpp) e nucleo DS2502 (ID Dell).
#include "../arch/intel_pm.hpp"
#include "../arch/acpi_ec.hpp"
#include "../tools/dell_adaptador_id/ds2502_core.h"
#include "../ui/shell_desempenho.hpp"
namespace power26test {

// ---------- MSRs simulados (Broadwell-U i5-5200U, como no Inspiron 5558) ----------
struct FakeMsr { uint32_t id; uint64_t v; bool ro; };
static FakeMsr g_msr[32];
static int g_nmsr = 0, g_writes = 0;
static bool g_ignore_power_ctl = false;
static uint64_t g_us = 0;
inline FakeMsr* find(uint32_t id) { for (int i = 0; i < g_nmsr; ++i) if (g_msr[i].id == id) return &g_msr[i]; return nullptr; }
inline void set(uint32_t id, uint64_t v) { FakeMsr* m = find(id); if (m) m->v = v; else g_msr[g_nmsr++] = {id, v, false}; }
inline uint64_t get(uint32_t id) { FakeMsr* m = find(id); return m ? m->v : 0; }
inline bool rd(uint32_t id, uint64_t& v) { FakeMsr* m = find(id); if (!m) return false; v = m->v; return true; }
inline bool rd_no_clockmod(uint32_t id, uint64_t& v) { if (id == intelpm::MSR_CLOCK_MOD) return false; return rd(id, v); }  // P2-6
inline bool wr(uint32_t id, uint64_t v) {
    FakeMsr* m = find(id); if (!m) return false; ++g_writes;
    if (id == intelpm::MSR_POWER_CTL && g_ignore_power_ctl) return true; // firmware/SMM que desfaz a escrita
    m->v = v; return true;
}
inline uint64_t now_us() { return g_us; }
inline void temp(int c, int tj = 105) { set(intelpm::MSR_THERM_STATUS, (1ull << 31) | (uint64_t(tj - c) << 16) | (1ull << 2)); set(intelpm::MSR_PKG_THERM, (1ull << 31) | (uint64_t(tj - c) << 16)); }
inline void reset_cpu() {
    g_nmsr = 0; g_writes = 0; g_ignore_power_ctl = false; g_us = 1000000;
    set(intelpm::MSR_POWER_CTL, 0x0004005Dull);                 // bit 0 = BD PROCHOT ligado
    set(intelpm::MSR_PKG_LIMIT, 0x00DD8078'00DD8078ull & ~(1ull << 63)); // valores tipicos
    set(intelpm::MSR_RAPL_UNIT, 0x000A0E03ull);                 // PU=3 (1/8 W), ESU=14, TU=10
    set(intelpm::MSR_PKG_INFO, 120);                            // 15 W
    set(intelpm::MSR_CLOCK_MOD, 0x1Aull);                       // modulacao ligada (bit 4), campo 101b = 62,5% (SDM)
    set(intelpm::MSR_MISC_ENABLE, 0x850089ull | (1ull << 38));  // turbo desligado pelo EC
    set(intelpm::MSR_TEMP_TARGET, 105ull << 16);
    set(intelpm::MSR_PERF_STATUS, 8ull << 8);                   // 800 MHz: preso pelo PROCHOT
    set(intelpm::MSR_PLATFORM_INFO, (22ull << 8) | (5ull << 40));
    set(intelpm::MSR_LIMIT_HSW, 1ull | (1ull << 16));           // PROCHOT ativo + registro
    set(intelpm::MSR_PKG_ENERGY, 0xFFFFF000ull);
    set(intelpm::MSR_APERF, 1000); set(intelpm::MSR_MPERF, 1000);
    temp(55);
}

inline void test_intel_pm() {
    using namespace intelpm;
    Cpu c{};
    CHECK(classify(0x3D, c) && c.limit_msr == MSR_LIMIT_HSW, "desempenho: Broadwell-U (0x3D, Inspiron 5558) usa 0x690");
    Cpu c2{};
    CHECK(classify(0x8E, c2) && c2.limit_msr == MSR_LIMIT_SKL, "desempenho: Kaby Lake (0x8E) usa 0x64F");
    Cpu c3{};
    CHECK(!classify(0x01, c3), "desempenho: modelo desconhecido recusado");

    Rapl r{}; decode_rapl(0x000A0E03ull, 0x00DD8078ull, 120, r);
    CHECK(r.ok && r.power_unit_w == 0.125 && r.pl1_w == 15.0 && r.pl1_en && r.tdp_w == 15.0, "desempenho: RAPL decodificado (unidade 1/8 W, PL1 15 W, TDP 15 W)");
    uint64_t e = encode_limits(0x00DD8078'00DD8078ull, 0.125, 20, 25);
    Rapl r2{}; decode_rapl(0x000A0E03ull, e, 120, r2);
    CHECK(r2.pl1_w == 20.0 && r2.pl2_w == 25.0 && r2.pl1_en && r2.pl2_en, "desempenho: PL1=20 W / PL2=25 W codificados e relidos");
    CHECK(encode_limits(1ull << 63, 0.125, 20, 25) == 0, "desempenho: registro travado (bit 63) nunca e escrito");
    const double p = power_from_energy(0xFFFFF000u, 0x00001000u, 1.0 / 16384.0, 1.0);
    CHECK(p > 0.49 && p < 0.51, "desempenho: contador de energia de 32 bits com volta (0x2000 * 61 uJ = 0,5 W)");
    Config cl{}; cl.pl1_w = 80; cl.pl2_w = 90; cl.adapter_w = 45; clamp_limits(cl, 15);
    CHECK(cl.pl1_w == 22.5 && cl.pl2_w > 28.2 && cl.pl2_w < 28.3, "desempenho: PL1 <= 1,5xTDP e PL2 <= 45 W x 0,85 - 10 (carregador fraco protegido)");
    Config cl9{}; cl9.pl1_w = 30; cl9.pl2_w = 20; clamp_limits(cl9, 15);
    CHECK(cl9.pl1_w == 20 && cl9.pl2_w == 20, "desempenho: PL1 > PL2 desce ao PL2 (PL2 nao sobe acima do teto do carregador)");
    Config cl7{}; cl7.pl1_w = 80; cl7.pl2_w = 90; clamp_limits(cl7, 0, 0x3D);
    CHECK(cl7.pl1_w == 22.5 && cl7.pl2_w > 37.4 && cl7.pl2_w < 37.6, "desempenho P2-7: sem TDP, Broadwell-U usa 15 W (PL1<=22,5 W, PL2<=37,5 W)");
    Config cl8{}; cl8.pl1_w = 80; cl8.pl2_w = 90; clamp_limits(cl8, 0, 0);
    CHECK(cl8.pl1_w == 0 && cl8.pl2_w == 0, "desempenho P2-7: sem TDP e sem modelo conhecido, PL manual recusado (firmware)");

    Ops o{rd, wr, now_us};
    Manager m; m.set_ops(o);
    reset_cpu();
    CHECK(!m.probe(false, false, true, 6, 0x3D, 4), "desempenho: CPU AMD recusada");
    CHECK(!m.probe(true, true, true, 6, 0x3D, 4) && kstd::contains(m.cpu().why, "virtual"), "desempenho: maquina virtual recusada (sem #GP)");
    CHECK(g_writes == 0, "desempenho: nenhuma escrita em MSR durante a sondagem");
    CHECK(m.probe(true, false, true, 6, 0x3D, 4), "desempenho: Broadwell real aceito");
    Status s = m.read();
    CHECK(s.ok && s.bd_prochot && s.prochot_now && s.reasons.prochot && s.ratio_now == 8 && s.temp_c == 55 && s.turbo_disabled, "desempenho: le PROCHOT preso, 800 MHz, 55 C e turbo bloqueado");
    g_us += 1000000; set(MSR_PKG_ENERGY, 0x00001000ull); set(MSR_APERF, 1000 + 8000000); set(MSR_MPERF, 1000 + 22000000);
    s = m.read();
    CHECK(s.pkg_power_w > 0.49 && s.pkg_power_w < 0.51 && s.freq_eff_mhz > 799 && s.freq_eff_mhz < 801, "desempenho: potencia (RAPL) e frequencia efetiva (APERF/MPERF) medidas");

    Config cfg{}; cfg.pl1_w = 20; cfg.pl2_w = 25; cfg.adapter_w = 65;
    char msg[160] = "";
    CHECK(m.configure(cfg, msg, sizeof msg) && kstd::contains(msg, "aplicado"), "desempenho: configurar e conferir por releitura");
    CHECK((get(MSR_POWER_CTL) & 1) == 0 && (get(MSR_POWER_CTL) & ~1ull) == (0x0004005Dull & ~1ull), "desempenho: so o bit 0 do POWER_CTL muda");
    CHECK(((get(MSR_CLOCK_MOD) >> 4) & 1) == 0 && ((get(MSR_MISC_ENABLE) >> 38) & 1) == 0, "desempenho: modulacao de clock e bloqueio de turbo removidos");
    Rapl r3{}; decode_rapl(get(MSR_RAPL_UNIT), get(MSR_PKG_LIMIT), 120, r3);
    CHECK(r3.pl1_w == 20 && r3.pl2_w == 25, "desempenho: PL1/PL2 gravados");
    // outro nucleo aplica uma unica vez
    uint32_t ap_gen = 0; const int w0 = g_writes;
    m.apply_local(&ap_gen); const int w1 = g_writes; m.apply_local(&ap_gen);
    CHECK(w1 - w0 == 4 && g_writes == w1, "desempenho: nucleo secundario aplica 1x por geracao (laco ocioso barato)");
    // guarda termica
    temp(95); CHECK(!m.guard_tick() && m.active(), "desempenho: 95 C (< TjMax-5) nao dispara a guarda");
    temp(100); CHECK(m.guard_tick() && !m.active() && m.guard_tripped(), "desempenho: 100 C (= TjMax-5) dispara a guarda");
    CHECK(get(MSR_POWER_CTL) == 0x0004005Dull && get(MSR_CLOCK_MOD) == 0x1Aull && (get(MSR_MISC_ENABLE) >> 38 & 1), "desempenho: guarda devolve exatamente os valores do firmware");
    CHECK(kstd::contains(m.last_event(), "guarda"), "desempenho: evento registrado");
    // escrita desfeita pelo firmware -> configure informa falha
    reset_cpu(); Manager m2; m2.set_ops(o); m2.probe(true, false, true, 6, 0x3D, 4);
    g_ignore_power_ctl = true; msg[0] = 0;
    CHECK(!m2.configure(Config{}, msg, sizeof msg) && kstd::contains(msg, "FALHOU"), "desempenho: escrita revertida pelo firmware e detectada");
    // PL travado
    reset_cpu(); set(MSR_PKG_LIMIT, get(MSR_PKG_LIMIT) | (1ull << 63));
    Manager m3; m3.set_ops(o); m3.probe(true, false, true, 6, 0x3D, 4);
    const uint64_t before = get(MSR_PKG_LIMIT); Config c4{}; c4.pl1_w = 20; msg[0] = 0;
    m3.configure(c4, msg, sizeof msg);
    CHECK(get(MSR_PKG_LIMIT) == before && kstd::contains(msg, "travados"), "desempenho: PL travado pelo BIOS e respeitado e avisado");
    // P1-2: configure() recusa desligar BD PROCHOT perto de TjMax (mesma recusa do setter)
    reset_cpu(); Manager m4; m4.set_ops(o); m4.probe(true, false, true, 6, 0x3D, 4);
    temp(100); msg[0] = 0;
    CHECK(!m4.configure(Config{}, msg, sizeof msg) && kstd::contains(msg, "guarda termica"), "desempenho P1-2: configure a 100 C recusa desligar o BD PROCHOT");
    CHECK((get(MSR_POWER_CTL) & 1) == 1, "desempenho P1-2: POWER_CTL intacto apos a recusa termica");
    // P1-3: temperatura ilegivel (bit 31 de THERM_STATUS limpo) = insegura
    set(MSR_THERM_STATUS, (uint64_t(105 - 55) << 16) | (1ull << 2));   // PROCHOT ativo, sem leitura valida
    const BdProchotDiag dg4 = m4.diagnose_bd_prochot();
    CHECK(dg4.temp_c < 0 && !dg4.ec_throttle_suspected, "desempenho P1-3: temperatura desconhecida nao e suspeita de EC (fail-closed)");
    msg[0] = 0;
    CHECK(!m4.set_bd_prochot(false, msg, sizeof msg) && kstd::contains(msg, "ilegivel"), "desempenho P1-3: set_bd_prochot sem temperatura legivel recusa");
    msg[0] = 0;
    CHECK(!m4.configure(Config{}, msg, sizeof msg) && kstd::contains(msg, "ilegivel"), "desempenho P1-3: configure sem temperatura legivel recusa");
    // P1-4: restauracao confirmada por nucleo (mascara por geracao) + denuncia de atraso
    reset_cpu(); Manager m5; m5.set_ops(o); m5.probe(true, false, true, 6, 0x3D, 4);
    Config c5{}; msg[0] = 0;
    CHECK(m5.configure(c5, msg, sizeof msg), "desempenho P1-4: configure para a restauracao");
    m5.restore_firmware("teste P1-4");
    uint32_t g0 = 0, g1 = 0;
    CHECK(!m5.restore_confirmed(2), "desempenho P1-4: restauracao pendente (nucleo 1 ainda nao confirmou)");
    m5.apply_local(&g0, 0);
    CHECK(m5.applied_mask() == 0x1 && !m5.restore_confirmed(2), "desempenho P1-4: so o nucleo 0 confirmou");
    m5.apply_local(&g1, 1);
    CHECK(m5.restore_confirmed(2) && m5.applied_mask() == 0x3, "desempenho P1-4: nucleos 0 e 1 confirmaram a restauracao");
    m5.restore_firmware("teste P1-4 overdue");
    g_us += 3000000;
    CHECK(m5.restore_overdue(2, g_us), "desempenho P1-4: restauracao sem confirmacao ha 3 s e denunciavel");
    // P1-5: cao-de-guarda da guarda termica
    reset_cpu(); Manager m6; m6.set_ops(o); m6.probe(true, false, true, 6, 0x3D, 4);
    Config c6{}; msg[0] = 0;
    CHECK(m6.configure(c6, msg, sizeof msg) && m6.active(), "desempenho P1-5: configure ativa o controle");
    g_us += 1000000;
    CHECK(!m6.guard_tick(), "desempenho P1-5: guarda a 55 C nao dispara (e marca a ultima guarda)");
    g_us += 3000000;   // 3 s sem ninguem chamar a guarda
    CHECK(m6.guard_watchdog() && !m6.active() && (get(MSR_POWER_CTL) & 1) == 1, "desempenho P1-5: cao-de-guarda restaura apos 3 s sem guarda");
    CHECK(m6.last_guard_age_ms() >= 3000, "desempenho P1-5: idade da ultima guarda visivel (>= 3000 ms)");
    // P2-5: apply_local confere por releitura e registra o MSR que falhou
    reset_cpu(); Manager m7; m7.set_ops(o); m7.probe(true, false, true, 6, 0x3D, 4);
    Config c7{}; msg[0] = 0;
    CHECK(m7.configure(c7, msg, sizeof msg), "desempenho P2-5: configure ok");
    g_ignore_power_ctl = true;
    m7.restore_firmware("teste P2-5");
    CHECK(m7.apply_fail_msr() == intelpm::MSR_POWER_CTL, "desempenho P2-5: escrita revertida registrada (MSR_POWER_CTL nao confirmou)");
    g_ignore_power_ctl = false;
    // P2-6: probe recusa snapshot do firmware ilegivel
    reset_cpu(); Ops o_bad{rd_no_clockmod, wr, now_us};
    Manager m8; m8.set_ops(o_bad);
    CHECK(!m8.probe(true, false, true, 6, 0x3D, 4), "desempenho P2-6: probe recusa MSR_CLOCK_MOD ilegivel (sem escrever 0 no restore)");
}

// ---------- EC ----------
static uint8_t g_ec_ram[256];
static int g_ec_state = 0; static uint8_t g_ec_out = 0; static bool g_ec_obf = false, g_ec_absent = false;
static int g_ec_writes_ram = 0;
inline uint8_t ec_inb(uint16_t port) {
    if (g_ec_absent) return 0xFF;
    if (port == 0x66) return g_ec_obf ? 0x01 : 0x00;
    if (port == 0x62) { g_ec_obf = false; return g_ec_out; }
    return 0xFF;
}
inline void ec_outb(uint16_t port, uint8_t v) {
    if (g_ec_absent) return;
    if (port == 0x66) { g_ec_state = v == 0x80 ? 1 : (v == 0x81 ? 3 : 0); return; }
    if (port == 0x62) {
        if (g_ec_state == 1) { g_ec_out = g_ec_ram[v]; g_ec_obf = true; g_ec_state = 0; }
        else if (g_ec_state >= 3) ++g_ec_writes_ram;
    }
}

inline void test_ec() {
    using namespace acpiec;
    // Scope: OperationRegion(ECOR, EmbeddedControl, 0, 0xFF)
    //        Field(ECOR, ByteAcc, Lock, Preserve) { Offset(0x10), ACIN,1, ,7, BTPR,1, Offset(0x20), BCAP,16, AccessAs(ByteAcc), TMP0,8 }
    //        OperationRegion(GNVS, SystemMemory, ...) + Field(GNVS) { XXXX,8 }  (deve ser ignorado)
    static const uint8_t aml[] = {
        0x5B, 0x80, 'E', 'C', 'O', 'R', 0x03, 0x00, 0x0A, 0xFF,
        0x5B, 0x80, 'G', 'N', 'V', 'S', 0x00, 0x0C, 0x00, 0x10, 0x00, 0x00, 0x0A, 0x40,
        0x5B, 0x81, 37, 'E', 'C', 'O', 'R', 0x11,
            0x00, 0x40, 0x08,           // Offset(0x10) -> 128 bits
            'A', 'C', 'I', 'N', 0x01,
            0x00, 0x07,
            'B', 'T', 'P', 'R', 0x01,
            0x00, 0x47, 0x07,           // 119 bits -> bit 256
            'B', 'C', 'A', 'P', 0x10,
            0x01, 0x01, 0x00,           // AccessAs
            'T', 'M', 'P', '0', 0x08,
        0x5B, 0x81, 0x0B, 'G', 'N', 'V', 'S', 0x01, 'X', 'X', 'X', 'X', 0x08,
    };
    static FieldMap fm; fm = FieldMap{};
    parse_fields(aml, sizeof aml, fm);
    CHECK(fm.nregions == 1 && detail::same(fm.regions[0], "ECOR"), "ec: so a regiao EmbeddedControl (0x03) e considerada");
    CHECK(fm.n == 4, "ec: 4 campos de EC extraidos do AML (o campo da GNVS e ignorado)");
    CHECK(fm.n == 4 && fm.f[0].bit_off == 128 && fm.f[0].bits == 1 && fm.f[1].bit_off == 136 && fm.f[2].bit_off == 256 && fm.f[2].bits == 16 && fm.f[3].bit_off == 272,
          "ec: Offset()/ReservedField/AccessAs/PkgLength de 2 bytes resolvidos nos bits certos");
    for (int i = 0; i < 256; ++i) g_ec_ram[i] = static_cast<uint8_t>(i * 7);
    g_ec_ram[0x10] = 0x01; g_ec_ram[0x11] = 0x00; g_ec_ram[0x20] = 0x34; g_ec_ram[0x21] = 0x12;
    uint32_t v = 0;
    CHECK(field_value(fm.f[0], g_ec_ram, v) && v == 1 && field_value(fm.f[2], g_ec_ram, v) && v == 0x1234, "ec: valores dos campos (ACIN=1, BCAP=0x1234, little-endian)");
    // AML truncado nao pode estourar
    static FieldMap fm2; fm2 = FieldMap{};
    for (size_t cut = 0; cut < sizeof aml; ++cut) parse_fields(aml, cut, fm2);
    CHECK(fm2.n <= FieldMap::MAX, "ec: AML truncado em qualquer ponto nao estoura (ASan)");

    ops() = Ops{ec_inb, ec_outb};
    g_ec_absent = false; g_ec_writes_ram = 0;
    Dump d = dump(Ports{});
    CHECK(d.ok && d.read_ok == 256 && d.ram[0x20] == 0x34 && d.ram[0xFF] == static_cast<uint8_t>(0xFF * 7), "ec: 256 bytes lidos pelo protocolo READ_EC (0x80)");
    CHECK(g_ec_writes_ram == 0, "ec: nenhum comando de escrita (0x81) enviado");
    g_ec_absent = true;
    Dump d2 = dump(Ports{});
    CHECK(!d2.ok && d2.read_ok == 0, "ec: EC ausente (0xFF) detectado sem travar");
    ops() = Ops{};
}

inline void test_ds2502() {
    ds_t d;
    uint8_t q[3] = {0xF0, 0x08, 0x00};
    CHECK(ds_crc8(q, 3) == 0xFB, "id dell: CRC8-Maxim(F0 08 00) == 0xFB (projeto de referencia)");
    CHECK(ds_setup(&d, 130) == -1, "id dell: potencia nao padrao recusada");
    ds_setup(&d, 65); ds_on_reset(&d);
    ds_on_byte(&d, 0xCC); ds_on_byte(&d, 0xF0); ds_on_byte(&d, 0x08); ds_on_byte(&d, 0x00);
    const int crc = ds_next_tx(&d), a = ds_next_tx(&d), b = ds_next_tx(&d), c = ds_next_tx(&d);
    CHECK(crc == 0xFB && a == '0' && b == '6' && c == '5', "id dell: notebook le \"065\" no endereco 8");
}

static char g_perf_cap[2048]; static int g_perf_capn = 0;
inline void perf_cap_line(void*, const char* t, int) { for (const char* p = t; *p && g_perf_capn < 2040; ++p) g_perf_cap[g_perf_capn++] = *p; g_perf_cap[g_perf_capn++] = '\n'; g_perf_cap[g_perf_capn] = 0; }

inline void test_desempenho_auto() {
    using namespace intelpm;
    // Predicado puro do automatico (A1)
    CHECK(perfui::auto_wanted(false, false, true, true), "desempenho auto: sem cfg + 5558 dispara desde o boot");
    CHECK(!perfui::auto_wanted(true, false, false, true), "desempenho auto: boot off (auto=0) inibe o automatico");
    CHECK(!perfui::auto_wanted(true, false, true, false), "desempenho auto: fora do 5558 nao dispara");
    CHECK(perfui::auto_wanted(true, false, true, true), "desempenho auto: cfg desligado + auto permitido + 5558 dispara");
    CHECK(!perfui::auto_wanted(true, true, true, true), "desempenho auto: cfg ativo usa o caminho do cfg, nao o auto");
    // cfg "auto" ida e volta
    {
        Config c{}; c.enabled = false; c.auto_boot = false;
        kbuf b; perfui::cfg_serialize(c, b);
        Config r{}; r.auto_boot = true;
        CHECK(perfui::cfg_parse(b.data, b.size, r) && !r.auto_boot && !r.enabled, "desempenho: cfg auto=0 salvo e relido");
        b.release();
        Config d{}; CHECK(d.auto_boot, "desempenho: auto_boot padrao e true");
    }
    // Diagnostico ec_throttle_suspected (o gatilho do auto)
    {
        Ops o{rd, wr, now_us};
        Manager m; m.set_ops(o); reset_cpu();
        CHECK(m.probe(true, false, true, 6, 0x3D, 4), "desempenho auto: probe p/ diagnose");
        const BdProchotDiag dg = m.diagnose_bd_prochot();
        CHECK(dg.valid && dg.ec_throttle_suspected && dg.temp_c == 55, "desempenho auto: EC limitando (PROCHOT ativo a 55 C) detectado");
        temp(100); const BdProchotDiag dg2 = m.diagnose_bd_prochot();
        CHECK(!dg2.ec_throttle_suspected, "desempenho auto: PROCHOT a 100 C (= TjMax-5) nao e suspeito de EC");
        reset_cpu(); set(MSR_POWER_CTL, get(MSR_POWER_CTL) & ~1ull);
        const BdProchotDiag dg3 = m.diagnose_bd_prochot();
        CHECK(!dg3.ec_throttle_suspected, "desempenho auto: BD PROCHOT ja desligado nao dispara o auto");
    }
    // C0% (novo) e Mod% (novo)
    {
        Ops o{rd, wr, now_us};
        Manager m; m.set_ops(o); reset_cpu();
        CHECK(m.probe(true, false, true, 6, 0x3D, 4), "desempenho C0: probe");
        Status s0 = m.read();
        CHECK(s0.clock_mod_pct == 62 && s0.c0_pct < 0, "desempenho H-01: Mod 62% (CLOCK_MOD 0x1A, campo 101b = 62,5% pelo SDM)");
        g_us += 1000000; set(MSR_APERF, 1000 + 550000000); set(MSR_MPERF, 1000 + 1100000000);
        Status s1 = m.read();
        CHECK(s1.c0_pct > 49 && s1.c0_pct < 51, "desempenho: C0% 50% (dMPERF 1,1e9 em 1 s a 2,2 GHz)");
        CHECK(s1.freq_eff_mhz > 1099 && s1.freq_eff_mhz < 1101, "desempenho: freq efetiva 1100 MHz no mesmo intervalo");
        g_us += 1000000;   // MPERF nao avanca: nucleo dormiu o intervalo inteiro
        Status s2 = m.read();
        CHECK(s2.c0_pct == 0, "desempenho H-06: C0% vai a 0 quando MPERF nao avanca (nao mantem valor obsoleto)");
    }
    // apply_saved de ponta a ponta (gerenciador global + OmniFS + BootInfo)
    {
        BootInfo bi{}; kstd::strcpy_safe(bi.smbios_maker, "Dell Inc.", sizeof bi.smbios_maker); kstd::strcpy_safe(bi.smbios_product, "Inspiron 5558", sizeof bi.smbios_product);
        static OmniFS fs; fs.init(bi, "x", "y");
        shelldrv::LineSink sink{nullptr, perf_cap_line};
        Ops o{rd, wr, now_us};
        intelpm::manager().set_ops(o);
        // (a) sem cfg: auto aplica em memoria e NAO grava cfg
        reset_cpu(); CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "desempenho auto: probe global");
        g_perf_capn = 0; g_perf_cap[0] = 0;
        CHECK(perfui::apply_saved(fs, sink, &bi), "desempenho auto: sem cfg, 5558 com EC limitando aplica no boot");
        CHECK(intelpm::manager().active() && (get(MSR_POWER_CTL) & 1) == 0, "desempenho auto: BD PROCHOT desligado");
        CHECK(kstd::contains(g_perf_cap, "auto:"), "desempenho auto: log serial marca o automatico");
        CHECK(kstd::contains(g_perf_cap, "Dell Inc. Inspiron 5558"), "desempenho P2-9: log registra fabricante + produto que casaram a porta");
        intelpm::Config tmp{}; CHECK(!perfui::cfg_load(fs, tmp), "desempenho auto: deteccao nao grava cfg silenciosamente");
        // (b) cfg auto=0: boot off inibe
        intelpm::manager().restore_firmware("teste");
        reset_cpu(); CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "desempenho auto: re-probe");
        intelpm::Config off{}; off.enabled = false; off.auto_boot = false;
        CHECK(perfui::cfg_save(fs, off, &bi), "desempenho auto: grava cfg auto=0");
        CHECK(!perfui::apply_saved(fs, sink, &bi) && !intelpm::manager().active(), "desempenho auto: boot off inibe o automatico");
        // (c) cfg ativo=1: caminho do cfg
        intelpm::Config on{}; on.enabled = true;
        CHECK(perfui::cfg_save(fs, on, &bi), "desempenho auto: grava cfg ativo=1");
        CHECK(perfui::apply_saved(fs, sink, &bi) && intelpm::manager().active(), "desempenho auto: cfg ativo=1 aplica");
        // (d) fora do 5558: nao dispara
        intelpm::manager().restore_firmware("teste");
        reset_cpu(); CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "desempenho auto: re-probe 2");
        BootInfo bi2{}; kstd::strcpy_safe(bi2.smbios_maker, "Dell Inc.", sizeof bi2.smbios_maker); kstd::strcpy_safe(bi2.smbios_product, "XPS 13", sizeof bi2.smbios_product);
        intelpm::Config off2{}; off2.enabled = false; off2.auto_boot = true;
        CHECK(perfui::cfg_save(fs, off2, &bi2), "desempenho auto: grava cfg p/ XPS");
        CHECK(!perfui::apply_saved(fs, sink, &bi2) && !intelpm::manager().active(), "desempenho auto: fora do 5558 nao dispara");
        // (d2) P2-9: substring solta "5558" sem "Inspiron" nao ancora a porta
        BootInfo bi3{}; kstd::strcpy_safe(bi3.smbios_maker, "Dell Inc.", sizeof bi3.smbios_maker); kstd::strcpy_safe(bi3.smbios_product, "5558", sizeof bi3.smbios_product);
        CHECK(!perfui::apply_saved(fs, sink, &bi3) && !intelpm::manager().active(), "desempenho P2-9: produto so '5558' nao dispara o auto");
        // (e) 5558 sem suspeita: aplica desde o boot mesmo assim (regra nova: sem esperar o diagnostico do EC)
        reset_cpu(); set(MSR_THERM_STATUS, (1ull << 31) | (uint64_t(105 - 55) << 16)); // PROCHOT ausente
        CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "desempenho auto: re-probe 3");
        CHECK(perfui::apply_saved(fs, sink, &bi) && intelpm::manager().active(), "desempenho auto: 5558 aplica desde o boot, sem esperar o EC");
        // (e2) P2-10: reavaliacao — a suspeita aparece depois, o auto dispara sem reboot
        reset_cpu();   // PROCHOT ativo a 55 C de novo
        CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "desempenho P2-10: re-probe");
        CHECK(perfui::apply_saved(fs, sink, &bi) && intelpm::manager().active(), "desempenho P2-10: suspeita tardia dispara o auto na reavaliacao");
        intelpm::manager().restore_firmware("teste");
        // (e3) P2-11: inibicao em memoria vale mesmo sem cfg salvo
        reset_cpu(); CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "desempenho P2-11: re-probe");
        perfui::session_inhibit() = true;
        CHECK(!perfui::apply_saved(fs, sink, &bi) && !intelpm::manager().active(), "desempenho P2-11: inibicao em memoria inibe o auto");
        perfui::session_inhibit() = false;
        perfui::session_inhibit_unsaved() = false;
        // (f) `desempenho ligar` implica boot (A2)
        char a0[] = "desempenho", a1[] = "ligar"; char* av[] = {a0, a1};
        perfui::cmd(2, av, &fs, &bi, sink);
        intelpm::Config sv{}; CHECK(perfui::cfg_load(fs, sv) && sv.enabled, "desempenho A2: `ligar` grava ativo=1 (implica boot)");
        intelpm::manager().restore_firmware("fim do teste");
    }
}

inline void test_power26() { test_intel_pm(); test_ec(); test_ds2502(); test_desempenho_auto(); }
} // namespace power26test
