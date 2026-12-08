#pragma once
// GiraOS Elite v4.1 — "Desempenho": controle nativo de limitacao de energia e BD PROCHOT da CPU Intel.
//
// Por que existe: notebooks Dell (ex.: Inspiron 15 5558, Intel Core i3-5005U Broadwell-U, model 0x3D)
// leem um chip 1-Wire (DS2501/DS2502) no pino central do carregador. Com carregador nao original
// ou pino central danificado, o EC (controlador embarcado) (1) bloqueia a carga da bateria e
// (2) mantem o sinal PROCHOT# externo ativo, derrubando a CPU para ~800 MHz.
// O item (2) e contornavel por software: com BD PROCHOT (MSR_POWER_CTL 0x1FC, bit 0) desligado a CPU
// deixa de obedecer ao PROCHOT# vindo de FORA. A protecao termica INTERNA (TCC/TjMax) continua
// ativa no silicio — independe deste bit (Intel SDM vol. 3B §15.8, vol. 4 tabelas 2-20/2-30).
// O item (1) e decidido no firmware do EC e NAO e contornavel por nenhum sistema
// operacional; ver tools/dell_adaptador_id/ (emulador de hardware do chip de ID).
//
// Registradores (Intel SDM vol. 4):
//   0x0CE MSR_PLATFORM_INFO            [15:8] razao maxima sem turbo, [47:40] razao minima
//   0x198 IA32_PERF_STATUS             [15:8] razao atual
//   0x19A IA32_CLOCK_MODULATION        [4] modulacao ligada, [3:1] ciclo (T-states)
//   0x19C IA32_THERM_STATUS            [31] leitura valida, [22:16] TjMax-T, [2] PROCHOT ativo, [3] PROCHOT log
//   0x1A0 IA32_MISC_ENABLE             [38] turbo desativado
//   0x1A2 MSR_TEMPERATURE_TARGET       [23:16] TjMax
//   0x1B1 IA32_PACKAGE_THERM_STATUS
//   0x1FC MSR_POWER_CTL                [0] BD PROCHOT (PROCHOT# bidirecional)
//   0x606 MSR_RAPL_POWER_UNIT          [3:0] PU (W = 1/2^PU), [12:8] ESU (J = 1/2^ESU), [19:16] TU
//   0x610 MSR_PKG_POWER_LIMIT          PL1 [14:0] en[15] clamp[16] janela[23:17]; PL2 [46:32] en[47]; trava [63]
//   0x611 MSR_PKG_ENERGY_STATUS        [31:0] energia acumulada (contador circular)
//   0x614 MSR_PKG_POWER_INFO           [14:0] TDP
//   0x690 MSR_CORE_PERF_LIMIT_REASONS  Haswell/Broadwell; 0x64F a partir de Skylake
//   0x0E7/0x0E8 IA32_MPERF/IA32_APERF  frequencia efetiva = base * dAPERF/dMPERF
//
// Seguranca: so liga em CPU Intel familia 6 de modelo conhecido (incluindo Broadwell-U 0x3D / i3-5005U),
// fora de hipervisor (sob hipervisor RDMSR/WRMSR podem gerar #GP); toda escrita e relida e conferida;
// a guarda termica restaura os valores originais do firmware se T >= TjMax - margem; PL1/PL2 sao
// limitados a faixas fisicas e nunca escritos com a trava (bit 63) ligada.
#include <stdint.h>
#include <stddef.h>

namespace intelpm {

enum : uint32_t {
    MSR_PLATFORM_INFO = 0xCE, MSR_MPERF = 0xE7, MSR_APERF = 0xE8, MSR_PERF_STATUS = 0x198,
    MSR_CLOCK_MOD = 0x19A, MSR_THERM_STATUS = 0x19C, MSR_MISC_ENABLE = 0x1A0, MSR_TEMP_TARGET = 0x1A2,
    MSR_PKG_THERM = 0x1B1, MSR_POWER_CTL = 0x1FC, MSR_RAPL_UNIT = 0x606, MSR_PKG_LIMIT = 0x610,
    MSR_PKG_ENERGY = 0x611, MSR_PKG_INFO = 0x614, MSR_LIMIT_HSW = 0x690, MSR_LIMIT_SKL = 0x64F,
};

inline constexpr uint32_t MODEL_BROADWELL_U         = 0x3Du; // Intel Core i3-5005U (Dell Inspiron 15 5558)
inline constexpr uint64_t MSR_POWER_CTL_BD_PROCHOT  = (1ULL << 0);
inline constexpr uint64_t MSR_THERM_PROCHOT_NOW     = (1ULL << 2);
inline constexpr uint64_t MSR_THERM_PROCHOT_LOG     = (1ULL << 3);

// Backend de MSR trocavel: o HAL x86 instala o real; os testes instalam um simulado.
struct Ops {
    bool (*rd)(uint32_t msr, uint64_t& v) = nullptr;
    bool (*wr)(uint32_t msr, uint64_t v) = nullptr;
    uint64_t (*now_us)() = nullptr;
};

struct Cpu {
    bool     supported = false;
    uint32_t family = 0, model = 0, stepping = 0;
    char     why[96] = "backend de MSR ausente";
    uint32_t limit_msr = 0;           // 0x690 ou 0x64F (0 = sem registrador de motivos)
    const char* gen = "";
};

// Modelos de familia 6 com MSR_POWER_CTL documentado (cliente/movel).
inline bool classify(uint32_t model, Cpu& c) {
    struct M { uint8_t m; uint16_t lim; const char* gen; };
    static const M T[] = {
        {0x2A, 0, "Sandy Bridge"}, {0x3A, 0, "Ivy Bridge"},
        {0x3C, MSR_LIMIT_HSW, "Haswell"}, {0x45, MSR_LIMIT_HSW, "Haswell-ULT"}, {0x46, MSR_LIMIT_HSW, "Haswell-GT3e"},
        {MODEL_BROADWELL_U, MSR_LIMIT_HSW, "Broadwell-U"}, {0x47, MSR_LIMIT_HSW, "Broadwell-H"},
        {0x4E, MSR_LIMIT_SKL, "Skylake-U"}, {0x5E, MSR_LIMIT_SKL, "Skylake-H"},
        {0x8E, MSR_LIMIT_SKL, "Kaby/Whiskey/Comet-U"}, {0x9E, MSR_LIMIT_SKL, "Kaby/Coffee-H"},
        {0xA5, MSR_LIMIT_SKL, "Comet Lake"}, {0xA6, MSR_LIMIT_SKL, "Comet Lake-U"},
        {0x7E, MSR_LIMIT_SKL, "Ice Lake"}, {0x8C, MSR_LIMIT_SKL, "Tiger Lake"}, {0x8D, MSR_LIMIT_SKL, "Tiger Lake-H"},
        {0x97, MSR_LIMIT_SKL, "Alder Lake"}, {0x9A, MSR_LIMIT_SKL, "Alder Lake-P"},
        {0xB7, MSR_LIMIT_SKL, "Raptor Lake"}, {0xBA, MSR_LIMIT_SKL, "Raptor Lake-P"}, {0xBF, MSR_LIMIT_SKL, "Raptor Lake-S"},
    };
    for (const M& e : T) if (e.m == model) { c.limit_msr = e.lim; c.gen = e.gen; return true; }
    return false;
}

struct Rapl {
    bool   ok = false;
    double power_unit_w = 0.125, energy_unit_j = 1.0 / 16384.0, time_unit_s = 1.0 / 1024.0;
    double tdp_w = 0;
    double pl1_w = 0, pl2_w = 0, pl1_window_s = 0;
    bool   pl1_en = false, pl2_en = false, locked = false;
};

// Decodificacao pura (testavel): unidades RAPL e limites do pacote.
inline void decode_rapl(uint64_t unit, uint64_t lim, uint64_t info, Rapl& r) {
    const uint32_t pu = unit & 0xF, esu = (unit >> 8) & 0x1F, tu = (unit >> 16) & 0xF;
    r.power_unit_w = 1.0 / static_cast<double>(1u << pu);
    r.energy_unit_j = 1.0 / static_cast<double>(1ull << esu);
    r.time_unit_s = 1.0 / static_cast<double>(1u << tu);
    r.tdp_w = static_cast<double>(info & 0x7FFF) * r.power_unit_w;
    r.pl1_w = static_cast<double>(lim & 0x7FFF) * r.power_unit_w;
    r.pl1_en = (lim >> 15) & 1;
    const uint32_t y = (lim >> 17) & 0x1F, z = (lim >> 22) & 0x3;
    r.pl1_window_s = static_cast<double>(1ull << y) * (1.0 + z / 4.0) * r.time_unit_s;
    r.pl2_w = static_cast<double>((lim >> 32) & 0x7FFF) * r.power_unit_w;
    r.pl2_en = (lim >> 47) & 1;
    r.locked = (lim >> 63) & 1;
    r.ok = true;
}

// Codifica novos PL1/PL2 (W) preservando janela/clamp/bits do firmware. Devolve 0 se invalido.
inline uint64_t encode_limits(uint64_t lim, double unit_w, double pl1_w, double pl2_w) {
    if (unit_w <= 0 || (lim >> 63)) return 0;
    auto q = [&](double w) -> uint64_t { double v = w / unit_w + 0.5; if (v < 1) v = 1; if (v > 0x7FFF) v = 0x7FFF; return static_cast<uint64_t>(v); };
    uint64_t out = lim;
    if (pl1_w > 0) { out &= ~0x7FFFull; out |= q(pl1_w) | (1ull << 15); }
    if (pl2_w > 0) { out &= ~(0x7FFFull << 32); out |= (q(pl2_w) << 32) | (1ull << 47); }
    return out;
}

// Energia: contador de 32 bits circular -> potencia media no intervalo (W).
inline double power_from_energy(uint32_t e0, uint32_t e1, double energy_unit_j, double dt_s) {
    if (dt_s <= 0) return 0;
    uint32_t d = e1 - e0;                 // aritmetica modulo 2^32 trata a volta do contador
    return static_cast<double>(d) * energy_unit_j / dt_s;
}

struct Reasons { bool prochot = false, thermal = false, pl1 = false, pl2 = false, edp = false, vr = false, prochot_log = false; };
inline Reasons decode_reasons(uint64_t v, uint32_t msr) {
    Reasons r{};
    // Mesma posicao nos dois registradores de cliente (Haswell/Broadwell 0x690, Skylake+ 0x64F):
    // 0 PROCHOT, 1 termico, 6 alerta termico do VR, 8 EDP/outros, 10 PL1, 11 PL2; 16 = registro de PROCHOT.
    (void)msr;
    r.prochot = v & 1; r.thermal = (v >> 1) & 1; r.prochot_log = (v >> 16) & 1;
    r.vr = (v >> 6) & 1; r.edp = (v >> 8) & 1; r.pl1 = (v >> 10) & 1; r.pl2 = (v >> 11) & 1;
    return r;
}

// Diagnostico dedicado de BD PROCHOT (MSR 0x1FC bit 0 + IA32_THERM_STATUS 0x19C bits 2 e 3).
struct BdProchotDiag {
    bool     valid = false;
    bool     bd_prochot_enabled = false;  // MSR 0x1FC bit 0
    bool     prochot_active_now = false;  // MSR 0x19C bit 2
    bool     prochot_logged = false;      // MSR 0x19C bit 3
    bool     ec_throttle_suspected = false;
    int      temp_c = -1;
    int      tjmax = 100;
    uint64_t raw_power_ctl = 0;
    uint64_t raw_therm_status = 0;
};

struct Status {
    bool   ok = false;
    bool   bd_prochot = false;          // 1 = CPU obedece PROCHOT# externo (MSR 0x1FC bit 0)
    bool   prochot_now = false;         // PROCHOT/FORCEPR ativo agora (THERM_STATUS 0x19C bit 2)
    bool   prochot_log = false;         // PROCHOT/FORCEPR ja ocorreu (THERM_STATUS 0x19C bit 3)
    bool   clock_mod = false;           // T-state por modulacao de clock ligado
    bool   turbo_disabled = false;
    int    tjmax = 100, temp_c = -1, pkg_temp_c = -1;
    uint32_t ratio_now = 0, ratio_base = 0, ratio_min = 0;
    double freq_eff_mhz = 0;            // APERF/MPERF
    double pkg_power_w = -1;
    Reasons reasons{};
    Rapl   rapl{};
};

// Configuracao desejada (persistida em /disco/config/desempenho.cfg).
struct Config {
    bool   enabled = false;           // aplicar no boot
    bool   bd_prochot_off = true;
    bool   clock_mod_off = true;
    bool   turbo_on = true;
    double pl1_w = 0, pl2_w = 0;      // 0 = manter firmware
    int    guard_margin_c = 5;        // restaura se T >= TjMax - margem
    int    adapter_w = 0;             // potencia do carregador (0 = desconhecida)
};

// Limites fisicos defensaveis: PL1 <= TDP+50% (ou 25 W se TDP desconhecido) e PL2 <= potencia do
// carregador * 0,85 - 10 W (tela, SSD, perdas). Garante que um carregador fraco nao seja sobrecarregado.
inline void clamp_limits(Config& c, double tdp_w) {
    const double pl1_max = tdp_w > 0 ? tdp_w * 1.5 : 25.0;
    double pl2_max = tdp_w > 0 ? tdp_w * 2.5 : 40.0;
    if (c.adapter_w > 0) { double a = c.adapter_w * 0.85 - 10.0; if (a < 5) a = 5; if (a < pl2_max) pl2_max = a; }
    if (c.pl1_w > pl1_max) c.pl1_w = pl1_max;
    if (c.pl1_w < 0) c.pl1_w = 0;
    if (c.pl1_w > 0 && c.pl1_w < 3) c.pl1_w = 3;
    if (c.pl2_w > pl2_max) c.pl2_w = pl2_max;
    if (c.pl2_w > 0 && c.pl1_w > 0 && c.pl2_w < c.pl1_w) c.pl2_w = c.pl1_w;
}

class Manager {
public:
    void set_ops(const Ops& o) { ops_ = o; }
    const Cpu& cpu() const { return cpu_; }
    bool is_broadwell_u() const { return cpu_.supported && cpu_.family == 6u && cpu_.model == MODEL_BROADWELL_U; }

    // vendor_intel/hypervisor/family/model vem do CPUID (o HAL preenche).
    bool probe(bool vendor_intel, bool hypervisor, bool has_msr, uint32_t family, uint32_t model, uint32_t stepping) {
        cpu_ = Cpu{};
        cpu_.family = family; cpu_.model = model; cpu_.stepping = stepping;
        auto no = [&](const char* w) { copy(cpu_.why, w, sizeof(cpu_.why)); return false; };
        if (!ops_.rd || !ops_.wr) return no("backend de MSR ausente");
        if (!vendor_intel) return no("CPU nao Intel (BD PROCHOT e especifico da Intel)");
        if (hypervisor) return no("maquina virtual: MSRs de energia nao sao expostos");
        if (!has_msr) return no("CPU sem RDMSR/WRMSR");
        if (family != 6 || !classify(model, cpu_)) return no("modelo de CPU fora da tabela verificada");
        uint64_t pc = 0;
        if (!ops_.rd(MSR_POWER_CTL, pc)) return no("MSR_POWER_CTL ilegivel");
        fw_power_ctl_ = pc;
        ops_.rd(MSR_PKG_LIMIT, fw_pkg_limit_);
        ops_.rd(MSR_CLOCK_MOD, fw_clock_mod_);
        ops_.rd(MSR_MISC_ENABLE, fw_misc_);
        want_power_ctl_ = fw_power_ctl_;
        want_clock_mod_ = fw_clock_mod_;
        want_misc_ = fw_misc_;
        want_pkg_limit_ = 0;
        uint64_t tt = 0;
        if (ops_.rd(MSR_TEMP_TARGET, tt)) { int t = static_cast<int>((tt >> 16) & 0xFF); tjmax_ = (t >= 60 && t <= 125) ? t : 100; }
        copy(cpu_.why, "ok", sizeof(cpu_.why));
        cpu_.supported = true;
        return true;
    }

    // Diagnostico somente leitura de BD PROCHOT (MSR 0x1FC bit 0 + MSR 0x19C bits 2 e 3).
    BdProchotDiag diagnose_bd_prochot() const {
        BdProchotDiag d{};
        if (!cpu_.supported || !ops_.rd) return d;
        uint64_t pc = 0, ts = 0;
        if (!ops_.rd(MSR_POWER_CTL, pc) || !ops_.rd(MSR_THERM_STATUS, ts)) return d;
        d.valid = true;
        d.raw_power_ctl = pc;
        d.raw_therm_status = ts;
        d.bd_prochot_enabled = (pc & MSR_POWER_CTL_BD_PROCHOT) != 0ULL;
        d.prochot_active_now = (ts & MSR_THERM_PROCHOT_NOW) != 0ULL;
        d.prochot_logged = (ts & MSR_THERM_PROCHOT_LOG) != 0ULL;
        d.tjmax = tjmax_;
        if ((ts >> 31) & 1ULL) {
            d.temp_c = tjmax_ - static_cast<int>((ts >> 16) & 0x7Fu);
        }
        // PROCHOT ativo com temperatura abaixo do limite termico interno indica sinal externo do EC
        const bool therm_safe = (d.temp_c < 0) || (d.temp_c < tjmax_ - cfg_.guard_margin_c);
        d.ec_throttle_suspected = d.bd_prochot_enabled && d.prochot_active_now && therm_safe;
        return d;
    }

    // Controle cirurgico e seguro do bit 0 do MSR 0x1FC (BD PROCHOT), com guarda termica e conferencia.
    bool set_bd_prochot(bool enable, char* msg = nullptr, size_t cap = 0) {
        if (!cpu_.supported || !ops_.rd || !ops_.wr) {
            copy(msg, cpu_.why, cap);
            return false;
        }
        if (!enable) {
            const BdProchotDiag d = diagnose_bd_prochot();
            if (d.valid && d.temp_c >= 0 && d.temp_c >= tjmax_ - cfg_.guard_margin_c) {
                copy(msg, "recusado pela guarda termica: temperatura proxima de TjMax", cap);
                return false;
            }
        }
        uint64_t cur = 0;
        if (!ops_.rd(MSR_POWER_CTL, cur)) {
            copy(msg, "falha ao ler MSR_POWER_CTL (0x1FC)", cap);
            return false;
        }
        const uint64_t target = enable ? (cur | MSR_POWER_CTL_BD_PROCHOT) : (cur & ~MSR_POWER_CTL_BD_PROCHOT);
        if (target != cur && !ops_.wr(MSR_POWER_CTL, target)) {
            copy(msg, "falha ao gravar MSR_POWER_CTL (0x1FC)", cap);
            return false;
        }
        uint64_t verify = 0;
        if (!ops_.rd(MSR_POWER_CTL, verify) ||
            ((verify & MSR_POWER_CTL_BD_PROCHOT) != (target & MSR_POWER_CTL_BD_PROCHOT))) {
            copy(msg, "conferencia falhou: bit BD PROCHOT nao manteve o valor gravado", cap);
            return false;
        }
        want_power_ctl_ = target;
        cfg_.bd_prochot_off = !enable;
        if (!enable) active_ = true;
        __atomic_add_fetch(&gen_, 1, __ATOMIC_RELEASE);
        copy(msg, enable ? "BD PROCHOT religado (padrao de firmware)" : "BD PROCHOT desligado e conferido", cap);
        return true;
    }

    Status read() {
        Status s{};
        if (!cpu_.supported) return s;
        uint64_t v = 0;
        s.tjmax = tjmax_;
        if (ops_.rd(MSR_POWER_CTL, v)) s.bd_prochot = (v & MSR_POWER_CTL_BD_PROCHOT) != 0ULL;
        if (ops_.rd(MSR_THERM_STATUS, v)) {
            s.prochot_now = (v & MSR_THERM_PROCHOT_NOW) != 0ULL;
            s.prochot_log = (v & MSR_THERM_PROCHOT_LOG) != 0ULL;
            if ((v >> 31) & 1ULL) s.temp_c = tjmax_ - static_cast<int>((v >> 16) & 0x7Fu);
        }
        if (ops_.rd(MSR_PKG_THERM, v) && ((v >> 31) & 1ULL)) s.pkg_temp_c = tjmax_ - static_cast<int>((v >> 16) & 0x7Fu);
        if (ops_.rd(MSR_CLOCK_MOD, v)) s.clock_mod = (v >> 4) & 1;
        if (ops_.rd(MSR_MISC_ENABLE, v)) s.turbo_disabled = (v >> 38) & 1;
        if (ops_.rd(MSR_PERF_STATUS, v)) s.ratio_now = static_cast<uint32_t>((v >> 8) & 0xFF);
        if (ops_.rd(MSR_PLATFORM_INFO, v)) { s.ratio_base = static_cast<uint32_t>((v >> 8) & 0xFF); s.ratio_min = static_cast<uint32_t>((v >> 40) & 0xFF); }
        if (cpu_.limit_msr && ops_.rd(cpu_.limit_msr, v)) s.reasons = decode_reasons(v, cpu_.limit_msr);
        uint64_t u = 0, l = 0, i = 0;
        if (ops_.rd(MSR_RAPL_UNIT, u) && ops_.rd(MSR_PKG_LIMIT, l)) { ops_.rd(MSR_PKG_INFO, i); decode_rapl(u, l, i, s.rapl); }
        // potencia e frequencia efetiva: diferenca desde a ultima leitura
        uint64_t e = 0, a = 0, m = 0;
        const uint64_t t = ops_.now_us ? ops_.now_us() : 0;
        const bool he = ops_.rd(MSR_PKG_ENERGY, e), ha = ops_.rd(MSR_APERF, a) && ops_.rd(MSR_MPERF, m);
        if (t && last_t_ && t > last_t_) {
            const double dt = static_cast<double>(t - last_t_) / 1e6;
            if (he && s.rapl.ok) s.pkg_power_w = power_from_energy(static_cast<uint32_t>(last_e_), static_cast<uint32_t>(e), s.rapl.energy_unit_j, dt);
            if (ha && m > last_m_ && s.ratio_base) s.freq_eff_mhz = 100.0 * s.ratio_base * static_cast<double>(a - last_a_) / static_cast<double>(m - last_m_);
        }
        last_t_ = t; last_e_ = e; last_a_ = a; last_m_ = m;
        s.ok = true;
        last_ = s;
        return s;
    }

    // Calcula os valores alvo (uma vez) e incrementa a geracao: cada nucleo aplica no proprio
    // laco ocioso (apply_local), porque POWER_CTL/CLOCK_MODULATION sao por nucleo.
    bool configure(Config c, char* msg, size_t cap) {
        if (!cpu_.supported) { copy(msg, cpu_.why, cap); return false; }
        Status s = read();
        clamp_limits(c, s.rapl.tdp_w);
        cfg_ = c;
        want_power_ctl_ = c.bd_prochot_off ? (fw_power_ctl_ & ~MSR_POWER_CTL_BD_PROCHOT) : fw_power_ctl_;
        want_clock_mod_ = c.clock_mod_off ? (fw_clock_mod_ & ~(1ull << 4)) : fw_clock_mod_;
        want_misc_ = c.turbo_on ? (fw_misc_ & ~(1ull << 38)) : fw_misc_;
        want_pkg_limit_ = 0;
        if ((c.pl1_w > 0 || c.pl2_w > 0) && s.rapl.ok) {
            if (s.rapl.locked) { copy(msg, "PL1/PL2 travados pelo BIOS (bit 63); mantidos. ", cap); }
            else want_pkg_limit_ = encode_limits(fw_pkg_limit_, s.rapl.power_unit_w, c.pl1_w, c.pl2_w);
        }
        active_ = true; guard_tripped_ = false;
        __atomic_add_fetch(&gen_, 1, __ATOMIC_RELEASE);
        apply_local();
        // confere no nucleo atual (escrita relida)
        uint64_t v = 0;
        bool ok = ops_.rd(MSR_POWER_CTL, v) && ((v & MSR_POWER_CTL_BD_PROCHOT) == (want_power_ctl_ & MSR_POWER_CTL_BD_PROCHOT));
        if (msg && cap) {
            append(msg, ok ? "aplicado: " : "FALHOU a conferencia do MSR_POWER_CTL: ", cap);
            append(msg, c.bd_prochot_off ? "BD PROCHOT desligado" : "BD PROCHOT do firmware", cap);
            append(msg, c.clock_mod_off ? ", modulacao de clock desligada" : "", cap);
            append(msg, c.turbo_on ? ", turbo liberado" : "", cap);
        }
        return ok;
    }

    // Volta exatamente aos valores lidos do firmware no boot.
    void restore_firmware(const char* why) {
        if (!cpu_.supported) return;
        active_ = false;
        want_power_ctl_ = fw_power_ctl_; want_clock_mod_ = fw_clock_mod_; want_misc_ = fw_misc_;
        want_pkg_limit_ = fw_pkg_limit_ >> 63 ? 0 : fw_pkg_limit_;
        copy(last_event_, why ? why : "restaurado", sizeof(last_event_));
        __atomic_add_fetch(&gen_, 1, __ATOMIC_RELEASE);
        apply_local();
    }

    // Chamado em cada nucleo (laco ocioso): aplica se a geracao mudou. Custo: 1 leitura atomica.
    void apply_local(uint32_t* local_gen = nullptr) {
        uint32_t* lg = local_gen ? local_gen : &bsp_gen_;
        const uint32_t g = __atomic_load_n(&gen_, __ATOMIC_ACQUIRE);
        if (*lg == g || !cpu_.supported) return;
        *lg = g;
        ops_.wr(MSR_POWER_CTL, want_power_ctl_);
        ops_.wr(MSR_CLOCK_MOD, want_clock_mod_);
        ops_.wr(MSR_MISC_ENABLE, want_misc_);
        if (want_pkg_limit_) ops_.wr(MSR_PKG_LIMIT, want_pkg_limit_);
    }

    // Guarda termica (1x por segundo): se T >= TjMax - margem, devolve o controle ao firmware.
    // Retorna true quando disparou nesta chamada.
    bool guard_tick() {
        if (!active_ || !cpu_.supported) return false;
        Status s = read();
        const int t = s.pkg_temp_c >= 0 ? s.pkg_temp_c : s.temp_c;
        if (t >= 0 && t >= tjmax_ - cfg_.guard_margin_c) {
            guard_tripped_ = true;
            restore_firmware("guarda termica: temperatura no limite, valores do firmware restaurados");
            return true;
        }
        return false;
    }

    bool active() const { return active_; }
    bool guard_tripped() const { return guard_tripped_; }
    const char* last_event() const { return last_event_; }
    const Config& config() const { return cfg_; }
    uint64_t fw_power_ctl() const { return fw_power_ctl_; }
    uint32_t generation() const { return gen_; }
    int tjmax() const { return tjmax_; }

private:
    static void copy(char* d, const char* s, size_t n) { if (!d || !n) return; size_t i = 0; for (; s && s[i] && i + 1 < n; ++i) d[i] = s[i]; d[i] = 0; }
    static void append(char* d, const char* s, size_t n) { size_t l = 0; while (l < n && d[l]) ++l; copy(d + l, s, n - l); }
    Ops ops_{};
    Cpu cpu_{};
    Config cfg_{};
    Status last_{};
    uint64_t fw_power_ctl_ = 0, fw_pkg_limit_ = 0, fw_clock_mod_ = 0, fw_misc_ = 0;
    uint64_t want_power_ctl_ = 0, want_pkg_limit_ = 0, want_clock_mod_ = 0, want_misc_ = 0;
    uint64_t last_t_ = 0, last_e_ = 0, last_a_ = 0, last_m_ = 0;
    int tjmax_ = 100;
    bool active_ = false, guard_tripped_ = false;
    uint32_t gen_ = 0, bsp_gen_ = 0;
    char last_event_[96] = "";
};

inline Manager& manager() { static Manager m; return m; }

} // namespace intelpm
