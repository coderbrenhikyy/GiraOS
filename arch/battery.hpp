#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Bateria: deteccao, leitura, autonomia e economia.
//
// ESTENDE `power::Manager` (arch/power.hpp, v1.13) sem o substituir:
//   * a leitura VIVA continua la: UEFI Battery Protocol, SMBIOS Tipo 22,
//     ACPI AML (PNP0C0A/ACPI0002) e o sensor termico Intel DTS;
//   * este header acrescenta: conversores puros BootInfo->leitura (testaveis
//     no host), um estimador de autonomia por media movel / regressao
//     (mesma matematica do power::Estimator, documentada la), os ganchos de
//     economia de energia (perfis 30/60 Hz ja existentes + brilho) e o
//     backend SIMULADO (FakeBattery) — que e o que FUNCIONA no simulador.
//     Em hardware fisico, o que vale e o power::Manager; o FakeBattery
//     nunca deve ser ligado fora de testes (ver INTEGRACAO.md §6).
//
// Regra de honestidade herdada de power.hpp: pct = -1 significa
// "telemetria indisponivel" — nunca se inventa porcentagem. A autonomia
// estimada e uma ESTIMATIVA (metodo informado em `estimate_method`); sem
// dados suficientes, minutes_left = -1.
//
// Freestanding: "../include/types.hpp" e "../include/boot_info.hpp".

#include "../include/types.hpp"
#include "../include/boot_info.hpp"

namespace battery {

enum class Source : uint8_t {
    NONE = 0,
    UEFI,       // EFI_BATTERY_CHARGING_PROTOCOL (telemetria viva)
    SMBIOS,     // SMBIOS Tipo 22 (estatica: fabricante/capacidade, sem %)
    ACPI,       // ACPI AML PNP0C0A / ACPI0002 (via power::Manager)
    VIRTUAL     // backend simulado (testes) / bateria virtual do power::Manager
};

enum class State : uint8_t {
    NO_BATTERY = 0,
    AC_ONLY,
    DISCHARGING,
    CHARGING,
    FULL,
    UNKNOWN_CHARGE
};

inline const char* state_name(State s) {
    switch (s) {
        case State::AC_ONLY:     return "somente AC";
        case State::DISCHARGING: return "descarregando";
        case State::CHARGING:    return "carregando";
        case State::FULL:        return "carga completa";
        case State::UNKNOWN_CHARGE: return "carga desconhecida";
        default:                 return "sem bateria";
    }
}

inline const char* source_name(Source s) {
    switch (s) {
        case Source::UEFI:    return "UEFI Battery Protocol";
        case Source::SMBIOS:  return "SMBIOS Tipo 22";
        case Source::ACPI:    return "ACPI DSDT/SSDT";
        case Source::VIRTUAL: return "bateria simulada (teste)";
        default:              return "sem bateria";
    }
}

// [FUSAO-M1] Quimica da bateria (SMBIOS Tipo 22, campo Chemistry):
// 1 outra, 2 desconhecida, 3 chumbo-acido, 4 NiCd, 5 NiMH, 6 Li-Ion,
// 7 zinco-ar, 8 Li-Polimero. So nomeacao — nada aqui muda estimativa.
enum class Chemistry : uint8_t {
    OTHER = 1, UNKNOWN = 2, LEAD_ACID = 3, NICD = 4,
    NIMH = 5, LIION = 6, ZNAIR = 7, LIPOLY = 8
};

inline const char* chemistry_name(uint8_t c) {
    switch (c) {
        case 1: return "outra";
        case 2: return "desconhecida";
        case 3: return "chumbo-acido";
        case 4: return "NiCd";
        case 5: return "NiMH";
        case 6: return "Li-Ion";
        case 7: return "zinco-ar";
        case 8: return "Li-Polimero";
        default: return "desconhecida";
    }
}

struct Reading {
    bool     has_battery = false;
    bool     ac_online = true;
    int8_t   pct = -1;                  // -1 = telemetria indisponivel
    State    state = State::AC_ONLY;
    Source   source = Source::NONE;
    uint32_t design_cap_mwh = 0;
    uint16_t design_volt_mv = 0;
    int32_t  current_ma = 0;            // >0 carregando, <0 descarregando
    int32_t  minutes_left = -1;         // -1 = sem dados para estimar
    uint8_t  estimate_method = 0;       // 0 nenhum, 1 potencia (I x V), 2 tendencia
    uint8_t  alert_level = 0;           // 0 ok, 1 baixa (<=20%), 2 critica (<=10%), 3 reserva (<=5%)
    char     maker[32] = "";
    char     model[48] = "";
};

// ---- conversores puros (BootInfo -> Reading). Testaveis no host.
// SMBIOS Tipo 22 so traz dados ESTATICOS: nunca ha % nem corrente — o
// estado fica UNKNOWN_CHARGE com pct = -1 (nunca inventado).
inline Reading from_smbios(const SmbiosBattery& b) {
    Reading r{};
    if (!b.present) return r;
    r.has_battery = true;
    r.source = Source::SMBIOS;
    r.state = State::UNKNOWN_CHARGE;
    r.design_cap_mwh = b.design_cap_mwh;
    r.design_volt_mv = b.design_volt_mv;
    kstd::strcpy_safe(r.maker, b.manufacturer, sizeof(r.maker));
    kstd::strcpy_safe(r.model, b.device_name, sizeof(r.model));
    return r;
}

// UEFI Battery Protocol: telemetria viva (SoC, corrente, AC).
inline Reading from_efi(const EfiBatterySnap& e) {
    Reading r{};
    if (!e.present) return r;
    r.has_battery = true;
    r.source = Source::UEFI;
    r.pct = e.soc_pct <= 100 ? static_cast<int8_t>(e.soc_pct) : static_cast<int8_t>(-1);
    r.ac_online = e.ac_online != 0;
    r.current_ma = e.charge_current_ma;
    if (e.rated_cap_mwh) r.design_cap_mwh = e.rated_cap_mwh;
    if (r.pct < 0) r.state = State::UNKNOWN_CHARGE;
    else if (r.pct >= 100 && r.ac_online) r.state = State::FULL;
    else if (e.charging) r.state = State::CHARGING;
    else r.state = State::DISCHARGING;
    return r;
}

// Deteccao a partir do BootInfo: UEFI vence (telemetria viva); sem ele,
// SMBIOS Tipo 22 confirma que EXISTE bateria (sem %). Sem nenhum dos dois,
// nao ha bateria detectavel por este header — o ACPI AML e lido pelo
// power::Manager (varredura DSDT/SSDT), nao aqui.
inline Reading detect_from_bootinfo(const BootInfo& bi) {
    if (bi.efi_battery.present) return from_efi(bi.efi_battery);
    if (bi.smbios_battery.present) return from_smbios(bi.smbios_battery);
    return Reading{};
}

// ------------------------------------------------- estimativa de autonomia
// Mesma matematica de power.hpp (v1.13), espelhada aqui para o backend
// simulado e para testes no host sem arrastar power::Manager:
//   Metodo 1 (potencia): E = pct/100 * C [mWh]; P = |I| * V / 1000 [mW];
//     t = 60 * E / P [min]; carregando: E = (100 - pct)/100 * C.
//   Metodo 2 (tendencia): regressao linear (minimos quadrados) de pct(t)
//     nas ultimas amostras; exige >= 4 amostras e >= 60 s de janela.
inline int32_t minutes_from_power(int pct, uint32_t cap_mwh, int32_t current_ma,
                                  uint16_t volt_mv, bool charging) {
    if (pct < 0 || !cap_mwh || !current_ma || !volt_mv) return -1;
    uint64_t i = static_cast<uint64_t>(current_ma < 0 ? -static_cast<int64_t>(current_ma) : current_ma);
    uint64_t p_mw = i * volt_mv / 1000;
    if (!p_mw) return -1;
    uint64_t e_mwh = static_cast<uint64_t>(charging ? 100 - pct : pct) * cap_mwh / 100;
    uint64_t m = e_mwh * 60 / p_mw;
    return m > 100000 ? 100000 : static_cast<int32_t>(m);
}

inline int32_t minutes_from_slope(int pct, double pct_per_hour) {
    if (pct < 0 || pct_per_hour == 0) return -1;
    double left = pct_per_hour < 0 ? pct / -pct_per_hour : (100 - pct) / pct_per_hour;
    double m = left * 60.0;
    return m > 100000 ? 100000 : static_cast<int32_t>(m + 0.5);
}

inline uint8_t alert_for(int pct, bool discharging) {
    if (!discharging || pct < 0) return 0;
    return pct <= 5 ? 3 : (pct <= 10 ? 2 : (pct <= 20 ? 1 : 0));
}

struct Estimator {
    static constexpr int N = 16;
    int64_t t_[N]{};
    int8_t  p_[N]{};
    int     n = 0, head = 0;
    void reset() { n = 0; head = 0; }
    void add(int64_t t_s, int8_t pct) {
        if (pct < 0) return;
        if (n) {
            int li = (head + N - 1) % N;
            if (t_[li] == t_s) return;
            if (p_[li] == pct) return;   // sem variacao nao ha tendencia
        }
        t_[head] = t_s; p_[head] = pct; head = (head + 1) % N; if (n < N) ++n;
    }
    bool slope_pct_per_hour(double& out) const {
        if (n < 4) return false;
        int first = (head + N - n) % N, last = (head + N - 1) % N;
        if (t_[last] - t_[first] < 60) return false;
        double st = 0, sp = 0, stt = 0, stp = 0;
        int64_t t0 = t_[first];
        for (int k = 0; k < n; ++k) {
            int i = (first + k) % N;
            double t = static_cast<double>(t_[i] - t0), pv = p_[i];
            st += t; sp += pv; stt += t * t; stp += t * pv;
        }
        double den = n * stt - st * st;
        if (den <= 0) return false;
        double b = (n * stp - st * sp) / den;   // %/s
        if (b == 0) return false;
        out = b * 3600.0;
        return true;
    }
};

// ------------------------------------------------- economia de energia
// Ganchos que o kernel injeta. No GiraOS real:
//   * set_target_hz -> power::Manager::set_profile(POWER_SAVER) (30 Hz) ou
//     BALANCED (60 Hz); os perfis 30/60 Hz ja existem em arch/power.hpp;
//   * set_brightness_pct -> compositor (gancho A IMPLEMENTAR: hoje nao ha
//     controle de brilho no compositor — ver INTEGRACAO.md §4).
//   * notify -> Central/Notificacoes (mensagem ao usuario).
// Sem ganchos injetados, apply_saver() so atualiza o estado interno.
struct SaverHooks {
    void* ctx = nullptr;
    void (*set_target_hz)(void* ctx, uint32_t hz) = nullptr;
    void (*set_brightness_pct)(void* ctx, uint8_t pct) = nullptr;
    void (*notify)(void* ctx, const char* msg) = nullptr;
};

inline constexpr uint32_t SAVER_HZ = 30;
inline constexpr uint32_t NORMAL_HZ = 60;
inline constexpr uint8_t  SAVER_BRIGHTNESS_PCT = 50;
inline constexpr uint8_t  NORMAL_BRIGHTNESS_PCT = 100;
// Liga a economia com <= 15% descarregando (mesmo limiar do power::Manager).
inline constexpr int8_t AUTO_SAVER_PCT = 15;

inline bool should_enable_saver(const Reading& r) {
    return r.has_battery && r.state == State::DISCHARGING && r.pct >= 0 && r.pct <= AUTO_SAVER_PCT;
}
inline bool should_restore(const Reading& r) {
    return r.state == State::CHARGING || r.ac_online;
}

// ------------------------------------------------- backend simulado
// FakeBattery: carga/descarga DETERMINISTICA (1 ponto a cada
// `seconds_per_pct` segundos simulados). Valores coerentes, nunca aleatorios.
// E o que FUNCIONA no simulador do host; em hardware fisico, a leitura vem
// de power::Manager (UEFI/ACPI) e este backend nao e usado.
struct FakeBattery {
    int8_t   pct = 80;
    bool     charging = false;
    bool     ac_online = false;
    uint32_t design_cap_mwh = 50000;   // 50 Wh
    uint16_t design_volt_mv = 11400;   // 11,4 V
    int32_t  drain_ma = 1200;          // corrente de descarga simulada
    int32_t  charge_ma = 2000;         // corrente de carga simulada
    int64_t  seconds_per_pct = 180;    // 1 ponto a cada 3 min simulados
    int64_t  last_change_s = 0;
    bool     started = false;

    void configure(uint8_t start_pct, bool chg, bool ac, uint32_t cap_mwh,
                   uint16_t volt_mv, int64_t secs_per_pct) {
        pct = static_cast<int8_t>(start_pct > 100 ? 100 : start_pct);
        charging = chg; ac_online = ac;
        design_cap_mwh = cap_mwh; design_volt_mv = volt_mv;
        seconds_per_pct = secs_per_pct > 0 ? secs_per_pct : 180;
        started = false;
    }
    // Avanca o relogio simulado; devolve a leitura atual.
    Reading tick(int64_t now_s) {
        if (!started) { started = true; last_change_s = now_s; }
        if (seconds_per_pct > 0) {
            int64_t elapsed = now_s - last_change_s;
            int64_t steps = elapsed / seconds_per_pct;
            if (steps > 0) {
                last_change_s += steps * seconds_per_pct;
                if (charging) {
                    int32_t np = pct + static_cast<int32_t>(steps);
                    pct = static_cast<int8_t>(np > 100 ? 100 : np);
                } else {
                    int32_t np = pct - static_cast<int32_t>(steps);
                    pct = static_cast<int8_t>(np < 0 ? 0 : np);
                }
            }
        }
        Reading r{};
        r.has_battery = true;
        r.source = Source::VIRTUAL;
        r.pct = pct;
        r.ac_online = ac_online;
        r.design_cap_mwh = design_cap_mwh;
        r.design_volt_mv = design_volt_mv;
        r.current_ma = charging ? charge_ma : -drain_ma;
        kstd::strcpy_safe(r.model, "Bateria Simulada", sizeof(r.model));
        kstd::strcpy_safe(r.maker, "Teste", sizeof(r.maker));
        if (pct >= 100 && ac_online) r.state = State::FULL;
        else if (charging) r.state = State::CHARGING;
        else r.state = State::DISCHARGING;
        return r;
    }
};

// ------------------------------------------------- gerente (consumidor de leituras)
// Recebe leituras (do FakeBattery, de power::Manager ou de detect_*),
// estima a autonomia e decide a economia automatica.
struct Manager {
    Reading    current{};
    Estimator  est{};
    SaverHooks hooks{};
    bool       saver_active = false;
    bool       auto_saver_enabled = true;
    int        last_dir = -1;   // -1 nenhum, 0 descarregando, 1 carregando

    void set_hooks(const SaverHooks& h) { hooks = h; }
    void set_auto_saver(bool on) { auto_saver_enabled = on; }

    void apply_saver(bool on) {
        saver_active = on;
        if (hooks.set_target_hz) hooks.set_target_hz(hooks.ctx, on ? SAVER_HZ : NORMAL_HZ);
        if (hooks.set_brightness_pct)
            hooks.set_brightness_pct(hooks.ctx, on ? SAVER_BRIGHTNESS_PCT : NORMAL_BRIGHTNESS_PCT);
        if (hooks.notify)
            hooks.notify(hooks.ctx, on ? "Economia de energia ligada (bateria baixa)"
                                       : "Economia de energia desligada");
    }

    // now_s: tempo monotono em segundos. Chamar ~1x por segundo.
    void update(const Reading& r, int64_t now_s) {
        current = r;
        current.minutes_left = -1;
        current.estimate_method = 0;
        current.alert_level = 0;
        if (!r.has_battery || r.pct < 0) return;
        bool chg = r.state == State::CHARGING;
        bool dis = r.state == State::DISCHARGING;
        int dir = chg ? 1 : (dis ? 0 : -1);
        if (dir != last_dir) { est.reset(); last_dir = dir; }
        est.add(now_s, r.pct);
        if (chg || dis) {
            int32_t m = minutes_from_power(r.pct, r.design_cap_mwh, r.current_ma, r.design_volt_mv, chg);
            if (m >= 0) { current.minutes_left = m; current.estimate_method = 1; }
            else {
                double b = 0;
                if (est.slope_pct_per_hour(b) && ((dis && b < 0) || (chg && b > 0))) {
                    current.minutes_left = minutes_from_slope(r.pct, b);
                    current.estimate_method = 2;
                }
            }
        }
        current.alert_level = alert_for(r.pct, dis);
        if (auto_saver_enabled) {
            if (dis && should_enable_saver(r) && !saver_active) apply_saver(true);
            else if (saver_active && should_restore(r)) apply_saver(false);
        }
    }

    const Reading& reading() const { return current; }
    bool saver() const { return saver_active; }
};

} // namespace battery
