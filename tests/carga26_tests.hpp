#pragma once
// v3.0 — "Carga por Evidencia" (arch/ec_charge.hpp): EC e BQ24737 SIMULADOS, com politicas diferentes
// de firmware (so-EC, EC+BQ, nunca) e um EC que desfaz a escrita. O que so o notebook real prova esta
// em docs/CARGA-INSPIRON-5558.md.
#include "../arch/ec_charge.hpp"
#include "../ui/shell_carga.hpp"
namespace cargatest {

static uint8_t g_ram[256]; static int g_ecst = 0; static uint8_t g_ecaddr = 0, g_ecout = 0; static bool g_obf = false;
static int g_ec_bad_writes = 0, g_ec_writes = 0; static bool g_ec_ignore = false, g_fight = false;
static uint8_t g_sm_reg[8]; static uint16_t g_bq_id = 0x0040, g_bq_opt = 0x7903, g_bq_cur = 0;
static int g_sm_bad = 0, g_bq_bad_reg = 0, g_bq_writes = 0; static int g_policy = 0;       // 0 so EC, 1 EC+BQ, 2 nunca
static bool g_ac = true, g_pci_dead = false; static int g_pct = 40, g_temp = 50; static uint16_t g_base = 0x0EE0;

inline uint8_t sm_cur_sts = 0;
inline uint8_t inb(uint16_t p) {
    if (p == 0x66) return g_obf ? 0x01 : 0x00;
    if (p == 0x62) { g_obf = false; return g_ecout; }
    if (p >= g_base && p < g_base + 8) {
        const int r = p - g_base;
        if (r == 0) return sm_cur_sts;
        if (r == 5) return static_cast<uint8_t>(g_sm_reg[5]);
        if (r == 6) return static_cast<uint8_t>(g_sm_reg[6]);
        return g_sm_reg[r];
    }
    return 0xFF;
}
inline void sm_exec() {
    const uint8_t slva = g_sm_reg[4], cmd = g_sm_reg[3], cnt = g_sm_reg[2];
    if ((cnt & 0x1C) != 0x0C) ++g_sm_bad;                     // tem de ser word data
    if ((slva >> 1) != 0x09) { sm_cur_sts = 0x04; return; }   // ninguem responde: DEV_ERR
    const bool rd = slva & 1;
    uint16_t* reg = nullptr; uint16_t idv = g_bq_id;
    if (cmd == 0xFE) reg = &idv; else if (cmd == 0x12) reg = &g_bq_opt; else if (cmd == 0x14) reg = &g_bq_cur;
    if (rd) {
        uint16_t v = reg ? *reg : 0; g_sm_reg[5] = v & 0xFF; g_sm_reg[6] = v >> 8;
    } else {
        ++g_bq_writes;
        if (cmd != 0x12 && cmd != 0x14) { ++g_bq_bad_reg; sm_cur_sts = 0x02; return; }
        uint16_t v = static_cast<uint16_t>(g_sm_reg[5] | (g_sm_reg[6] << 8));
        if (cmd == 0x14) { if (v & ~0x1FC0) ++g_sm_bad; v &= 0x1FC0; }
        *reg = v;
    }
    sm_cur_sts = 0x02;
}
inline void outb(uint16_t p, uint8_t v) {
    if (p == 0x66) { g_ecst = v == 0x80 ? 1 : (v == 0x81 ? 3 : 0); return; }
    if (p == 0x62) {
        if (g_ecst == 1) { g_ecout = g_ram[v]; g_obf = true; g_ecst = 0; }
        else if (g_ecst == 3) { g_ecaddr = v; g_ecst = 4; }
        else if (g_ecst == 4) { ++g_ec_writes; if (g_ecaddr != 0x07 && g_ecaddr != 0x3B) ++g_ec_bad_writes; if (!g_ec_ignore) g_ram[g_ecaddr] = v; g_ecst = 0; }
        return;
    }
    if (p >= g_base && p < g_base + 8) {
        const int r = p - g_base;
        if (r == 0) { sm_cur_sts = 0; return; }
        g_sm_reg[r] = v;
        if (r == 2 && (v & 0x40)) sm_exec();
    }
}
inline uint32_t pci(uint8_t b, uint8_t d, uint8_t f, uint16_t off) {
    if (g_pci_dead || b != 0 || d != 0x1F || f != 3) return 0xFFFFFFFFu;
    if (off == 0x00) return 0x9CA28086u;
    if (off == 0x20) return static_cast<uint32_t>(g_base) | 1u;
    if (off == 0x40) return 1u;
    return 0;
}
inline bool ac() { return g_ac; }
inline int pct() { return g_pct; }
inline int temp() { return g_temp; }
inline int32_t chg() {
    bool ec_open = (g_ram[7] & 0xE0) == 0x20 && !(g_ram[0x3B] & 1);
    bool bq_open = !(g_bq_opt & 1) && (g_bq_cur & 0x1FC0) >= ecchg::encode_ma(512);
    int32_t r = -900;
    if (g_policy == 0 && ec_open) r = 1200;
    if (g_policy == 1 && ec_open && bq_open) r = 1100;
    if (g_fight) g_ram[7] = 0xE0;                            // o firmware desfaz depois de cada amostra
    return r;
}
using namespace ecchg;
inline void reset(int policy) {
    for (int i = 0; i < 256; ++i) { g_ram[i] = 0; }
    g_ram[7] = 0xE0; g_ram[0x3B] = 0x31; g_ram[0x10] = 0xAA;
    g_ecst = 0; g_obf = false; g_ec_bad_writes = g_ec_writes = 0; g_ec_ignore = false; g_fight = false;
    for (auto& x : g_sm_reg) { x = 0; }
    g_bq_id = 0x0040; g_bq_opt = 0x7903; g_bq_cur = 0; sm_cur_sts = 0;
    g_sm_bad = g_bq_bad_reg = g_bq_writes = 0; g_policy = policy; g_ac = true; g_pci_dead = false; g_pct = 40; g_temp = 50; g_base = 0x0EE0;
    acpiec::ops() = acpiec::Ops{inb, outb};
}
inline Manager& fresh(Manager& m, bool vm = false, bool machine = true) {
    Ops o{}; o.inb = inb; o.outb = outb; o.pci_read32 = pci;
    Sensors s{}; s.ac_present = ac; s.battery_pct = pct; s.charge_ma = chg; s.temp_c = temp;
    m.set_backends(o, s); m.probe(machine, vm, true); return m;
}
inline uint32_t run_ticks(Manager& m, uint32_t t0, int n, uint32_t step = 250) { for (int i = 0; i < n; ++i) { t0 += step; m.tick(t0); } return t0; }

inline void test_carga() {
    CHECK(encode_ma(1024) == 0x0400 && encode_ma(64) == 0x0040 && encode_ma(0) == 0, "carga: ChargeCurrent do BQ = mA com LSB de 64 mA em bits 12:6 (1024 mA = 0x0400, nao 0x10)");
    CHECK(encode_ma(9000) == encode_ma(MAX_CHARGE_MA) && decode_ma(encode_ma(1024)) == 1024 && (encode_ma(2500) & ~0x1FC0) == 0, "carga: teto duro de corrente e codificacao sem bits fora da mascara");

    // --- recusas: nada e escrito ---
    reset(0); Manager m1; fresh(m1, true);
    CHECK(!m1.allowed() && kstd::contains(m1.last(), "virtual"), "carga: maquina virtual recusada");
    reset(0); Manager m2; fresh(m2, false, false);
    CHECK(!m2.allowed() && !m2.enable(Config{}, 0), "carga: modelo que nao e Inspiron 5558 so le");
    reset(0); Manager m3; fresh(m3); g_ac = false;
    CHECK(!m3.enable(Config{}, 0) && kstd::contains(m3.last(), "adaptador") && g_ec_writes == 0, "carga: sem adaptador nao ativa e nao escreve");
    reset(0); g_ac = true; g_pct = -1; Manager m4; fresh(m4);
    CHECK(!m4.enable(Config{}, 0) && kstd::contains(m4.last(), "bateria") && g_ec_writes == 0, "carga: bateria desconhecida/ausente nao ativa");
    reset(0); g_ram[7] = 0x00; Manager m5; fresh(m5);
    CHECK(!m5.enable(Config{}, 0) && kstd::contains(m5.last(), "assinatura") && g_ec_writes == 0 && g_bq_writes == 0, "carga: assinatura do EC diferente -> nenhuma escrita (sem modo cego)");
    reset(0); g_pct = 100; Manager m6; fresh(m6);
    CHECK(!m6.enable(Config{}, 0) && g_ec_writes == 0, "carga: bateria cheia nao ativa");
    reset(0); Manager m7; fresh(m7); Snapshot sn = m7.read();
    CHECK(sn.ec_ok && sn.signature_blocked && sn.bq_ok && sn.bq_id == 0x0040 && g_ec_writes == 0 && g_bq_writes == 0, "carga: leitura (EC e BQ) nao escreve nada");

    // --- SMBus ---
    SmBus sb; Ops o{}; o.inb = inb; o.outb = outb; o.pci_read32 = pci;
    reset(0); g_pci_dead = true; CHECK(!sb.init(o), "carga: SMBus recusa 0xFFFFFFFF (a regressao do endereco 0xFA da outra IA)");
    reset(0); g_base = 0xFFE0; CHECK(!sb.init(o), "carga: SMBus recusa base de I/O 0xFFE0");
    reset(0); CHECK(sb.init(o), "carga: SMBus 0:1F.3 aceito");
    uint16_t idv = 0; CHECK(sb.read_word(0x09, 0xFE, idv) && idv == 0x0040 && g_sm_bad == 0, "carga: leitura de word usa bit R/W e comando de word");
    CHECK(!sb.read_word(0x0A, 0xFE, idv), "carga: dispositivo inexistente devolve erro (DEV_ERR), sem travar");

    // --- politica A: so o EC basta, e o firmware desfaz a escrita ---
    reset(0); g_fight = true; Manager a; fresh(a);
    CHECK(a.enable(Config{}, 1000) && a.state() == State::EC_TRY, "carga A: degrau 1 (EC) aplicado");
    CHECK((g_ram[7] & 0xE0) == 0x20 && (g_ram[0x3B] & 1) == 0 && g_ram[0x10] == 0xAA && (g_ram[7] & 0x1F) == 0, "carga A: so os bits permitidos mudam (outros bytes e bits intactos)");
    uint32_t t = run_ticks(a, 1000, 8);
    CHECK(a.state() == State::HOLD && a.reapplied() > 0, "carga A: corrente medida -> carga liberada; EC que desfaz e reaplicado");
    g_ac = false; t = run_ticks(a, t, 1);
    CHECK(a.state() == State::FAILED && g_ram[7] == 0xE0 && g_ram[0x3B] == 0x31 && kstd::contains(a.last(), "adaptador"), "carga A: adaptador removido restaura EXATAMENTE 0x07=0xE0 e 0x3B=0x31");
    CHECK(g_ec_bad_writes == 0 && g_bq_writes == 0, "carga A: so offsets da lista de permissao e nenhuma escrita no BQ");

    // --- politica B: precisa do BQ ---
    reset(1); Manager b; fresh(b);
    CHECK(b.enable(Config{}, 0), "carga B: ativa");
    t = run_ticks(b, 0, 90);                                  // 22,5 s: passa de prove_ms (20 s)
    CHECK(b.state() == State::HOLD && (g_bq_opt & 1) == 0 && (g_bq_cur & 0x1FC0) == encode_ma(1024), "carga B: EC nao bastou -> degrau 2 limpa Charge Inhibit e fixa 1024 mA");
    CHECK((g_bq_opt & 0xFFFE) == 0x7902, "carga B: demais bits do ChargeOption preservados (so o bit 0 muda)");
    CHECK(g_bq_bad_reg == 0 && g_sm_bad == 0 && g_ec_bad_writes == 0, "carga B: nunca escreve ChargeVoltage/InputCurrent/outros; codificacao correta");
    g_temp = 90; t = run_ticks(b, t, 1);
    CHECK(b.state() == State::FAILED && (g_bq_opt & 1) == 1 && g_bq_cur == 0 && g_ram[7] == 0xE0, "carga B: temperatura alta restaura BQ e EC aos valores originais");

    // --- politica C: nunca carrega ---
    reset(2); Manager c; fresh(c); c.enable(Config{}, 0);
    t = run_ticks(c, 0, 200);
    CHECK(c.state() == State::FAILED && kstd::contains(c.last(), "nenhum degrau") && g_ram[7] == 0xE0 && g_ram[0x3B] == 0x31 && g_bq_opt == 0x7903 && g_bq_cur == 0, "carga C: sem evidencia de corrente tudo e restaurado e o motivo e informado");

    // --- BQ com ID desconhecido: nunca escreve no BQ ---
    reset(1); g_bq_id = 0x1234; Manager d; fresh(d); d.enable(Config{}, 0); t = run_ticks(d, 0, 120);
    CHECK(d.state() == State::FAILED && g_bq_writes == 0 && kstd::contains(d.last(), "BQ nao foi reconhecido"), "carga D: ID do BQ desconhecido -> so leitura");

    // --- escrita ignorada pelo EC: detectada e revertida ---
    reset(0); g_ec_ignore = true; Manager e; fresh(e);
    CHECK(!e.enable(Config{}, 0) && e.state() == State::FAILED && kstd::contains(e.last(), "EC"), "carga E: escrita nao conferida no EC aborta e restaura");

    // --- bateria cheia durante a carga + desativar ---
    reset(0); Manager f; fresh(f); f.enable(Config{}, 0); t = run_ticks(f, 0, 6);
    g_pct = 100; t = run_ticks(f, t, 1);
    CHECK(f.state() == State::FAILED && g_ram[7] == 0xE0, "carga F: bateria cheia devolve o controle ao firmware");
    reset(0); Manager g; fresh(g); g.enable(Config{}, 0); run_ticks(g, 0, 6); g.disable();
    CHECK(g.state() == State::OFF && g_ram[7] == 0xE0 && g_ram[0x3B] == 0x31, "carga G: desativar restaura o EC");
}

static char g_cap[2048]; static int g_capn = 0;
inline void cap_line(void*, const char* t, int) { for (const char* p = t; *p && g_capn < 2040; ++p) g_cap[g_capn++] = *p; g_cap[g_capn++] = '\n'; g_cap[g_capn] = 0; }
inline void test_carga_shell() {
    // configuracao: ida e volta, e valores fora da faixa caem no padrao
    ecchg::Config c{}; c.enabled = true; c.target_ma = 1536; c.bq_id = 0x0040; c.temp_limit_c = 80;
    kbuf b; chargeui::cfg_serialize(c, b);
    ecchg::Config r{}; const bool ok = chargeui::cfg_parse(b.data, b.size, r);
    CHECK(ok && r.enabled && r.target_ma == 1536 && r.bq_id == 0x0040 && r.temp_limit_c == 80, "carga: cfg salva e relida");
    b.release();
    const char* ruim = "GIRAOS-CARGA 1\ncorrente_ma=999999\ntemp_max=200\nativo=1\n";
    ecchg::Config r2{}; CHECK(chargeui::cfg_parse(ruim, kstd::strlen(ruim), r2) && r2.target_ma == 1024 && r2.temp_limit_c == 85, "carga: valores absurdos no cfg voltam ao padrao seguro");
    CHECK(!chargeui::cfg_parse("lixo", 4, r2), "carga: cfg invalido recusado");
    CHECK(chargeui::parse_num("0x0040", 9) == 0x40 && chargeui::parse_num("1024", 9) == 1024 && chargeui::parse_num("12z", 9) == 9, "carga: parser de numeros (decimal/hex/lixo)");
    // comando: sem EC/ACPI (host) ele recusa e nao escreve
    reset(0); chargeui::probed() = false;
    BootInfo bi{}; kstd::strcpy_safe(bi.smbios_product, "Inspiron 5558", sizeof bi.smbios_product);
    shelldrv::LineSink sink{nullptr, cap_line};
    char a0[] = "carga", a1[] = "ativar"; char* av[] = {a0, a1};
    g_capn = 0; g_cap[0] = 0; chargeui::cmd(2, av, nullptr, &bi, 1000, sink);
    CHECK(kstd::contains(g_cap, "Nao ativado") && g_ec_writes == 0, "carga: `carga ativar` sem EC/ACPI recusa e nao escreve");
    char a2[] = "verificar"; char* av2[] = {a0, a2};
    g_capn = 0; g_cap[0] = 0; chargeui::cmd(2, av2, nullptr, &bi, 1000, sink);
    CHECK(g_cap[0] != 0 && g_ec_writes == 0, "carga: `carga verificar` responde e e somente leitura");
}
} // namespace cargatest
