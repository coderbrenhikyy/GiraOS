// Rodada 3 — Bloco B (R3-B3): Teste em host do caminho ISL88731 (Renesas FN9258 Rev 3.00)
// Verifica: (1) kEnableIsl88731 == false recusa start() por padrao;
//           (2) com override exclusivo de host, ISL88731 fake que NACKa 0x12 funciona com read-back
//               em 0x14/0x15 e emergency_cutoff() zera 0x14 e 0x15 sem tocar 0x12.
// STATUS FISICO: PENDENTE DE APROVACAO HUMANA / VALIDACAO EM HARDWARE.
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "../arch/dell_safe_charge.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) ++g_pass;
    else { ++g_fail; std::fprintf(stderr, "FAIL: %s\n", msg); }
}

namespace fake_isl {
static uint16_t chg[256]{};
static uint16_t sbs[256]{};
static int      reg12_touches = 0;
static uint16_t sm_base = 0xF040u;
static uint8_t  sm_addr = 0, sm_cmd = 0, sm_d0 = 0, sm_d1 = 0, sm_sts = 0;

static void reset() {
    std::memset(chg, 0, sizeof(chg));
    std::memset(sbs, 0, sizeof(sbs));
    reg12_touches = 0;
    sm_sts = 0;
    chg[dell_power::CHG_REG_MFG_ID] = 0x0049u; // 'I' Intersil/Renesas
    chg[dell_power::CHG_REG_DEV_ID] = 0x0001u; // ISL88731 (FN9258 p.11)
    chg[dell_power::CHG_REG_CURRENT] = 0x0000u; // POR = 0
    chg[dell_power::CHG_REG_VOLTAGE] = 0x0000u; // POR = 0

    sbs[dell_power::SBS_TEMPERATURE]      = 3031u; // 30.0 C
    sbs[dell_power::SBS_VOLTAGE]          = 11400u;
    sbs[dell_power::SBS_CURRENT]          = 0u;
    sbs[dell_power::SBS_REL_SOC]          = 50u;
    sbs[dell_power::SBS_REM_CAPACITY]     = 2000u;
    sbs[dell_power::SBS_FULL_CAPACITY]    = 4000u;
    sbs[dell_power::SBS_CHARGING_VOLTAGE] = 12600u;
    sbs[dell_power::SBS_CHARGING_CURRENT] = 1000u;
    sbs[dell_power::SBS_BATTERY_STATUS]   = 0x0000u;
    sbs[dell_power::SBS_DESIGN_VOLTAGE]   = 11100u; // 3S
}

static uint32_t pci_r32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off) {
    if (bus == 0 && dev == 0x1F && fn == 3) {
        if (off == 0x00) return 0x9CA28086u;
        if (off == 0x08) return 0x0C050000u;
        if (off == 0x20) return static_cast<uint32_t>(sm_base) | 1u;
        if (off == 0x40) return 0x00000001u;
    }
    return 0xFFFFFFFFu;
}
static uint8_t io_in8(uint16_t p) {
    uint16_t r = static_cast<uint16_t>(p - sm_base);
    if (r == 0x00) return sm_sts;
    if (r == 0x05) return sm_d0;
    if (r == 0x06) return sm_d1;
    return 0;
}
static void io_out8(uint16_t p, uint8_t v) {
    uint16_t r = static_cast<uint16_t>(p - sm_base);
    if (r == 0x00) { sm_sts &= static_cast<uint8_t>(~v); return; }
    if (r == 0x04) { sm_addr = v; return; }
    if (r == 0x03) { sm_cmd = v; return; }
    if (r == 0x05) { sm_d0 = v; return; }
    if (r == 0x06) { sm_d1 = v; return; }
    if (r == 0x02 && (v & 0x40u)) {
        const uint8_t dev = static_cast<uint8_t>(sm_addr >> 1);
        const bool is_read = (sm_addr & 1u) != 0u;
        if (dev == dell_power::CHARGER_ADDR && sm_cmd == dell_power::CHG_REG_OPTION) {
            ++reg12_touches;
            sm_sts = 0x04u; // DEV_ERR: ISL88731 nao possui registrador 0x12!
            return;
        }
        uint16_t* bank = (dev == dell_power::CHARGER_ADDR) ? chg : sbs;
        if (is_read) {
            uint16_t w = bank[sm_cmd];
            sm_d0 = static_cast<uint8_t>(w & 0xFFu);
            sm_d1 = static_cast<uint8_t>(w >> 8);
        } else {
            uint16_t w = static_cast<uint16_t>(sm_d0 | (static_cast<uint16_t>(sm_d1) << 8));
            if (dev == dell_power::CHARGER_ADDR && sm_cmd == dell_power::CHG_REG_CURRENT) w &= 0x1FC0u;
            if (dev == dell_power::CHARGER_ADDR && sm_cmd == dell_power::CHG_REG_VOLTAGE) w &= 0x7FF0u;
            bank[sm_cmd] = w;
        }
        sm_sts = 0x02u;
    }
}
static bool ac_on() { return true; }
static int  cpu_t() { return 50; }
} // namespace fake_isl

} // namespace

int main() {
    check(!dell_power::kEnableIsl88731, "R3-B3: kEnableIsl88731 e false por padrao");

    fake_isl::reset();
    ecchg::Ops ops{};
    ops.pci_read32 = fake_isl::pci_r32;
    ops.inb = fake_isl::io_in8;
    ops.outb = fake_isl::io_out8;

    // 1) Com config padrao (kEnableIsl88731 == false): DEVE recusar start()
    dell_power::SafeChargeController chg_default;
    chg_default.set_backends(ops, {}, {}, fake_isl::ac_on, fake_isl::cpu_t);
    check(chg_default.init(dell_power::SafeChargeConfig{}), "init() identifica SMBus e chip");
    check(chg_default.chip() == dell_power::ChargerChip::ISL88731, "Chip ISL88731 identificado (0x0049/0x0001)");
    check(!chg_default.start(1000), "R3-B3: start() recusa ISL88731 por padrao");
    check(fake_isl::reg12_touches == 0, "R3-B3: 0 acessos ao registrador inexistente 0x12");

    // 2) Com override exclusivo de teste em host: aplica carga e corta em sobretemperatura
    dell_power::SafeChargeConfig cfg{};
    cfg.allow_isl88731_host_test = true;
    cfg.allow_charge_voltage_write = true;
    dell_power::SafeChargeController chg_host;
    chg_host.set_backends(ops, {}, {}, fake_isl::ac_on, fake_isl::cpu_t);
    check(chg_host.init(cfg), "R3-B3 host model: init() ok");
    check(chg_host.start(1000), "R3-B3 host model: start() aceita ISL88731 sob override de teste");
    check(chg_host.tick(2000), "R3-B3 host model: tick() grava 0x14/0x15 com read-back");
    check(fake_isl::chg[dell_power::CHG_REG_CURRENT] > 0u && fake_isl::chg[dell_power::CHG_REG_VOLTAGE] > 0u,
          "R3-B3 host model: ChargeCurrent e ChargeVoltage gravados");
    check(fake_isl::reg12_touches == 0, "R3-B3 host model: 0 acessos a 0x12 durante carga");

    // Injeta sobretemperatura (46.0 C = 3191 dK) -> emergency_cutoff deve zerar 0x14 e 0x15
    fake_isl::sbs[dell_power::SBS_TEMPERATURE] = 3191u;
    check(!chg_host.tick(3000), "R3-B3 host model: corte termico dispara em 46 C");
    check(fake_isl::chg[dell_power::CHG_REG_CURRENT] == 0u && fake_isl::chg[dell_power::CHG_REG_VOLTAGE] == 0u,
          "R3-B3 host model: emergency_cutoff zerou 0x14 e 0x15");
    check(fake_isl::reg12_touches == 0, "R3-B3 host model: 0 acessos a 0x12 no corte de emergencia");

    std::printf("[GiraOS R3-B3 ISL88731 Host Model Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
