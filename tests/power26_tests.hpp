#pragma once
// v2.6 — "desempenho" (intel_pm.hpp), EC somente leitura (acpi_ec.hpp) e nucleo DS2502 (ID Dell).
#include "../arch/intel_pm.hpp"
#include "../arch/acpi_ec.hpp"
#include "../tools/dell_adaptador_id/ds2502_core.h"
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
    set(intelpm::MSR_CLOCK_MOD, 0x1Aull);                       // modulacao ligada (bit 4), ciclo 5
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

inline void test_power26() { test_intel_pm(); test_ec(); test_ds2502(); }
} // namespace power26test
