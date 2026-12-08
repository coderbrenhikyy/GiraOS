#pragma once
// v2.6 — telefonia (SMS PDU, operadoras BR, modem AT), PPP (dados moveis)
// e roteador NAPT do hotspot. Tudo ponta a ponta com pares simulados:
//   * modem falso que fala AT como um Quectel/SIMCom;
//   * dois enlaces PPP (cliente x servidor) ligados por um "fio" serial;
//   * pilha "internet" <-> pilha do aparelho (uplink) <-> roteador <-> cliente DHCP.
#include "../kernel/telephony/sms_pdu.hpp"
#include "../kernel/telephony/operators_br.hpp"
#include "../kernel/telephony/at_modem.hpp"
#include "../kernel/crypto/md5.hpp"
#include "../net/ppp.hpp"
#include "../net/router.hpp"

namespace teltest {

// ------------------------------------------------------------------ fio serial
struct Fifo {
    uint8_t b[65536]; size_t h = 0, n = 0;
    void put(const uint8_t* d, size_t k) { for (size_t i = 0; i < k && n < sizeof(b); ++i) { b[(h + n) % sizeof(b)] = d[i]; ++n; } }
    size_t get(uint8_t* o, size_t cap) { size_t k = 0; while (k < cap && n) { o[k++] = b[h]; h = (h + 1) % sizeof(b); --n; } return k; }
};
struct End : modem::Transport {
    Fifo* rx = nullptr; Fifo* tx = nullptr;
    uint32_t corrupt_every = 0, count = 0;
    size_t read(uint8_t* o, size_t cap) override { return rx->get(o, cap); }
    bool write(const uint8_t* d, size_t k) override {
        if (!corrupt_every) { tx->put(d, k); return true; }
        for (size_t i = 0; i < k; ++i) { uint8_t c = d[i]; if (++count % corrupt_every == 0 && c != 0x7E) c ^= 0x10; tx->put(&c, 1); }
        return true;
    }
};

// ------------------------------------------------------------------ modem falso
struct FakeModem : modem::Transport {
    char out[8192]; size_t on = 0, oh = 0;
    char line[600]; size_t ln = 0;
    bool pdu_mode = false;
    char last_pdu[400]{};
    char last_cmd[128]{};
    int cmgs_len = 0, cmgs_count = 0, mr = 0;
    bool has5g = true, pin = false;
    bool dialing = false;
    char dialed[40]{};
    void say(const char* s) { size_t k = kstd::strlen(s); for (size_t i = 0; i < k && on < sizeof(out); ++i) out[on++] = s[i]; }
    size_t read(uint8_t* o, size_t cap) override { size_t k = 0; while (k < cap && oh < on) o[k++] = static_cast<uint8_t>(out[oh++]); if (oh == on) oh = on = 0; return k; }
    bool write(const uint8_t* d, size_t k) override {
        for (size_t i = 0; i < k; ++i) {
            char c = static_cast<char>(d[i]);
            if (pdu_mode) {
                if (c == 0x1A) { line[ln] = 0; kstd::strcpy_safe(last_pdu, line, sizeof(last_pdu)); ln = 0; pdu_mode = false; ++cmgs_count; char r[40] = "\r\n+CMGS: "; char nb[8]; kstd::u64_to_str(static_cast<uint64_t>(++mr), nb); kstd::strcat_safe(r, nb, sizeof(r)); kstd::strcat_safe(r, "\r\n\r\nOK\r\n", sizeof(r)); say(r); }
                else if (ln + 1 < sizeof(line)) line[ln++] = c;
                continue;
            }
            if (c == '\r') { line[ln] = 0; cmd(line); ln = 0; }
            else if (c != '\n' && ln + 1 < sizeof(line)) line[ln++] = c;
        }
        return true;
    }
    void cmd(const char* l) {
        kstd::strcpy_safe(last_cmd, l, sizeof(last_cmd));
        if (kstd::streq(l, "AT+CGSN")) { say("\r\n861234567890123\r\n\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+CPIN?")) { say(pin ? "\r\n+CPIN: SIM PIN\r\n\r\nOK\r\n" : "\r\n+CPIN: READY\r\n\r\nOK\r\n"); return; }
        if (kstd::starts_with(l, "AT+CPIN=\"")) { if (kstd::contains(l, "1234")) { pin = false; say("\r\nOK\r\n"); } else say("\r\n+CME ERROR: incorrect password\r\n"); return; }
        if (kstd::streq(l, "AT+CIMI")) { say("\r\n724069876543210\r\n\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+CCID")) { say("\r\n+CCID: 89551012345678901234\r\n\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+CNUM")) { say("\r\n+CNUM: \"\",\"+5521987654321\",145\r\n\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+COPS?")) { say("\r\n+COPS: 0,0,\"VIVO\",13\r\n\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+CEREG?")) { say("\r\n+CEREG: 2,1,\"1A2B\",\"01ABCDEF\",7\r\n\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+C5GREG?")) { if (has5g) say("\r\n+C5GREG: 2,1,\"00A1\",\"0000000123\",11\r\n\r\nOK\r\n"); else say("\r\nERROR\r\n"); return; }
        if (kstd::streq(l, "AT+C5GREG=2") && !has5g) { say("\r\nERROR\r\n"); return; }
        if (kstd::streq(l, "AT+CSQ")) { say("\r\n+CSQ: 20,99\r\n\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+CESQ")) { say("\r\n+CESQ: 99,99,255,255,20,45,30,60,40\r\n\r\nOK\r\n"); return; }
        if (kstd::starts_with(l, "AT+CMGS=")) { const char* p = l + 8; cmgs_len = modem::parse_int(p); pdu_mode = true; say("\r\n> "); return; }
        if (kstd::starts_with(l, "ATD")) { kstd::strcpy_safe(dialed, l + 3, sizeof(dialed)); dialing = true; say("\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+CLCC")) { if (dialing) say("\r\n+CLCC: 1,0,0,0,0,\"+5521912345678\",145\r\n\r\nOK\r\n"); else say("\r\nOK\r\n"); return; }
        if (kstd::streq(l, "AT+CHUP")) { dialing = false; say("\r\nOK\r\n"); return; }
        if (kstd::starts_with(l, "AT+CUSD=1")) { say("\r\nOK\r\n\r\n+CUSD: 0,\"Seu saldo e R$ 12,34. Validade 30/12.\",15\r\n"); return; }
        if (kstd::starts_with(l, "AT+CMGR=")) { say("\r\n+CMGR: 0,,29\r\n0791551299999999040D91551278563412F00000262160214300290AE8329BFD4697D9EC37\r\n\r\nOK\r\n"); return; }
        say("\r\nOK\r\n");
    }
};

struct Inbox { int n = 0; char from[40]{}; char text[2000]{}; int calls = 0; modem::Call last = modem::Call::LIVRE; char ussd[160]{}; int sent_ok = 0; };
inline void on_sms(void* c, const char* from, const char* text, const sms::Deliver&) { Inbox* b = static_cast<Inbox*>(c); ++b->n; kstd::strcpy_safe(b->from, from, sizeof(b->from)); kstd::strcpy_safe(b->text, text, sizeof(b->text)); }
inline void on_call(void* c, modem::Call st, const char*) { Inbox* b = static_cast<Inbox*>(c); ++b->calls; b->last = st; }
inline void on_ussd(void* c, const char* t) { kstd::strcpy_safe(static_cast<Inbox*>(c)->ussd, t, 160); }
inline void on_sent(void* c, uint32_t, bool ok) { if (ok) ++static_cast<Inbox*>(c)->sent_ok; }

inline void run_modem(modem::Modem& m, uint64_t& t, int steps) { for (int i = 0; i < steps; ++i) { t += 10; m.poll(t); } }

// ------------------------------------------------------------------ fio Ethernet
struct WireNic : net::Nic {
    uint8_t m[6]{};
    WireNic* peer = nullptr;
    struct F { uint16_t n; uint8_t d[1600]; };
    F q[32]; int h = 0, n = 0;
    uint32_t sent = 0;
    const char* name() const override { return "fio"; }
    const uint8_t* mac() const override { return m; }
    bool link_up() const override { return true; }
    bool send(const uint8_t* f, size_t len) override {
        if (!peer || peer->n == 32 || len > 1600) return false;
        F& x = peer->q[(peer->h + peer->n) % 32]; memcpy(x.d, f, len); x.n = static_cast<uint16_t>(len); ++peer->n; ++sent;
        return true;
    }
    size_t recv(uint8_t* o, size_t cap) override {
        if (!n) return 0;
        F& x = q[h]; size_t k = x.n <= cap ? x.n : 0; if (k) memcpy(o, x.d, k); h = (h + 1) % 32; --n; return k;
    }
};

// Servidor TCP minimo no lado "internet" (a pilha nao tem listen): responde
// SYN com SYN-ACK e registra a porta de origem que viu (deve ser a do NAPT).
struct TcpResponder {
    net::Stack* s = nullptr;
    uint16_t seen_sport = 0; uint32_t seen_src = 0; bool mss_ok = false; uint16_t seen_mss = 0;
    static bool hook(void* c, const uint8_t* p, size_t n) {
        TcpResponder* r = static_cast<TcpResponder*>(c);
        if (p[9] != net::PROTO_TCP) return false;
        size_t ihl = static_cast<size_t>(p[0] & 15) * 4;
        const uint8_t* t = p + ihl;
        if (n < ihl + 20 || net::rd16(t + 2) != 80) return false;
        uint32_t src = net::rd32(p + 12);
        // soma do TCP precisa estar correta apos a traducao
        size_t tl = n - ihl;
        if (net::csum_fold(net::csum_partial(t, tl, net::pseudo_sum(src, net::rd32(p + 16), net::PROTO_TCP, tl))) != 0) return true;
        if (!(t[13] & 0x02)) return true;
        r->seen_sport = net::rd16(t); r->seen_src = src;
        size_t hl = static_cast<size_t>(t[12] >> 4) * 4;
        for (size_t i = 20; i + 3 < hl;) { if (t[i] == 2 && t[i + 1] == 4) { r->seen_mss = net::rd16(t + i + 2); break; } if (t[i] == 1) { ++i; continue; } if (t[i] == 0 || t[i + 1] < 2) break; i += t[i + 1]; }
        uint8_t seg[24] = {};
        net::wr16(seg, 80); net::wr16(seg + 2, r->seen_sport);
        net::wr32(seg + 4, 0x10000000u); net::wr32(seg + 8, net::rd32(t + 4) + 1);
        seg[12] = 6 << 4; seg[13] = 0x12; net::wr16(seg + 14, 8192);
        seg[20] = 2; seg[21] = 4; net::wr16(seg + 22, 1460);
        uint32_t me = r->s->ip();
        net::wr16(seg + 16, net::csum_fold(net::csum_partial(seg, 24, net::pseudo_sum(me, src, net::PROTO_TCP, 24))));
        r->s->ip_send(src, net::PROTO_TCP, seg, 24);
        return true;
    }
};

struct UdpEcho { net::Stack* s; uint32_t last_src = 0; uint16_t last_sport = 0; int n = 0; };
inline void udp_echo(void* c, uint32_t src, uint16_t sport, uint16_t dport, const uint8_t* d, size_t len) {
    UdpEcho* e = static_cast<UdpEcho*>(c); ++e->n; e->last_src = src; e->last_sport = sport;
    e->s->udp_send(src, dport, sport, d, len);
}
struct UdpGot { int n = 0; uint32_t src = 0; uint16_t sport = 0; char data[64]{}; };
inline void udp_got(void* c, uint32_t src, uint16_t sport, uint16_t, const uint8_t* d, size_t len) {
    UdpGot* g = static_cast<UdpGot*>(c); ++g->n; g->src = src; g->sport = sport;
    size_t k = len < 63 ? len : 63; memcpy(g->data, d, k); g->data[k] = 0;
}

// DNS falso no lado internet: responde qualquer A com 93.184.216.34
inline void fake_dns(void* c, uint32_t src, uint16_t sport, uint16_t, const uint8_t* d, size_t len) {
    net::Stack* s = static_cast<net::Stack*>(c);
    if (len < 12 || len > 400) return;
    uint8_t r[512]; memcpy(r, d, len);
    r[2] = 0x81; r[3] = 0x80; net::wr16(r + 6, 1);
    size_t o = len;
    r[o++] = 0xC0; r[o++] = 12; net::wr16(r + o, 1); o += 2; net::wr16(r + o, 1); o += 2;
    net::wr32(r + o, 300); o += 4; net::wr16(r + o, 4); o += 2; net::wr32(r + o, 0x5DB8D822u); o += 4;
    s->udp_send(src, 53, sport, r, o);
}


inline void test_operadoras() {
    using namespace operadoras;
    const Operadora* v = por_imsi("724069876543210");
    const Operadora* c = por_imsi("72405");
    const Operadora* t = por_imsi("724031111111111");
    const Operadora* a = por_imsi("724330000000000");
    CHECK(v && kstd::streq(v->nome, "Vivo") && kstd::streq(v->apn, "zap.vivo.com.br"), "operadoras: IMSI 72406 = Vivo, APN zap.vivo.com.br");
    CHECK(c && kstd::streq(c->nome, "Claro") && kstd::streq(c->apn, "java.claro.com.br"), "operadoras: 72405 = Claro");
    CHECK(t && kstd::streq(t->nome, "TIM") && kstd::streq(t->apn, "timbrasil.br") && (t->rats & R5G), "operadoras: 72403 = TIM com 5G");
    CHECK(a && kstd::streq(a->nome, "Algar") && kstd::streq(a->senha, "1212"), "operadoras: 72433 = Algar (senha 1212)");
    const Operadora* o = por_imsi("72431");
    CHECK(o && !o->ativa, "operadoras: Oi marcada como rede desativada");
    CHECK(por_imsi("72477") == &GENERICA, "operadoras: MNC desconhecido usa perfil generico");
    CHECK(por_imsi("310260123456789") == nullptr && roaming_internacional("310260123456789"), "operadoras: chip estrangeiro = roaming internacional");
    // todas as entradas tem MNC de 2 digitos e nome; MNCs nao se repetem
    bool sane = true;
    for (size_t i = 0; i < N; ++i) {
        sane = sane && kstd::strlen(TABELA[i].mnc) == 2 && TABELA[i].nome[0] && TABELA[i].rats;
        for (size_t j = i + 1; j < N; ++j) sane = sane && !kstd::streq(TABELA[i].mnc, TABELA[j].mnc);
    }
    CHECK(sane, "operadoras: tabela consistente (MNC unico, nome, tecnologias)");
    char e[24];
    CHECK(normaliza_e164("(21) 98765-4321", "11", e, sizeof(e)) && kstd::streq(e, "+5521987654321"), "e164: (21) 98765-4321");
    CHECK(normaliza_e164("987654321", "21", e, sizeof(e)) && kstd::streq(e, "+5521987654321"), "e164: local usa DDD padrao");
    CHECK(normaliza_e164("0 41 21 98765-4321", "11", e, sizeof(e)) && kstd::streq(e, "+5521987654321"), "e164: 0 + operadora (41) + DDD");
    CHECK(normaliza_e164("+55 21 3333-4444", "11", e, sizeof(e)) && kstd::streq(e, "+552133334444"), "e164: ja internacional");
    CHECK(normaliza_e164("190", "21", e, sizeof(e)) && kstd::streq(e, "190"), "e164: numero de servico curto preservado");
    CHECK(!normaliza_e164("21 88765-4321", "21", e, sizeof(e)), "e164: celular de 9 digitos sem o 9 inicial recusado");
    char f[24]; formata_br("+5521987654321", f, sizeof(f));
    CHECK(kstd::streq(f, "(21) 98765-4321"), "e164: formatacao brasileira");
    CHECK(emergencia("190") && emergencia("192") && emergencia("193") && !emergencia("1900"), "emergencia: 190/192/193");
    char rt[24];
    CHECK(kstd::streq(rats_texto(R2G | R4G | R5G, rt, sizeof(rt)), "2G 4G 5G"), "operadoras: texto das tecnologias");
}

inline void test_modem() {
    {
        CHECK(modem::act_to_gen(0) == 2 && modem::act_to_gen(3) == 2 && modem::act_to_gen(2) == 3 && modem::act_to_gen(6) == 3 &&
              modem::act_to_gen(7) == 4 && modem::act_to_gen(10) == 4 && modem::act_to_gen(11) == 5 && modem::act_to_gen(13) == 5 && modem::act_to_gen(99) == 0,
              "modem: AcT 27.007 -> 2G/3G/4G/5G");
        CHECK(modem::csq_to_dbm(0) == -113 && modem::csq_to_dbm(31) == -51 && modem::csq_to_dbm(99) == 0, "modem: +CSQ -> dBm");
        char f[32];
        CHECK(modem::field("0,0,\"VIVO, S.A.\",13", 2, f, sizeof(f)) && kstd::streq(f, "VIVO, S.A."), "modem: campo entre aspas com virgula");
    }
    FakeModem fm;
    modem::Modem m;
    Inbox box;
    modem::Events ev; ev.ctx = &box; ev.sms = on_sms; ev.call = on_call; ev.ussd = on_ussd; ev.sms_sent = on_sent;
    m.attach(&fm, ev);
    uint64_t t = 1000;
    m.start(t);
    run_modem(m, t, 300);
    const modem::Status& st = m.status();
    CHECK(st.present && st.sim_ready, "modem: presente e SIM pronto");
    CHECK(kstd::streq(st.imei, "861234567890123") && kstd::streq(st.imsi, "724069876543210"), "modem: IMEI e IMSI lidos");
    CHECK(st.op && kstd::streq(st.op->nome, "Vivo"), "modem: operadora identificada pelo IMSI");
    CHECK(kstd::streq(st.iccid, "89551012345678901234") && kstd::streq(st.numero, "+5521987654321"), "modem: ICCID e numero proprio");
    CHECK(kstd::streq(st.rede, "VIVO") && st.reg == modem::Reg::CASA, "modem: rede registrada (casa)");
    CHECK(st.gen == 5, "modem: +C5GREG AcT 11 = 5G");
    CHECK(st.dbm == 60 - 157 && st.barras == 2, "modem: ss_rsrp NR do +CESQ -> -97 dBm (2 barras)");
    // modem sem 5G: fica em 4G e usa RSRP do LTE
    {
        FakeModem f2; f2.has5g = false; modem::Modem m2; m2.attach(&f2); uint64_t t2 = 0; m2.start(t2); run_modem(m2, t2, 300);
        CHECK(m2.status().gen == 4 && m2.status().dbm == 45 - 141, "modem: sem 5G cai para 4G (RSRP -96 dBm)");
    }
    // PIN
    {
        FakeModem f3; f3.pin = true; modem::Modem m3; m3.attach(&f3); m3.set_pin("1234"); uint64_t t3 = 0; m3.start(t3); run_modem(m3, t3, 400);
        CHECK(m3.status().sim_ready && kstd::streq(m3.status().imsi, "724069876543210"), "modem: desbloqueio por PIN e inicializacao completa");
    }
    // URCs
    fm.say("\r\n+CEREG: 1,\"1A2B\",\"01ABCDEF\",7\r\n\r\n+C5GREG: 0\r\n");
    run_modem(m, t, 5);
    CHECK(st.gen == 4 && st.reg == modem::Reg::CASA, "modem: URC perde 5G e mantem 4G");
    fm.say("\r\n+CREG: 5,\"00FF\",\"1234\",0\r\n\r\n+CEREG: 0\r\n");
    run_modem(m, t, 5);
    CHECK(st.gen == 2 && st.reg == modem::Reg::ROAMING, "modem: so 2G em roaming");
    // SMS enviado
    uint32_t id = m.send_sms("21 99999-8888", "Teste GiraOS");
    run_modem(m, t, 100);
    CHECK(id && box.sent_ok == 1 && fm.cmgs_count == 1, "modem: AT+CMGS com prompt '>' e Ctrl-Z");
    {
        static sms::Submit ref[1];
        sms::build_submit("+5521999998888", "Teste GiraOS", 1, ref, 1, 0);
        CHECK(kstd::streq(fm.last_pdu, ref[0].pdu_hex) && fm.cmgs_len == static_cast<int>(ref[0].tpdu_len), "modem: PDU e comprimento TPDU corretos");
    }
    char big[500]; for (int i = 0; i < 499; ++i) big[i] = static_cast<char>('A' + i % 26); big[499] = 0;
    m.send_sms("+5521999998888", big);
    run_modem(m, t, 400);
    CHECK(fm.cmgs_count == 5 && box.sent_ok == 2, "modem: SMS de 499 caracteres em 4 partes, 1 evento de enviado");
    // SMS recebido (+CMT direto e +CMTI armazenado)
    fm.say("\r\n+CMT: ,24\r\n07917283010010F5040BC87238880900F10000993092516195800AE8329BFD4697D9EC37\r\n");
    run_modem(m, t, 5);
    CHECK(box.n == 1 && kstd::streq(box.text, "hellohello") && kstd::streq(box.from, "27838890001"), "modem: +CMT entrega SMS");
    fm.say("\r\n+CMTI: \"SM\",3\r\n");
    run_modem(m, t, 50);
    CHECK(box.n == 2 && kstd::streq(box.from, "+5521876543210") && kstd::streq(fm.last_cmd, "AT+CMGD=3"), "modem: +CMTI le (CMGR) e apaga (CMGD) do SIM");
    // chamadas
    bool dial_ok = m.dial("21 91234-5678");
    run_modem(m, t, 20);
    if (!kstd::streq(fm.dialed, "+5521912345678;")) printf("    discado='%s' estado=%d fila_ociosa=%d\n", fm.dialed, static_cast<int>(st.call), m.idle());
    CHECK(dial_ok && kstd::streq(fm.dialed, "+5521912345678;"), "modem: ATD com numero normalizado e ';' de voz");
    t += 1500; m.poll(t); run_modem(m, t, 20);
    CHECK(st.call == modem::Call::ATIVA, "modem: +CLCC estado 0 = chamada ativa");
    m.hangup(); run_modem(m, t, 20);
    CHECK(st.call == modem::Call::LIVRE, "modem: AT+CHUP encerra");
    fm.say("\r\nRING\r\n\r\n+CLIP: \"+5511955554444\",145,,,,0\r\n");
    run_modem(m, t, 5);
    CHECK(st.call == modem::Call::RECEBENDO && kstd::streq(st.call_num, "+5511955554444"), "modem: RING + CLIP = chamada recebida com numero");
    fm.say("\r\nNO CARRIER\r\n");
    run_modem(m, t, 5);
    CHECK(st.call == modem::Call::LIVRE, "modem: NO CARRIER volta a livre");
    CHECK(m.dial("190"), "modem: emergencia aceita");
    run_modem(m, t, 10);
    CHECK(kstd::streq(fm.dialed, "190;"), "modem: 190 discado literalmente");
    m.hangup(); run_modem(m, t, 20);
    CHECK(m.dial("*144#"), "modem: codigo com * e # aceito");
    run_modem(m, t, 10);
    CHECK(kstd::streq(fm.dialed, "*144#;"), "modem: codigo de servico discado literalmente");
    m.hangup(); run_modem(m, t, 20);
    // USSD
    m.ussd("*8000#"); run_modem(m, t, 20);
    CHECK(kstd::contains(box.ussd, "R$ 12,34"), "modem: USSD (+CUSD) devolve texto da operadora");
    // tempo esgotado sem modem
    {
        End dead; Fifo a, b; dead.rx = &a; dead.tx = &b;
        modem::Modem m4; m4.attach(&dead); uint64_t t4 = 0; m4.start(t4);
        for (int i = 0; i < 100; ++i) { t4 += 100; m4.poll(t4); }
        CHECK(!m4.status().present && m4.idle() && kstd::contains(m4.status().ultimo_erro, "tempo esgotado"), "modem: ausente detectado por tempo esgotado, fila esvaziada");
    }
}

inline void ppp_pump(ppp::Link& a, ppp::Link& b, uint64_t& t, int steps) { for (int i = 0; i < steps; ++i) { t += 5; a.poll(t); b.poll(t); } }

inline void test_ppp() {
    {
        const uint8_t v[] = {0xFF, 0x03, 0xC0, 0x21};
        uint16_t f = static_cast<uint16_t>(~ppp::fcs16(ppp::FCS_INIT, v, 4));
        uint8_t w[6] = {0xFF, 0x03, 0xC0, 0x21, static_cast<uint8_t>(f), static_cast<uint8_t>(f >> 8)};
        CHECK(ppp::fcs16(ppp::FCS_INIT, w, 6) == ppp::FCS_GOOD, "ppp: FCS-16 com residuo 0xF0B8 (RFC 1662)");
    }
    for (int mode = 0; mode < 3; ++mode) {          // 0 = PAP, 1 = CHAP-MD5, 2 = PAP com linha ruidosa
        Fifo ab, ba;
        End ca, cb; ca.rx = &ba; ca.tx = &ab; cb.rx = &ab; cb.tx = &ba;
        if (mode == 2) ca.corrupt_every = 97;       // corrompe ~1% dos bytes do cliente
        ppp::Config cc; kstd::strcpy_safe(cc.user, "vivo", 48); kstd::strcpy_safe(cc.pass, "vivo", 48);
        ppp::Config sc; sc.role = ppp::Role::SERVER; kstd::strcpy_safe(sc.user, "vivo", 48); kstd::strcpy_safe(sc.pass, "vivo", 48);
        sc.server_ip = 0x0A400001u; sc.client_ip = 0x0A40002Au; sc.dns1 = 0x08080808u; sc.dns2 = 0x01010101u; sc.chap = mode == 1;
        static ppp::Link cl, sv;
        cl.attach(&ca, cc, 0x11111111u); sv.attach(&cb, sc, 0x22222222u);
        uint64_t t = 0;
        cl.open(t); sv.open(t);
        ppp_pump(cl, sv, t, mode == 2 ? 8000 : 400);
        const char* nm[] = {"ppp: PAP, LCP+IPCP abertos", "ppp: CHAP-MD5, LCP+IPCP abertos", "ppp: abre mesmo com 1% de bytes corrompidos (FCS + retransmissao)"};
        CHECK(cl.is_open() && sv.is_open(), nm[mode]);
        if (mode == 0) {
            CHECK(cl.ip() == 0x0A40002Au && cl.peer_ip() == 0x0A400001u, "ppp: IP do cliente atribuido por IPCP Nak");
            CHECK(cl.dns1() == 0x08080808u && cl.dns2() == 0x01010101u, "ppp: DNS primario/secundario (RFC 1877)");
            CHECK(kstd::streq(cl.auth_used(), "PAP"), "ppp: autenticacao PAP usada");
            // pilhas IP sobre o enlace: ping e UDP de ponta a ponta
            static net::Stack sa, sb;
            sa.attach(&cl); sb.attach(&sv);
            sa.set_static(cl.ip(), 0xFFFFFFFFu, cl.peer_ip(), cl.dns1());
            sb.set_static(sv.ip(), 0xFFFFFFFFu, cl.ip(), 0);
            uint64_t us = 0;
            for (int i = 0; i < 20; ++i) { t += 5; us += 5000; cl.poll(t); sv.poll(t); sa.poll(us); sb.poll(us); }
            sa.ping_send(0x0A400001u, 7);
            for (int i = 0; i < 60; ++i) { t += 5; us += 5000; cl.poll(t); sv.poll(t); sa.poll(us); sb.poll(us); }
            CHECK(sa.ping_state(7) == net::PingState::REPLIED, "ppp: ping IP atraves do enlace PPP (ARP emulado)");
            static UdpEcho echo; echo.s = &sb;
            static UdpGot got;
            sb.udp_bind(7, udp_echo, &echo); sa.udp_bind(40000, udp_got, &got);
            const char msg[] = "dados moveis GiraOS";
            sa.udp_send(0x0A400001u, 40000, 7, reinterpret_cast<const uint8_t*>(msg), sizeof(msg) - 1);
            for (int i = 0; i < 60; ++i) { t += 5; us += 5000; cl.poll(t); sv.poll(t); sa.poll(us); sb.poll(us); }
            CHECK(got.n == 1 && kstd::streq(got.data, msg), "ppp: UDP eco ida e volta");
            // Echo LCP mantido e encerramento limpo
            t += 31000; ppp_pump(cl, sv, t, 50);
            CHECK(cl.is_open() && sv.stats().echo_rx >= 1, "ppp: keepalive LCP (Echo-Request/Reply)");
            cl.close(); ppp_pump(cl, sv, t, 100);
            CHECK(cl.phase() == ppp::Phase::DEAD && sv.phase() == ppp::Phase::DEAD, "ppp: Terminate-Request/Ack encerra os dois lados");
        }
        if (mode == 1) CHECK(kstd::streq(cl.auth_used(), "CHAP-MD5"), "ppp: autenticacao CHAP-MD5 usada");
        if (mode == 2) CHECK(cl.stats().rx_bad_fcs + sv.stats().rx_bad_fcs > 0 && cl.stats().retrans + sv.stats().retrans > 0, "ppp: quadros corrompidos detectados e retransmitidos");
    }
    // senha errada
    {
        Fifo ab, ba; End ca, cb; ca.rx = &ba; ca.tx = &ab; cb.rx = &ab; cb.tx = &ba;
        ppp::Config cc; kstd::strcpy_safe(cc.user, "tim", 48); kstd::strcpy_safe(cc.pass, "errada", 48);
        ppp::Config sc; sc.role = ppp::Role::SERVER; kstd::strcpy_safe(sc.user, "tim", 48); kstd::strcpy_safe(sc.pass, "tim", 48); sc.server_ip = 1; sc.client_ip = 2;
        static ppp::Link cl, sv; cl.attach(&ca, cc, 5); sv.attach(&cb, sc, 6);
        uint64_t t = 0; cl.open(t); sv.open(t); ppp_pump(cl, sv, t, 200);
        CHECK(!cl.is_open() && kstd::contains(cl.fail_reason(), "recusou"), "ppp: senha errada recusada pela operadora (PAP Nak)");
    }
    // modem: ATD*99# -> CONNECT -> modo dados
    {
        FakeModem fm; modem::Modem m; m.attach(&fm); uint64_t t = 0; m.start(t); run_modem(m, t, 300);
        fm.say("");
        m.start_data();
        // o falso responde OK ao CGDCONT; para o ATD*99 respondemos CONNECT
        for (int i = 0; i < 30; ++i) { t += 10; m.poll(t); if (kstd::starts_with(fm.last_cmd, "ATD*99")) { fm.on = fm.oh = 0; fm.say("\r\nCONNECT 150000000\r\n"); fm.last_cmd[0] = 0; } }
        CHECK(m.in_data_mode() && m.status().data_up, "modem: ATD*99***1# + CONNECT entra em modo dados (PPP)");
    }
}

inline void test_router() {
    // internet (10.0.0.1) --fio-- aparelho/uplink (10.0.0.2)   roteador LAN --fio-- cliente (DHCP)
    static WireNic inet_n, wan_n, lan_n, cli_n;
    const uint8_t m1[6] = {2, 0, 0, 0, 0, 1}, m2[6] = {2, 0, 0, 0, 0, 2}, m3[6] = {2, 0, 0, 0, 0, 3}, m4[6] = {2, 0, 0, 0, 0, 4};
    memcpy(inet_n.m, m1, 6); memcpy(wan_n.m, m2, 6); memcpy(lan_n.m, m3, 6); memcpy(cli_n.m, m4, 6);
    inet_n.peer = &wan_n; wan_n.peer = &inet_n; lan_n.peer = &cli_n; cli_n.peer = &lan_n;
    static net::Stack inet, wan, cli;
    inet.attach(&inet_n); wan.attach(&wan_n); cli.attach(&cli_n);
    inet.set_static(0x0A000001u, 0xFFFFFF00u, 0, 0);
    wan.set_static(0x0A000002u, 0xFFFFFF00u, 0x0A000001u, 0x0A000001u);
    static router::Router r;
    r.start(&wan, &lan_n);
    r.set_wan_mtu(1400);
    uint64_t us = 1000000;
    auto pump = [&](int n) { for (int i = 0; i < n; ++i) { us += 10000; inet.poll(us); wan.poll(us); r.poll(us); cli.poll(us); } };
    pump(400);
    CHECK(cli.up() && cli.ip() == 0xC0A84D64u && cli.gateway() == 0xC0A84D01u && cli.dns() == 0xC0A84D01u, "roteador: cliente recebe 192.168.77.100 por DHCP (gw/DNS = roteador)");
    CHECK(r.client_count() == 1 && r.stats().dhcp_acks >= 1, "roteador: concessao registrada");
    cli.ping_send(0xC0A84D01u, 1);
    pump(20);
    CHECK(cli.ping_state(1) == net::PingState::REPLIED, "roteador: responde ping no IP da LAN");
    cli.ping_send(0x0A000001u, 2);
    pump(30);
    CHECK(cli.ping_state(2) == net::PingState::REPLIED, "roteador: ping para a internet atravessa o NAPT");
    static UdpEcho echo; echo.s = &inet;
    static UdpGot got;
    inet.udp_bind(7, udp_echo, &echo);
    cli.udp_bind(41000, udp_got, &got);
    const char msg[] = "hotspot GiraOS";
    cli.udp_send(0x0A000001u, 41000, 7, reinterpret_cast<const uint8_t*>(msg), sizeof(msg) - 1);
    pump(30);
    CHECK(echo.n == 1 && echo.last_src == 0x0A000002u && echo.last_sport >= router::NAT_LO, "roteador: internet ve o IP do uplink e porta NAPT >= 57344");
    CHECK(got.n == 1 && kstd::streq(got.data, msg) && got.src == 0x0A000001u && got.sport == 7, "roteador: resposta UDP traduzida de volta ao cliente");
    // DNS pelo roteador (DNAT para o DNS do uplink)
    inet.udp_bind(53, fake_dns, &inet);
    uint32_t ip = 0;
    for (int i = 0; i < 60 && !ip; ++i) { pump(1); if (cli.resolve("exemplo.com.br", ip) == net::Resolve::FAILED) break; }
    CHECK(ip == 0x5DB8D822u && r.stats().dns_relayed >= 1, "roteador: DNS do cliente encaminhado ao DNS do uplink");
    // TCP: SYN atravessa, soma correta, MSS limitado a 1360, SYN-ACK volta
    static TcpResponder tr; tr.s = &inet;
    inet.set_ip_hook(&TcpResponder::hook, &tr);
    int sock = cli.tcp_connect(0x0A000001u, 80);
    pump(30);
    CHECK(sock >= 0 && tr.seen_src == 0x0A000002u && tr.seen_sport >= router::NAT_LO, "roteador: TCP SYN sai com IP/porta NAPT e soma valida");
    CHECK(tr.seen_mss == 1360 && r.stats().mss_clamped >= 1, "roteador: MSS do SYN limitado ao MTU do uplink (1400-40)");
    CHECK(cli.tcp_state(sock) == net::TcpState::ESTABLISHED, "roteador: SYN-ACK traduzido, conexao TCP estabelecida");
    inet.set_ip_hook(nullptr, nullptr);
    // porta NAPT desconhecida chegando de fora: descartada (nao vaza para a pilha local)
    {
        uint8_t u[8 + 4]; net::wr16(u, 7); net::wr16(u + 2, 60000); net::wr16(u + 4, 12); net::wr16(u + 6, 0); memcpy(u + 8, "xxxx", 4);
        uint64_t before = r.stats().fwd_in;
        inet.udp_send(0x0A000002u, 7, 60000, u + 8, 4);
        pump(10);
        CHECK(r.stats().fwd_in == before, "roteador: trafego nao solicitado na faixa NAPT descartado");
    }
    // trafego local do uplink continua funcionando ao mesmo tempo
    wan.ping_send(0x0A000001u, 9);
    pump(20);
    CHECK(wan.ping_state(9) == net::PingState::REPLIED, "roteador: o proprio aparelho segue navegando (uplink nao e derrubado)");
    // cota por aparelho
    const router::Client* cs[4]; r.clients(cs, 4);
    uint64_t used = cs[0]->tx_bytes + cs[0]->rx_bytes;
    CHECK(used > 0, "roteador: trafego contabilizado por aparelho");
    r.set_quota(cli.ip(), used);
    cli.ping_send(0x0A000001u, 3);
    pump(30);
    CHECK(cli.ping_state(3) != net::PingState::REPLIED && r.stats().dropped_quota >= 1, "roteador: cota de dados por aparelho bloqueia ao estourar");
    r.set_quota(cli.ip(), 0);
    cli.ping_send(0x0A000001u, 4);
    pump(30);
    CHECK(cli.ping_state(4) == net::PingState::REPLIED, "roteador: cota removida libera o aparelho");
    // fluxos expiram
    int flows = r.active_flows();
    us += 8000ull * 1000000; pump(2);
    CHECK(flows > 0 && r.active_flows() < flows, "roteador: tabela NAPT expira fluxos ociosos");
    r.stop();
    cli.ping_send(0x0A000001u, 5);
    pump(30);
    CHECK(cli.ping_state(5) != net::PingState::REPLIED, "roteador: desligado nao encaminha mais");
}

inline void test_telephony() {
    printf("[telefonia] SMS PDU, operadoras, modem AT, PPP, roteador NAPT\n");
    // ---------------- MD5 (RFC 1321, apendice A.5)
    {
        auto hex = [](const char* s) { static char o[33]; uint8_t h[16]; md5::hash(s, kstd::strlen(s), h); sms::to_hex(h, 16, o, sizeof(o)); return static_cast<const char*>(o); };
        CHECK(kstd::streq(hex(""), "D41D8CD98F00B204E9800998ECF8427E"), "md5: vazio (RFC 1321)");
        CHECK(kstd::streq(hex("abc"), "900150983CD24FB0D6963F7D28E17F72"), "md5: abc");
        CHECK(kstd::streq(hex("12345678901234567890123456789012345678901234567890123456789012345678901234567890"), "57EDF4A22BE3C955AC49DA2E2107B67A"), "md5: 80 digitos (2 blocos)");
    }
    // ---------------- GSM 7 bits
    {
        uint8_t sept[10] = {'h', 'e', 'l', 'l', 'o', 'h', 'e', 'l', 'l', 'o'};
        uint8_t pk[16]; char hx[40];
        size_t n = sms::pack7(sept, 10, pk, sizeof(pk));
        sms::to_hex(pk, n, hx, sizeof(hx));
        CHECK(n == 9 && kstd::streq(hx, "E8329BFD4697D9EC37"), "sms: empacotamento GSM7 'hellohello' (vetor classico)");
        uint8_t back[10];
        CHECK(sms::unpack7(pk, n, 10, back) == 10 && memcmp(back, sept, 10) == 0, "sms: desempacotamento GSM7");
        // ida e volta com preenchimento apos UDH (1..6 bits), 1..160 septetos
        bool all = true;
        for (uint32_t fill = 0; fill < 7 && all; ++fill)
            for (size_t len = 1; len <= 160 && all; len += 13) {
                uint8_t s[160], p2[160], b2[160];
                for (size_t i = 0; i < len; ++i) s[i] = static_cast<uint8_t>((i * 37 + fill) & 0x7F);
                size_t pn = sms::pack7(s, len, p2, sizeof(p2), fill);
                all = pn && sms::unpack7(p2, pn, len, b2, fill) == len && memcmp(s, b2, len) == 0;
            }
        CHECK(all, "sms: GSM7 ida e volta com preenchimento 0..6 bits");
        sms::Plan a = sms::plan("Oi, tudo bem? Chego as 19h.");
        CHECK(a.coding == sms::Coding::GSM7 && a.parts == 1, "sms: texto ASCII vai em GSM7, 1 parte");
        sms::Plan b = sms::plan("Promocao: 10\xE2\x82\xAC {ok}");
        CHECK(b.coding == sms::Coding::GSM7 && b.units == 21, "sms: euro e chaves usam a tabela de extensao (2 septetos)");
        sms::Plan c = sms::plan("Ol\xC3\xA1 \xE2\x80\x94 a\xC3\xA7\xC3\xA3o \xF0\x9F\x98\x80");
        CHECK(c.coding == sms::Coding::UCS2, "sms: travessao/cedilha-til/emoji forcam UCS-2");
        char longo[400]; for (int i = 0; i < 399; ++i) longo[i] = static_cast<char>('a' + i % 26); longo[399] = 0;
        sms::Plan d = sms::plan(longo);
        CHECK(d.parts == 3 && d.per_part == 153, "sms: 399 caracteres = 3 partes de 153 (UDH de concatenacao)");
    }
    // ---------------- enderecos e DELIVER (vetor publico dreamfabric)
    {
        sms::Deliver d;
        bool ok = sms::parse_deliver("07917283010010F5040BC87238880900F10000993092516195800AE8329BFD4697D9EC37", d);
        CHECK(ok && kstd::streq(d.text, "hellohello"), "sms: DELIVER decodifica texto");
        CHECK(ok && kstd::streq(d.from, "27838890001") && kstd::streq(d.smsc, "+27381000015"), "sms: remetente e SMSC em semi-octetos");
        CHECK(ok && d.year == 1999 && d.month == 3 && d.day == 29 && d.hour == 15 && d.minute == 16 && d.second == 59 && d.tz_quarters == 8, "sms: carimbo SCTS 29/03/1999 15:16:59 +02:00");
        uint8_t a[16]; char back[24];
        size_t n = sms::encode_address("+5521987654321", a, sizeof(a));
        CHECK(n == 9 && a[0] == 13 && a[1] == 0x91 && sms::decode_address(a, n, back, sizeof(back)) == n && kstd::streq(back, "+5521987654321"), "sms: endereco E.164 ida e volta (digito impar com F)");
        uint8_t sept[4] = {'V', 'I', 'V', 'O'}; uint8_t pk[8];
        size_t pn = sms::pack7(sept, 4, pk, sizeof(pk));
        uint8_t ad[12] = {static_cast<uint8_t>(pn * 2), 0xD0}; memcpy(ad + 2, pk, pn);
        CHECK(sms::decode_address(ad, 2 + pn, back, sizeof(back)) && kstd::streq(back, "VIVO"), "sms: remetente alfanumerico (VIVO)");
        CHECK(!sms::parse_deliver("07917283", d) && !sms::parse_deliver("ZZ", d) && !sms::parse_deliver("", d), "sms: PDU truncado/invalido recusado");
    }
    // ---------------- SUBMIT -> DELIVER -> remontagem: texto identico
    {
        const char* casos[] = {
            "Oi! Reuniao amanha as 9h no centro. Leva o notebook.",
            "Promo\xC3\xA7\xC3\xA3o rel\xC3\xA2mpago \xF0\x9F\x94\xA5 s\xC3\xB3 hoje: 50% \xE2\x80\x94 corre!",
            nullptr, nullptr };
        char longo[500]; longo[480] = 0;
        for (int i = 0; i < 480; ++i) longo[i] = static_cast<char>("Texto longo {GiraOS} "[i % 21]);
        casos[2] = longo;
        char longo_u[600]; longo_u[0] = 0;
        for (int i = 0; i < 40; ++i) kstd::strcat_safe(longo_u, "a\xC3\xA7\xC3\xA3o ", sizeof(longo_u));
        casos[3] = longo_u;
        uint32_t expect_parts[] = {1, 1, 4, 3};
        for (int ci = 0; ci < 4; ++ci) {
            static sms::Submit s[8];
            uint32_t parts = sms::build_submit("+5521999998888", casos[ci], static_cast<uint8_t>(0x40 + ci), s, 8);
            sms::Reassembler r;
            static char out[4000]; out[0] = 0;
            bool done = false, parse_ok = true;
            // entrega fora de ordem (ultima primeiro) para testar a remontagem
            for (uint32_t kk = 0; kk < parts; ++kk) {
                uint32_t k = (kk + parts - 1) % parts;
                uint8_t t[200]; size_t tn = sms::from_hex(s[k].pdu_hex + 2, t, sizeof(t));
                parse_ok = parse_ok && tn == s[k].tpdu_len;
                uint8_t d[230]; size_t o = 0;
                d[o++] = 0;                                              // sem SMSC
                d[o++] = static_cast<uint8_t>((t[0] & 0x40) | 0x04);     // DELIVER, UDHI preservado
                size_t al = 2 + (t[2] + 1) / 2;
                memcpy(d + o, t + 2, al); o += al;                       // DA vira OA
                d[o++] = t[2 + al]; d[o++] = t[3 + al];                  // PID, DCS
                const uint8_t ts[7] = {0x62, 0x21, 0x60, 0x21, 0x43, 0x00, 0x29};
                memcpy(d + o, ts, 7); o += 7;
                size_t rest = tn - (4 + al);
                memcpy(d + o, t + 4 + al, rest); o += rest;
                char hx[480]; sms::to_hex(d, o, hx, sizeof(hx));
                sms::Deliver dv;
                if (!sms::parse_deliver(hx, dv)) { parse_ok = false; break; }
                if (kk == 0) parse_ok = parse_ok && dv.tz_quarters == -12 && dv.year == 2026;
                done = r.add(dv, out, sizeof(out), 100 + k);
            }
            char msg[96] = "sms: SUBMIT->DELIVER->remontagem identica, caso ";
            char nb[4] = {static_cast<char>('1' + ci), 0}; kstd::strcat_safe(msg, nb, sizeof(msg));
            CHECK(parts == expect_parts[ci] && parse_ok && done && kstd::streq(out, casos[ci]), msg);
        }
        sms::Reassembler r;
        sms::Deliver p1{}; kstd::strcpy_safe(p1.from, "+5521900000000", 40); p1.ref = 7; p1.total = 2; p1.seq = 1; kstd::strcpy_safe(p1.text, "metade", 700);
        char out[64];
        CHECK(!r.add(p1, out, sizeof(out), 10) && r.pending() == 1, "sms: parte isolada fica pendente");
        CHECK(!r.add(p1, out, sizeof(out), 11) && r.pending() == 1, "sms: parte duplicada nao duplica");
        r.expire(10 + 25 * 3600);
        CHECK(r.pending() == 0, "sms: conversa incompleta expira em 24 h");
        p1.seq = 3;
        CHECK(!r.add(p1, out, sizeof(out), 12) && r.pending() == 0, "sms: indice de parte invalido recusado");
    }
    test_operadoras();
    test_modem();
    test_ppp();
    test_router();
}

} // namespace teltest
