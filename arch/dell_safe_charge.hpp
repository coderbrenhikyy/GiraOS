#pragma once
// GiraOS Elite v4.0 — Engenharia de Energia & Carregamento Forcado Seguro (Dell Inspiron 5558)
//
// Arquitetura em 2 camadas para contornar o bloqueio de carregador nao original da Dell:
//   Camada 1 (Software no Kernel — este modulo + arch/ec_charge.hpp + arch/intel_pm.hpp):
//     1) Desbloqueia BD PROCHOT (MSR 0x1FC bit 0) no boot para liberar a CPU de ~400-800 MHz,
//        mantendo intacta a protecao termica interna TCC/TjMax do silicio Intel Broadwell.
//     2) Comunica-se diretamente com ACPI EC (0x62/0x66) e controlador SMBus Intel Broadwell
//        (PCI 00:1f.3) para conversar com o CI carregador (BQ24735/BQ24737/ISL88731 @ 0x09)
//        e com a Smart Battery (SBS @ 0x0B).
//     3) Executa maquina de estados Safe Trickle-to-Nominal com watchdog de 1-2 s:
//        - Estagio 1 (Recuperacao 0%-5%): 256 mA -> 512 mA (faixa 250-500 mA ultra-conservadora).
//        - Estagio 2 (Carga Lenta 5%-85%): 768 mA -> 1024 mA -> 1152 mA (faixa 750-1200 mA),
//          somente se temperatura da bateria (SMBus 0x08) < 40.0 C e tensao subindo estavel.
//        - Estagio 3 (Taper CV 85%-99%): 512 mA -> 256 mA para longevidade das celulas.
//        - Protecoes imediatas: temp >= 40 C (reduz), temp >= 45 C ou CPU >= 85 C (corta),
//          sobretensao, variacao brusca de tensao (|dV| > 600 mV) ou desconexao da fonte.
//   Camada 2 (Hardware 1-Wire PS_ID — tools/dell_adaptador_id/):
//     Quando o EC do notebook mantem o MOSFET ACFET/BATFET fisicamente bloqueado por falta do
//     chip DS2502 no pino central, o firmware AVR dell_id_45W.hex / dell_id_65W.hex emula o
//     protocolo 1-Wire PS_ID da Dell para que o hardware enxergue um carregador original 45W/65W.

#include <stdint.h>
#include <stddef.h>
#include "ec_charge.hpp"
#include "intel_pm.hpp"

namespace dell_power {

// Enderecos e comandos Smart Battery System (SBS v1.1) e Charger IC (BQ24735/BQ24737/ISL88731)
inline constexpr uint8_t CHARGER_ADDR          = 0x09;
inline constexpr uint8_t SMART_BATTERY_ADDR    = 0x0B;

// Registradores Smart Battery (0x0B)
inline constexpr uint8_t SBS_TEMPERATURE       = 0x08; // 0.1 Kelvin
inline constexpr uint8_t SBS_VOLTAGE           = 0x09; // mV
inline constexpr uint8_t SBS_CURRENT           = 0x0A; // mA (signed int16_t)
inline constexpr uint8_t SBS_REL_SOC           = 0x0D; // % (0..100)
inline constexpr uint8_t SBS_REM_CAPACITY      = 0x0F; // mAh
inline constexpr uint8_t SBS_FULL_CAPACITY     = 0x10; // mAh
inline constexpr uint8_t SBS_CHARGING_CURRENT  = 0x14; // mA desejado pela bateria
inline constexpr uint8_t SBS_CHARGING_VOLTAGE  = 0x15; // mV desejado pela bateria
inline constexpr uint8_t SBS_BATTERY_STATUS    = 0x16;
inline constexpr uint8_t SBS_DESIGN_VOLTAGE    = 0x19; // mV nominal (3S ~11100, 4S ~14800)
// Alarmes criticos SBS_BATTERY_STATUS (0x16): OVER_CHARGED (0x8000), TERMINATE_CHARGE (0x4000), OVER_TEMP (0x1000)
inline constexpr uint16_t SBS_ALARM_MASK       = 0xD000u;
inline constexpr uint32_t MAX_VOLTAGE_3S_MV    = 13050u;
inline constexpr uint32_t MAX_VOLTAGE_4S_MV    = 17400u;

// Registradores Charger IC (0x09 — BQ24735/BQ24737/ISL88731)
inline constexpr uint8_t CHG_REG_OPTION        = 0x12;
inline constexpr uint8_t CHG_REG_CURRENT       = 0x14;
inline constexpr uint8_t CHG_REG_VOLTAGE       = 0x15;
inline constexpr uint8_t CHG_REG_INPUT_CURRENT = 0x3F;
inline constexpr uint8_t CHG_REG_MFG_ID        = 0xFE;
inline constexpr uint8_t CHG_REG_DEV_ID        = 0xFF;

inline constexpr uint16_t CHG_OPT_INHIBIT      = 0x0001;
// [GIRA-24] Watchdog Timer hardware BQ24735/BQ24737: bits [14:13] de ChargeOption (0x12)
// 00=desabilitado, 01=44s, 10=88s, 11=175s
inline constexpr uint16_t CHG_OPT_WDTMR_MASK   = 0x6000u;
inline constexpr uint16_t CHG_OPT_WDTMR_44S    = 0x2000u;
// [R3-B3] Renesas/Intersil ISL88731 (Datasheet FN9258 Rev 3.00, p. 11 & 15):
//   - Suporta apenas 5 registradores SMBus: 0x14 (ChargeCurrent), 0x15 (ChargeVoltage),
//     0x3F (InputCurrent), 0xFE (MfgID=0x0049), 0xFF (DevID=0x0001). NAO possui 0x12 (ChargeOption).
//   - Watchdog hardware fixo: 175 s Charger Timeout sem escrita em 0x14/0x15 + 25 ms SCL-low timeout.
//   - DESABILITADO POR PADRAO ate validacao em bancada (PENDENTE DE APROVACAO HUMANA).
inline constexpr bool     kEnableIsl88731           = false;
inline constexpr uint32_t ISL88731_HW_TIMEOUT_MS    = 175000u;

// Codificacao ChargeVoltage do BQ24735/BQ24737/ISL88731: LSB = 16 mV em bits [14:4]
inline uint16_t encode_charge_voltage_mv(uint32_t mv) {
    if (mv > 19200u) mv = 19200u;
    return static_cast<uint16_t>((mv / 16u) << 4) & 0x7FF0u;
}
inline uint32_t decode_charge_voltage_mv(uint16_t reg) {
    return ((reg >> 4) & 0x07FFu) * 16u;
}

// Conversao 0.1 Kelvin -> decimos de grau Celsius (ex.: 3131 dK = 40.0 C -> 400 dC)
inline int32_t decikelvin_to_decicelsius(uint16_t dk) {
    return static_cast<int32_t>(dk) - 2731;
}

enum class ChargerChip : uint8_t { UNKNOWN = 0, BQ24735_737, ISL88731 };

enum class ChargeStage : uint8_t {
    IDLE = 0,
    RECOVERY_TRICKLE, // 0% - 5%: 256..512 mA
    SLOW_SAFE,        // 5% - 85%: 768..1152 mA (somente se temp < 40C e tensao estavel)
    TAPER_CV,         // 85% - 99%: 512..256 mA
    FULL,             // 100%
    THERMAL_THROTTLE, // temp entre 40C e 44.9C: reduz para 384 mA
    FAULT_CUTOFF      // corte de seguranca (temp >= 45C, sobretensao, dV brusco, AC fora)
};

inline const char* stage_label(ChargeStage st) {
    switch (st) {
        case ChargeStage::RECOVERY_TRICKLE: return "Carregando - Modo Seguro (Recuperacao)";
        case ChargeStage::SLOW_SAFE:        return "Carregando - Modo Seguro (Lento)";
        case ChargeStage::TAPER_CV:         return "Carregando - Modo Seguro (Finalizacao)";
        case ChargeStage::FULL:             return "Carregado";
        case ChargeStage::THERMAL_THROTTLE: return "Carregando - Reducao Termica";
        case ChargeStage::FAULT_CUTOFF:     return "Carga Interrompida (Protecao)";
        default:                            return "Na Bateria";
    }
}

struct BatteryTelemetry {
    bool     valid = false;
    bool     ac_present = false;
    uint8_t  soc_pct = 0;            // RelativeStateOfCharge (0x0D)
    uint16_t remaining_mah = 0;      // RemainingCapacity (0x0F)
    uint16_t full_mah = 0;           // FullChargeCapacity (0x10)
    uint16_t voltage_mv = 0;         // Voltage (0x09)
    int16_t  current_ma = 0;         // Current (0x0A): >0 carregando, <0 descarregando
    int32_t  temp_decic = 0;         // Temperature (0x08) em decimos de C (ex.: 325 = 32.5 C)
    uint16_t req_charge_mv = 0;      // ChargingVoltage (0x15) requisitado pela Smart Battery
    uint16_t req_charge_ma = 0;      // ChargingCurrent (0x14) requisitado pela Smart Battery
    uint16_t battery_status = 0;     // [GIRA-25] BatteryStatus (0x16)
    uint16_t design_voltage_mv = 0;  // [GIRA-25] DesignVoltage (0x19) para distinguir 3S vs 4S
    bool     sbs_alarm = false;      // [GIRA-25] true se (battery_status & SBS_ALARM_MASK) != 0
    int32_t  power_mw = 0;           // Potencia instantanea em mW
    uint32_t eta_minutes = 0;        // Tempo estimado para carga completa ou descarga
    ChargeStage stage = ChargeStage::IDLE;
};

struct SafeChargeConfig {
    uint32_t recovery_min_ma = 256;       // Estagio 1 (0-5%): 256 mA
    uint32_t recovery_max_ma = 512;       // Estagio 1 teto: 512 mA
    uint32_t slow_step1_ma   = 768;       // Estagio 2 inicio: 768 mA
    uint32_t slow_step2_ma   = 1024;      // Estagio 2 nominal: 1024 mA
    uint32_t slow_max_ma     = 1152;      // Estagio 2 teto (dentro de 750-1200 mA)
    uint32_t thermal_ma      = 384;       // Corrente reduzida entre 40.0 C e 44.9 C
    int32_t  temp_throttle_dc = 400;      // 40.0 C -> impede escalar / reduz corrente
    int32_t  temp_cutoff_dc   = 450;      // 45.0 C -> corte imediato
    int32_t  cpu_cutoff_c     = 85;       // 85 C na CPU -> corte imediato
    uint32_t max_voltage_mv   = 17400;    // Teto seguro 4S Li-Ion (ajustavel para 3S = 13050 mV)
    uint32_t max_dv_step_mv   = 600;      // Variacao brusca de tensao por ciclo -> corte
    uint32_t watchdog_ms      = 1500;     // Watchdog periodico 1-2 s (padrao 1.5 s)
    bool     unlock_bd_prochot = true;    // Limpar MSR 0x1FC bit 0 no boot
    bool     allow_charge_voltage_write = false;
    bool     allow_isl88731_host_test = false; // [R3-B3] uso exclusivo em teste unitario de host // So escreve 0x15 se explicitamente autorizado e validado via SBS 0x15
};

class SafeChargeController {
public:
    void set_backends(const ecchg::Ops& smbus_ops,
                      const acpiec::Ports& ec_ports,
                      const intelpm::Ops& msr_ops,
                      bool (*ac_present_fn)(),
                      int (*cpu_temp_fn)() = nullptr) {
        smbus_ops_ = smbus_ops;
        ec_ports_ = ec_ports;
        msr_ops_ = msr_ops;
        ac_present_fn_ = ac_present_fn;
        cpu_temp_fn_ = cpu_temp_fn;
    }

    // Passo 1 do boot: desbloqueia BD PROCHOT (MSR 0x1FC bit 0) mantendo protecao interna TCC ativa.
    bool unlock_bd_prochot() {
        bd_prochot_unlocked_ = false;
        if (!msr_ops_.rd || !msr_ops_.wr) return false;
        // Guarda termica obrigatoria antes de alterar MSR 0x1FC
        if (cpu_temp_fn_) {
            const int32_t tc = cpu_temp_fn_();
            if (tc >= 85) { set_fault("BD PROCHOT mantido: temperatura CPU >= 85C"); return false; }
        }
        uint64_t val = 0;
        if (!msr_ops_.rd(intelpm::MSR_POWER_CTL, val)) return false;
        saved_msr_power_ctl_ = val;
        has_saved_msr_ = true;
        if ((val & 1ULL) == 0ULL) {
            bd_prochot_unlocked_ = true;
            return true;
        }
        const uint64_t next = val & ~1ULL;
        if (!msr_ops_.wr(intelpm::MSR_POWER_CTL, next)) return false;
        uint64_t check = 0;
        if (!msr_ops_.rd(intelpm::MSR_POWER_CTL, check) || (check & 1ULL) != 0ULL) return false;
        bd_prochot_unlocked_ = true;
        return true;
    }

    bool init(const SafeChargeConfig& cfg) {
        cfg_ = cfg;
        active_ = false;
        stage_ = ChargeStage::IDLE;
        fault_reason_[0] = 0;
        watchdog_writes_ = 0;
        last_voltage_mv_ = 0;
        stable_ticks_ = 0;
        applied_ma_ = 0;
        applied_mv_ = 0;

        if (cfg_.unlock_bd_prochot) {
            unlock_bd_prochot();
        }
        if (!smbus_.init(smbus_ops_)) {
            set_fault("SMBus Intel 00:1f.3 indisponivel");
            return false;
        }
        detect_charger_chip();
        initialized_ = true;
        return true;
    }

    // Le telemetria real da Smart Battery (0x0B) via SMBus.
    BatteryTelemetry read_telemetry() {
        BatteryTelemetry t{};
        t.ac_present = ac_present_fn_ ? ac_present_fn_() : false;
        t.stage = stage_;
        if (!smbus_.ok) return t;

        uint16_t raw_temp = 0, raw_v = 0, raw_i = 0, raw_soc = 0, raw_rem = 0, raw_full = 0;
        const bool ok_v = smbus_.read_word(SMART_BATTERY_ADDR, SBS_VOLTAGE, raw_v);
        const bool ok_i = smbus_.read_word(SMART_BATTERY_ADDR, SBS_CURRENT, raw_i);
        const bool ok_s = smbus_.read_word(SMART_BATTERY_ADDR, SBS_REL_SOC, raw_soc);
        const bool ok_t = smbus_.read_word(SMART_BATTERY_ADDR, SBS_TEMPERATURE, raw_temp);
        smbus_.read_word(SMART_BATTERY_ADDR, SBS_REM_CAPACITY, raw_rem);
        smbus_.read_word(SMART_BATTERY_ADDR, SBS_FULL_CAPACITY, raw_full);
        smbus_.read_word(SMART_BATTERY_ADDR, SBS_CHARGING_VOLTAGE, t.req_charge_mv);
        smbus_.read_word(SMART_BATTERY_ADDR, SBS_CHARGING_CURRENT, t.req_charge_ma);
        smbus_.read_word(SMART_BATTERY_ADDR, SBS_BATTERY_STATUS, t.battery_status);
        smbus_.read_word(SMART_BATTERY_ADDR, SBS_DESIGN_VOLTAGE, t.design_voltage_mv);
        t.sbs_alarm = (t.battery_status & SBS_ALARM_MASK) != 0u;

        if (!(ok_v && ok_i && ok_s && ok_t)) return t;
        t.valid = true;
        t.voltage_mv = raw_v;
        t.current_ma = static_cast<int16_t>(raw_i);
        t.soc_pct = raw_soc > 100u ? 100u : static_cast<uint8_t>(raw_soc);
        t.remaining_mah = raw_rem;
        t.full_mah = raw_full;
        t.temp_decic = decikelvin_to_decicelsius(raw_temp);
        t.power_mw = static_cast<int32_t>((static_cast<int64_t>(t.voltage_mv) * static_cast<int64_t>(t.current_ma)) / 1000LL);

        if (t.current_ma > 30 && t.full_mah > t.remaining_mah) {
            const uint32_t missing_mah = static_cast<uint32_t>(t.full_mah - t.remaining_mah);
            t.eta_minutes = (missing_mah * 60u) / static_cast<uint32_t>(t.current_ma);
        } else if (t.current_ma < -30 && t.remaining_mah > 0) {
            t.eta_minutes = (static_cast<uint32_t>(t.remaining_mah) * 60u) / static_cast<uint32_t>(-t.current_ma);
        }
        return t;
    }

    // Inicia o modo de carga lenta segura (salva valores originais antes de qualquer escrita).
    bool start(uint32_t now_ms) {
        if (!initialized_) return false;
        const BatteryTelemetry tel = read_telemetry();
        if (!tel.valid || !tel.ac_present) {
            set_fault("Adaptador ausente ou Smart Battery (0x0B) nao respondeu");
            return false;
        }
        if (tel.temp_decic < 0 || tel.temp_decic >= cfg_.temp_cutoff_dc) {
            set_fault("Temperatura da bateria fora da janela segura (< 0.0 C ou >= 45.0 C)");
            return false;
        }
        if (tel.sbs_alarm) {
            set_fault("Alarme critico SBS_BATTERY_STATUS (0x16) ativo antes da carga");
            return false;
        }
        const uint32_t eff_max_mv = effective_max_voltage_mv(tel);
        if (tel.voltage_mv < 6000u || tel.voltage_mv > eff_max_mv) {
            set_fault("Tensao da bateria fora da faixa segura (subtensao critica ou sobretensao)");
            return false;
        }
        // [R3-B3] ISL88731 desabilitado por padrao (PENDENTE DE APROVACAO HUMANA)
        if (chip_ == ChargerChip::ISL88731 && !kEnableIsl88731 && !cfg_.allow_isl88731_host_test) {
            set_fault("ISL88731 desabilitado por padrao (PENDENTE DE APROVACAO HUMANA / BANCADA)");
            return false;
        }
        // [GIRA-23 / R3-B3] Salva estado original do Charger IC (0x09) exigindo sucesso nas leituras
        uint16_t ro = 0, rc = 0, rv = 0;
        const bool ok_opt = (chip_ == ChargerChip::ISL88731) ? true : smbus_.read_word(CHARGER_ADDR, CHG_REG_OPTION, ro);
        if (!ok_opt ||
            !smbus_.read_word(CHARGER_ADDR, CHG_REG_CURRENT, rc) ||
            !smbus_.read_word(CHARGER_ADDR, CHG_REG_VOLTAGE, rv)) {
            saved_orig_ = false;
            set_fault("Falha ao ler registradores iniciais do Charger IC (0x09)");
            return false;
        }
        orig_opt_ = ro; orig_cur_ = rc; orig_vol_ = rv;
        saved_orig_ = true;

        active_ = true;
        last_voltage_mv_ = tel.voltage_mv;
        stable_ticks_ = 0;
        last_watchdog_ms_ = 0;
        return tick(now_ms);
    }

    // Ciclo periodico da maquina de estados (chamar a cada 250-1000 ms).
    bool tick(uint32_t now_ms) {
        if (!active_) return false;
        const BatteryTelemetry tel = read_telemetry();
        last_tel_ = tel;

        // 1) Checagens criticas de seguranca (corte imediato)
        if (!tel.valid || !tel.ac_present) {
            emergency_cutoff("Adaptador desconectado ou perda de telemetria SMBus");
            return false;
        }
        if (tel.temp_decic < 0) {
            emergency_cutoff("Corte termico: subtemperatura (< 0.0 C) ou termistor desconectado");
            return false;
        }
        if (tel.temp_decic >= cfg_.temp_cutoff_dc) {
            emergency_cutoff("Corte termico: temperatura da bateria >= 45.0 C");
            return false;
        }
        if (cpu_temp_fn_ && cpu_temp_fn_() >= cfg_.cpu_cutoff_c) {
            emergency_cutoff("Corte termico: temperatura da CPU >= 85 C");
            return false;
        }
        if (tel.sbs_alarm) {
            emergency_cutoff("Corte de protecao: alarme critico SBS_BATTERY_STATUS (0x16)");
            return false;
        }
        const uint32_t eff_max_mv = effective_max_voltage_mv(tel);
        if (tel.voltage_mv < 6000u || tel.voltage_mv > eff_max_mv) {
            emergency_cutoff("Corte de protecao: tensao fora da faixa segura");
            return false;
        }
        if (last_voltage_mv_ > 0) {
            const uint32_t dv = (tel.voltage_mv > last_voltage_mv_)
                                    ? (tel.voltage_mv - last_voltage_mv_)
                                    : (last_voltage_mv_ - tel.voltage_mv);
            if (dv > cfg_.max_dv_step_mv) {
                emergency_cutoff("Corte por variacao brusca de tensao (|dV| > 600 mV)");
                return false;
            }
            if (tel.voltage_mv >= last_voltage_mv_) {
                if (stable_ticks_ < 1000) ++stable_ticks_;
            } else if (last_voltage_mv_ - tel.voltage_mv > 150u) {
                stable_ticks_ = 0;
            }
        }
        last_voltage_mv_ = tel.voltage_mv;

        // 2) Bateria cheia -> encerra suavemente e restaura
        if (tel.soc_pct >= 100u) {
            stage_ = ChargeStage::FULL;
            last_tel_.stage = stage_;
            restore_original();
            active_ = false;
            return true;
        }

        // 3) Selecao do estagio e corrente alvo (Safe Trickle-to-Nominal)
        uint32_t target_ma = cfg_.recovery_min_ma;
        if (tel.temp_decic >= cfg_.temp_throttle_dc) {
            stage_ = ChargeStage::THERMAL_THROTTLE;
            target_ma = cfg_.thermal_ma;
        } else if (tel.soc_pct < 5u) {
            // Estagio 1: Recuperacao (0%-5%) -> 256 mA a 512 mA
            stage_ = ChargeStage::RECOVERY_TRICKLE;
            target_ma = (stable_ticks_ >= 3u) ? cfg_.recovery_max_ma : cfg_.recovery_min_ma;
        } else if (tel.soc_pct < 85u) {
            // Estagio 2: Carga Lenta Continua (5%-85%) -> 768..1152 mA somente se temp < 40 C e tensao estavel
            stage_ = ChargeStage::SLOW_SAFE;
            if (stable_ticks_ >= 6u)      target_ma = cfg_.slow_max_ma;
            else if (stable_ticks_ >= 3u) target_ma = cfg_.slow_step2_ma;
            else                          target_ma = cfg_.slow_step1_ma;
        } else {
            // Estagio 3: Taper CV (85%-99%) -> reducao suave
            stage_ = ChargeStage::TAPER_CV;
            target_ma = (tel.soc_pct >= 95u) ? cfg_.recovery_min_ma : cfg_.recovery_max_ma;
        }
        last_tel_.stage = stage_;

        // 4) Watchdog periodico (1-2 s) ou mudanca de corrente alvo
        const bool due = (last_watchdog_ms_ == 0) || (now_ms - last_watchdog_ms_ >= cfg_.watchdog_ms);
        const uint32_t quant_ma = ecchg::decode_ma(ecchg::encode_ma(target_ma));
        if (due || quant_ma != applied_ma_) {
            if (!apply_charger_watchdog(target_ma, tel)) {
                emergency_cutoff("Falha ao gravar registradores do Charger IC (0x09)");
                return false;
            }
            last_watchdog_ms_ = now_ms ? now_ms : 1;
        }
        return true;
    }

    void stop() {
        if (active_) restore_original();
        restore_bd_prochot();
        active_ = false;
        stage_ = ChargeStage::IDLE;
    }

    bool active() const { return active_; }
    bool bd_prochot_unlocked() const { return bd_prochot_unlocked_; }
    ChargeStage stage() const { return stage_; }
    ChargerChip chip() const { return chip_; }
    uint32_t applied_ma() const { return applied_ma_; }
    uint32_t applied_mv() const { return applied_mv_; }
    uint32_t watchdog_writes() const { return watchdog_writes_; }
    const char* fault_reason() const { return fault_reason_; }
    const BatteryTelemetry& last_telemetry() const { return last_tel_; }

private:
    ecchg::Ops smbus_ops_{};
    acpiec::Ports ec_ports_{};
    intelpm::Ops msr_ops_{};
    ecchg::SmBus smbus_{};
    SafeChargeConfig cfg_{};
    bool (*ac_present_fn_)() = nullptr;
    int  (*cpu_temp_fn_)() = nullptr;

    bool initialized_ = false;
    bool active_ = false;
    bool bd_prochot_unlocked_ = false;
    bool has_saved_msr_ = false;
    uint64_t saved_msr_power_ctl_ = 0;

    bool saved_orig_ = false;
    bool has_ec07_orig_ = false, has_ec3b_orig_ = false;
    uint8_t orig_ec07_ = 0, orig_ec3b_ = 0;
    uint16_t orig_opt_ = 0, orig_cur_ = 0, orig_vol_ = 0;

    ChargerChip chip_ = ChargerChip::UNKNOWN;
    ChargeStage stage_ = ChargeStage::IDLE;
    BatteryTelemetry last_tel_{};
    uint32_t last_voltage_mv_ = 0;
    uint32_t stable_ticks_ = 0;
    uint32_t last_watchdog_ms_ = 0;
    uint32_t applied_ma_ = 0;
    uint32_t applied_mv_ = 0;
    uint32_t watchdog_writes_ = 0;
    char fault_reason_[128] = "";

    void set_fault(const char* s) {
        size_t i = 0;
        for (; s[i] && i + 1 < sizeof(fault_reason_); ++i) fault_reason_[i] = s[i];
        fault_reason_[i] = 0;
    }

    void detect_charger_chip() {
        uint16_t mfg = 0, dev = 0;
        if (smbus_.read_word(CHARGER_ADDR, CHG_REG_MFG_ID, mfg) &&
            smbus_.read_word(CHARGER_ADDR, CHG_REG_DEV_ID, dev)) {
            if (mfg == 0x0040u || dev == 0x000Bu || dev == 0x000Cu) chip_ = ChargerChip::BQ24735_737;
            else if (mfg == 0x0049u || dev == 0x0008u)             chip_ = ChargerChip::ISL88731;
            else                                                   chip_ = ChargerChip::UNKNOWN;
        }
    }

    bool apply_charger_watchdog(uint32_t target_ma, const BatteryTelemetry& tel) {
        if (chip_ == ChargerChip::UNKNOWN) {
            set_fault("Charger IC desconhecido: escrita bloqueada por seguranca");
            return false;
        }
        // 1) Backup obrigatorio antes de liberar EC (0x07 / 0x3B)
        if (ec_ports_.cmd && ec_ports_.data && acpiec::ops().inb && acpiec::ops().outb) {
            uint8_t v07 = 0, v3b = 0;
            if (acpiec::read_byte(ec_ports_, 0x07, v07) && ((v07 & 0xE0u) == 0xE0u)) {
                if (!has_ec07_orig_) { orig_ec07_ = v07; has_ec07_orig_ = true; }
                acpiec::write_byte(ec_ports_, 0x07, static_cast<uint8_t>((v07 & ~0xE0u) | 0x20u));
            }
            if (acpiec::read_byte(ec_ports_, 0x3B, v3b) && (v3b & 0x01u)) {
                if (!has_ec3b_orig_) { orig_ec3b_ = v3b; has_ec3b_orig_ = true; }
                acpiec::write_byte(ec_ports_, 0x3B, static_cast<uint8_t>(v3b & ~0x01u));
            }
        }

        // 2) [GIRA-24 / R3-B3] BQ24735/737 usa ChargeOption (0x12) com WDTMR_ADJ=44s;
        //    ISL88731 NAO possui 0x12 (usa timeout hardware fixo de 175 s em 0x14/0x15, FN9258 p.15).
        if (chip_ != ChargerChip::ISL88731) {
            uint16_t opt = 0;
            if (!smbus_.read_word(CHARGER_ADDR, CHG_REG_OPTION, opt)) return false;
            uint16_t new_opt = static_cast<uint16_t>(opt & ~CHG_OPT_INHIBIT);
            if (chip_ == ChargerChip::BQ24735_737) {
                new_opt = static_cast<uint16_t>((new_opt & ~CHG_OPT_WDTMR_MASK) | CHG_OPT_WDTMR_44S);
            }
            if (!smbus_.write_word(CHARGER_ADDR, CHG_REG_OPTION, new_opt)) return false;
            if (chip_ == ChargerChip::BQ24735_737) {
                uint16_t verify_opt = 0;
                if (!smbus_.read_word(CHARGER_ADDR, CHG_REG_OPTION, verify_opt) ||
                    (verify_opt & CHG_OPT_WDTMR_MASK) != CHG_OPT_WDTMR_44S) {
                    set_fault("Watchdog hardware WDTMR_ADJ (44 s) nao confirmado no Charger IC");
                    return false;
                }
            }
        }

        // 3) Grava ChargeVoltage (0x15) SOMENTE quando autorizado e validado pela Smart Battery (0x0B:0x15)
        if (cfg_.allow_charge_voltage_write && tel.req_charge_mv > 0) {
            const bool valid_3s = (tel.req_charge_mv >= 12000u && tel.req_charge_mv <= 13050u);
            const bool valid_4s = (tel.req_charge_mv >= 16000u && tel.req_charge_mv <= cfg_.max_voltage_mv);
            if (valid_3s || valid_4s) {
                const uint16_t vreg = encode_charge_voltage_mv(tel.req_charge_mv);
                if (!smbus_.write_word(CHARGER_ADDR, CHG_REG_VOLTAGE, vreg)) return false;
                applied_mv_ = decode_charge_voltage_mv(vreg);
            }
        }

        // 4) Grava ChargeCurrent (0x14) com teto seguro
        const uint16_t creg = ecchg::encode_ma(target_ma);
        if (!smbus_.write_word(CHARGER_ADDR, CHG_REG_CURRENT, creg)) return false;
        uint16_t verify_c = 0;
        if (!smbus_.read_word(CHARGER_ADDR, CHG_REG_CURRENT, verify_c) || (verify_c & 0x1FC0u) != creg) {
            return false;
        }
        applied_ma_ = ecchg::decode_ma(creg);
        ++watchdog_writes_;
        return true;
    }

    void restore_original() {
        if (has_ec07_orig_ && ec_ports_.cmd && ec_ports_.data) {
            acpiec::write_byte(ec_ports_, 0x07, orig_ec07_);
            has_ec07_orig_ = false;
        }
        if (has_ec3b_orig_ && ec_ports_.cmd && ec_ports_.data) {
            acpiec::write_byte(ec_ports_, 0x3B, orig_ec3b_);
            has_ec3b_orig_ = false;
        }
        if (!saved_orig_ || !smbus_.ok) return;
        smbus_.write_word(CHARGER_ADDR, CHG_REG_CURRENT, orig_cur_);
        if (cfg_.allow_charge_voltage_write) {
            smbus_.write_word(CHARGER_ADDR, CHG_REG_VOLTAGE, orig_vol_);
        }
        smbus_.write_word(CHARGER_ADDR, CHG_REG_OPTION, orig_opt_);
        applied_ma_ = 0;
    }

    uint32_t effective_max_voltage_mv(const BatteryTelemetry& tel) const {
        uint32_t cap = cfg_.max_voltage_mv;
        if (cap > MAX_VOLTAGE_4S_MV) cap = MAX_VOLTAGE_4S_MV;
        // [GIRA-25] Detecta pack 3S (DesignVoltage <= 12.0V ou ChargingVoltage <= 13.5V)
        const bool is_3s = (tel.design_voltage_mv > 0u && tel.design_voltage_mv <= 12000u) ||
                           (tel.design_voltage_mv == 0u && tel.req_charge_mv > 0u && tel.req_charge_mv <= 13500u);
        if (is_3s && cap > MAX_VOLTAGE_3S_MV) cap = MAX_VOLTAGE_3S_MV;
        return cap;
    }

    void restore_bd_prochot() {
        // [GIRA-25] Restaura MSR_POWER_CTL (BD PROCHOT) em corte de emergencia ou parada
        if (has_saved_msr_ && msr_ops_.wr) {
            if (msr_ops_.wr(intelpm::MSR_POWER_CTL, saved_msr_power_ctl_)) {
                bd_prochot_unlocked_ = ((saved_msr_power_ctl_ & 1ULL) == 0ULL);
            }
        }
    }

    void force_charger_inhibit() {
        // [GIRA-23 / R3-B3] Fail-safe incondicional com read-back (BQ24735: 0x14=0 + 0x12 INHIBIT; ISL88731: 0x14=0 + 0x15=0)
        if (!smbus_.ok) return;
        for (int attempt = 0; attempt < 3; ++attempt) {
            smbus_.write_word(CHARGER_ADDR, CHG_REG_CURRENT, 0x0000u);
            if (chip_ == ChargerChip::ISL88731) {
                smbus_.write_word(CHARGER_ADDR, CHG_REG_VOLTAGE, 0x0000u);
                uint16_t rb_cur = 0xFFFFu, rb_vol = 0xFFFFu;
                if (smbus_.read_word(CHARGER_ADDR, CHG_REG_CURRENT, rb_cur) &&
                    smbus_.read_word(CHARGER_ADDR, CHG_REG_VOLTAGE, rb_vol) &&
                    (rb_cur & 0x1FC0u) == 0u && rb_vol == 0u) {
                    break;
                }
            } else {
                uint16_t cur_opt = orig_opt_;
                smbus_.read_word(CHARGER_ADDR, CHG_REG_OPTION, cur_opt);
                const uint16_t safe_opt = static_cast<uint16_t>(cur_opt | CHG_OPT_INHIBIT);
                smbus_.write_word(CHARGER_ADDR, CHG_REG_OPTION, safe_opt);
                uint16_t rb_cur = 0xFFFFu, rb_opt = 0x0000u;
                if (smbus_.read_word(CHARGER_ADDR, CHG_REG_CURRENT, rb_cur) &&
                    smbus_.read_word(CHARGER_ADDR, CHG_REG_OPTION, rb_opt) &&
                    (rb_cur & 0x1FC0u) == 0u && (rb_opt & CHG_OPT_INHIBIT) != 0u) {
                    break;
                }
            }
        }
        applied_ma_ = 0;
    }

    void emergency_cutoff(const char* reason) {
        set_fault(reason);
        // [GIRA-23] Sempre inibe carga e zera corrente ANTES de restaurar EC
        force_charger_inhibit();
        if (has_ec07_orig_ && ec_ports_.cmd && ec_ports_.data) {
            acpiec::write_byte(ec_ports_, 0x07, orig_ec07_);
            has_ec07_orig_ = false;
        }
        if (has_ec3b_orig_ && ec_ports_.cmd && ec_ports_.data) {
            acpiec::write_byte(ec_ports_, 0x3B, orig_ec3b_);
            has_ec3b_orig_ = false;
        }
        restore_bd_prochot();
        stage_ = ChargeStage::FAULT_CUTOFF;
        last_tel_.stage = stage_;
        active_ = false;
    }
};

inline SafeChargeController& safe_charger() {
    static SafeChargeController c;
    return c;
}

} // namespace dell_power
