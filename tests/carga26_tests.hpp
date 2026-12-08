#pragma once
// v3.0 — "Carga por Evidencia" (arch/ec_charge.hpp): EC e BQ24737 SIMULADOS, com politicas diferentes
// de firmware (so-EC, EC+BQ, nunca) e um EC que desfaz a escrita. O que so o notebook real prova esta
// em docs/CARGA-INSPIRON-5558.md.
#include "../arch/ec_charge.hpp"
#include "../ui/shell_carga.hpp"
namespace cargatest {

static uint8_t g_ram[256]; static int g_ecst = 0; static uint8_t g_ecaddr = 0, g_ecout = 0; static bool g_obf = false;
static int g_ec_bad_writes = 0, g_ec_writes = 0; static bool g_ec_ignore = false, g_fight = false, g_ec_flip_outside = false;
static uint8_t g_sm_reg[8]; static uint16_t g_bq_id = 0x0040, g_bq_opt = 0x7903, g_bq_cur = 0, g_bq_vol = 0;
static uint16_t g_sbs[256]; // Smart Battery (0x0B) simulada p/ o diagnostico B1 e a prova B4
static int g_sm_bad = 0, g_bq_bad_reg = 0, g_bq_writes = 0; static int g_policy = 0;       // 0 so EC, 1 EC+BQ, 2 nunca
static bool g_ac = true, g_pci_dead = false, g_sbs_ok = true, g_bq_ignore = false, g_pulse = false, g_pulse_state = false, g_ec_dead = false;
static int g_pct = 40, g_temp = 50; static uint16_t g_base = 0x0EE0;

inline uint8_t sm_cur_sts = 0;
inline uint8_t inb(uint16_t p) {
    if (g_ec_dead && (p == 0x66 || p == 0x62)) return 0xFF;   // P2-1: EC mudo (leitura falha)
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
    if ((slva >> 1) == 0x0B) {                               // Smart Battery: so leitura
        if (!(slva & 1)) { sm_cur_sts = 0x04; return; }
        const uint16_t v = g_sbs[cmd]; g_sm_reg[5] = v & 0xFF; g_sm_reg[6] = v >> 8;
        sm_cur_sts = 0x02; return;
    }
    if ((slva >> 1) != 0x09) { sm_cur_sts = 0x04; return; }   // ninguem responde: DEV_ERR
    const bool rd = slva & 1;
    uint16_t* reg = nullptr; uint16_t idv = g_bq_id;
    if (cmd == 0xFE) reg = &idv; else if (cmd == 0x12) reg = &g_bq_opt; else if (cmd == 0x14) reg = &g_bq_cur; else if (cmd == 0x15) reg = &g_bq_vol;
    if (rd) {
        uint16_t v = reg ? *reg : 0; g_sm_reg[5] = v & 0xFF; g_sm_reg[6] = v >> 8;
    } else {
        ++g_bq_writes;
        if (cmd != 0x12 && cmd != 0x14 && cmd != 0x15) { ++g_bq_bad_reg; sm_cur_sts = 0x02; return; }
        uint16_t v = static_cast<uint16_t>(g_sm_reg[5] | (g_sm_reg[6] << 8));
        if (cmd == 0x14) { if (v & ~0x1FC0) ++g_sm_bad; v &= 0x1FC0; }
        if (!g_bq_ignore) *reg = v;   // P2-2: ignora a escrita p/ simular restauracao perdida
    }
    sm_cur_sts = 0x02;
}
inline void outb(uint16_t p, uint8_t v) {
    if (p == 0x66) { g_ecst = v == 0x80 ? 1 : (v == 0x81 ? 3 : 0); return; }
    if (p == 0x62) {
        if (g_ecst == 1) { g_ecout = g_ram[v]; g_obf = true; g_ecst = 0; }
        else if (g_ecst == 3) { g_ecaddr = v; g_ecst = 4; }
        else if (g_ecst == 4) {
            ++g_ec_writes; if (g_ecaddr != 0x07 && g_ecaddr != 0x3B) ++g_ec_bad_writes;
            if (!g_ec_ignore) {
                g_ram[g_ecaddr] = v;
                // P2-4: o firmware do EC muda um bit FORA da mascara depois da nossa escrita
                if (g_ec_flip_outside && g_ecaddr == 0x07) g_ram[0x07] ^= 0x01;
            }
            g_ecst = 0;
        }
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
    if (g_pulse) { g_pulse_state = !g_pulse_state; if (!g_pulse_state) r = 0; }  // P2-8: corrente em pulsos
    if (g_fight) g_ram[7] = 0xE0;                            // o firmware desfaz depois de cada amostra
    return r;
}
// Hook SBS vivo (P1-1): le a Smart Battery simulada direto, sem passar pelo snapshot morto.
inline bool sbs_hook(ecchg::SbsLive& o) {
    if (!g_sbs_ok) return false;
    o.valid = true;
    o.soc_pct = g_sbs[dell_power::SBS_REL_SOC];
    o.current_ma = static_cast<int16_t>(g_sbs[dell_power::SBS_CURRENT]);
    o.voltage_mv = g_sbs[dell_power::SBS_VOLTAGE];
    o.temp_decic = dell_power::decikelvin_to_decicelsius(g_sbs[dell_power::SBS_TEMPERATURE]);
    o.status = g_sbs[dell_power::SBS_BATTERY_STATUS];
    o.design_voltage_mv = g_sbs[dell_power::SBS_DESIGN_VOLTAGE];
    o.ac_present = g_ac;
    return true;
}
using namespace ecchg;
inline void reset(int policy) {
    for (int i = 0; i < 256; ++i) { g_ram[i] = 0; }
    g_ram[7] = 0xE0; g_ram[0x3B] = 0x31; g_ram[0x10] = 0xAA;
    g_ecst = 0; g_obf = false; g_ec_bad_writes = g_ec_writes = 0; g_ec_ignore = false; g_fight = false;
    for (auto& x : g_sm_reg) { x = 0; }
    for (auto& x : g_sbs) { x = 0; }
    g_sbs[dell_power::SBS_TEMPERATURE] = 2981;      // 25,0 C
    g_sbs[dell_power::SBS_VOLTAGE] = 12000;
    g_sbs[dell_power::SBS_CURRENT] = 0;
    g_sbs[dell_power::SBS_REL_SOC] = 40;
    g_sbs[dell_power::SBS_REM_CAPACITY] = 1000;
    g_sbs[dell_power::SBS_FULL_CAPACITY] = 2700;
    g_sbs[dell_power::SBS_DESIGN_CAPACITY] = 3000;
    g_sbs[dell_power::SBS_CYCLE_COUNT] = 123;
    g_sbs[dell_power::SBS_CHARGING_VOLTAGE] = 12600;
    g_sbs[dell_power::SBS_CHARGING_CURRENT] = 1024;
    g_sbs[dell_power::SBS_BATTERY_STATUS] = 0;
    g_sbs[dell_power::SBS_DESIGN_VOLTAGE] = 11100;  // pack 3S
    g_bq_id = 0x0040; g_bq_opt = 0x7903; g_bq_cur = 0; g_bq_vol = 0; sm_cur_sts = 0;
    g_sm_bad = g_bq_bad_reg = g_bq_writes = 0; g_policy = policy; g_ac = true; g_pci_dead = false; g_pct = 40; g_temp = 50; g_base = 0x0EE0;
    g_sbs_ok = true; g_bq_ignore = false; g_pulse = false; g_pulse_state = false; g_ec_flip_outside = false; g_ec_dead = false;
    acpiec::ops() = acpiec::Ops{inb, outb};
}
inline Manager& fresh(Manager& m, bool vm = false, bool machine = true) {
    Ops o{}; o.inb = inb; o.outb = outb; o.pci_read32 = pci;
    Sensors s{}; s.ac_present = ac; s.battery_pct = pct; s.charge_ma = chg; s.temp_c = temp;
    m.set_backends(o, s); m.probe(machine, vm, true); return m;
}
inline Manager& fresh_sbs(Manager& m, bool vm = false, bool machine = true) {
    Ops o{}; o.inb = inb; o.outb = outb; o.pci_read32 = pci;
    Sensors s{}; s.ac_present = ac; s.battery_pct = pct; s.charge_ma = chg; s.temp_c = temp;
    s.sbs = sbs_hook;   // P1-1: fonte primaria viva (o legado fica como fallback)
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

inline void test_safecharge_proof() {
    using namespace dell_power;
    // B1: diagnostico via telemetria SBS (0x10/0x18/0x17)
    reset(1);
    SafeChargeController chg;
    ecchg::Ops so{}; so.inb = inb; so.outb = outb; so.pci_read32 = pci;
    acpiec::Ports ports{}; ports.cmd = 0x66; ports.data = 0x62;
    chg.set_backends(so, ports, intelpm::Ops{}, ac);
    SafeChargeConfig cfg{}; cfg.unlock_bd_prochot = false;
    CHECK(chg.init(cfg), "carga B1: init do leitor SBS ok");
    const BatteryTelemetry t0 = chg.read_telemetry();
    CHECK(t0.valid && t0.cycle_known && t0.cycle_count == 123 && t0.design_mah == 3000 && t0.full_mah == 2700 && t0.health_pct == 90,
          "carga B1: saude 90% (2700/3000 mAh), 123 ciclos, tensao 12000 mV");
    g_sbs[SBS_DESIGN_CAPACITY] = 0;
    const BatteryTelemetry t1 = chg.read_telemetry();
    CHECK(t1.health_pct == -1 && t1.design_mah == 0, "carga B1: sem DesignCapacity (0x18), saude nao inventada");
    g_sbs[SBS_DESIGN_CAPACITY] = 3000;
    // H-05: sentinela 0xFFFF em 0x17/0x18 = "nao implementado", nao 65535
    g_sbs[SBS_DESIGN_CAPACITY] = 0xFFFF;
    g_sbs[SBS_CYCLE_COUNT] = 0xFFFF;
    const BatteryTelemetry t1b = chg.read_telemetry();
    CHECK(t1b.health_pct == -1 && t1b.design_mah == 0 && !t1b.cycle_known, "carga H-05: 0xFFFF em 0x17/0x18 tratado como nao informado");
    g_sbs[SBS_DESIGN_CAPACITY] = 3000;
    g_sbs[SBS_CYCLE_COUNT] = 123;

    // B4: EC reescreve 0x14 entre ticks e a corrente nunca aparece -> aborta e restaura.
    // H-07: a reescrita agora e DETECTADA (contador bq14_divergences), nao so sofrida.
    reset(1);
    g_bq_opt = 0x7902; g_bq_cur = ecchg::encode_ma(512);   // P1-9: originais nao-triviais (sem INHIBIT, 512 mA)
    SafeChargeController c2;
    c2.set_backends(so, ports, intelpm::Ops{}, ac);
    CHECK(c2.init(cfg) && c2.start(1000), "carga B4: start em 40% com EC bloqueado");
    CHECK(c2.applied_ma() == 768, "carga B4: corrente lenta inicial 768 mA");
    const uint32_t w0 = c2.watchdog_writes();
    for (uint32_t t = 2500; t <= 10000; t += 1500) {
        CHECK(c2.tick(t), "carga B4: tick com EC reescrevendo 0x14");
        g_bq_cur = 0;   // o EC desfaz o ChargeCurrent entre ticks
    }
    CHECK(c2.active() && c2.watchdog_writes() > w0 && c2.applied_ma() >= 768u && c2.applied_ma() <= 1152u,
          "carga B4: EC que reescreve 0x14 e reaplicado (watchdog), sem abortar antes da prova");
    CHECK(c2.bq14_divergences() > 0, "carga H-07: reescritas do EC em 0x14 detectadas pelo contador");
    bool aborted = false;
    for (uint32_t t = 11500; t <= 22000; t += 1500) { if (!c2.tick(t)) aborted = true; }
    CHECK(aborted && !c2.active() && c2.stage() == ChargeStage::FAULT_CUTOFF,
          "carga B4: corrente nunca aparece -> aborta apos a prova de 20 s (FAULT_CUTOFF)");
    CHECK(kstd::contains(c2.fault_reason(), "corrente"), "carga B4: motivo do aborto informa a corrente");
    CHECK(g_bq_cur == ecchg::encode_ma(512) && (g_bq_opt & 1) == 0 && g_ram[7] == 0xE0 && g_ram[0x3B] == 0x31,
          "carga P1-9: corte de emergencia restaura os originais nao-triviais (BQ 512 mA sem INHIBIT, EC 0x07=0xE0, 0x3B=0x31)");
    CHECK(!c2.restore_partial(), "carga P2-2: restauracao com read-back confirmado (sem divergencia)");
    CHECK(c2.applied_ma() == 0, "carga B4: corrente aplicada zerada apos o corte");

    // Controle positivo: corrente aparece -> nao aborta
    reset(1);
    g_sbs[SBS_CURRENT] = 800;
    SafeChargeController c3;
    c3.set_backends(so, ports, intelpm::Ops{}, ac);
    CHECK(c3.init(cfg) && c3.start(1000), "carga B4: start com corrente presente");
    for (uint32_t t = 2500; t <= 31000; t += 1500) CHECK(c3.tick(t), "carga B4: corrente presente nao aborta");
    CHECK(c3.active(), "carga B4: com corrente medida, segue carregando apos 30 s");

    // P2-8 (SafeCharge): pulsos isolados de corrente nao zeram o relogio da prova
    reset(1);
    SafeChargeController c5;
    c5.set_backends(so, ports, intelpm::Ops{}, ac);
    CHECK(c5.init(cfg) && c5.start(1000), "carga P2-8: start p/ pulso");
    bool aborted_pulse = false;
    for (uint32_t t = 2500; t <= 26000; t += 1500) {
        g_sbs[SBS_CURRENT] = (t % 3000 == 2500) ? 800 : 0;   // pulso a cada 2 ticks
        if (!c5.tick(t)) aborted_pulse = true;
    }
    CHECK(aborted_pulse && !c5.active(), "carga P2-8: pulsos isolados nao adiam o aborto da prova de 20 s");

    // P1-8: SBS pede 16500 mV com pack 3S -> 0x15 NAO e escrito
    reset(1);
    g_sbs[dell_power::SBS_CHARGING_VOLTAGE] = 16500;   // pack 3S (design 11100), max efetivo 13050
    g_bq_vol = 0;
    SafeChargeController c8;
    c8.set_backends(so, ports, intelpm::Ops{}, ac);
    SafeChargeConfig cfg8{}; cfg8.unlock_bd_prochot = false; cfg8.allow_charge_voltage_write = true;
    CHECK(c8.init(cfg8), "carga P1-8: init com escrita de 0x15 autorizada");
    CHECK(!c8.start(1000), "carga P1-8: start recusa SBS pedindo 16500 mV num pack 3S");
    CHECK(g_bq_vol == 0, "carga P1-8: 0x15 nao escrito (ChargeVoltage acima do maximo do pack)");
    // P1-8 positivo: 12600 mV num pack 3S -> 0x15 escrito e confirmado por read-back
    reset(1);
    g_sbs[dell_power::SBS_CHARGING_VOLTAGE] = 12600;
    g_bq_vol = 0;
    SafeChargeController c9;
    c9.set_backends(so, ports, intelpm::Ops{}, ac);
    CHECK(c9.init(cfg8) && c9.start(1000), "carga P1-8: start com 12600 mV num pack 3S");
    CHECK(g_bq_vol == dell_power::encode_charge_voltage_mv(12600) && c9.applied_mv() == 12592,
          "carga P1-8: 0x15 escrito com 12600 mV e confirmado por read-back (12592 mV quantizado)");
    CHECK(dell_power::encode_charge_voltage_mv(99999) == dell_power::encode_charge_voltage_mv(17400), "carga P1-8: encode de ChargeVoltage travado em 17400 mV");

    // P1-10: ramo FULL restaura o BD PROCHOT (via intelpm::Manager, P2-13)
    reset(1);
    g_sbs[dell_power::SBS_REL_SOC] = 100;
    g_sbs[dell_power::SBS_CURRENT] = 0;
    power26test::reset_cpu();
    intelpm::Ops po{power26test::rd, power26test::wr, power26test::now_us};
    intelpm::manager().set_ops(po);
    CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "carga P1-10: probe do gerenciador global");
    SafeChargeController c10;
    c10.set_backends(so, ports, intelpm::Ops{}, ac);
    c10.set_pm_manager(&intelpm::manager());
    SafeChargeConfig cfg10{}; cfg10.unlock_bd_prochot = true;
    CHECK(c10.init(cfg10) && c10.bd_prochot_unlocked(), "carga P1-10: init desbloqueia BD PROCHOT pelo Manager");
    CHECK((power26test::get(intelpm::MSR_POWER_CTL) & 1) == 0, "carga P1-10: BD PROCHOT desligado apos o unlock");
    CHECK(c10.start(1000), "carga P1-10: start com bateria em 100%");
    CHECK(c10.stage() == ChargeStage::FULL && !c10.active() && !c10.bd_prochot_unlocked(), "carga P1-10: FULL encerra e restaura o BD PROCHOT");
    CHECK((power26test::get(intelpm::MSR_POWER_CTL) & 1) == 1, "carga P1-10: MSR_POWER_CTL volta ao valor do firmware");
    intelpm::manager().restore_firmware("fim do teste P1-10");
}

inline void test_carga_correcoes() {
    // P1-7: teto de corrente amarrado ao carregador
    CHECK(ecchg::charge_current_cap_ma(0, 12000) == 1152, "carga P1-7: adaptador desconhecido trava em 1152 mA");
    CHECK(ecchg::charge_current_cap_ma(45, 12000) == 2354, "carga P1-7: 45 W -> (38,25-10) W / 12 V = 2354 mA");
    CHECK(ecchg::charge_current_cap_ma(65, 12000) == 3008, "carga P1-7: 65 W daria 3770 mA, mas o teto duro de 3008 mA manda");
    // P1-1: sensores vivos via SBS (sem protocolo EFI, enable nao recusa por pct quando o SBS responde)
    reset(0); g_pct = -1;   // legado morto (snapshot: pct -1, corrente 0, ac sempre true)
    Manager v; fresh_sbs(v);
    CHECK(v.enable(Config{}, 1000) && v.state() == State::EC_TRY, "carga P1-1: enable nao recusa por pct quando o SBS responde (SoC 40%)");
    g_sbs[dell_power::SBS_CURRENT] = 1200;
    uint32_t t = run_ticks(v, 1000, 4);
    CHECK(v.state() == State::HOLD && v.sbs_snapshot().current_ma == 1200, "carga P1-1: corrente SBS viva leva a HOLD");
    g_sbs[dell_power::SBS_CURRENT] = 0;   // o hardware muda: a corrente some
    t = run_ticks(v, t, 250);
    CHECK(v.state() == State::FAILED && v.sbs_snapshot().current_ma == 0, "carga P1-1: sensor acompanha o hardware (corrente some -> perda detectada, nao congelado)");
    // P1-1: SBS sem resposta recusa (falha fechada)
    reset(0); g_sbs_ok = false; Manager v2; fresh_sbs(v2);
    CHECK(!v2.enable(Config{}, 1000) && kstd::contains(v2.last(), "SBS"), "carga P1-1: SBS sem resposta recusa sem escrever");
    // P1-6: supervisao SBS no tick (mesmas janelas do SafeCharge)
    reset(0); Manager h; fresh_sbs(h);
    CHECK(h.enable(Config{}, 1000), "carga P1-6: enable p/ supervisao");
    g_sbs[dell_power::SBS_CURRENT] = 1200; t = run_ticks(h, 1000, 4);
    CHECK(h.state() == State::HOLD, "carga P1-6: HOLD antes da supervisao");
    g_sbs[dell_power::SBS_TEMPERATURE] = 3181;   // 45,0 C
    t = run_ticks(h, t, 1);
    CHECK(h.state() == State::FAILED && kstd::contains(h.last(), "45"), "carga P1-6: bateria >= 45 C corta");
    reset(0); Manager h2; fresh_sbs(h2);
    CHECK(h2.enable(Config{}, 1000), "carga P1-6: enable p/ sobretensao");
    g_sbs[dell_power::SBS_CURRENT] = 1200; t = run_ticks(h2, 1000, 4);
    g_sbs[dell_power::SBS_VOLTAGE] = 14000;   // pack 3S (design 11100), max 13050
    t = run_ticks(h2, t, 1);
    CHECK(h2.state() == State::FAILED && kstd::contains(h2.last(), "sobretensao"), "carga P1-6: sobretensao 3S corta");
    reset(0); Manager h3; fresh_sbs(h3);
    CHECK(h3.enable(Config{}, 1000), "carga P1-6: enable p/ dV");
    g_sbs[dell_power::SBS_CURRENT] = 1200; t = run_ticks(h3, 1000, 4);
    g_sbs[dell_power::SBS_VOLTAGE] = 12700;   // |dV| = 700 mV
    t = run_ticks(h3, t, 1);
    CHECK(h3.state() == State::FAILED && kstd::contains(h3.last(), "dV"), "carga P1-6: |dV| > 600 mV corta");
    reset(0); Manager h4; fresh_sbs(h4);
    CHECK(h4.enable(Config{}, 1000), "carga P1-6: enable p/ alarme");
    g_sbs[dell_power::SBS_CURRENT] = 1200; t = run_ticks(h4, 1000, 4);
    g_sbs[dell_power::SBS_BATTERY_STATUS] = 0x8000;   // OVER_CHARGED
    t = run_ticks(h4, t, 1);
    CHECK(h4.state() == State::FAILED && kstd::contains(h4.last(), "alarme"), "carga P1-6: alarme SBS corta");
    // P1-6: rampa de corrente com SoC baixo (512 mA, nao o alvo cheio de uma vez)
    reset(1); g_sbs[dell_power::SBS_REL_SOC] = 2;
    Manager h5; fresh_sbs(h5);
    CHECK(h5.enable(Config{}, 1000), "carga P1-6: enable p/ rampa");
    t = run_ticks(h5, 1000, 90);   // 22,5 s: passa da prova do degrau EC
    CHECK(h5.state() == State::BQ_TRY && (g_bq_cur & 0x1FC0) == ecchg::encode_ma(512), "carga P1-6: SoC 2% -> degrau BQ com rampa de 512 mA");
    // P1-7: alvo travado no teto do carregador no enable
    reset(0); Manager p7; fresh_sbs(p7);
    Config cp{}; cp.target_ma = 3008; cp.adapter_w = 0;
    CHECK(p7.enable(cp, 1000) && p7.config().target_ma == 1152, "carga P1-7: alvo 3008 mA travado em 1152 mA sem carregador informado");
    reset(0); Manager p8; fresh_sbs(p8);
    Config cp2{}; cp2.target_ma = 3008; cp2.adapter_w = 45;
    CHECK(p8.enable(cp2, 1000) && p8.config().target_ma == 2354, "carga P1-7: alvo 3008 mA travado em 2354 mA com carregador de 45 W");
    // P2-1: falhas transitorias espacadas nao abortam; 5 consecutivas abortam
    reset(0); Manager w; fresh(w);
    CHECK(w.enable(Config{}, 1000), "carga P2-1: enable");
    t = run_ticks(w, 1000, 8);
    CHECK(w.state() == State::HOLD, "carga P2-1: HOLD");
    for (int i = 0; i < 4; ++i) {
        g_ec_dead = true; t = run_ticks(w, t, 1);
        CHECK(w.state() == State::HOLD, "carga P2-1: falha transitoria de leitura do EC nao aborta");
        g_ec_dead = false; t = run_ticks(w, t, 1);
        CHECK(w.state() == State::HOLD, "carga P2-1: sucesso apos a transitoria recupera");
    }
    g_ec_dead = true; t = run_ticks(w, t, 5);
    CHECK(w.state() == State::FAILED, "carga P2-1: 5 falhas consecutivas de escrita abortam");
    g_ec_dead = false;
    // P2-2: restauracao com read-back divergente e denunciada
    reset(1); Manager r2; fresh(r2);
    CHECK(r2.enable(Config{}, 1000), "carga P2-2: enable");
    t = run_ticks(r2, 1000, 100);
    CHECK(r2.state() == State::HOLD, "carga P2-2: HOLD com BQ escrito");
    g_bq_ignore = true; g_ac = false; t = run_ticks(r2, t, 1);
    CHECK(r2.state() == State::FAILED && kstd::contains(r2.last(), "RESTAURACAO PARCIAL"), "carga P2-2: restauracao perdida no BQ vira RESTAURACAO PARCIAL");
    g_bq_ignore = false; g_ac = true;
    // P2-3: dois SmBus no mesmo barramento, leituras intercaladas sem corrupcao
    reset(0);
    SmBus sb1, sb2; Ops o{}; o.inb = inb; o.outb = outb; o.pci_read32 = pci;
    CHECK(sb1.init(o) && sb2.init(o), "carga P2-3: dois SmBus no mesmo barramento iniciam (trava unica)");
    uint16_t ra = 0, rb = 0;
    CHECK(sb1.read_word(0x09, 0xFE, ra) && sb2.read_word(0x0B, 0x09, rb) && ra == 0x0040 && rb == 12000, "carga P2-3: leituras intercaladas nao se corrompem");
    // P2-4: janela RMW contra o firmware do EC e detectada (bit fora da mascara muda)
    reset(0); g_ec_flip_outside = true;
    const int div0 = acpiec::rmw_outside_mask_divergences();
    Manager d4; fresh(d4);
    CHECK(d4.enable(Config{}, 1000), "carga P2-4: enable com EC disputando bits fora da mascara");
    CHECK(acpiec::rmw_outside_mask_divergences() > div0, "carga P2-4: divergencia fora da mascara contada (janela RMW documentada)");
    g_ec_flip_outside = false;
    // P2-8: pulsos isolados de corrente nao contam como "carregando" (debounce)
    reset(0); g_pulse = true; Manager pu; fresh(pu);
    CHECK(pu.enable(Config{}, 1000), "carga P2-8: enable p/ pulso");
    t = run_ticks(pu, 1000, 200);   // 50 s de pulsos
    CHECK(pu.state() == State::FAILED && kstd::contains(pu.last(), "nenhum degrau"), "carga P2-8: pulsos isolados nao contam como carregando");
    g_pulse = false;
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
    BootInfo bi{}; kstd::strcpy_safe(bi.smbios_maker, "Dell Inc.", sizeof bi.smbios_maker); kstd::strcpy_safe(bi.smbios_product, "Inspiron 5558", sizeof bi.smbios_product);
    shelldrv::LineSink sink{nullptr, cap_line};
    // P2-11: inibicao em memoria vale sem cfg salvo (e sem nem sondar o hardware)
    {
        static OmniFS fsx; fsx.init(bi, "x", "y");
        chargeui::session_inhibit() = true;
        g_capn = 0; g_cap[0] = 0;
        CHECK(!chargeui::apply_saved(fsx, &bi, 1000, sink) && !chargeui::probed(), "carga P2-11: inibicao em memoria impede o auto sem nem sondar");
        chargeui::session_inhibit() = false;
        CHECK(!chargeui::apply_saved(fsx, &bi, 1000, sink) && chargeui::probed(), "carga P2-11: sem inibicao, o boot tenta sondar (e recusa sem EC)");
        chargeui::probed() = false;
        chargeui::inhibit_unsaved() = false;
    }
    // P1-7: `carga corrente` acima do teto exige `desempenho carregador <W>` antes
    {
        char b0[] = "carga", b1[] = "corrente", b2[] = "3008"; char* bv[] = {b0, b1, b2};
        g_capn = 0; g_cap[0] = 0; chargeui::cmd(3, bv, nullptr, &bi, 1000, sink);
        CHECK(kstd::contains(g_cap, "desempenho carregador"), "carga P1-7: corrente 3008 mA sem carregador informado e recusada no Shell");
        char c2[] = "1024"; char* cv[] = {b0, b1, c2};
        g_capn = 0; g_cap[0] = 0; chargeui::cmd(3, cv, nullptr, &bi, 1000, sink);
        CHECK(!kstd::contains(g_cap, "desempenho carregador"), "carga P1-7: corrente 1024 mA (dentro do teto) nao e recusada");
        chargeui::inhibit_unsaved() = false;
    }
    test_carga_correcoes();
    // Os 3 comandos abaixo exigem EC virgem (g_ec_writes == 0); test_carga_correcoes() deixou
    // escritas para tras — zerar o fixture antes (regressao de ordem de teste, nao de producao).
    reset(0); chargeui::probed() = false;
    char a0[] = "carga", a1[] = "ativar"; char* av[] = {a0, a1};
    g_capn = 0; g_cap[0] = 0; chargeui::cmd(2, av, nullptr, &bi, 1000, sink);
    CHECK(kstd::contains(g_cap, "Nao ativado") && g_ec_writes == 0, "carga: `carga ativar` sem EC/ACPI recusa e nao escreve");
    char a2[] = "verificar"; char* av2[] = {a0, a2};
    g_capn = 0; g_cap[0] = 0; chargeui::cmd(2, av2, nullptr, &bi, 1000, sink);
    CHECK(g_cap[0] != 0 && g_ec_writes == 0, "carga: `carga verificar` responde e e somente leitura");
    char a3[] = "diagnostico"; char* av3[] = {a0, a3};
    g_capn = 0; g_cap[0] = 0; chargeui::cmd(2, av3, nullptr, &bi, 1000, sink);
    CHECK(kstd::contains(g_cap, "indisponivel") && g_ec_writes == 0, "carga: `carga diagnostico` sem EC/ACPI recusa e nao escreve");
    test_safecharge_proof();
}
} // namespace cargatest
