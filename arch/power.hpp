#pragma once
// GiraOS Elite v1.5 — Gerenciamento Real de Energia, Bateria e Termica.
//
// Fontes reais inspecionadas (sem fabricar porcentagens ou sensores):
//   1. UEFI EFI_BATTERY_CHARGING_PROTOCOL (quando exposto pelo firmware: SoC%, corrente, AC);
//   2. SMBIOS Tipo 22 (Portable Battery: fabricante, modelo, quimica, capacidade mWh, tensao mV);
//   3. ACPI FADT (Preferred_PM_Profile, HW_REDUCED_ACPI), ECDT e varredura AML de DSDT/SSDT
//      por PNP0C0A (Control Method Battery), ACPI0002 (Smart Battery), ACPI0003 (AC Adapter),
//      PNP0C09 (Embedded Controller) e PNP0C0D (Lid Switch);
//   4. Sensor termico digital Intel DTS (CPUID.06H:EAX[0], somente CPU fisica sem hipervisor).
//
// Perfis de energia funcionais (aplicados de verdade no kernel e compositor):
//   * Equilibrado (0)      : 60 Hz, efeitos completos, prefetch padrao.
//   * Economia (1)         : 30 Hz no laco principal, efeitos leves (sem acrylic pesado), prefetch reduzido.
//   * Alto Desempenho (2)  : 60 Hz, prefetch maximo (512 B) e rep_min agressivo (64 B).
#include "../include/boot_info.hpp"
#include "../include/efi.hpp"
#include "acpi.hpp"
#include "soc.hpp"
#include "../kernel/system.hpp"

namespace power {

enum class Profile : uint8_t {
    BALANCED    = 0,
    POWER_SAVER = 1,
    PERFORMANCE = 2
};

enum class Source : uint8_t {
    NONE = 0,
    SMBIOS_TYPE22,
    ACPI_AML,
    UEFI_BATTERY_PROTO,
    VIRTUAL_TEST
};

enum class State : uint8_t {
    NO_BATTERY = 0,
    AC_ONLY,
    DISCHARGING,
    CHARGING,
    FULL,
    UNKNOWN_CHARGE
};

inline const char* profile_name(Profile p) {
    switch (p) {
        case Profile::POWER_SAVER: return "Economia de Energia";
        case Profile::PERFORMANCE: return "Alto Desempenho";
        default:                   return "Equilibrado";
    }
}

inline const char* profile_short(Profile p) {
    switch (p) {
        case Profile::POWER_SAVER: return "Economia";
        case Profile::PERFORMANCE: return "Desempenho";
        default:                   return "Equilibrado";
    }
}

inline const char* chemistry_name(uint8_t c) {
    switch (c) {
        case 3:  return "Chumbo-ácido";
        case 4:  return "NiCd";
        case 5:  return "NiMH";
        case 6:  return "Íon de Lítio";
        case 7:  return "Zinco-Ar";
        case 8:  return "Polímero de Lítio";
        default: return "Desconhecida";
    }
}

inline const char* source_name(Source s) {
    switch (s) {
        case Source::UEFI_BATTERY_PROTO: return "UEFI Battery Protocol";
        case Source::SMBIOS_TYPE22:      return "SMBIOS Tipo 22";
        case Source::ACPI_AML:           return "ACPI DSDT/SSDT";
        case Source::VIRTUAL_TEST:       return "Bateria virtual (teste)";
        default:                         return "Sem bateria";
    }
}

struct Snapshot {
    bool     has_battery = false;
    bool     ac_online = true;
    bool     has_ec = false;
    bool     has_lid = false;
    bool     has_thermal = false;
    bool     hw_reduced_acpi = false;
    bool     is_virtual_test = false;
    State    state = State::AC_ONLY;
    Source   source = Source::NONE;
    Profile  profile = Profile::BALANCED;
    int8_t   pct = -1;                 // -1 = telemetria de carga indisponivel (nunca inventa %)
    uint8_t  battery_count = 0;
    uint8_t  chemistry = 2;
    uint8_t  pm_profile = 0;
    uint8_t  target_hz = 60;
    uint32_t design_cap_mwh = 0;
    uint16_t design_volt_mv = 0;
    int32_t  current_ma = 0;
    int16_t  cpu_temp_c = -1;          // -1 = sensor indisponivel
    char     maker[32] = "";
    char     model[48] = "";
    char     source_desc[64] = "Alimentação AC (sem bateria detectada)";
    char     status_text[96] = "Alimentação AC · sem bateria detectada";
    // v1.9: estimativa e alertas
    int32_t  minutes_left = -1;        // ate esvaziar (descarregando) ou encher (carregando); -1 = sem dados
    uint8_t  estimate_method = 0;      // 0 nenhum, 1 potencia (I x V), 2 tendencia da carga (regressao)
    uint8_t  alert_level = 0;          // 0 ok, 1 baixa (<=20%), 2 critica (<=10%), 3 reserva (<=5%)
    bool     auto_saver_active = false;// economia ligada automaticamente pela bateria baixa
};

// v1.9: estimativa de autonomia.
//   Metodo 1 (potencia): E = pct/100 * C_design [mWh]; P = |I| * V / 1000 [mW]; t = 60 * E / P [min].
//     Carregando: t = 60 * (1 - pct/100) * C / P.
//   Metodo 2 (tendencia): regressao linear minimos quadrados de pct(t) nas ultimas N amostras:
//     b = (N*Sum(t*p) - Sum(t)*Sum(p)) / (N*Sum(t^2) - Sum(t)^2)  [%/s]
//     descarregando (b < 0): t = pct / -b / 60 min;  carregando (b > 0): t = (100 - pct) / b / 60.
//   Exige variacao observada (|b| > 0) e N >= 4 amostras com pelo menos 60 s de janela.
struct Estimator {
    static constexpr int N = 32;
    int64_t t_[N]{};
    int8_t  p_[N]{};
    int     n = 0, head = 0;
    void reset() { n = 0; head = 0; }
    // Amostra quando a carga muda ou a cada SPACING s: com tick de 1 s, guardar tudo encheria as
    // 32 posicoes em 31 s (janela curta demais: a carga muda ~1 % a cada varios minutos).
    static constexpr int64_t SPACING = 60;
    void add(int64_t t_s, int8_t pct) {
        if (pct < 0) return;
        if (n) {
            int li = (head + N - 1) % N;
            if (t_[li] == t_s) return;
            if (p_[li] == pct && t_s - t_[li] < SPACING) return;
        }
        t_[head] = t_s; p_[head] = pct; head = (head + 1) % N; if (n < N) ++n;
    }
    // inclinacao em %/hora; false se indeterminada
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
        double b = (n * stp - st * sp) / den;          // %/s
        if (b == 0) return false;
        out = b * 3600.0;
        return true;
    }
};

inline int32_t minutes_from_power(int pct, uint32_t cap_mwh, int32_t current_ma, uint16_t volt_mv, bool charging) {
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

class Manager {
public:
    void init(const BootInfo& bi, Settings* settings) {
        bi_ = &bi;
        settings_ = settings;
        snap_ = Snapshot{};
        virtual_active_ = false;
        dts_ok_ = false;
        dts_tjmax_ = 100;

        // 1. ACPI FADT / ECDT / AML (DSDT + SSDT) — somente leitura
        acpi::FadtPowerInfo fp = acpi::fadt_power(bi.acpi_rsdp);
        acpi::PowerDevices pd = acpi::scan_power_devices(bi.acpi_rsdp);
        snap_.pm_profile = fp.valid ? fp.pm_profile : 0;
        snap_.hw_reduced_acpi = fp.hw_reduced;
        snap_.has_ec = pd.has_ec;
        snap_.has_lid = pd.has_lid;

        // 2. SMBIOS Tipo 22 (Portable Battery)
        if (bi.smbios_battery.present) {
            snap_.has_battery = true;
            snap_.battery_count = pd.battery_count ? pd.battery_count : 1;
            snap_.source = Source::SMBIOS_TYPE22;
            snap_.chemistry = bi.smbios_battery.chemistry;
            snap_.design_cap_mwh = bi.smbios_battery.design_cap_mwh;
            snap_.design_volt_mv = bi.smbios_battery.design_volt_mv;
            kstd::strcpy_safe(snap_.maker, bi.smbios_battery.manufacturer, sizeof(snap_.maker));
            kstd::strcpy_safe(snap_.model, bi.smbios_battery.device_name, sizeof(snap_.model));
            snap_.state = State::UNKNOWN_CHARGE;
            snap_.pct = -1;
        }

        // 3. ACPI AML PNP0C0A / ACPI0002 (Control Method / Smart Battery)
        if (pd.battery_count > 0) {
            snap_.has_battery = true;
            if (pd.battery_count > snap_.battery_count) snap_.battery_count = pd.battery_count;
            if (snap_.source == Source::NONE) {
                snap_.source = Source::ACPI_AML;
                snap_.state = State::UNKNOWN_CHARGE;
                snap_.pct = -1;
                kstd::strcpy_safe(snap_.model, pd.has_smart_battery ? "Bateria ACPI (ACPI0002)" : "Bateria ACPI (PNP0C0A)", sizeof(snap_.model));
            }
        }

        // 4. UEFI EFI_BATTERY_CHARGING_PROTOCOL (telemetria viva quando exposta pelo firmware)
        if (bi.efi_battery.present) {
            apply_efi_battery(bi.efi_battery);
        }

        // 5. Sensor termico digital Intel DTS (somente CPU fisica real, nunca sob hipervisor)
        probe_thermal();

        // 6. Perfil salvo pelo usuario
        Profile p = Profile::BALANCED;
        if (settings_ && settings_->power_profile <= 2) p = static_cast<Profile>(settings_->power_profile);
        set_profile(p, nullptr);
        rebuild_strings();
    }

    void detach_settings() { settings_ = nullptr; bi_ = nullptr; }

    // [cache-l1l2l3, GAP-03, H-10] O perfil de energia aplica um DELTA
    // sobre a linha de base derivada da cache (soc::tune().cache_prefetch/
    // cache_rep_min, preenchida por cache_tune::apply_to_tune() no boot),
    // nunca constantes cruas por cima dela — COM AS EXCECOES DOCUMENTADAS
    // ABAIXO. Sem base de cache (cache_tuned=false) valem os legados
    // exatos de sempre, para nao mudar o comportamento de maquinas sem
    // deteccao. A BASE NUNCA E DESTRUIDA: set_profile() so escreve
    // tn.prefetch/tn.rep_min; cache_prefetch/cache_rep_min ficam intactos
    // e BALANCED os restaura (o teste da secao 12 prova isso).
    //   BALANCED:     prefetch/rep_min = a propria base (prevalece total).
    //   POWER_SAVER:  prefetch = base/4 (piso 64, teto 256) — delta;
    //                 rep_min = max(base, 512) — delta com piso: o piso
    //                 512 e DECISAO DO PERFIL (evitar rep movsb em
    //                 copias curtas para economizar energia), nao dado da
    //                 cache: com base 64/256 o rep_min derivado NAO
    //                 prevalece neste perfil, por desenho.
    //   PERFORMANCE:  prefetch = min(512, base*2) — delta; rep_min = 64
    //                 FIXO — DECISAO DO PERFIL (usar rep movsb ate em
    //                 copias curtas, custe o que custar): com base 256/
    //                 512 o rep_min derivado NAO prevalece neste perfil,
    //                 por desenho.
    //   ARMv7/RISC-V: sem base de cache (hal_arm32/hal_riscv64 chamam
    //   soc::configure() direto, sem configure_from_detected()): la
    //   cache_tuned fica falso e valem os legados. A afirmacao "o tune
    //   derivado sobrevive ao boot" vale para x86_64/ARM64/host, perfil
    //   BALANCED; nos demais perfis vale para o prefetch e para a base
    //   preservada, nao para o rep_min em vigor.
    // Com base 256/512 (Broadwell/Haswell) os valores sao os legados
    // (64/512, 512/64, 256/512) — so a ORIGEM mudou.
    void set_profile(Profile p, Settings* s = nullptr) {
        snap_.profile = p;
        if (s) s->power_profile = static_cast<uint8_t>(p);
        else if (settings_) settings_->power_profile = static_cast<uint8_t>(p);

        soc::Tune& tn = soc::tune();
        if (!tn.cache_tuned) {
            switch (p) {
                case Profile::POWER_SAVER:
                    snap_.target_hz = 30;
                    tn.prefetch = 64;
                    tn.rep_min = 512;
                    break;
                case Profile::PERFORMANCE:
                    snap_.target_hz = 60;
                    tn.prefetch = 512;
                    tn.rep_min = 64;
                    break;
                default:
                    snap_.target_hz = 60;
                    tn.prefetch = 256;
                    tn.rep_min = 256;
                    break;
            }
            return;
        }
        switch (p) {
            case Profile::POWER_SAVER: {
                snap_.target_hz = 30;
                uint32_t pf = tn.cache_prefetch / 4;
                tn.prefetch = pf < 64 ? 64 : (pf > 256 ? 256 : pf);
                tn.rep_min = tn.cache_rep_min < 512 ? 512 : tn.cache_rep_min;
                break;
            }
            case Profile::PERFORMANCE: {
                snap_.target_hz = 60;
                uint32_t pf = tn.cache_prefetch * 2;
                tn.prefetch = pf > 512 ? 512 : pf;
                tn.rep_min = 64;
                break;
            }
            default:
                snap_.target_hz = 60;
                tn.prefetch = tn.cache_prefetch;
                tn.rep_min = tn.cache_rep_min;
                break;
        }
    }

    void cycle_profile(Settings* s = nullptr) {
        uint8_t next = static_cast<uint8_t>((static_cast<uint8_t>(snap_.profile) + 1) % 3);
        set_profile(static_cast<Profile>(next), s);
    }

    // v1.9: chamado a cada segundo pelo laco principal (t em segundos, monotono).
    void tick(int64_t t_s) {
        now_s_ = t_s;
        poll_second();
        update_estimate();
    }
    // Liga Economia ao cair para <= 15% descarregando; volta ao perfil anterior ao carregar.
    void set_auto_saver(bool on) { auto_saver_enabled_ = on; }
    bool auto_saver() const { return auto_saver_enabled_; }

    void poll_second() {
        if (virtual_active_) return;
        // Em modo firmware UEFI, reconsulta EFI_BATTERY_CHARGING_PROTOCOL se disponivel.
        if (bi_ && bi_->boot_mode == BootMode::FIRMWARE && bi_->efi_system_table) {
            auto* st = reinterpret_cast<EFI_SYSTEM_TABLE*>(static_cast<uintptr_t>(bi_->efi_system_table));
            if (st && st->BootServices && st->BootServices->LocateProtocol) {
                EFI_BATTERY_CHARGING_PROTOCOL* proto = nullptr;
                if (st->BootServices->LocateProtocol(&EfiGuid::BATTERY_CHARGING, nullptr, reinterpret_cast<void**>(&proto)) == EFI_SUCCESS &&
                    proto && proto->GetBatteryStatus) {
                    uint32_t soc = 0xFF, cap = 0;
                    int32_t cur = 0;
                    if (proto->GetBatteryStatus(proto, &soc, &cap, &cur) == EFI_SUCCESS && soc <= 100) {
                        EfiBatterySnap eb{};
                        eb.present = 1;
                        eb.soc_pct = static_cast<uint8_t>(soc);
                        eb.charging = cur > 0 ? 1 : 0;
                        eb.ac_online = (cur >= 0) ? 1 : 0;
                        eb.charge_current_ma = cur;
                        eb.rated_cap_mwh = cap;
                        apply_efi_battery(eb);
                    }
                }
            }
        }
        if (dts_ok_) read_thermal_dts();
        rebuild_strings();
    }

    // Gancho explicito apenas para testes automatizados (marca is_virtual_test = true).
    void inject_virtual_battery_for_test(uint8_t pct, bool charging, bool ac_online, const char* model, uint32_t mwh, uint16_t mv) {
        virtual_active_ = true;
        snap_.is_virtual_test = true;
        snap_.has_battery = true;
        snap_.battery_count = 1;
        snap_.source = Source::VIRTUAL_TEST;
        snap_.pct = static_cast<int8_t>(pct > 100 ? 100 : pct);
        snap_.ac_online = ac_online;
        snap_.state = (pct >= 100 && ac_online) ? State::FULL : (charging ? State::CHARGING : State::DISCHARGING);
        snap_.design_cap_mwh = mwh;
        snap_.design_volt_mv = mv;
        snap_.chemistry = 6;
        snap_.current_ma = charging ? 1850 : -1120;
        kstd::strcpy_safe(snap_.model, model && *model ? model : "Bateria Virtual Teste", sizeof(snap_.model));
        kstd::strcpy_safe(snap_.maker, "Teste", sizeof(snap_.maker));
        rebuild_strings();
    }

    // Teste: muda a carga da bateria virtual (simula descarga real ao longo do tempo).
    void set_virtual_pct_for_test(uint8_t pct, bool charging, bool ac_online) {
        if (!virtual_active_) return;
        snap_.pct = static_cast<int8_t>(pct > 100 ? 100 : pct);
        snap_.ac_online = ac_online;
        snap_.state = (pct >= 100 && ac_online) ? State::FULL : (charging ? State::CHARGING : State::DISCHARGING);
        snap_.current_ma = charging ? 1850 : -1120;
        rebuild_strings();
    }
    void set_virtual_current_for_test(int32_t ma) { if (virtual_active_) snap_.current_ma = ma; }

    void clear_virtual_battery_for_test() {
        virtual_active_ = false;
        if (bi_) init(*bi_, settings_);
        else { snap_ = Snapshot{}; rebuild_strings(); }
    }

    const Snapshot& snapshot() const { return snap_; }
    Profile profile() const { return snap_.profile; }
    uint32_t target_frame_hz() const { return snap_.target_hz ? snap_.target_hz : 60u; }
    bool saver_mode() const { return snap_.profile == Profile::POWER_SAVER; }

    // Formatacao curta para barra superior (ex.: "84%", "Bateria", "AC").
    void format_topbar(char* out, size_t cap) const {
        if (snap_.has_battery) {
            if (snap_.pct >= 0) {
                out[0] = 0;
                if (snap_.state == State::CHARGING) kstd::strcat_safe(out, "+", cap);
                kstd::cat_u64(out, static_cast<uint64_t>(snap_.pct), cap);
                kstd::strcat_safe(out, "%", cap);
            } else {
                kstd::strcpy_safe(out, "BAT", cap);
            }
        } else {
            kstd::strcpy_safe(out, snap_.profile == Profile::POWER_SAVER ? "AC·Eco" : "AC", cap);
        }
    }

private:
    void update_estimate() {
        if (!snap_.has_battery || snap_.pct < 0) { snap_.minutes_left = -1; snap_.estimate_method = 0; snap_.alert_level = 0; return; }
        const bool chg = snap_.state == State::CHARGING;
        const bool dis = snap_.state == State::DISCHARGING;
        if (static_cast<int>(chg) != last_dir_) { est_.reset(); last_dir_ = chg; }   // mudou de sentido: recomeca a serie
        est_.add(now_s_, snap_.pct);
        snap_.minutes_left = -1; snap_.estimate_method = 0;
        if (chg || dis) {
            int32_t m = minutes_from_power(snap_.pct, snap_.design_cap_mwh, snap_.current_ma, snap_.design_volt_mv, chg);
            if (m >= 0) { snap_.minutes_left = m; snap_.estimate_method = 1; }
            else {
                double b;
                if (est_.slope_pct_per_hour(b) && ((dis && b < 0) || (chg && b > 0))) {
                    snap_.minutes_left = minutes_from_slope(snap_.pct, b); snap_.estimate_method = 2;
                }
            }
        }
        snap_.alert_level = alert_for(snap_.pct, dis);
        // economia automatica
        if (auto_saver_enabled_) {
            if (dis && snap_.pct <= 15 && !snap_.auto_saver_active && snap_.profile != Profile::POWER_SAVER) {
                saved_profile_ = snap_.profile;
                set_profile(Profile::POWER_SAVER, nullptr);
                snap_.auto_saver_active = true;
            } else if (snap_.auto_saver_active && (chg || snap_.ac_online)) {
                set_profile(saved_profile_, nullptr);
                snap_.auto_saver_active = false;
            }
        }
        rebuild_strings();
    }

    void apply_efi_battery(const EfiBatterySnap& eb) {
        snap_.has_battery = true;
        if (snap_.battery_count == 0) snap_.battery_count = 1;
        snap_.source = Source::UEFI_BATTERY_PROTO;
        snap_.pct = eb.soc_pct <= 100 ? static_cast<int8_t>(eb.soc_pct) : static_cast<int8_t>(-1);
        snap_.ac_online = eb.ac_online != 0;
        snap_.current_ma = eb.charge_current_ma;
        if (eb.rated_cap_mwh && !snap_.design_cap_mwh) snap_.design_cap_mwh = eb.rated_cap_mwh;
        if (snap_.pct < 0) snap_.state = State::UNKNOWN_CHARGE;
        else if (snap_.pct >= 100 && snap_.ac_online) snap_.state = State::FULL;
        else if (eb.charging) snap_.state = State::CHARGING;
        else snap_.state = State::DISCHARGING;
        if (!snap_.model[0]) kstd::strcpy_safe(snap_.model, "Bateria UEFI", sizeof(snap_.model));
    }

    void probe_thermal() {
        snap_.has_thermal = false;
        snap_.cpu_temp_c = -1;
#if defined(__x86_64__) && !defined(__linux__) && !defined(__APPLE__)
        uint32_t a = 0, b = 0, c = 0, d = 0;
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
        bool is_intel = (b == 0x756E6547u && d == 0x49656E69u && c == 0x6C65746Eu); // "GenuineIntel"
        uint32_t max_leaf = a;
        if (!is_intel || max_leaf < 6) return;
        a = 1; c = 0;
        asm volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
        if ((c >> 31) & 1u) return; // sob hipervisor: MSR termico nao confiavel / pode dar #GP
        a = 6; c = 0;
        asm volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
        if (!(a & 1u)) return; // CPUID.06H:EAX[0] = Digital Temperature Sensor
        uint32_t lo = 0, hi = 0;
        asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1A2u)); // MSR_TEMPERATURE_TARGET
        uint32_t tj = (lo >> 16) & 0xFFu;
        dts_tjmax_ = (tj >= 60 && tj <= 125) ? static_cast<int16_t>(tj) : 100;
        dts_ok_ = true;
        read_thermal_dts();
#endif
    }

    void read_thermal_dts() {
#if defined(__x86_64__) && !defined(__linux__) && !defined(__APPLE__)
        if (!dts_ok_) return;
        uint32_t lo = 0, hi = 0;
        asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x19Cu)); // IA32_THERM_STATUS
        if (lo & (1u << 31)) { // Reading Valid
            int16_t delta = static_cast<int16_t>((lo >> 16) & 0x7Fu);
            int16_t tc = static_cast<int16_t>(dts_tjmax_ - delta);
            if (tc >= -10 && tc <= 130) { snap_.has_thermal = true; snap_.cpu_temp_c = tc; }
        }
#endif
    }

    void rebuild_strings() {
        if (!snap_.has_battery) {
            snap_.state = State::AC_ONLY;
            snap_.ac_online = true;
            kstd::strcpy_safe(snap_.source_desc, "Alimentação AC (sem bateria detectada)", sizeof(snap_.source_desc));
            kstd::strcpy_safe(snap_.status_text, "Alimentação AC · sem bateria detectada", sizeof(snap_.status_text));
            return;
        }
        kstd::strcpy_safe(snap_.source_desc, source_name(snap_.source), sizeof(snap_.source_desc));
        if (snap_.model[0]) {
            kstd::strcat_safe(snap_.source_desc, " · ", sizeof(snap_.source_desc));
            kstd::strcat_safe(snap_.source_desc, snap_.model, sizeof(snap_.source_desc));
        }
        snap_.status_text[0] = 0;
        if (snap_.pct >= 0) {
            kstd::cat_u64(snap_.status_text, static_cast<uint64_t>(snap_.pct), sizeof(snap_.status_text));
            kstd::strcat_safe(snap_.status_text, "% · ", sizeof(snap_.status_text));
            if (snap_.state == State::CHARGING) kstd::strcat_safe(snap_.status_text, "Carregando", sizeof(snap_.status_text));
            else if (snap_.state == State::FULL) kstd::strcat_safe(snap_.status_text, "Carga completa", sizeof(snap_.status_text));
            else kstd::strcat_safe(snap_.status_text, "Na bateria", sizeof(snap_.status_text));
        } else {
            kstd::strcpy_safe(snap_.status_text, "Bateria presente (telemetria EC indisponível)", sizeof(snap_.status_text));
        }
        if (snap_.minutes_left >= 0 && snap_.state != State::FULL) {
            kstd::strcat_safe(snap_.status_text, " · ", sizeof(snap_.status_text));
            kstd::cat_u64(snap_.status_text, static_cast<uint64_t>(snap_.minutes_left / 60), sizeof(snap_.status_text));
            kstd::strcat_safe(snap_.status_text, " h ", sizeof(snap_.status_text));
            uint64_t mm = static_cast<uint64_t>(snap_.minutes_left % 60);
            if (mm < 10) kstd::strcat_safe(snap_.status_text, "0", sizeof(snap_.status_text));
            kstd::cat_u64(snap_.status_text, mm, sizeof(snap_.status_text));
            kstd::strcat_safe(snap_.status_text, snap_.state == State::CHARGING ? " para encher" : " restantes", sizeof(snap_.status_text));
        }
        if (snap_.design_cap_mwh) {
            kstd::strcat_safe(snap_.status_text, " · ", sizeof(snap_.status_text));
            kstd::cat_u64(snap_.status_text, snap_.design_cap_mwh / 1000, sizeof(snap_.status_text));
            kstd::strcat_safe(snap_.status_text, " Wh", sizeof(snap_.status_text));
        }
    }

    const BootInfo* bi_ = nullptr;
    Settings*       settings_ = nullptr;
    Snapshot        snap_{};
    Estimator       est_{};
    int64_t         now_s_ = 0;
    int             last_dir_ = -1;
    bool            auto_saver_enabled_ = true;
    Profile         saved_profile_ = Profile::BALANCED;
    bool            virtual_active_ = false;
    bool            dts_ok_ = false;
    int16_t         dts_tjmax_ = 100;
};

inline Manager& manager() {
    static constinit Manager m{};
    return m;
}

} // namespace power

