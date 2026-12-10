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
// limitados a faixas fisicas e nunca escritos com a trava (bit 63) ligada. A guarda roda 1x/s no
// desktop e tem cao-de-guarda (guard_watchdog, > 2 s sem guarda restaura) acionado tambem pelo
// laco ocioso do kernel; sem desktop e sem nucleo ocioso nao ha guarda por software garantida —
// nesse caso so o TCC interno do silicio protege. Temperatura ilegivel nunca conta como segura.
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
    double c0_pct = -1;                 // % de tempo em C0 (dMPERF / (dt * freq. base)); -1 = sem 2a leitura ainda
    int    clock_mod_pct = 100;         // ciclo util da modulacao de clock (100 = desligada)
    double pkg_power_w = -1;
    Reasons reasons{};
    Rapl   rapl{};
};

// Configuracao desejada (persistida em /disco/config/desempenho.cfg).
struct Config {
    bool   enabled = false;           // aplicar no boot
    bool   auto_boot = true;          // auto no Inspiron 5558 quando o EC limita a CPU (A1);
                                       // `desempenho boot off` grava auto=0 e inibe o automatico
    bool   bd_prochot_off = true;
    bool   clock_mod_off = true;
    bool   turbo_on = true;
    double pl1_w = 0, pl2_w = 0;      // 0 = manter firmware
    int    guard_margin_c = 5;        // restaura se T >= TjMax - margem
    int    adapter_w = 0;             // potencia do carregador (0 = desconhecida)
};

// Limites fisicos defensaveis: PL1 <= TDP+50% e PL2 <= potencia do
// carregador * 0,85 - 10 W (tela, SSD, perdas). Garante que um carregador fraco nao seja sobrecarregado.
// P2-7: sem TDP legivel (tdp_w == 0), o teto cai para o modelo conhecido (Broadwell-U -> 15 W);
// para modelo desconhecido sem TDP, PL manual e recusado (pl1/pl2 zerados = firmware) em vez de
// usar os 25/40 W genericos antigos, que davam PL2 de 40 W = 2,67x o TDP de 15 W do 5558.
inline void clamp_limits(Config& c, double tdp_w, uint32_t model = 0) {
    double eff_tdp = tdp_w;
    if (eff_tdp <= 0 && model == MODEL_BROADWELL_U) eff_tdp = 15.0;
    if (eff_tdp <= 0) { c.pl1_w = 0; c.pl2_w = 0; return; }   // TDP desconhecido e modelo desconhecido: sem PL manual
    const double pl1_max = eff_tdp * 1.5;
    double pl2_max = eff_tdp * 2.5;
    if (c.adapter_w > 0) { double a = c.adapter_w * 0.85 - 10.0; if (a < 5) a = 5; if (a < pl2_max) pl2_max = a; }
    if (c.pl1_w > pl1_max) c.pl1_w = pl1_max;
    if (c.pl1_w < 0) c.pl1_w = 0;
    if (c.pl1_w > 0 && c.pl1_w < 3) c.pl1_w = 3;
    if (c.pl2_w > pl2_max) c.pl2_w = pl2_max;
    if (c.pl2_w > 0 && c.pl1_w > c.pl2_w) c.pl1_w = c.pl2_w;   // PL1 desce ao PL2; PL2 nunca sobe acima do teto do carregador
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
        // P2-6: as leituras do snapshot do firmware sao validadas — um RDMSR falho deixaria
        // os campos em 0 e um restore_firmware() posterior escreveria 0 em IA32_MISC_ENABLE
        // (bit 3 = controle termico automatico, o TCC) e em CLOCK_MODULATION.
        if (!ops_.rd(MSR_PKG_LIMIT, fw_pkg_limit_) || !ops_.rd(MSR_CLOCK_MOD, fw_clock_mod_) ||
            !ops_.rd(MSR_MISC_ENABLE, fw_misc_)) return no("MSR do firmware ilegivel (PKG_LIMIT/CLOCK_MOD/MISC_ENABLE)");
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
        // PROCHOT ativo com temperatura abaixo do limite termico interno indica sinal externo do EC.
        // P1-3: temperatura desconhecida (temp_c < 0, bit 31 de THERM_STATUS limpo ou leitura
        // falhada) conta como INSEGURA (fail-closed): sem leitura valida nao se conclui que esta
        // seguro, e o auto-BD-PROCHOT nao dispara.
        const bool therm_safe = (d.temp_c >= 0) && (d.temp_c < tjmax_ - cfg_.guard_margin_c);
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
            // P1-3: sem diagnostico valido ou sem temperatura legivel, recusar (fail-closed).
            if (!d.valid || d.temp_c < 0) {
                copy(msg, "recusado: temperatura ilegivel (THERM_STATUS sem leitura valida); BD PROCHOT mantido", cap);
                return false;
            }
            if (d.temp_c >= tjmax_ - cfg_.guard_margin_c) {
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
        if (!enable) { active_ = true; last_guard_us_ = ops_.now_us ? ops_.now_us() : 0; }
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
        if (ops_.rd(MSR_CLOCK_MOD, v)) {
            s.clock_mod = (v >> 4) & 1;
            // IA32_CLOCK_MODULATION bits 3:1 = ciclo util (SDM vol. 3A, tabela 13-1 "On-Demand
            // Clock Modulation Duty Cycle"): o campo e CRESCENTE, v x 12,5%: 000 reservado,
            // 001=12,5%, 010=25%, 011=37,5%, 100=50%, 101=62,5%, 110=75%, 111=87,5%.
            // (H-01: a tabela antiga estava invertida e exibia 25% para 0x1A, que e 62,5%.)
            // Limite documentado: o bit 0 (extensao de 6,25%, CPUID.06H:EAX[5]) nao e lido
            // aqui; com a extensao ativa o valor real pode divergir em ate 6,25 pontos.
            static const int kDuty[8] = {0, 12, 25, 37, 50, 62, 75, 87};
            s.clock_mod_pct = s.clock_mod ? kDuty[(v >> 1) & 7] : 100;
        }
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
            if (ha && s.ratio_base) {
                if (m > last_m_) {
                    s.freq_eff_mhz = 100.0 * s.ratio_base * static_cast<double>(a - last_a_) / static_cast<double>(m - last_m_);
                    // C0%: MPERF avanca na frequencia base enquanto o nucleo esta em C0, logo
                    // dMPERF / (dt * freq. base) = fracao do tempo acordado (0..100%).
                    double c0 = 100.0 * static_cast<double>(m - last_m_) / (dt * static_cast<double>(s.ratio_base) * 100.0e6);
                    s.c0_pct = c0 < 0 ? 0 : (c0 > 100 ? 100 : c0);
                } else {
                    // H-06: MPERF nao avancou no intervalo (nucleo dormiu o intervalo inteiro):
                    // C0% vai a 0 em vez de manter o valor do intervalo anterior (obsoleto).
                    s.c0_pct = 0;
                    s.freq_eff_mhz = 0;
                }
            }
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
        // P1-2: a mesma recusa termica de set_bd_prochot() no caminho que todo mundo usa
        // (`desempenho ligar`, `prochot off`, auto do boot). P1-3: temperatura ilegivel recusa.
        if (c.bd_prochot_off) {
            if (s.temp_c < 0) { copy(msg, "recusado: temperatura ilegivel (THERM_STATUS sem leitura valida); BD PROCHOT mantido", cap); return false; }
            if (s.temp_c >= tjmax_ - c.guard_margin_c) { copy(msg, "recusado pela guarda termica: temperatura proxima de TjMax", cap); return false; }
        }
        const bool had_pl = cfg_.pl1_w > 0 || cfg_.pl2_w > 0;   // PL gravado pela configuracao anterior
        clamp_limits(c, s.rapl.tdp_w, cpu_.model);
        cfg_ = c;
        want_power_ctl_ = c.bd_prochot_off ? (fw_power_ctl_ & ~MSR_POWER_CTL_BD_PROCHOT) : fw_power_ctl_;
        want_clock_mod_ = c.clock_mod_off ? (fw_clock_mod_ & ~(1ull << 4)) : fw_clock_mod_;
        want_misc_ = c.turbo_on ? (fw_misc_ & ~(1ull << 38)) : fw_misc_;
        want_pkg_limit_ = 0;
        if ((c.pl1_w > 0 || c.pl2_w > 0) && s.rapl.ok) {
            if (s.rapl.locked) { copy(msg, "PL1/PL2 travados pelo BIOS (bit 63); mantidos. ", cap); }
            else want_pkg_limit_ = encode_limits(fw_pkg_limit_, s.rapl.power_unit_w, c.pl1_w, c.pl2_w);
        } else if (had_pl && s.rapl.ok && !s.rapl.locked) {
            // "0 = firmware": apply_local() so regrava MSR_PKG_LIMIT quando want != 0; restaura aqui
            want_pkg_limit_ = fw_pkg_limit_ >> 63 ? 0 : fw_pkg_limit_;
        }
        active_ = true; guard_tripped_ = false;
        last_guard_us_ = ops_.now_us ? ops_.now_us() : 0;   // P1-5: o relogio da guarda comeca aqui
        __atomic_add_fetch(&gen_, 1, __ATOMIC_RELEASE);
        const bool applied = apply_local();
        // P2-5: confere por releitura TODOS os MSRs escritos no nucleo atual (nao so o
        // POWER_CTL) e propaga a falha; apply_local() ja registra qual nucleo falhou.
        uint64_t v = 0;
        bool ok = applied;
        ok = ok && ops_.rd(MSR_POWER_CTL, v) && ((v & MSR_POWER_CTL_BD_PROCHOT) == (want_power_ctl_ & MSR_POWER_CTL_BD_PROCHOT));
        ok = ok && ops_.rd(MSR_CLOCK_MOD, v) && v == want_clock_mod_;
        ok = ok && ops_.rd(MSR_MISC_ENABLE, v) && v == want_misc_;
        if (want_pkg_limit_) ok = ok && ops_.rd(MSR_PKG_LIMIT, v) && v == want_pkg_limit_;
        if (!ok) { active_ = false; restore_firmware("configure: conferencia falhou; valores do firmware restaurados"); }
        if (msg && cap) {
            append(msg, ok ? "aplicado: " : "FALHOU a conferencia dos MSRs: ", cap);
            append(msg, c.bd_prochot_off ? "BD PROCHOT desligado" : "BD PROCHOT do firmware", cap);
            append(msg, c.clock_mod_off ? ", modulacao de clock desligada" : "", cap);
            append(msg, c.turbo_on ? ", turbo liberado" : "", cap);
        }
        return ok;
    }

    // Volta exatamente aos valores lidos do firmware no boot.
    // P1-4: a restauracao so e sincrona no nucleo corrente; os demais aplicam no laco
    // ocioso (apply_local). restore_since_us_ + applied_mask() permitem verificar por
    // nucleo e denunciar no serial quem nao confirmou (ver restore_report()); atraso
    // maximo documentado: um nucleo sob carga de 100% pode nao passar pelo laco ocioso
    // e manter os MSRs modificados ate ficar ocioso — sem prazo garantido por software;
    // a ultima linha nesse caso continua sendo o TCC interno do silicio.
    void restore_firmware(const char* why) {
        if (!cpu_.supported) return;
        active_ = false;
        want_power_ctl_ = fw_power_ctl_; want_clock_mod_ = fw_clock_mod_; want_misc_ = fw_misc_;
        want_pkg_limit_ = fw_pkg_limit_ >> 63 ? 0 : fw_pkg_limit_;
        copy(last_event_, why ? why : "restaurado", sizeof(last_event_));
        restore_pending_ = true;
        restore_since_us_ = ops_.now_us ? ops_.now_us() : 0;
        __atomic_add_fetch(&gen_, 1, __ATOMIC_RELEASE);
        apply_local();
    }

    // Chamado em cada nucleo (laco ocioso): aplica se a geracao mudou. Custo: 1 leitura atomica.
    // P2-5: cada MSR escrito e conferido por releitura; falha de escrita ou de conferencia
    // retorna false e fica registrada por nucleo (apply_state_/apply_fail_msr_). P1-4: o
    // nucleo que aplica com sucesso entra em applied_mask() para a geracao corrente.
    bool apply_local(uint32_t* local_gen = nullptr, uint32_t core_id = 0) {
        uint32_t* lg = local_gen ? local_gen : &bsp_gen_;
        const uint32_t g = __atomic_load_n(&gen_, __ATOMIC_ACQUIRE);
        if (*lg == g || !cpu_.supported) return true;
        *lg = g;
        bool ok = true;
        if (!ops_.wr(MSR_POWER_CTL, want_power_ctl_)) ok = false;
        if (!ops_.wr(MSR_CLOCK_MOD, want_clock_mod_)) ok = false;
        if (!ops_.wr(MSR_MISC_ENABLE, want_misc_)) ok = false;
        if (want_pkg_limit_ && !ops_.wr(MSR_PKG_LIMIT, want_pkg_limit_)) ok = false;
        uint64_t v = 0;
        if (!ops_.rd(MSR_POWER_CTL, v) || v != want_power_ctl_) { ok = false; apply_fail_msr_ = MSR_POWER_CTL; }
        else if (!ops_.rd(MSR_CLOCK_MOD, v) || v != want_clock_mod_) { ok = false; apply_fail_msr_ = MSR_CLOCK_MOD; }
        else if (!ops_.rd(MSR_MISC_ENABLE, v) || v != want_misc_) { ok = false; apply_fail_msr_ = MSR_MISC_ENABLE; }
        else if (want_pkg_limit_ && (!ops_.rd(MSR_PKG_LIMIT, v) || v != want_pkg_limit_)) { ok = false; apply_fail_msr_ = MSR_PKG_LIMIT; }
        if (core_id < 64) {
            apply_state_[core_id] = ok ? 1 : 2;
            if (ok) {
                if (apply_mask_gen_ != g) { apply_mask_gen_ = g; apply_mask_ok_ = 0; }
                apply_mask_ok_ |= (1ULL << core_id);
            } else if (apply_mask_gen_ == g) {
                apply_mask_ok_ &= ~(1ULL << core_id);
            }
            last_apply_core_ = core_id;
        }
        return ok;
    }

    // P1-4: verificacao por nucleo da restauracao do firmware.
    uint64_t applied_mask() const { return apply_mask_ok_; }
    uint32_t applied_gen() const { return apply_mask_gen_; }
    uint32_t apply_fail_msr() const { return apply_fail_msr_; }
    uint32_t last_apply_core() const { return last_apply_core_; }
    // true quando os n primeiros nucleos ja aplicaram a geracao corrente (a da restauracao).
    bool restore_confirmed(uint32_t n_cores) const {
        if (!restore_pending_ || n_cores == 0 || n_cores > 64) return false;
        if (apply_mask_gen_ != gen_) return false;
        const uint64_t all = n_cores == 64 ? ~0ULL : ((1ULL << n_cores) - 1ULL);
        return (apply_mask_ok_ & all) == all;
    }
    // true quando a restauracao esta pendente ha mais de 2 s sem confirmacao de todos os nucleos.
    bool restore_overdue(uint32_t n_cores, uint64_t now_us) const {
        if (!restore_pending_ || restore_confirmed(n_cores)) return false;
        if (!restore_since_us_ || now_us < restore_since_us_) return false;
        return now_us - restore_since_us_ > 2000000ULL;
    }
    // Relatorio curto para o log serial: geracao, mascara de nucleos confirmados e nucleos
    // com falha de conferencia (0 = sem dado, 1 = ok, 2 = falha). Sem contagem total de
    // nucleos conhecida, nucleos fora da mascara sao "sem confirmacao", nao "falhos".
    void restore_report(char* buf, size_t cap) const {
        if (!buf || !cap) return;
        buf[0] = 0;
        auto cat = [&](const char* s) { size_t l = 0; while (l < cap && buf[l]) ++l; copy(buf + l, s, cap - l); };
        auto cat_u = [&](uint64_t x) { char t[24]; int n = 0; if (!x) t[n++] = '0'; else { char r[24]; int m = 0; while (x) { r[m++] = static_cast<char>('0' + x % 10); x /= 10; } while (m) t[n++] = r[--m]; } t[n] = 0; cat(t); };
        auto cat_h = [&](uint64_t x) { char t[20] = "0x"; int n = 2; const char* H = "0123456789ABCDEF"; if (!x) t[n++] = '0'; else { char r[20]; int m = 0; while (x) { r[m++] = H[x & 0xF]; x >>= 4; } while (m) t[n++] = r[--m]; } t[n] = 0; cat(t); };
        cat("restauracao gen "); cat_u(gen_); cat(", nucleos confirmados mascara "); cat_h(apply_mask_ok_);
        bool any_fail = false;
        for (int i = 0; i < 64; ++i) if (apply_state_[i] == 2) { if (!any_fail) { cat(" (falha de conferencia no nucleo "); any_fail = true; } else cat(", "); cat_u(static_cast<uint64_t>(i)); }
        if (any_fail) { cat(" MSR 0x"); cat_h(apply_fail_msr_); cat(")"); }
    }

    // Guarda termica (1x por segundo): se T >= TjMax - margem, devolve o controle ao firmware.
    // Retorna true quando disparou nesta chamada.
    bool guard_tick() {
        if (!active_ || !cpu_.supported) return false;
        last_guard_us_ = ops_.now_us ? ops_.now_us() : 0;
        Status s = read();
        const int t = s.pkg_temp_c >= 0 ? s.pkg_temp_c : s.temp_c;
        // Temperatura ilegivel (t < 0) conta como insegura, como em configure() (fail-closed).
        if (t < 0 || t >= tjmax_ - cfg_.guard_margin_c) {
            guard_tripped_ = true;
            restore_firmware(t < 0 ? "guarda termica: temperatura ilegivel, valores do firmware restaurados"
                                   : "guarda termica: temperatura no limite, valores do firmware restaurados");
            return true;
        }
        return false;
    }

    // P1-5: cao-de-guarda da guarda termica. Se o controle esta ativo e ninguem chamou
    // guard_tick() ha mais de 2 s (desktop travado ou sem desktop), restaura o firmware e
    // retorna true. Chamado pelo laco ocioso do kernel (independente da thread do desktop)
    // e pelo tick do desktop. Limite honesto: se TODOS os nucleos estiverem ocupados a 100%
    // sem passar pelo laco ocioso, nenhum software roda o cao-de-guarda — nesse caso so o
    // TCC interno do silicio protege; sem desktop nao ha guarda por software garantida.
    bool guard_watchdog() {
        if (!active_ || !cpu_.supported || !ops_.now_us) return false;
        const uint64_t now = ops_.now_us();
        if (!last_guard_us_ || now < last_guard_us_) return false;
        if (now - last_guard_us_ > 2000000ULL) {
            guard_tripped_ = true;
            restore_firmware("cao-de-guarda: guarda termica sem rodar ha > 2 s; valores do firmware restaurados");
            return true;
        }
        return false;
    }
    // Idade da ultima guarda (ms) para o `desempenho status`; -1 = nunca rodada / sem relogio.
    int64_t last_guard_age_ms() const {
        if (!last_guard_us_ || !ops_.now_us) return -1;
        const uint64_t now = ops_.now_us();
        if (now < last_guard_us_) return -1;
        return static_cast<int64_t>((now - last_guard_us_) / 1000ULL);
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
    uint64_t last_guard_us_ = 0;                       // P1-5: instante da ultima guarda termica
    int tjmax_ = 100;
    bool active_ = false, guard_tripped_ = false;
    bool restore_pending_ = false;                     // P1-4: restauracao aguardando confirmacao
    uint64_t restore_since_us_ = 0;
    uint32_t gen_ = 0, bsp_gen_ = 0;
    uint8_t apply_state_[64]{};                       // P1-4/P2-5: 0 sem dado, 1 ok, 2 falha, por nucleo
    uint64_t apply_mask_ok_ = 0;                       // nucleos que aplicaram a geracao corrente
    uint32_t apply_mask_gen_ = 0, apply_fail_msr_ = 0, last_apply_core_ = 0;
    char last_event_[96] = "";
};

inline Manager& manager() { static Manager m; return m; }

} // namespace intelpm
