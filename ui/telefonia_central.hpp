#pragma once
// Central de telefonia (v2.6) — um unico dono para modem, agenda, chamadas e
// mensagens, compartilhado por Telefone, Contatos, Mensagens e Ancoragem.
//
//  * Modem AT (kernel/telephony/at_modem.hpp) na COM2 (hal::modem_port_*).
//  * Agenda (kernel/contacts.hpp) + sincronizacao CardDAV (net/carddav.hpp).
//  * Mensagens: SMS (PDU, multipartes, UCS-2) pelo modem e GiraLink — protocolo
//    proprio sobre UDP/IP (porta 7447) com recibo de entrega, de leitura e
//    indicador de digitacao, os recursos que o usuario espera do RCS.
//    RCS de verdade (GSMA Universal Profile) exige credenciais da operadora ou
//    do Google Jibe; nenhum sistema independente consegue provisiona-lo. Por isso
//    o GiraLink entrega o mesmo resultado entre aparelhos GiraOS e o SMS cobre o
//    resto, com troca automatica.
//  * Persistencia em /disco/telefonia/{agenda.vcf,mensagens.tsv,ligacoes.tsv}.
#include "app_base.hpp"
#include "../kernel/telephony/at_modem.hpp"
#include "../kernel/contacts.hpp"
#include "../net/carddav.hpp"
#include "../net/net.hpp"
#include "../net/ppp.hpp"

namespace telefonia {

class Uart final : public modem::Transport {
public:
    size_t read(uint8_t* out, size_t cap) override { return hal::modem_port_read(out, cap); }
    bool write(const uint8_t* d, size_t n) override { return hal::modem_port_write(d, n); }
};

enum class Estado : uint8_t { ENVIANDO, ENVIADA, ENTREGUE, LIDA, FALHOU, RECEBIDA };
enum class Via : uint8_t { SMS, GIRALINK };
struct Msg {
    char peer[24]{};        // E.164
    char texto[640]{};
    int64_t t = 0;
    uint32_t id = 0;        // id local (envio) ou do remetente (GiraLink)
    Estado estado = Estado::ENVIANDO;
    Via via = Via::SMS;
    bool saida = false, lida = false;
};
enum class TipoLig : uint8_t { FEITA, RECEBIDA, PERDIDA };
struct Lig { char num[24]{}; int64_t t = 0; uint32_t dur_s = 0; TipoLig tipo = TipoLig::FEITA; };
struct Par { char num[24]{}; char nome[48]{}; uint32_t ip = 0; int64_t visto = 0; bool digitando = false; int64_t dig_t = 0; };

inline constexpr uint16_t GIRALINK_PORT = 7447;

class Central {
public:
    // ------------------------------------------------------------ ciclo de vida
    void attach(const AppEnv& env) {
        if (attached_) return;
        attached_ = true; env_ = env;
        carregar();
        if (hal::modem_port_open()) {
            modem::Events ev; ev.ctx = this;
            ev.sms = &Central::on_sms; ev.call = &Central::on_call; ev.sms_sent = &Central::on_sent; ev.ussd = &Central::on_ussd;
            modem_.attach(&uart_, ev);
            modem_.start(0);
            tem_porta_ = true;
        }
    }
    void poll(net::Stack& s, uint64_t now_ms, int64_t epoch) {
        now_ms_ = now_ms; epoch_ = epoch;
        if (tem_porta_) modem_.poll(now_ms);
        dados(s, now_ms);
        sync_.poll(s);
        if (sync_.step() == carddav::Step::DONE && !sync_salvo_) { sync_salvo_ = true; sujo_ = true; }
        giralink(s);
        if (sujo_ && now_ms - salvo_ms_ > 1500) { salvar(); salvo_ms_ = now_ms; }
    }

    // ------------------------------------------------------------ consultas
    modem::Modem& modem() { return modem_; }
    const modem::Status& st() const { return modem_.status(); }
    bool tem_modem() const { return tem_porta_ && modem_.status().present; }
    contatos::Book& agenda() { return agenda_; }
    carddav::Sync& sync() { return sync_; }
    const kvec<Msg>& msgs() const { return msgs_; }
    const kvec<Lig>& ligs() const { return ligs_; }
    const char* meu_numero() const { return st().numero[0] ? st().numero : meu_num_; }
    void set_meu_numero(const char* n) { operadoras::normaliza_e164(n, modem_.ddd(), meu_num_, sizeof(meu_num_)); sujo_ = true; }
    const char* meu_nome() const { return meu_nome_; }
    const char* ultimo_ussd() const { return ussd_; }
    int pares(const Par** out, int max) const { int n = 0; for (const Par& p : par_) if (p.num[0] && epoch_ - p.visto < 180 && n < max) out[n++] = &p; return n; }
    const Par* par(const char* num) const { for (const Par& p : par_) if (p.num[0] && contatos::same_phone(p.num, num) && epoch_ - p.visto < 180) return &p; return nullptr; }
    int nao_lidas(const char* peer = nullptr) const {
        int n = 0;
        for (size_t i = 0; i < msgs_.size; ++i) if (!msgs_[i].saida && !msgs_[i].lida && (!peer || contatos::same_phone(peer, msgs_[i].peer))) ++n;
        return n;
    }
    const char* nome_de(const char* num, char* out, size_t cap) const {
        const contatos::Contact* c = agenda_.caller(num);
        if (c && c->fn[0]) kstd::strcpy_safe(out, c->fn, cap);
        else if (const Par* p = par(num)) kstd::strcpy_safe(out, p->nome, cap);
        else operadoras::formata_br(num, out, cap);
        return out;
    }

    // Conversas: ultimo indice de cada interlocutor, mais recente primeiro.
    int conversas(int* idx, int max) const {
        int n = 0;
        for (size_t i = msgs_.size; i-- > 0;) {
            bool ja = false;
            for (int k = 0; k < n && !ja; ++k) ja = contatos::same_phone(msgs_[static_cast<size_t>(idx[k])].peer, msgs_[i].peer);
            if (!ja && n < max) idx[n++] = static_cast<int>(i);
        }
        return n;
    }

    // ------------------------------------------------------------ acoes
    // Envia pela melhor via: GiraLink se o destinatario estiver online, senao SMS.
    bool enviar(const char* dest, const char* texto) {
        char e[24];
        if (!operadoras::normaliza_e164(dest, modem_.ddd(), e, sizeof(e))) kstd::strcpy_safe(e, dest, sizeof(e));
        Msg m{}; kstd::strcpy_safe(m.peer, e, sizeof(m.peer)); kstd::strcpy_safe(m.texto, texto, sizeof(m.texto));
        m.t = epoch_; m.saida = true; m.lida = true;
        const Par* p = par(e);
        if (p && stack_) {
            m.via = Via::GIRALINK; m.id = ++gl_id_;
            m.estado = gl_send(*stack_, p->ip, 'M', m.id, texto) ? Estado::ENVIADA : Estado::FALHOU;
        } else if (tem_modem()) {
            m.via = Via::SMS; m.id = modem_.send_sms(e, texto);
            m.estado = m.id ? Estado::ENVIANDO : Estado::FALHOU;
        } else m.estado = Estado::FALHOU;
        msgs_.push(m); limitar(); sujo_ = true;
        return m.estado != Estado::FALHOU;
    }
    void marcar_lidas(const char* peer) {
        for (size_t i = 0; i < msgs_.size; ++i) {
            Msg& m = msgs_[i];
            if (m.saida || m.lida || !contatos::same_phone(peer, m.peer)) continue;
            m.lida = true; sujo_ = true;
            if (m.via == Via::GIRALINK && stack_) if (const Par* p = par(peer)) gl_send(*stack_, p->ip, 'R', m.id, "");
        }
    }
    void digitando(const char* peer) {
        if (!stack_ || now_ms_ - dig_ms_ < 2500) return;
        if (const Par* p = par(peer)) { gl_send(*stack_, p->ip, 'T', 0, ""); dig_ms_ = now_ms_; }
    }
    bool ligar(const char* num) {
        if (!tem_modem()) return false;
        char e[24]; if (!operadoras::normaliza_e164(num, modem_.ddd(), e, sizeof(e))) kstd::strcpy_safe(e, num, sizeof(e));
        if (!modem_.dial(operadoras::emergencia(num) ? num : e)) return false;
        lig_ini_ = epoch_; lig_tipo_ = TipoLig::FEITA; kstd::strcpy_safe(lig_num_, e, sizeof(lig_num_));
        return true;
    }
    void desligar() { modem_.hangup(); }

    // ------------------------------------------------------------ dados moveis
    // Liga: AT+CGDCONT com o APN da operadora + ATD*99#; apos CONNECT o PPP
    // (LCP/PAP|CHAP/IPCP) assume a serial e a pilha IP passa a usar o enlace.
    // Desliga: LCP Terminate e volta para a placa anterior (Ethernet/Wi-Fi).
    bool dados_ligar(const char* usuario = nullptr, const char* senha = nullptr) {
        if (!tem_modem() || dados_fase_ != 0) return false;
        const operadoras::Operadora* op = st().op;
        ppp::Config c; c.role = ppp::Role::CLIENT;
        kstd::strcpy_safe(c.user, usuario ? usuario : (op ? op->usuario : ""), sizeof(c.user));
        kstd::strcpy_safe(c.pass, senha ? senha : (op ? op->senha : ""), sizeof(c.pass));
        ppp_.attach(&uart_, c, static_cast<uint32_t>(now_ms_ * 2654435761u));
        if (!modem_.start_data()) return false;
        dados_fase_ = 1; dados_t0_ = now_ms_; return true;
    }
    void dados_desligar() {
        if (dados_fase_ == 0) return;
        ppp_.close();
        dados_fase_ = 3; dados_t0_ = now_ms_;
    }
    int dados_fase() const { return dados_fase_; }    // 0 off, 1 discando, 2 ativo, 3 encerrando
    const ppp::Link& ppp_link() const { return ppp_; }
    const char* dados_erro() const { return dados_erro_; }
    void atender() { if (modem_.answer()) { lig_tipo_ = TipoLig::RECEBIDA; lig_ini_ = epoch_; } }
    void apagar_conversa(const char* peer) {
        for (size_t i = msgs_.size; i-- > 0;) if (contatos::same_phone(peer, msgs_[i].peer)) msgs_.erase(i);
        sujo_ = true;
    }
    void agenda_mudou() { sujo_ = true; }

    // Importa um arquivo .vcf/.csv do disco para a agenda.
    contatos::Book::ImportResult importar(const char* data, size_t n, bool csv, const char* origem) {
        contatos::Book::ImportResult r = csv ? agenda_.import_csv(data, n) : agenda_.import_vcf(data, n, origem);
        agenda_.sort_by_name(); sujo_ = true; return r;
    }
    void sincronizar(net::Stack& s, const char* base, const char* user, const char* pass) {
        sync_.configure(base, user, pass); sync_.start(s, &agenda_, "carddav"); sync_salvo_ = false;
    }

    // Para testes e para a vitrine: insere eventos sem rede/modem.
    void injetar_msg(const char* peer, const char* texto, bool saida, Via via, int64_t t, Estado e) {
        Msg m{}; kstd::strcpy_safe(m.peer, peer, sizeof(m.peer)); kstd::strcpy_safe(m.texto, texto, sizeof(m.texto));
        m.t = t; m.saida = saida; m.lida = saida; m.via = via; m.estado = e; msgs_.push(m); sujo_ = true;
    }
    void injetar_lig(const char* num, TipoLig tp, int64_t t, uint32_t dur) { Lig l{}; kstd::strcpy_safe(l.num, num, sizeof(l.num)); l.tipo = tp; l.t = t; l.dur_s = dur; ligs_.push(l); sujo_ = true; }
    void injetar_par(const char* num, const char* nome, uint32_t ip, int64_t t) { Par* p = slot(num); kstd::strcpy_safe(p->num, num, sizeof(p->num)); kstd::strcpy_safe(p->nome, nome, sizeof(p->nome)); p->ip = ip; p->visto = t; }
    void set_stack(net::Stack* s) { stack_ = s; }
    // Recebe um datagrama GiraLink (exposto para testes).
    void gl_input(uint32_t ip, const uint8_t* d, size_t n) {
        char b[800]; if (n >= sizeof(b)) n = sizeof(b) - 1; memcpy(b, d, n); b[n] = 0;
        if (!kstd::starts_with(b, "GLNK1|") || n < 9) return;
        char tipo = b[6];
        char* f[4]{}; int k = 0; char* p = b + 8;
        f[k++] = p;
        while (*p && k < 4) { if (*p == '|') { *p = 0; f[k++] = p + 1; } ++p; }   // o texto (4o campo) pode conter '|'
        if (k < 4) return;
        const char* num = f[0]; const char* nome = f[1]; uint32_t id = static_cast<uint32_t>(pi(f[2])); const char* txt = k >= 4 ? f[3] : "";
        if (!num[0] || contatos::same_phone(num, meu_numero())) return;   // eco do proprio anuncio
        Par* pr = slot(num);
        kstd::strcpy_safe(pr->num, num, sizeof(pr->num)); if (nome[0]) kstd::strcpy_safe(pr->nome, nome, sizeof(pr->nome));
        pr->ip = ip; pr->visto = epoch_;
        if (tipo == 'M') {
            Msg m{}; kstd::strcpy_safe(m.peer, num, sizeof(m.peer)); kstd::strcpy_safe(m.texto, txt, sizeof(m.texto));
            m.t = epoch_; m.id = id; m.via = Via::GIRALINK; m.estado = Estado::RECEBIDA; msgs_.push(m); limitar(); sujo_ = true;
            pr->digitando = false;
            if (stack_) gl_send(*stack_, ip, 'A', id, "");
            avisar(num, txt);
        } else if (tipo == 'A' || tipo == 'R') {
            for (size_t i = msgs_.size; i-- > 0;) {
                Msg& m = msgs_[i];
                if (m.saida && m.via == Via::GIRALINK && (tipo == 'R' ? true : m.id == id) && contatos::same_phone(m.peer, num)) {
                    Estado alvo = tipo == 'A' ? Estado::ENTREGUE : Estado::LIDA;
                    if (static_cast<int>(m.estado) < static_cast<int>(alvo)) { m.estado = alvo; sujo_ = true; }
                    if (tipo == 'A') break;
                }
            }
        } else if (tipo == 'T') { pr->digitando = true; pr->dig_t = epoch_; }
    }
    bool digitando_agora(const char* num) const { const Par* p = par(num); return p && p->digitando && epoch_ - p->dig_t < 6; }

    // ------------------------------------------------------------ persistencia
    void salvar() {
        sujo_ = false;
        if (!env_.fs) return;
        kbuf vcf; agenda_.export_vcf(vcf); escrever("agenda.vcf", vcf); vcf.release();
        kbuf m;
        m.append("#GiraOS mensagens v1\tmeu="); m.append(meu_num_); m.append("\n");
        for (size_t i = 0; i < msgs_.size; ++i) {
            const Msg& x = msgs_[i];
            m.append_i64(x.t); m.push('\t'); m.append(x.saida ? "S" : "E"); m.push('\t'); m.append_u64(static_cast<uint64_t>(x.estado)); m.push('\t');
            m.append(x.via == Via::GIRALINK ? "G" : "S"); m.push('\t'); m.append(x.lida ? "1" : "0"); m.push('\t'); m.append(x.peer); m.push('\t');
            for (const char* c = x.texto; *c; ++c) { if (*c == '\n') m.append("\\n"); else if (*c == '\t') m.append("\\t"); else if (*c == '\\') m.append("\\\\"); else m.push(*c); }
            m.push('\n');
        }
        escrever("mensagens.tsv", m); m.release();
        kbuf l;
        for (size_t i = 0; i < ligs_.size; ++i) { l.append_i64(ligs_[i].t); l.push('\t'); l.append_u64(static_cast<uint64_t>(ligs_[i].tipo)); l.push('\t'); l.append_u64(ligs_[i].dur_s); l.push('\t'); l.append(ligs_[i].num); l.push('\n'); }
        escrever("ligacoes.tsv", l); l.release();
    }
    void carregar() {
        if (!env_.fs) return;
        OmniFS& fs = *env_.fs;
        int dir = fs.resolve("/disco/telefonia", OmniFS::ROOT);
        if (dir < 0) return;
        int f = fs.find_child(dir, "agenda.vcf");
        if (f >= 0 && fs.node(f).size_bytes) { agenda_.import_vcf(fs.node(f).content, static_cast<size_t>(fs.node(f).size_bytes), "local"); agenda_.sort_by_name(); }
        f = fs.find_child(dir, "mensagens.tsv");
        if (f >= 0) linhas(fs.node(f).content, [&](char** c, int n) {
            if (n == 2 && kstd::starts_with(c[0], "#GiraOS")) { if (kstd::starts_with(c[1], "meu=")) kstd::strcpy_safe(meu_num_, c[1] + 4, sizeof(meu_num_)); return; }
            if (n < 7) return;
            Msg m{}; m.t = pi(c[0]); m.saida = c[1][0] == 'S'; m.estado = static_cast<Estado>(pi(c[2]) % 6);
            m.via = c[3][0] == 'G' ? Via::GIRALINK : Via::SMS; m.lida = c[4][0] == '1'; kstd::strcpy_safe(m.peer, c[5], sizeof(m.peer));
            size_t o = 0; for (const char* s = c[6]; *s && o + 1 < sizeof(m.texto); ++s) {
                if (*s == '\\' && s[1]) { ++s; m.texto[o++] = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s; } else m.texto[o++] = *s;
            }
            m.texto[o] = 0;
            if (m.estado == Estado::ENVIANDO) m.estado = Estado::FALHOU;   // envio interrompido por desligamento
            msgs_.push(m);
        });
        f = fs.find_child(dir, "ligacoes.tsv");
        if (f >= 0) linhas(fs.node(f).content, [&](char** c, int n) {
            if (n < 4) return;
            Lig l{}; l.t = pi(c[0]); l.tipo = static_cast<TipoLig>(pi(c[1]) % 3); l.dur_s = static_cast<uint32_t>(pi(c[2])); kstd::strcpy_safe(l.num, c[3], sizeof(l.num));
            ligs_.push(l);
        });
        sujo_ = false;
    }

private:
    static int64_t pi(const char* s) { int64_t v = 0; return kstd::parse_i64(s, v) ? v : 0; }
    template <typename F>
    static void linhas(const char* s, F&& fn) {
        if (!s) return;
        static char ln[1600];
        while (*s) {
            size_t n = 0; while (s[n] && s[n] != '\n') ++n;
            size_t m = n < sizeof(ln) - 1 ? n : sizeof(ln) - 1; memcpy(ln, s, m); ln[m] = 0;
            char* c[8]{}; int k = 0; c[k++] = ln;
            for (char* p = ln; *p && k < 8; ++p) if (*p == '\t') { *p = 0; c[k++] = p + 1; }
            fn(c, k);
            s += n; if (*s) ++s;
        }
    }
    void escrever(const char* nome, const kbuf& b) {
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/telefonia");
        if (dir < 0) return;
        int f = fs.find_child(dir, nome);
        if (f < 0) f = fs.create(dir, nome, false, "");
        if (f >= 0 && fs.write_bin(f, b.data ? b.data : "", b.size, false) == FsError::OK) persist_to_boot_volume(fs, env_.info, f);
    }
    void limitar() { while (msgs_.size > 4000) msgs_.erase(0); while (ligs_.size > 500) ligs_.erase(0); }
    void avisar(const char* num, const char* txt) {
        if (!env_.desk) return;
        char nome[64]; nome_de(num, nome, sizeof(nome));
        env_.desk->notify(nome, txt, Tone::ACCENT);
    }
    Par* slot(const char* num) {
        Par* livre = nullptr; Par* velho = &par_[0];
        for (Par& p : par_) {
            if (p.num[0] && contatos::same_phone(p.num, num)) return &p;
            if (!p.num[0] && !livre) livre = &p;
            if (p.visto < velho->visto) velho = &p;
        }
        Par* r = livre ? livre : velho; *r = Par{}; return r;
    }

    void dados(net::Stack& s, uint64_t now) {
        if (dados_fase_ == 0) return;
        if (modem_.in_data_mode()) ppp_.poll(now);
        if (dados_fase_ == 1) {
            if (modem_.in_data_mode() && ppp_.ip() == 0 && !ppp_open_sent_) { ppp_.open(now); ppp_open_sent_ = true; }
            if (ppp_.is_open()) {
                anterior_ = hal::net_nic();
                s.attach(&ppp_);
                s.set_static(ppp_.ip(), 0xFFFFFFFFu, ppp_.peer_ip(), ppp_.dns1());
                gl_bound_ = false; dados_fase_ = 2; dados_erro_[0] = 0;
            } else if (now - dados_t0_ > 45000) { kstd::strcpy_safe(dados_erro_, ppp_.fail_reason() && ppp_.fail_reason()[0] ? ppp_.fail_reason() : "sem resposta da operadora", sizeof(dados_erro_)); dados_desligar(); }
        } else if (dados_fase_ == 2) {
            if (!ppp_.is_open() || !modem_.in_data_mode()) { kstd::strcpy_safe(dados_erro_, "conexao de dados caiu", sizeof(dados_erro_)); dados_fase_ = 3; dados_t0_ = now; }
        }
        if (dados_fase_ == 3 && (!ppp_.is_open() || now - dados_t0_ > 3000)) {
            if (s.nic() == &ppp_) { s.attach(anterior_); if (anterior_) s.request_dhcp(); gl_bound_ = false; }
            modem_.data_ended(); ppp_open_sent_ = false; dados_fase_ = 0;
        }
    }

    // ------------------------------------------------------------ GiraLink
    // Datagrama: "GLNK1|<tipo>|<numero>|<nome>|<id>|<texto>"
    //   H = anuncio (broadcast a cada 30 s), M = mensagem, A = entregue,
    //   R = lida, T = digitando. A mensagem e reenviada ate 3 vezes sem A.
    bool gl_send(net::Stack& s, uint32_t ip, char tipo, uint32_t id, const char* txt) {
        if (!s.ip()) return false;
        char b[760] = "GLNK1|"; size_t n = 6;
        b[n++] = tipo; b[n] = 0;
        kstd::strcat_safe(b, "|", sizeof(b)); kstd::strcat_safe(b, meu_numero(), sizeof(b));
        kstd::strcat_safe(b, "|", sizeof(b)); kstd::strcat_safe(b, meu_nome_, sizeof(b));
        kstd::strcat_safe(b, "|", sizeof(b)); kstd::cat_u64(b, id, sizeof(b));
        kstd::strcat_safe(b, "|", sizeof(b)); kstd::strcat_safe(b, txt, sizeof(b));
        return static_cast<int8_t>(s.udp_send(ip, GIRALINK_PORT, GIRALINK_PORT, reinterpret_cast<const uint8_t*>(b), kstd::strlen(b))) >= 0;
    }
    static void gl_rx(void* ctx, uint32_t src, uint16_t, uint16_t, const uint8_t* d, size_t n) { static_cast<Central*>(ctx)->gl_input(src, d, n); }
    void giralink(net::Stack& s) {
        stack_ = &s;
        if (!s.ip()) return;
        if (!gl_bound_) gl_bound_ = s.udp_bind(GIRALINK_PORT, &Central::gl_rx, this);
        if (!meu_num_[0] && !st().numero[0]) {   // sem chip: identidade estavel derivada do IP local
            kstd::strcpy_safe(meu_num_, "+55000", sizeof(meu_num_)); kstd::cat_u64(meu_num_, s.ip() & 0xFFFFFF, sizeof(meu_num_));
        }
        if (now_ms_ - anuncio_ms_ >= 30000 || !anuncio_ms_) {
            anuncio_ms_ = now_ms_ ? now_ms_ : 1;
            uint32_t bc = s.mask() ? (s.ip() | ~s.mask()) : 0xFFFFFFFFu;
            gl_send(s, bc, 'H', 0, "");
        }
    }

    // ------------------------------------------------------------ eventos do modem
    static void on_sms(void* ctx, const char* from, const char* text, const sms::Deliver&) {
        Central& c = *static_cast<Central*>(ctx);
        char e[24]; if (!operadoras::normaliza_e164(from, c.modem_.ddd(), e, sizeof(e))) kstd::strcpy_safe(e, from, sizeof(e));
        Msg m{}; kstd::strcpy_safe(m.peer, e, sizeof(m.peer)); kstd::strcpy_safe(m.texto, text, sizeof(m.texto));
        m.t = c.epoch_; m.estado = Estado::RECEBIDA; m.via = Via::SMS; c.msgs_.push(m); c.limitar(); c.sujo_ = true;
        c.avisar(e, text);
    }
    static void on_sent(void* ctx, uint32_t id, bool ok) {
        Central& c = *static_cast<Central*>(ctx);
        for (size_t i = c.msgs_.size; i-- > 0;) if (c.msgs_[i].saida && c.msgs_[i].via == Via::SMS && c.msgs_[i].id == id) { c.msgs_[i].estado = ok ? Estado::ENVIADA : Estado::FALHOU; c.sujo_ = true; break; }
    }
    static void on_ussd(void* ctx, const char* t) { Central& c = *static_cast<Central*>(ctx); kstd::strcpy_safe(c.ussd_, t, sizeof(c.ussd_)); if (c.env_.desk) c.env_.desk->notify("Operadora", t, Tone::NORMAL); }
    static void on_call(void* ctx, modem::Call st, const char* num) {
        Central& c = *static_cast<Central*>(ctx);
        if (st == modem::Call::RECEBENDO) {
            c.lig_tipo_ = TipoLig::PERDIDA; c.lig_ini_ = 0;
            if (!operadoras::normaliza_e164(num, c.modem_.ddd(), c.lig_num_, sizeof(c.lig_num_))) kstd::strcpy_safe(c.lig_num_, num, sizeof(c.lig_num_));
            char nome[64]; c.nome_de(c.lig_num_, nome, sizeof(nome));
            if (c.env_.desk) { c.env_.desk->notify("Chamada recebida", nome, Tone::ACCENT); c.env_.desk->open_app(WIN_TELEFONE); }
        } else if (st == modem::Call::ATIVA && !c.lig_ini_) c.lig_ini_ = c.epoch_;
        else if (st == modem::Call::ENCERRADA || st == modem::Call::LIVRE) {
            if (!c.lig_num_[0]) return;
            Lig l{}; kstd::strcpy_safe(l.num, c.lig_num_, sizeof(l.num)); l.t = c.epoch_; l.tipo = c.lig_tipo_;
            l.dur_s = c.lig_ini_ && c.epoch_ > c.lig_ini_ ? static_cast<uint32_t>(c.epoch_ - c.lig_ini_) : 0;
            c.ligs_.push(l); c.limitar(); c.sujo_ = true; c.lig_num_[0] = 0; c.lig_ini_ = 0;
        }
    }

    AppEnv env_{};
    bool attached_ = false, tem_porta_ = false, sujo_ = false, gl_bound_ = false, sync_salvo_ = true;
    Uart uart_;
    modem::Modem modem_;
    contatos::Book agenda_;
    carddav::Sync sync_;
    kvec<Msg> msgs_;
    kvec<Lig> ligs_;
    Par par_[16]{};
    net::Stack* stack_ = nullptr;
    uint64_t now_ms_ = 0, salvo_ms_ = 0, anuncio_ms_ = 0, dig_ms_ = 0;
    int64_t epoch_ = 0, lig_ini_ = 0;
    TipoLig lig_tipo_ = TipoLig::FEITA;
    char lig_num_[24]{}, meu_num_[24]{}, meu_nome_[48] = "GiraOS", ussd_[200]{};
    uint32_t gl_id_ = 0;
    ppp::Link ppp_;
    net::Nic* anterior_ = nullptr;
    int dados_fase_ = 0; uint64_t dados_t0_ = 0; bool ppp_open_sent_ = false; char dados_erro_[64]{};
};

inline Central& central() { static Central c; return c; }

} // namespace telefonia
