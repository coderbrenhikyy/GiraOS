#pragma once
// GiraOS v3.0 — "Carga por Evidencia": habilitar a carga da bateria do Dell Inspiron 5558 com
// carregador nao identificado (sem o chip de ID DS2502), de forma NATIVA, reversivel e vigiada.
//
// HONESTIDADE: o EC le o chip de ID por um fio fisico que o PC nao controla; nenhum software no
// PC "emula" esse chip (a emulacao real e o AVR em tools/dell_adaptador_id). O que o software
// pode fazer e o que este modulo faz, em degraus que so sobem com EVIDENCIA MEDIDA:
//   0 observar (somente leitura)           — sempre
//   1 EC: bits de habilitacao (0x07 / 0x3B) por leitura-mascara-escrita, com conferencia
//   2 BQ24737 por SMBus (0x09): limpa SO o bit Charge Inhibit e fixa corrente conservadora
// A hipotese dos offsets vem de UM relato de forum (0x07: 0xE0 bloqueado / 0x20 liberado;
// 0x3B bit 0) e NAO esta confirmada neste notebook. Por isso nada e escrito sem a assinatura.
//
// Seguranca (todas testadas em tests/carga26_tests.hpp):
//  * LISTA DE PERMISSAO: so EC 0x07 (mascara 0xE0) e 0x3B (mascara 0x01); so BQ 0x12 (bit 0) e
//    0x14 (corrente). NUNCA ChargeVoltage (0x15), InputCurrent (0x3F) ou qualquer outro.
//  * ChargeCurrent do BQ2473x: mA com LSB de 64 mA em bits 12:6 (bits 5:0 ignorados) -> encode_ma().
//  * Valores originais salvos antes da 1a escrita e restaurados em qualquer falha, adaptador
//    removido, temperatura alta, bateria cheia, erro de conferencia ou pedido do usuario.
//  * Sem "modo cego": sem assinatura do EC e sem ID do BQ reconhecido, so leitura.
//  * SMBus: dispositivo PCI 0:1F.3 com VendorID Intel, base de I/O validada (nunca 0xFFxx).
//  * H-08 (limite documentado): a prova de corrente exige 3 amostras consecutivas >= 150 mA
//    (debounce), mas em HOLD um unico pulso de corrente zera o relogio de perda de 60 s —
//    "corrente nunca aparece" significa, na pratica, "nenhum pulso >= 150 mA em 20 s
//    corridos" (prova) e "nenhum pulso em 60 s" (perda em HOLD). Corrente intermitente
//    (EC deixando passar pulsos curtos) adia o aborto; o corte por temperatura/tensao/alarme
//    SBS continua valendo nesses casos.
#include <stdint.h>
#include <stddef.h>
#include "acpi_ec.hpp"

namespace ecchg {

// ---------- BQ24737 (TI) ----------
inline constexpr uint8_t BQ_ADDR = 0x09;
inline constexpr uint8_t REG_CHARGE_OPTION = 0x12, REG_CHARGE_CURRENT = 0x14, REG_DEVICE_ID = 0xFE;
inline constexpr uint16_t OPT_CHARGE_INHIBIT = 0x0001;
inline constexpr uint16_t MAX_CHARGE_MA = 3008;            // teto duro (~0,7C numa bateria de ~41 Wh)
inline uint16_t encode_ma(uint32_t ma) {                    // 64 mA/LSB em bits 12:6
    if (ma > MAX_CHARGE_MA) ma = MAX_CHARGE_MA;
    return static_cast<uint16_t>((ma / 64u) << 6) & 0x1FC0;
}
inline uint32_t decode_ma(uint16_t reg) { return ((reg >> 6) & 0x7F) * 64u; }

// ---------- backends trocaveis (HAL real ou simulado) ----------
struct Ops {
    uint8_t  (*inb)(uint16_t) = nullptr;
    void     (*outb)(uint16_t, uint8_t) = nullptr;
    uint32_t (*pci_read32)(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off) = nullptr;
    uint32_t (*spin_us)(uint32_t) = nullptr;                 // pausa curta (opcional)
};

// ---------- SMBus (controlador Intel PCH, 0:1F.3) ----------
// P2-3: trava unica do barramento SMBus. O SmBus do ecchg e o smbus_ do SafeChargeController
// sao dois objetos falando com os mesmos registradores do host 00:1f.3. Uma transacao SMBus
// sao varios `outb` — intercalar duas corrompe endereco/comando/dados das duas. O spinlock
// estatico abaixo (uma so instancia em todo o binario, via `inline`) cobre cada transacao
// inteira (read_word/write_word/init). Sem aninhamento: nenhuma dessas funcoes chama outra
// que trave. Hoje os dois modulos rodam na mesma thread do desktop; a trava impoe a
// exclusao mesmo se isso mudar um dia.
namespace detail {
inline bool g_smbus_lock_flag = false;
struct SmBusGuard {
    SmBusGuard() { while (__atomic_test_and_set(&g_smbus_lock_flag, __ATOMIC_ACQUIRE)) { } }
    ~SmBusGuard() { __atomic_clear(&g_smbus_lock_flag, __ATOMIC_RELEASE); }
    SmBusGuard(const SmBusGuard&) = delete;
    SmBusGuard& operator=(const SmBusGuard&) = delete;
};
} // namespace detail
struct SmBus {
    Ops ops{}; uint16_t base = 0; bool ok = false; char why[80] = "nao iniciado";
    enum : uint8_t { HST_STS = 0, HST_CNT = 2, HST_CMD = 3, XMIT_SLVA = 4, HST_D0 = 5, HST_D1 = 6 };
    bool init(const Ops& o) {
        detail::SmBusGuard guard;
        ops = o; ok = false; base = 0;
        if (!o.pci_read32 || !o.inb || !o.outb) { kcopy("sem backend PCI/IO"); return false; }
        const uint32_t id = o.pci_read32(0, 0x1F, 3, 0x00);
        if (id == 0xFFFFFFFFu || (id & 0xFFFF) != 0x8086) { kcopy("0:1F.3 nao e o SMBus da Intel"); return false; }
        const uint32_t bar = o.pci_read32(0, 0x1F, 3, 0x20);
        if (!(bar & 1)) { kcopy("BAR de I/O do SMBus ausente"); return false; }
        const uint16_t b = static_cast<uint16_t>(bar & 0xFFE0);
        if (b < 0x0400 || b >= 0xFFE0) { kcopy("base de I/O do SMBus invalida"); return false; }
        const uint32_t cfg = o.pci_read32(0, 0x1F, 3, 0x40);
        if (!(cfg & 1)) { kcopy("controlador SMBus desabilitado no BIOS"); return false; }
        base = b; ok = true; kcopy("ok"); return true;
    }
    bool wait_done(uint8_t& st) {
        for (uint32_t i = 0; i < 200000; ++i) {
            st = ops.inb(static_cast<uint16_t>(base + HST_STS));
            if (st & 0x1C) return false;                     // DEV_ERR | BUS_ERR | FAILED
            if (st & 0x02) return true;                      // INTR = concluido
        }
        return false;
    }
    bool idle() {
        for (uint32_t i = 0; i < 100000; ++i)
            if (!(ops.inb(static_cast<uint16_t>(base + HST_STS)) & 0x01)) return true;   // HOST_BUSY
        return false;
    }
    bool read_word(uint8_t dev, uint8_t cmd, uint16_t& v) {
        detail::SmBusGuard guard;                          // P2-3: transacao inteira sob a trava
        if (!ok || !idle()) return false;
        ops.outb(static_cast<uint16_t>(base + HST_STS), 0xFF);
        ops.outb(static_cast<uint16_t>(base + XMIT_SLVA), static_cast<uint8_t>((dev << 1) | 1));   // bit 0 = leitura
        ops.outb(static_cast<uint16_t>(base + HST_CMD), cmd);
        ops.outb(static_cast<uint16_t>(base + HST_CNT), 0x40 | 0x0C);                               // START | word data
        uint8_t st = 0; const bool r = wait_done(st);
        ops.outb(static_cast<uint16_t>(base + HST_STS), 0xFF);
        if (!r) return false;
        v = static_cast<uint16_t>(ops.inb(static_cast<uint16_t>(base + HST_D0)) | (ops.inb(static_cast<uint16_t>(base + HST_D1)) << 8));
        return true;
    }
    bool write_word(uint8_t dev, uint8_t cmd, uint16_t v) {
        detail::SmBusGuard guard;                          // P2-3: transacao inteira sob a trava
        if (!ok || !idle()) return false;
        ops.outb(static_cast<uint16_t>(base + HST_STS), 0xFF);
        ops.outb(static_cast<uint16_t>(base + XMIT_SLVA), static_cast<uint8_t>(dev << 1));          // bit 0 = escrita
        ops.outb(static_cast<uint16_t>(base + HST_CMD), cmd);
        ops.outb(static_cast<uint16_t>(base + HST_D0), static_cast<uint8_t>(v & 0xFF));
        ops.outb(static_cast<uint16_t>(base + HST_D1), static_cast<uint8_t>(v >> 8));
        ops.outb(static_cast<uint16_t>(base + HST_CNT), 0x40 | 0x0C);                               // word data
        uint8_t st = 0; const bool r = wait_done(st);
        ops.outb(static_cast<uint16_t>(base + HST_STS), 0xFF);
        return r;
    }
private:
    void kcopy(const char* s) { size_t i = 0; for (; s[i] && i + 1 < sizeof why; ++i) why[i] = s[i]; why[i] = 0; }
};

// ---------- sensores externos (energia/termico) ----------
// P1-1 (estrutural): a fonte VIVA dos sensores de carga e a Smart Battery via SMBus (0x0B),
// lida a cada tick pelo hook `sbs` — SoC 0x0D, corrente 0x0A, tensao 0x09, temperatura 0x08,
// status 0x16, tensao de projeto 0x19. A fiacao de producao esta em ui/shell_carga.hpp
// (reusa o caminho que SafeChargeController::read_telemetry() ja usa). Os callbacks legados
// (power::manager().snapshot()) ficam como fallback SOMENTE quando nao ha hook SBS: num boot
// normal eles estao mortos (pct -1, corrente 0, ac_online sempre true) e nao podem alimentar
// a prova de corrente. `ac_present` so vem de fonte viva: no hook SBS, da resposta do BQ
// 0x09 (o CI carregador so responde alimentado pelo adaptador); sem hook, o legado e usado
// e o fato fica registrado no doc como limitacao.
struct SbsLive {
    bool     valid = false;
    int      soc_pct = -1;            // 0x0D
    int32_t  current_ma = 0;          // 0x0A
    uint16_t voltage_mv = 0;          // 0x09
    int32_t  temp_decic = 0;          // 0x08, decimos de C
    uint16_t status = 0;              // 0x16
    uint16_t design_voltage_mv = 0;   // 0x19 (3S ~11100, 4S ~14800)
    bool     ac_present = false;      // fonte viva (ver acima)
};
struct Sensors {
    bool    (*ac_present)() = nullptr;                       // adaptador conectado (legado)
    int     (*battery_pct)() = nullptr;                      // -1 = desconhecido (legado)
    int32_t (*charge_ma)() = nullptr;                        // + carregando, - descarregando (legado)
    int     (*temp_c)() = nullptr;                           // temperatura da CPU (proxy), -1 = desconhecido
    bool    (*sbs)(SbsLive&) = nullptr;                      // P1-1: telemetria SBS viva (fonte primaria)
};

// P1-7: teto de corrente amarrado ao carregador — (adapter_w x 0,85 - 10 W) / tensao do pack;
// adaptador desconhecido (adapter_w == 0) -> 1152 mA, o mesmo teto do SafeChargeController.
// `carga corrente` acima disso exige `desempenho carregador <W>` informado antes (ver Shell).
// Unidades: mA = W x 1000 / V = budget_w x 1.000.000 / voltage_mv (mV) — sem o x1000 extra o
// teto sairia ~1000x menor (ex.: 45 W daria 2 mA -> travado no piso de 128 mA, carga inutil).
inline uint32_t charge_current_cap_ma(int adapter_w, uint16_t voltage_mv) {
    if (adapter_w <= 0) return 1152;
    double budget_w = static_cast<double>(adapter_w) * 0.85 - 10.0;
    if (budget_w < 5.0) budget_w = 5.0;
    const uint32_t v = voltage_mv ? voltage_mv : 12600u;
    uint32_t cap = static_cast<uint32_t>(budget_w * 1000000.0 / static_cast<double>(v));
    if (cap < 128) cap = 128;
    if (cap > MAX_CHARGE_MA) cap = MAX_CHARGE_MA;
    return cap;
}

enum class State : uint8_t { OFF, OBSERVE, EC_TRY, BQ_TRY, HOLD, FAILED };
inline const char* state_name(State s) {
    switch (s) { case State::OBSERVE: return "observando"; case State::EC_TRY: return "testando EC";
                 case State::BQ_TRY: return "testando carregador (BQ)"; case State::HOLD: return "carga liberada (mantendo)";
                 case State::FAILED: return "falhou (restaurado)"; default: return "desligado"; }
}

struct Config {
    bool     enabled = false;           // aplicar a cada boot
    uint32_t target_ma = 1024;          // corrente de carga pedida ao BQ (1 A padrao; teto MAX_CHARGE_MA)
    uint32_t prove_ms = 20000;          // tempo para a corrente aparecer em cada degrau
    int32_t  min_charge_ma = 150;       // abaixo disso nao conta como "carregando"
    uint32_t bq_id = 0x0040;            // ID esperado em 0xFE (NAO verificado no datasheet — ver docs)
    int      temp_limit_c = 85;
    int      stop_pct = 100;
    int      adapter_w = 0;             // P1-7: potencia do carregador (0 = desconhecida -> teto 1152 mA)
};

struct Snapshot {                       // estado lido (somente leitura)
    bool ec_ok = false; uint8_t ec07 = 0, ec3b = 0;
    bool bq_ok = false; uint16_t bq_id = 0, bq_opt = 0, bq_cur = 0;
    bool signature_blocked = false;     // 0x07 & 0xE0 == 0xE0  (hipotese: EC bloqueando)
    bool signature_open = false;        // 0x07 & 0xE0 == 0x20
};

class Manager {
public:
    void set_backends(const Ops& o, const Sensors& s) { ops_ = o; sens_ = s; }
    void set_ec_ports(const acpiec::Ports& p) { ports_ = p; }

    // Sondagem: nunca escreve. machine_ok = SMBIOS diz Inspiron 5558; vm = hipervisor.
    bool probe(bool machine_ok, bool vm, bool has_ec) {
        state_ = State::OFF; allowed_ = false;
        if (vm) { why("maquina virtual: EC/SMBus nao existem"); return false; }
        if (!has_ec) { why("ACPI nao declara EC"); return false; }
        if (!machine_ok) { why("modelo diferente do Inspiron 5558: so leitura"); read_only_ = true; allowed_ = false; return false; }
        allowed_ = true; read_only_ = false; why("pronto (somente leitura ate ativar)");
        smbus_.init(ops_);                                    // falha aqui so desabilita o degrau BQ
        return true;
    }
    Snapshot read() {
        Snapshot s{};
        uint8_t a = 0, b = 0;
        s.ec_ok = acpiec::read_byte(ports_, 0x07, a) && acpiec::read_byte(ports_, 0x3B, b);
        if (s.ec_ok) { s.ec07 = a; s.ec3b = b; s.signature_blocked = (a & 0xE0) == 0xE0; s.signature_open = (a & 0xE0) == 0x20; }
        if (smbus_.ok) {
            uint16_t id = 0, o = 0, c = 0;
            if (smbus_.read_word(BQ_ADDR, REG_DEVICE_ID, id)) {
                s.bq_id = id;
                s.bq_ok = id == cfg_.bq_id && smbus_.read_word(BQ_ADDR, REG_CHARGE_OPTION, o) && smbus_.read_word(BQ_ADDR, REG_CHARGE_CURRENT, c);
                s.bq_opt = o; s.bq_cur = c;
            }
        }
        return s;
    }
    // Inicia a escada. Falha (sem escrever) se a assinatura/condicoes nao baterem.
    // P1-1: com hook SBS, exige telemetria viva antes de qualquer escrita — sem protocolo
    // EFI, enable() nao recusa por pct quando o SBS responde (regressao testada).
    bool enable(const Config& c, uint32_t now_ms) {
        cfg_ = c; if (cfg_.target_ma > MAX_CHARGE_MA) cfg_.target_ma = MAX_CHARGE_MA;
        if (!allowed_) { why("nao permitido nesta maquina"); return false; }
        if (sens_.sbs) { if (!refresh_sbs(now_ms, true)) { why("telemetria SBS (0x0B) sem resposta: carga recusada"); return false; } }
        if (!ac_now()) { why("adaptador nao conectado"); return false; }
        const int pct = pct_now();
        if (pct < 0) { why("bateria ausente ou percentual desconhecido"); return false; }
        if (pct >= cfg_.stop_pct) { why("bateria ja cheia"); return false; }
        // P1-7: trava o alvo no teto do carregador antes de escrever qualquer coisa.
        const uint32_t cap = charge_current_cap_ma(cfg_.adapter_w, sbs_mode() ? sbs_.voltage_mv : 0);
        if (cfg_.target_ma > cap) cfg_.target_ma = cap;
        Snapshot s = read();
        if (!s.ec_ok) { why("EC nao respondeu"); return false; }
        if (!s.signature_blocked && !s.signature_open) { why("assinatura do EC diferente da esperada (0x07): nada foi escrito"); return false; }
        saved_.ec07 = s.ec07; saved_.ec3b = s.ec3b; saved_.bq_opt = s.bq_opt; saved_.bq_cur = s.bq_cur; saved_.bq_valid = s.bq_ok;
        saved_.valid = true; wrote_ec_ = wrote_bq_ = false; reapplied_ = 0; write_fail_ = 0;
        prove_hits_ = 0; lost_since_ = 0; last_sbs_mv_ = sbs_mode() ? sbs_.voltage_mv : 0;
        state_ = State::EC_TRY; step_start_ = now_ms; last_apply_ = 0;
        if (!apply_ec()) { restore("falha ao escrever/conferir o EC"); return false; }
        why("degrau 1 (EC) aplicado; medindo corrente");
        return true;
    }
    // Chamado ~4x por segundo. Devolve true se mudou de estado.
    bool tick(uint32_t now_ms) {
        if (state_ == State::OFF || state_ == State::FAILED || state_ == State::OBSERVE) return false;
        // --- vigias: qualquer um restaura tudo ---
        if (sens_.sbs && !refresh_sbs(now_ms, false)) { restore("telemetria SBS perdida ha mais de 5 s"); return true; }
        if (!ac_now()) { restore("adaptador removido"); return true; }
        const int t = sens_.temp_c ? sens_.temp_c() : -1;
        if (t >= cfg_.temp_limit_c) { restore("temperatura alta"); return true; }
        const int pct = pct_now();
        if (pct >= cfg_.stop_pct) { restore("bateria cheia"); return true; }
        // P1-6: supervisao da bateria pelo SBS vivo (mesmas janelas do SafeChargeController).
        if (sbs_mode() && sbs_.valid) {
            if (sbs_.temp_decic >= 450) { restore("temperatura da bateria >= 45 C"); return true; }
            const uint32_t eff_max_mv = (sbs_.design_voltage_mv > 0 && sbs_.design_voltage_mv <= 12000u) ? 13050u : 17400u;
            if (sbs_.voltage_mv > eff_max_mv) { restore("sobretensao na bateria"); return true; }
            if (sbs_.status & 0xD000u) { restore("alarme critico SBS (0x16)"); return true; }
            if (last_sbs_mv_ > 0) {
                const uint32_t dv = sbs_.voltage_mv > last_sbs_mv_ ? sbs_.voltage_mv - last_sbs_mv_ : last_sbs_mv_ - sbs_.voltage_mv;
                if (dv > 600) { restore("variacao brusca de tensao (|dV| > 600 mV)"); return true; }
            }
            last_sbs_mv_ = sbs_.voltage_mv;
        }
        const int32_t ma = ma_now();
        const bool charging = ma >= cfg_.min_charge_ma;
        // P2-8: a prova de corrente exige 3 amostras CONSECUTIVAS >= minimo (debounce): um
        // pico isolado nao conta como "carregando". H-08: em HOLD, um unico pulso ainda zera
        // o relogio de perda de 60 s — limite documentado (ver cabecalho deste arquivo).
        if (charging) { if (prove_hits_ < 1000) ++prove_hits_; } else prove_hits_ = 0;
        const bool sustained = prove_hits_ >= 3;
        if (state_ == State::EC_TRY || state_ == State::BQ_TRY) {
            if (!reapply(now_ms)) { restore("erro de escrita/conferencia"); return true; }
            if (sustained) { state_ = State::HOLD; why("carregando"); return true; }
            if (now_ms - step_start_ >= cfg_.prove_ms) {
                if (state_ == State::EC_TRY) {
                    Snapshot s = read();
                    if (s.bq_ok && saved_.bq_valid) {
                        state_ = State::BQ_TRY; step_start_ = now_ms; prove_hits_ = 0;
                        if (!apply_bq()) { restore("falha ao escrever/conferir o BQ"); return true; }
                        why("degrau 2 (BQ24737) aplicado; medindo corrente"); return true;
                    }
                    restore("EC nao liberou a carga e o BQ nao foi reconhecido (so leitura)"); return true;
                }
                restore("nenhum degrau liberou a corrente de carga"); return true;
            }
            return false;
        }
        // HOLD: reaplica so o que o EC desfez; se a corrente sumir por muito tempo, volta a tentar
        if (!reapply(now_ms)) { restore("erro de escrita/conferencia"); return true; }
        if (!charging) { if (!lost_since_) lost_since_ = now_ms ? now_ms : 1; else if (now_ms - lost_since_ > 60000) { restore("corrente de carga sumiu por 60 s"); return true; } }
        else lost_since_ = 0;
        return false;
    }
    // Restaura EXATAMENTE os valores salvos (somente os bits/registradores permitidos).
    // P2-2: a restauracao do BQ e conferida por read-back (0x14 e 0x12), como a do EC ja
    // era pelo rmw_byte — uma escrita perdida na restauracao vira "RESTAURACAO PARCIAL".
    bool restore(const char* motivo) {
        bool ok = true;
        if (saved_.valid) {
            if (wrote_ec_) {
                ok &= acpiec::rmw_byte(ports_, 0x07, 0xE0, static_cast<uint8_t>(saved_.ec07 & 0xE0));
                ok &= acpiec::rmw_byte(ports_, 0x3B, 0x01, static_cast<uint8_t>(saved_.ec3b & 0x01));
            }
            if (wrote_bq_ && smbus_.ok) {
                ok &= smbus_.write_word(BQ_ADDR, REG_CHARGE_CURRENT, saved_.bq_cur);
                uint16_t rb = 0;
                ok &= smbus_.read_word(BQ_ADDR, REG_CHARGE_CURRENT, rb) && ((rb & 0x1FC0) == (saved_.bq_cur & 0x1FC0));
                uint16_t o = 0;
                if (smbus_.read_word(BQ_ADDR, REG_CHARGE_OPTION, o)) {
                    const uint16_t want = static_cast<uint16_t>((o & ~OPT_CHARGE_INHIBIT) | (saved_.bq_opt & OPT_CHARGE_INHIBIT));
                    ok &= smbus_.write_word(BQ_ADDR, REG_CHARGE_OPTION, want);
                    uint16_t rb2 = 0;
                    ok &= smbus_.read_word(BQ_ADDR, REG_CHARGE_OPTION, rb2) && ((rb2 & OPT_CHARGE_INHIBIT) == (want & OPT_CHARGE_INHIBIT));
                } else ok = false;
            }
        }
        wrote_ec_ = wrote_bq_ = false; saved_.valid = false; lost_since_ = 0;
        state_ = State::FAILED; why(motivo); if (!ok) why("RESTAURACAO PARCIAL: desplugue o adaptador e a bateria por 30 s");
        return ok;
    }
    void disable() { if (state_ == State::HOLD || state_ == State::EC_TRY || state_ == State::BQ_TRY) restore("desativado pelo usuario"); state_ = State::OFF; }
    State state() const { return state_; }
    const char* last() const { return why_; }
    int reapplied() const { return reapplied_; }
    const Config& config() const { return cfg_; }
    bool allowed() const { return allowed_; }
    const SmBus& smbus() const { return smbus_; }
    // P1-1/P1-6: observacao para testes e diagnostico (ultima telemetria SBS viva lida).
    const SbsLive& sbs_snapshot() const { return sbs_; }
    uint32_t prove_hits() const { return prove_hits_; }
    uint32_t effective_target_ma() const { return eff_target_ma(); }
private:
    Ops ops_{}; Sensors sens_{}; acpiec::Ports ports_{}; SmBus smbus_{}; Config cfg_{};
    struct Saved { bool valid = false, bq_valid = false; uint8_t ec07 = 0, ec3b = 0; uint16_t bq_opt = 0, bq_cur = 0; } saved_{};
    State state_ = State::OFF; bool allowed_ = false, read_only_ = true, wrote_ec_ = false, wrote_bq_ = false;
    uint32_t step_start_ = 0, last_apply_ = 0, lost_since_ = 0; int reapplied_ = 0, write_fail_ = 0; char why_[120] = "";
    SbsLive sbs_{}; uint32_t sbs_lost_since_ms_ = 0, prove_hits_ = 0; uint32_t last_sbs_mv_ = 0;
    bool sbs_mode() const { return sens_.sbs != nullptr; }
    // Le a telemetria SBS viva (hook). Com require_fresh=true (enable), a leitura tem de
    // responder agora; no tick, tolera ate 5 s de dados obsoletos antes de abortar.
    bool refresh_sbs(uint32_t now_ms, bool require_fresh) {
        if (!sens_.sbs) return true;
        SbsLive t{};
        if (sens_.sbs(t) && t.valid) { sbs_ = t; sbs_lost_since_ms_ = 0; return true; }
        if (!sbs_lost_since_ms_) sbs_lost_since_ms_ = now_ms ? now_ms : 1;
        if (require_fresh) return false;
        return now_ms - sbs_lost_since_ms_ < 5000;
    }
    bool ac_now() const {
        if (sens_.sbs) return sbs_.valid && sbs_.ac_present;
        return sens_.ac_present && sens_.ac_present();
    }
    int pct_now() const {
        if (sens_.sbs) return sbs_.valid ? sbs_.soc_pct : -1;
        return sens_.battery_pct ? sens_.battery_pct() : -1;
    }
    int32_t ma_now() const {
        if (sens_.sbs) return sbs_.valid ? sbs_.current_ma : 0;
        return sens_.charge_ma ? sens_.charge_ma() : 0;
    }
    // P1-6/P1-7: alvo efetivo = pedido, travado no teto do carregador, com rampa suave
    // (512 mA) enquanto o SoC esta abaixo de 5% (celula em descarga profunda).
    uint32_t eff_target_ma() const {
        uint32_t t = cfg_.target_ma;
        const uint32_t cap = charge_current_cap_ma(cfg_.adapter_w, sbs_mode() ? sbs_.voltage_mv : 0);
        if (t > cap) t = cap;
        if (sbs_mode() && sbs_.valid && sbs_.soc_pct >= 0 && sbs_.soc_pct < 5 && t > 512) t = 512;
        return t;
    }
    void why(const char* s) { size_t i = 0; for (; s[i] && i + 1 < sizeof why_; ++i) why_[i] = s[i]; why_[i] = 0; }
    uint8_t cur07() { uint8_t v = 0; acpiec::read_byte(ports_, 0x07, v); return v; }
    uint8_t cur3b() { uint8_t v = 0; acpiec::read_byte(ports_, 0x3B, v); return v; }
    bool rmw_ec(uint8_t addr, uint8_t mask, uint8_t val) {          // LISTA DE PERMISSAO (acpi_ec.hpp)
        return acpiec::rmw_byte(ports_, addr, mask, val);
    }
    bool apply_ec() { const bool a = rmw_ec(0x07, 0xE0, 0x20), b = rmw_ec(0x3B, 0x01, 0x00); wrote_ec_ = true; return a && b; }
    bool apply_bq() {
        if (!smbus_.ok) return false;
        uint16_t o = 0; if (!smbus_.read_word(BQ_ADDR, REG_CHARGE_OPTION, o)) return false;
        wrote_bq_ = true;
        const uint16_t no = static_cast<uint16_t>(o & ~OPT_CHARGE_INHIBIT);
        if (no != o) { if (!smbus_.write_word(BQ_ADDR, REG_CHARGE_OPTION, no)) return false; uint16_t r = 0; if (!smbus_.read_word(BQ_ADDR, REG_CHARGE_OPTION, r) || (r & OPT_CHARGE_INHIBIT)) return false; }
        const uint16_t want = encode_ma(eff_target_ma());
        if (!smbus_.write_word(BQ_ADDR, REG_CHARGE_CURRENT, want)) return false;
        uint16_t r = 0; return smbus_.read_word(BQ_ADDR, REG_CHARGE_CURRENT, r) && (r & 0x1FC0) == want;
    }
    // Reaplica so o que o EC desfez (leitura barata antes; escrita so se divergiu). Falhas repetidas abortam.
    // P2-1: um reapply() bem-sucedido zera write_fail_ — falhas transitorias espacadas ao longo
    // da sessao nao somam ate 5 e nao abortam a carga; so 5 falhas CONSECUTIVAS abortam.
    bool reapply(uint32_t) {
        uint8_t a = 0, b = 0;
        if (!acpiec::read_byte(ports_, 0x07, a) || !acpiec::read_byte(ports_, 0x3B, b)) return ++write_fail_ < 5;
        if ((a & 0xE0) != 0x20 || (b & 1)) { ++reapplied_; if (!apply_ec()) return ++write_fail_ < 5; }
        if (state_ == State::BQ_TRY || (state_ == State::HOLD && wrote_bq_)) {
            uint16_t o = 0, c = 0;
            if (smbus_.read_word(BQ_ADDR, REG_CHARGE_OPTION, o) && smbus_.read_word(BQ_ADDR, REG_CHARGE_CURRENT, c)) {
                if ((o & OPT_CHARGE_INHIBIT) || (c & 0x1FC0) != encode_ma(eff_target_ma())) { ++reapplied_; if (!apply_bq()) return ++write_fail_ < 5; }
            }
        }
        write_fail_ = 0;
        return true;
    }
};

inline Manager& manager() { static Manager m; return m; }

} // namespace ecchg
