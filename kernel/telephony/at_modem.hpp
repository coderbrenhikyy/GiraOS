#pragma once
// Driver de modem celular por comandos AT (3GPP TS 27.007 / 27.005) — v2.6.
// Funciona com qualquer modem padrao (Quectel EC25/EG25/RM500Q, SIMCom
// SIM7600/SIM8200, Fibocom, Sierra, u-blox): todos falam o mesmo conjunto
// basico. Maquina de estados NAO bloqueante: poll(now_ms) le o transporte,
// separa linhas, trata respostas e eventos nao solicitados (RING, +CLIP,
// +CMT, +CMTI, +CREG/+CEREG/+C5GREG, +CUSD, NO CARRIER).
//
// Tecnologia de acesso (AcT, 27.007 sec. 7.3):
//   0 GSM, 1 GSM compacto, 3 EGPRS               -> 2G
//   2 UTRAN, 4 HSDPA, 5 HSUPA, 6 HSPA            -> 3G
//   7 E-UTRAN, 8 EC-GSM-IoT, 9 E-UTRAN NB-S1, 10 E-UTRA/5GCN -> 4G
//   11 NR/5GCN, 12 NG-RAN, 13 E-UTRA-NR dual     -> 5G
// Sinal: +CSQ rssi n -> -113 + 2n dBm (99 = desconhecido);
//        +CESQ rsrp n -> n - 141 dBm (LTE), ss_rsrp n -> n - 157 dBm (NR, 27.007 R15).
#include "../../include/types.hpp"
#include "sms_pdu.hpp"
#include "operators_br.hpp"

namespace modem {

class Transport {
public:
    virtual size_t read(uint8_t* out, size_t cap) { (void)out; (void)cap; return 0; }
    virtual bool write(const uint8_t* data, size_t n) { (void)data; (void)n; return false; }
protected:
    ~Transport() = default;   // sem destrutor virtual: o kernel nao tem operator delete
};

enum class Reg : uint8_t { NENHUM, CASA, BUSCANDO, NEGADO, DESCONHECIDO, ROAMING };
enum class Call : uint8_t { LIVRE, DISCANDO, CHAMANDO, ATIVA, EM_ESPERA, RECEBENDO, ENCERRADA };

inline int act_to_gen(int act) {
    if (act == 0 || act == 1 || act == 3) return 2;
    if (act == 2 || (act >= 4 && act <= 6)) return 3;
    if (act >= 7 && act <= 10) return 4;
    if (act >= 11 && act <= 13) return 5;
    return 0;
}
inline int csq_to_dbm(int n) { return (n < 0 || n > 31) ? 0 : -113 + 2 * n; }
// Barras (0..4) a partir de dBm, com limiares diferentes por geracao: em LTE/NR
// medimos RSRP (escala ~20 dB mais baixa que RSSI).
inline int bars(int dbm, int gen) {
    if (dbm == 0) return 0;
    if (gen >= 4) return dbm >= -85 ? 4 : dbm >= -95 ? 3 : dbm >= -105 ? 2 : dbm >= -115 ? 1 : 0;
    return dbm >= -73 ? 4 : dbm >= -83 ? 3 : dbm >= -93 ? 2 : dbm >= -105 ? 1 : 0;
}

struct Status {
    bool present = false, sim_ready = false, pin_needed = false, puk_needed = false;
    char imsi[20]{}, imei[20]{}, iccid[24]{}, rede[32]{}, numero[24]{};
    const operadoras::Operadora* op = nullptr;
    Reg reg = Reg::NENHUM;
    int gen = 0;               // 2/3/4/5; 0 = sem servico
    int dbm = 0;
    int barras = 0;
    Call call = Call::LIVRE;
    char call_num[32]{};
    uint64_t call_start_ms = 0;
    bool data_up = false;
    uint32_t sms_rx = 0, sms_tx = 0, sms_fail = 0;
    char ultimo_erro[48]{};
};

struct Events {
    void* ctx = nullptr;
    void (*sms)(void* ctx, const char* from, const char* text, const sms::Deliver& meta) = nullptr;
    void (*ussd)(void* ctx, const char* text) = nullptr;
    void (*call)(void* ctx, Call st, const char* num) = nullptr;
    void (*sms_sent)(void* ctx, uint32_t id, bool ok) = nullptr;
    void (*data)(void* ctx, bool connected) = nullptr;
};

// ---------------------------------------------------------------- utilitarios
inline int parse_int(const char*& p) {
    while (*p == ' ') ++p;
    bool neg = *p == '-';
    if (neg) ++p;
    int v = 0; bool any = false;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); ++p; any = true; }
    return any ? (neg ? -v : v) : -1;
}
// Le o campo n (0-based) de "a,b,"c",d" — aspas removidas.
inline bool field(const char* s, int n, char* out, size_t cap) {
    int i = 0; bool q = false; size_t o = 0;
    for (const char* p = s; ; ++p) {
        if (!*p || (*p == ',' && !q)) {
            if (i == n) { out[o] = 0; return true; }
            if (!*p) break;
            ++i; o = 0; continue;
        }
        if (*p == '"') { q = !q; continue; }
        if (!q && o == 0 && *p == ' ') continue;          // espaco apos "+XXX:" ou ","
        if (i == n && o + 1 < cap) out[o++] = *p;
    }
    if (cap) out[0] = 0;
    return false;
}
inline int field_int(const char* s, int n, int def = -1) {
    char b[24];
    if (!field(s, n, b, sizeof(b)) || !b[0]) return def;
    const char* p = b;
    int v = parse_int(p);
    return v;
}

class Modem {
public:
    static constexpr int QN = 24;

    void attach(Transport* t, const Events& ev = {}) { t_ = t; ev_ = ev; }
    const Status& status() const { return st_; }
    Status& status_mut() { return st_; }
    bool idle() const { return qn_ == 0 && !busy_; }
    bool in_data_mode() const { return data_mode_; }
    const char* ddd() const { return ddd_; }
    void set_ddd(const char* d) { kstd::strcpy_safe(ddd_, d, sizeof(ddd_)); }
    void set_pin(const char* pin) { kstd::strcpy_safe(pin_, pin, sizeof(pin_)); }
    uint32_t commands_sent() const { return sent_; }
    const char* last_ussd() const { return ussd_; }

    // Sequencia de inicializacao. Cada passo tolera ERROR (modem sem 5G
    // responde ERROR a +C5GREG e seguimos).
    void start(uint64_t now_ms) {
        now_ = now_ms;
        st_ = Status{};
        qn_ = 0; qh_ = 0; busy_ = false;
        push("ATE0", K_INIT);
        push("AT+CMEE=2", K_INIT);
        push("AT+CGSN", K_CGSN);
        push("AT+CPIN?", K_CPIN);
        last_poll_ = now_ms;
    }

    // Chamada de voz (ATD<n>; — o ";" indica voz). Normaliza para E.164.
    bool dial(const char* number) {
        if (st_.call != Call::LIVRE && st_.call != Call::ENCERRADA) return false;
        char e[32];
        bool literal = operadoras::emergencia(number) || kstd::contains(number, "*") || kstd::contains(number, "#");
        if (!literal) {
            if (!operadoras::normaliza_e164(number, ddd_, e, sizeof(e))) kstd::strcpy_safe(e, number, sizeof(e));
        } else kstd::strcpy_safe(e, number, sizeof(e));
        char cmd[48] = "ATD";
        kstd::strcat_safe(cmd, e, sizeof(cmd));
        kstd::strcat_safe(cmd, ";", sizeof(cmd));
        kstd::strcpy_safe(st_.call_num, e, sizeof(st_.call_num));
        set_call(Call::DISCANDO);
        return push(cmd, K_DIAL);
    }
    bool answer() { if (st_.call != Call::RECEBENDO) return false; return push("ATA", K_ANSWER); }
    bool hangup() { if (st_.call == Call::LIVRE) return false; return push("AT+CHUP", K_HANGUP); }
    // DTMF durante a chamada (menus de operadora, banco...)
    bool dtmf(char c) { char cmd[16] = "AT+VTS="; cmd[7] = c; cmd[8] = 0; return push(cmd, K_PLAIN); }

    // SMS: divide em partes (concatenado) e enfileira AT+CMGS para cada uma.
    // Retorna o id do envio (0 = falha).
    uint32_t send_sms(const char* dest, const char* text) {
        char e[32];
        if (!operadoras::normaliza_e164(dest, ddd_, e, sizeof(e))) kstd::strcpy_safe(e, dest, sizeof(e));
        static sms::Submit parts[8];
        uint32_t n = sms::build_submit(e, text, ++ref_, parts, 8, mr_);
        if (!n || qn_ + static_cast<int>(n) > QN) { ++st_.sms_fail; return 0; }
        mr_ = static_cast<uint8_t>(mr_ + n);
        uint32_t id = ++sms_id_;
        for (uint32_t i = 0; i < n; ++i) {
            char cmd[24] = "AT+CMGS=";
            char num[12]; kstd::u64_to_str(parts[i].tpdu_len, num);
            kstd::strcat_safe(cmd, num, sizeof(cmd));
            Cmd* c = push_cmd(cmd, K_CMGS);
            if (!c) return 0;
            kstd::strcpy_safe(c->payload, parts[i].pdu_hex, sizeof(c->payload));
            c->id = id;
            c->last_part = i + 1 == n;
        }
        return id;
    }

    // USSD (*222# saldo, recarga etc.). DCS 15 = GSM7 padrao.
    bool ussd(const char* code) {
        char cmd[64] = "AT+CUSD=1,\"";
        kstd::strcat_safe(cmd, code, sizeof(cmd));
        kstd::strcat_safe(cmd, "\",15", sizeof(cmd));
        ussd_[0] = 0;
        return push(cmd, K_PLAIN);
    }

    // Dados moveis: define o contexto PDP com o APN da operadora e disca *99#.
    // Apos CONNECT o fluxo do transporte passa a ser PPP (net/ppp.hpp).
    bool start_data(const char* apn_override = nullptr) {
        const char* apn = apn_override ? apn_override : (st_.op ? st_.op->apn : "");
        char cmd[96] = "AT+CGDCONT=1,\"IPV4V6\",\"";
        kstd::strcat_safe(cmd, apn, sizeof(cmd));
        kstd::strcat_safe(cmd, "\"", sizeof(cmd));
        if (!push(cmd, K_PLAIN)) return false;
        return push("ATD*99***1#", K_DATA);
    }
    // Chamado pelo PPP quando o enlace termina (LCP Terminate / NO CARRIER).
    void data_ended() { data_mode_ = false; st_.data_up = false; if (ev_.data) ev_.data(ev_.ctx, false); }

    void poll(uint64_t now_ms) {
        now_ = now_ms;
        if (!t_) return;
        if (data_mode_) return;                 // o PPP e dono do transporte
        uint8_t buf[256];
        for (int guard = 0; guard < 16; ++guard) {
            size_t n = t_->read(buf, sizeof(buf));
            if (!n) break;
            for (size_t i = 0; i < n; ++i) feed(static_cast<char>(buf[i]));
            if (data_mode_) return;
        }
        // tempo limite do comando em curso
        if (busy_ && now_ms - cur_.sent_ms > cur_.timeout_ms) {
            kstd::strcpy_safe(st_.ultimo_erro, "tempo esgotado: ", sizeof(st_.ultimo_erro));
            kstd::strcat_safe(st_.ultimo_erro, cur_.text, sizeof(st_.ultimo_erro));
            if (!st_.present && cur_.kind == K_INIT) { qn_ = 0; }   // nenhum modem respondeu
            finish(false);
        }
        if (!busy_ && qn_) issue();
        // monitoramento periodico: 10 s em repouso, 1 s durante chamada
        uint64_t every = (st_.call != Call::LIVRE && st_.call != Call::ENCERRADA) ? 1000 : 10000;
        if (st_.sim_ready && !busy_ && qn_ == 0 && now_ms - last_poll_ >= every) {
            last_poll_ = now_ms;
            if (st_.call != Call::LIVRE && st_.call != Call::ENCERRADA) push("AT+CLCC", K_CLCC);
            else { push("AT+CSQ", K_CSQ); push("AT+CESQ", K_CESQ); push("AT+COPS?", K_COPS); }
        }
    }

private:
    enum Kind : uint8_t { K_PLAIN, K_INIT, K_CGSN, K_CPIN, K_CIMI, K_CCID, K_CNUM, K_CSQ, K_CESQ, K_COPS, K_REG,
                          K_DIAL, K_ANSWER, K_HANGUP, K_CLCC, K_CMGS, K_CMGR, K_DATA };
    struct Cmd {
        char text[96]{};
        char payload[2 * 176 + 2]{};
        Kind kind = K_PLAIN;
        uint32_t id = 0;
        bool last_part = false;
        uint64_t sent_ms = 0, timeout_ms = 3000;
        bool prompted = false;
        int index = -1;
    };

    Cmd* push_cmd(const char* text, Kind k) {
        if (qn_ >= QN) return nullptr;
        Cmd& c = q_[(qh_ + qn_) % QN];
        c = Cmd{};
        kstd::strcpy_safe(c.text, text, sizeof(c.text));
        c.kind = k;
        c.timeout_ms = (k == K_CMGS) ? 30000 : (k == K_COPS) ? 8000 : (k == K_DIAL || k == K_DATA) ? 20000 : 3000;
        ++qn_;
        return &c;
    }
    bool push(const char* text, Kind k) { return push_cmd(text, k) != nullptr; }

    void issue() {
        cur_ = q_[qh_];
        qh_ = (qh_ + 1) % QN; --qn_;
        busy_ = true;
        cur_.sent_ms = now_;
        pending_pdu_ = false;
        write_str(cur_.text);
        write_str("\r");
        ++sent_;
    }
    void write_str(const char* s) { t_->write(reinterpret_cast<const uint8_t*>(s), kstd::strlen(s)); }

    void feed(char c) {
        if (c == '\n') return;
        if (c == '\r') { line_[ln_] = 0; if (ln_) on_line(line_); ln_ = 0; return; }
        if (ln_ + 1 < sizeof(line_)) line_[ln_++] = c;
        // prompt do CMGS: "> " sem fim de linha
        if (busy_ && cur_.kind == K_CMGS && !cur_.prompted && ln_ >= 1 && line_[0] == '>') {
            cur_.prompted = true; ln_ = 0;
            write_str(cur_.payload);
            uint8_t z = 0x1A;
            t_->write(&z, 1);
        }
    }

    void on_line(const char* l) {
        // linha seguinte a +CMT:/+CMGR: e o PDU em hexadecimal
        if (pending_pdu_) {
            pending_pdu_ = false;
            sms::Deliver d;
            if (sms::parse_deliver(l, d) && !d.status_report) {
                static char full[sms::Reassembler::MAXP * 700];
                if (reasm_.add(d, full, sizeof(full), now_ / 1000)) {
                    ++st_.sms_rx;
                    if (ev_.sms) ev_.sms(ev_.ctx, d.from, full, d);
                }
            }
            return;
        }
        if (kstd::streq(l, "OK")) { if (busy_) finish(true); return; }
        if (kstd::streq(l, "ERROR") || kstd::starts_with(l, "+CME ERROR") || kstd::starts_with(l, "+CMS ERROR")) {
            kstd::strcpy_safe(st_.ultimo_erro, l, sizeof(st_.ultimo_erro));
            if (busy_) finish(false);
            return;
        }
        if (kstd::streq(l, "CONNECT") || kstd::starts_with(l, "CONNECT ")) {
            if (busy_ && cur_.kind == K_DATA) {
                busy_ = false; data_mode_ = true; st_.data_up = true;
                if (ev_.data) ev_.data(ev_.ctx, true);
            }
            return;
        }
        if (kstd::streq(l, "NO CARRIER") || kstd::streq(l, "BUSY") || kstd::streq(l, "NO ANSWER") || kstd::streq(l, "NO DIALTONE")) {
            if (st_.call != Call::LIVRE) set_call(Call::ENCERRADA);
            if (busy_ && (cur_.kind == K_DIAL || cur_.kind == K_DATA || cur_.kind == K_ANSWER)) finish(false);
            return;
        }
        if (kstd::streq(l, "RING") || kstd::starts_with(l, "+CRING")) {
            if (st_.call == Call::LIVRE || st_.call == Call::ENCERRADA) { st_.call_num[0] = 0; set_call(Call::RECEBENDO); }
            return;
        }
        if (kstd::starts_with(l, "+CLIP:")) {
            field(l + 6, 0, st_.call_num, sizeof(st_.call_num));
            if (st_.call == Call::RECEBENDO && ev_.call) ev_.call(ev_.ctx, st_.call, st_.call_num);
            return;
        }
        if (kstd::starts_with(l, "+CMT:")) { pending_pdu_ = true; return; }
        if (kstd::starts_with(l, "+CMTI:")) {
            int idx = field_int(l + 6, 1);
            if (idx >= 0) {
                char cmd[24] = "AT+CMGR="; char n[8]; kstd::u64_to_str(static_cast<uint64_t>(idx), n);
                kstd::strcat_safe(cmd, n, sizeof(cmd));
                Cmd* c = push_cmd(cmd, K_CMGR);
                if (c) c->index = idx;
            }
            return;
        }
        if (kstd::starts_with(l, "+CUSD:")) {
            char txt[160];
            field(l + 6, 1, txt, sizeof(txt));
            kstd::strcpy_safe(ussd_, txt, sizeof(ussd_));
            if (ev_.ussd) ev_.ussd(ev_.ctx, txt);
            return;
        }
        if (kstd::starts_with(l, "+CREG:") || kstd::starts_with(l, "+CEREG:") || kstd::starts_with(l, "+C5GREG:") || kstd::starts_with(l, "+CGREG:")) {
            on_reg(l);
            return;
        }
        if (!busy_) return;
        // respostas intermediarias do comando em curso
        switch (cur_.kind) {
        case K_CGSN: if (l[0] >= '0' && l[0] <= '9') kstd::strcpy_safe(st_.imei, l, sizeof(st_.imei)); st_.present = true; break;
        case K_CIMI: if (l[0] >= '0' && l[0] <= '9') { kstd::strcpy_safe(st_.imsi, l, sizeof(st_.imsi)); st_.op = operadoras::por_imsi(st_.imsi); } break;
        case K_CCID: if (kstd::starts_with(l, "+CCID:") || kstd::starts_with(l, "+ICCID:") || kstd::starts_with(l, "+QCCID:")) { const char* p = l; while (*p && *p != ':') ++p; if (*p) ++p; while (*p == ' ') ++p; kstd::strcpy_safe(st_.iccid, p, sizeof(st_.iccid)); } break;
        case K_CNUM: if (kstd::starts_with(l, "+CNUM:")) field(l + 6, 1, st_.numero, sizeof(st_.numero)); break;
        case K_CPIN:
            if (kstd::starts_with(l, "+CPIN:")) {
                st_.present = true;
                st_.sim_ready = kstd::contains(l, "READY");
                st_.pin_needed = kstd::contains(l, "SIM PIN");
                st_.puk_needed = kstd::contains(l, "SIM PUK");
            }
            break;
        case K_CSQ: if (kstd::starts_with(l, "+CSQ:")) { int r = field_int(l + 5, 0); if (r >= 0 && r <= 31 && st_.gen < 4) st_.dbm = csq_to_dbm(r); else if (r >= 0 && r <= 31 && st_.dbm == 0) st_.dbm = csq_to_dbm(r); st_.barras = bars(st_.dbm, st_.gen); } break;
        case K_CESQ:
            if (kstd::starts_with(l, "+CESQ:")) {
                int rsrp = field_int(l + 6, 5);
                int ss = field_int(l + 6, 7);          // ss_rsrp (NR), campo 8 do R15 (indice 7)
                if (st_.gen == 5 && ss >= 0 && ss != 255) st_.dbm = ss - 157;
                else if (st_.gen >= 4 && rsrp >= 0 && rsrp != 255) st_.dbm = rsrp - 141;
                st_.barras = bars(st_.dbm, st_.gen);
            }
            break;
        case K_COPS:
            if (kstd::starts_with(l, "+COPS:")) {
                char name[32];
                if (field(l + 6, 2, name, sizeof(name)) && name[0]) {
                    // formato numerico (2) => traduz pela tabela
                    if (name[0] >= '0' && name[0] <= '9' && kstd::strlen(name) >= 5) {
                        const operadoras::Operadora* o = operadoras::por_imsi(name);
                        kstd::strcpy_safe(st_.rede, o ? o->nome : name, sizeof(st_.rede));
                    } else kstd::strcpy_safe(st_.rede, name, sizeof(st_.rede));
                }
                int act = field_int(l + 6, 3);
                if (act >= 0 && !st_.gen) st_.gen = act_to_gen(act);
                st_.barras = bars(st_.dbm, st_.gen);
            }
            break;
        case K_CLCC:
            if (kstd::starts_with(l, "+CLCC:")) {
                clcc_seen_ = true;
                int stat = field_int(l + 6, 2);
                Call c = stat == 0 ? Call::ATIVA : stat == 1 ? Call::EM_ESPERA : stat == 2 ? Call::DISCANDO : stat == 3 ? Call::CHAMANDO : (stat == 4 || stat == 5) ? Call::RECEBENDO : st_.call;
                char num[32]; field(l + 6, 5, num, sizeof(num));
                if (num[0]) kstd::strcpy_safe(st_.call_num, num, sizeof(st_.call_num));
                set_call(c);
            }
            break;
        case K_CMGS: break;
        case K_CMGR: if (kstd::starts_with(l, "+CMGR:")) { pending_pdu_ = true; } break;
        default: break;
        }
    }

    // Tres dominios independentes: CS (+CREG/+CGREG, 2G/3G), EPS (+CEREG, 4G)
    // e 5GS (+C5GREG). A geracao exibida e a maior entre os dominios registrados.
    void on_reg(const char* l) {
        const char* p = l; while (*p && *p != ':') ++p;
        if (*p) ++p;
        bool query = busy_ && cur_.kind == K_REG;   // consulta: "n,stat,..."; URC: "stat,..."
        int base = query ? 1 : 0;
        int stat = field_int(p, base);
        int act = field_int(p, base + 3);
        int dom = kstd::starts_with(l, "+C5GREG") ? 2 : kstd::starts_with(l, "+CEREG") ? 1 : 0;
        bool ok = stat == 1 || stat == 5;
        int g = 0;
        if (ok) g = act >= 0 ? act_to_gen(act) : (dom == 2 ? 5 : dom == 1 ? 4 : 2);
        dom_gen_[dom] = g;
        dom_stat_[dom] = static_cast<int8_t>(stat);
        int best = 0, bstat = -1;
        for (int i = 0; i < 3; ++i) {
            if (dom_gen_[i] > best) { best = dom_gen_[i]; bstat = dom_stat_[i]; }
        }
        if (best) {
            st_.gen = best;
            st_.reg = bstat == 5 ? Reg::ROAMING : Reg::CASA;
        } else {
            st_.gen = 0;
            int s2 = -1;
            for (int i = 0; i < 3; ++i) if (dom_stat_[i] > s2) s2 = dom_stat_[i];
            st_.reg = s2 == 2 ? Reg::BUSCANDO : s2 == 3 ? Reg::NEGADO : s2 == 4 ? Reg::DESCONHECIDO : Reg::NENHUM;
        }
        st_.barras = bars(st_.dbm, st_.gen);
    }

    void set_call(Call c) {
        if (c == st_.call) return;
        if (c == Call::ATIVA) st_.call_start_ms = now_;
        st_.call = c;
        if (ev_.call) ev_.call(ev_.ctx, c, st_.call_num);
        if (c == Call::ENCERRADA) st_.call = Call::LIVRE;
    }

    void finish(bool ok) {
        busy_ = false;
        Kind k = cur_.kind;
        switch (k) {
        case K_INIT: if (ok) st_.present = true; break;
        case K_CPIN:
            if (st_.sim_ready) {
                push("AT+CIMI", K_CIMI);
                push("AT+CCID", K_CCID);
                push("AT+CNUM", K_CNUM);
                push("AT+CMGF=0", K_PLAIN);               // SMS em modo PDU
                push("AT+CNMI=2,2,0,0,0", K_PLAIN);       // entrega direta (+CMT)
                push("AT+CLIP=1", K_PLAIN);               // identificador de chamadas
                push("AT+CREG=2", K_PLAIN);
                push("AT+CEREG=2", K_PLAIN);
                push("AT+C5GREG=2", K_PLAIN);             // modem sem 5G responde ERROR: ok
                push("AT+COPS=3,0", K_PLAIN);             // nome alfanumerico longo
                push("AT+COPS?", K_COPS);
                push("AT+CEREG?", K_REG);
                push("AT+C5GREG?", K_REG);
                push("AT+CSQ", K_CSQ);
                push("AT+CESQ", K_CESQ);
            } else if (st_.pin_needed && pin_[0]) {
                char cmd[32] = "AT+CPIN=\""; kstd::strcat_safe(cmd, pin_, sizeof(cmd)); kstd::strcat_safe(cmd, "\"", sizeof(cmd));
                pin_[0] = 0;                               // uma tentativa so: nao queima o PUK
                push(cmd, K_PLAIN);
                push("AT+CPIN?", K_CPIN);
            }
            break;
        case K_DIAL: if (!ok) set_call(Call::ENCERRADA); else if (st_.call == Call::DISCANDO) set_call(Call::CHAMANDO); break;
        case K_ANSWER: if (ok) set_call(Call::ATIVA); break;
        case K_HANGUP: set_call(Call::ENCERRADA); break;
        case K_CLCC: if (ok && !clcc_seen_ && st_.call != Call::LIVRE) set_call(Call::ENCERRADA); clcc_seen_ = false; break;
        case K_CMGS:
            if (ok) { if (cur_.last_part) { ++st_.sms_tx; if (ev_.sms_sent) ev_.sms_sent(ev_.ctx, cur_.id, true); } }
            else {
                ++st_.sms_fail;
                // descarta as partes restantes do mesmo envio
                while (qn_ && q_[qh_].kind == K_CMGS && q_[qh_].id == cur_.id) { qh_ = (qh_ + 1) % QN; --qn_; }
                if (ev_.sms_sent) ev_.sms_sent(ev_.ctx, cur_.id, false);
            }
            break;
        case K_CMGR:
            if (cur_.index >= 0) {
                char cmd[24] = "AT+CMGD="; char n[8]; kstd::u64_to_str(static_cast<uint64_t>(cur_.index), n);
                kstd::strcat_safe(cmd, n, sizeof(cmd));
                push(cmd, K_PLAIN);
            }
            break;
        case K_DATA: if (!ok) st_.data_up = false; break;
        default: break;
        }
    }

    Transport* t_ = nullptr;
    Events ev_{};
    Status st_{};
    Cmd q_[QN]{};
    int qh_ = 0, qn_ = 0;
    Cmd cur_{};
    bool busy_ = false;
    char line_[512]{};
    size_t ln_ = 0;
    bool pending_pdu_ = false, clcc_seen_ = false;
    bool data_mode_ = false;
    uint64_t now_ = 0, last_poll_ = 0;
    uint8_t ref_ = 0, mr_ = 0;
    uint32_t sms_id_ = 0, sent_ = 0;
    char ddd_[4] = "21";
    char pin_[12]{};
    char ussd_[160]{};
    int dom_gen_[3]{};
    int8_t dom_stat_[3]{-1, -1, -1};
    sms::Reassembler reasm_{};
};

} // namespace modem
