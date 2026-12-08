#pragma once
// Pilha de rede do GiraOS (v1.2): Ethernet II, ARP, IPv4, ICMP, UDP, TCP
// (lado cliente), cliente DHCP e resolvedor DNS. HTTP fica em net/http.hpp.
//
// Modelo de execucao: tudo por polling a partir do laco principal do kernel
// (Stack::poll). Nao ha interrupcoes nem threads; nenhuma funcao bloqueia.
// Memoria: buffers fixos dentro do objeto (sem alocacao dinamica).
//
// Decisoes de seguranca:
//   * todo quadro recebido e validado (tamanhos, somas IPv4/ICMP/UDP);
//   * fragmentos IPv4 sao descartados (sem remontagem = sem a classe de
//     ataques de remontagem);
//   * eco ICMP so e respondido para enderecos unicast nossos (nada de
//     "smurf" via broadcast);
//   * respostas DHCP/DNS precisam casar xid/id, porta e servidor esperados.
#include "proto.hpp"
#include "nic.hpp"
#include "ipv4_reasm.hpp"
#include "dhcp.hpp"
#include "dns.hpp"
#include "ipv6.hpp"
#include "../kernel/crypto/random.hpp"

namespace net {

struct Stats {
    uint64_t rx_frames = 0, tx_frames = 0, rx_bytes = 0, tx_bytes = 0;
    uint64_t rx_dropped = 0;        // formato invalido, destino alheio ou protocolo sem tratamento
    uint64_t rx_bad_checksum = 0;   // IPv4, ICMP ou UDP com soma errada
    uint64_t rx_fragments = 0;      // fragmentos IPv4 descartados
    uint64_t tx_failed = 0;         // placa sem espaco, sem rota ou pacote grande demais
    uint64_t arp_queued = 0;        // pacotes que esperaram resolucao ARP
    uint64_t arp_dropped = 0;       // pacotes descartados por ARP sem resposta ou fila cheia
    uint64_t echo_answered = 0;     // pings recebidos e respondidos
};

enum class DhcpState : uint8_t { OFF, INIT, SELECTING, REQUESTING, BOUND, RENEWING, REBINDING };

inline const char* dhcp_state_str(DhcpState s) {
    switch (s) {
        case DhcpState::OFF:        return "desligado (configuracao manual)";
        case DhcpState::INIT:       return "iniciando";
        case DhcpState::SELECTING:  return "procurando servidor (DISCOVER)";
        case DhcpState::REQUESTING: return "solicitando endereco (REQUEST)";
        case DhcpState::BOUND:      return "concedido";
        case DhcpState::RENEWING:   return "renovando";
        case DhcpState::REBINDING:  return "religando (qualquer servidor)";
    }
    return "?";
}

enum class SendStatus : int8_t { SENT = 0, QUEUED = 1, NO_NIC = -1, NO_ROUTE = -2, TOO_BIG = -3, NIC_BUSY = -4 };

inline const char* send_status_str(SendStatus s) {
    switch (s) {
        case SendStatus::SENT:     return "enviado";
        case SendStatus::QUEUED:   return "aguardando ARP";
        case SendStatus::NO_NIC:   return "sem placa de rede";
        case SendStatus::NO_ROUTE: return "sem rota para o destino";
        case SendStatus::TOO_BIG:  return "pacote grande demais";
        case SendStatus::NIC_BUSY: return "fila de envio da placa cheia";
    }
    return "?";
}

enum class Resolve : uint8_t { DONE, PENDING, FAILED };

enum class TcpState : uint8_t { CLOSED, SYN_SENT, ESTABLISHED, FIN_WAIT_1, FIN_WAIT_2, CLOSE_WAIT, CLOSING, LAST_ACK, TIME_WAIT };

inline const char* tcp_state_str(TcpState s) {
    switch (s) {
        case TcpState::CLOSED:      return "fechada";
        case TcpState::SYN_SENT:    return "conectando";
        case TcpState::ESTABLISHED: return "estabelecida";
        case TcpState::FIN_WAIT_1:  return "fechando (FIN enviado)";
        case TcpState::FIN_WAIT_2:  return "fechando (aguardando servidor)";
        case TcpState::CLOSE_WAIT:  return "servidor fechou";
        case TcpState::CLOSING:     return "fechando (simultaneo)";
        case TcpState::LAST_ACK:    return "fechando (ultimo ACK)";
        case TcpState::TIME_WAIT:   return "TIME_WAIT";
    }
    return "?";
}

struct TcpStats {
    uint64_t segs_in = 0, segs_out = 0, retransmits = 0, rst_sent = 0, rst_in = 0;
    uint64_t bad_checksum = 0, out_of_order = 0, zero_window = 0, connects = 0;
};
enum class PingState : uint8_t { NONE, WAITING, REPLIED, UNREACHABLE, CORRUPT };

// Recebe datagramas de uma porta UDP ligada com udp_bind.
using UdpHandler = void (*)(void* ctx, uint32_t src_ip, uint16_t src_port, uint16_t dst_port, const uint8_t* data, size_t len);

enum : uint8_t { ARP_FREE = 0, ARP_PENDING = 1, ARP_RESOLVED = 2 };
struct ArpEntry {
    uint32_t ip = 0;
    uint8_t  mac[6] = {};
    uint8_t  state = ARP_FREE;
    uint8_t  tries = 0;
    uint64_t expires_us = 0;      // RESOLVED: validade
    uint64_t next_try_us = 0;     // PENDING: proxima retransmissao
};

class Stack {
public:
    static constexpr int ARP_N = 16, ARP_QUEUE_N = 4, ARP_TRIES = 3;
    static constexpr int UDP_N = 12, DNS_CACHE_N = 16, DNS_Q_N = 4, DNS_TRIES = 3, PING_N = 32, LOOP_N = 2;
    static constexpr uint64_t SEC = 1000000;
    static constexpr uint64_t ARP_RETRY_US = SEC;
    static constexpr uint64_t DNS_NEG_TTL_US = 30 * SEC;

    // ------------------------------------------------------------ ciclo de vida
    // Liga a pilha a uma placa (ou nullptr) e inicia o DHCP.
    void attach(Nic* nic) {
        reset();
        nic_ = nic;
        if (!nic_) return;
        memcpy(mac_, nic_->mac(), 6);
        uint64_t seed = 0x9E3779B97F4A7C15ULL;
        for (int i = 0; i < 6; ++i) seed = (seed ^ mac_[i]) * 0x100000001B3ULL;
        rng_ = seed ^ now_us_ ^ reinterpret_cast<uintptr_t>(this);
        ping_id_ = static_cast<uint16_t>(rand() % 57344);   // fora da faixa do NAPT (net/router.hpp)
        next_port_ = static_cast<uint16_t>(49152 + rand() % 8192);
        link_ = nic_->link_up();
        ipv6_.reset(mac_);
        dhcp_state_ = DhcpState::INIT;
        dhcp_next_us_ = 0;
        udp_bind(dhcp::CLIENT_PORT, &Stack::dhcp_rx, this);
    }

    // Processa quadros recebidos e temporizadores. Retorna quadros tratados.
    int poll(uint64_t now_us) {
        if (now_us > now_us_) now_us_ = now_us;
        if (!nic_) return 0;
        int n = 0;
        for (; n < 32; ++n) {
            size_t len = nic_->recv(rxf_, sizeof(rxf_));
            if (!len) break;
            input(rxf_, len);
        }
        for (int i = 0; i < LOOP_N; ++i) {           // entrega local (127.0.0.0/8 e o proprio IP)
            int k = -1;
            for (int j = 0; j < LOOP_N; ++j) if (loop_[j].len && (k < 0 || loop_[j].seq < loop_[k].seq)) k = j;
            if (k < 0) break;
            size_t len = loop_[k].len;
            memcpy(lpkt_, loop_[k].pkt, len);
            loop_[k].len = 0;
            ip_input(lpkt_, len, true);
            ++n;
        }
        link_tick();
        if (link_ && !ipv6_.rs_sent()) {
            size_t rlen = ipv6_.build_rs(txf_, sizeof(txf_));
            if (rlen && nic_->send(txf_, rlen)) { ++stats_.tx_frames; stats_.tx_bytes += rlen; }
        }
        arp_tick();
        dhcp_tick();
        dns_tick();
        tcp_tick();
        return n;
    }

    // Entrega um quadro Ethernet recebido (a placa chama via poll; os testes
    // usam direto para injetar quadros arbitrarios).
    void input(const uint8_t* f, size_t len) {
        crypto::rng().add_timing(now_us_ ^ (static_cast<uint64_t>(len) << 48) ^ (len >= 14 ? rd32(f + len - 4) : 0));   // jitter de chegada
        ++stats_.rx_frames;
        stats_.rx_bytes += len;
        if (len < ETH_HDR || len > ETH_MAX) { ++stats_.rx_dropped; return; }
        bool ipv6_mcast = (f[0] == 0x33 && f[1] == 0x33);
        if (!mac_eq(f, mac_) && !mac_is_broadcast(f) && !ipv6_mcast) { ++stats_.rx_dropped; return; }
        uint16_t type = rd16(f + 12);
        if (type == ETH_ARP) arp_input(f + ETH_HDR, len - ETH_HDR);
        else if (type == ETH_IPV4) ip_input(f + ETH_HDR, len - ETH_HDR, false);
        else if (type == ETH_IPV6) {
            size_t rlen = ipv6_.on_rx(f + 6, f + ETH_HDR, len - ETH_HDR, now_us_, txf_, sizeof(txf_));
            if (rlen && nic_ && nic_->send(txf_, rlen)) { ++stats_.tx_frames; stats_.tx_bytes += rlen; }
        } else ++stats_.rx_dropped;
    }

    // ------------------------------------------------------------ estado
    bool        has_nic() const { return nic_ != nullptr; }
    Nic*        nic() const { return nic_; }
    bool        link() const { return nic_ && link_; }
    bool        up() const { return link() && ip_ != 0; }
    const char* nic_name() const { return nic_ ? nic_->name() : "Nenhuma placa de rede suportada (virtio-net / Intel e1000) encontrada"; }
    uint32_t    ip() const { return ip_; }
    uint32_t    mask() const { return mask_; }
    uint32_t    gateway() const { return gw_; }
    uint32_t    dns() const { return dns_; }
    const uint8_t* mac() const { return mac_; }
    const Stats& stats() const { return stats_; }
    uint64_t    now_us() const { return now_us_; }
    const Ipv6State& ipv6() const { return ipv6_; }
    Ipv6State&  ipv6_mut() { return ipv6_; }
    bool        ping6(const Ipv6Addr& dst, uint16_t seq) {
        if (!nic_ || !link_) return false;
        size_t len = ipv6_.build_ping(txf_, sizeof(txf_), dst, ping_id_, seq, now_us_);
        if (!len) {
            // Dispara Neighbor Solicitation para resolver o MAC do destino/roteador
            Ipv6Addr nh = (dst.b[0] == 0xFE && (dst.b[1] & 0xC0) == 0x80) ? dst : (ipv6_.router().is_zero() ? dst : ipv6_.router());
            size_t ns = ipv6_.build_ns(txf_, sizeof(txf_), nh);
            if (ns && nic_->send(txf_, ns)) { ++stats_.tx_frames; stats_.tx_bytes += ns; }
            return false;
        }
        if (nic_->send(txf_, len)) { ++stats_.tx_frames; stats_.tx_bytes += len; return true; }
        return false;
    }
    // Relogio de parede (validade de certificados): segundos desde 1970, 0 = desconhecido.
    void        set_epoch_base(int64_t e) { epoch_base_ = e; }
    int64_t     epoch_now() const { return epoch_base_ ? epoch_base_ + static_cast<int64_t>(now_us_ / SEC) : 0; }

    // ------------------------------------------------------------ DHCP
    void request_dhcp() { ++dhcp_requests_; renew_dhcp(); }
    uint32_t dhcp_requests() const { return dhcp_requests_; }
    DhcpState dhcp_state() const { return dhcp_state_; }
    uint32_t dhcp_server() const { return dhcp_server_; }
    uint32_t dhcp_naks() const { return dhcp_naks_; }
    uint32_t dhcp_bad() const { return dhcp_bad_; }
    uint32_t dhcp_xid() const { return dhcp_xid_; }
    uint64_t lease_remaining_s() const { return dhcp_expire_us_ > now_us_ ? (dhcp_expire_us_ - now_us_) / SEC : 0; }
    uint64_t renew_in_s() const { return dhcp_t1_us_ > now_us_ ? (dhcp_t1_us_ - now_us_) / SEC : 0; }

    // Forca a renovacao: com concessao ativa vai a RENEWING (REQUEST unicast
    // ao servidor); sem concessao, recomeca do DISCOVER.
    void renew_dhcp() {
        if (!nic_) return;
        if (dhcp_state_ == DhcpState::BOUND || dhcp_state_ == DhcpState::RENEWING || dhcp_state_ == DhcpState::REBINDING) {
            dhcp_state_ = DhcpState::RENEWING;
            dhcp_xid_ = static_cast<uint32_t>(rand());
            if (dhcp_t2_us_ <= now_us_) dhcp_t2_us_ = now_us_ + (dhcp_expire_us_ > now_us_ ? (dhcp_expire_us_ - now_us_) / 2 : 0);
        } else {
            dhcp_state_ = DhcpState::INIT;
        }
        dhcp_tries_ = 0;
        dhcp_next_us_ = now_us_;
    }

    // Configuracao manual (desliga o DHCP).
    void set_static(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns) {
        dhcp_state_ = DhcpState::OFF;
        apply_config(ip, mask, gw, dns);
    }

    // ------------------------------------------------------------ UDP
    bool udp_bind(uint16_t port, UdpHandler fn, void* ctx) {
        if (!port || !fn) return false;
        int free_slot = -1;
        for (int i = 0; i < UDP_N; ++i) {
            if (udp_[i].port == port) return false;
            if (!udp_[i].port && free_slot < 0) free_slot = i;
        }
        if (free_slot < 0) return false;
        udp_[free_slot] = {port, fn, ctx};
        return true;
    }
    void udp_unbind(uint16_t port) { for (int i = 0; i < UDP_N; ++i) if (udp_[i].port == port) udp_[i] = {}; }
    bool udp_bound(uint16_t port) const { for (int i = 0; i < UDP_N; ++i) if (udp_[i].port == port) return true; return false; }

    uint16_t ephemeral_port() {
        // 49152..57343: a faixa 57344..65535 fica reservada ao NAPT do roteador
        // (net/router.hpp), para que conexoes locais e traduzidas nunca colidam.
        uint16_t start = static_cast<uint16_t>(49152 + (rand() & 8191u));
        for (uint16_t off = 0; off < 8192; ++off) {
            uint16_t p = static_cast<uint16_t>(49152 + ((start - 49152 + off) & 8191u));
            if (!udp_bound(p) && !tcp_port_used(p)) return p;
        }
        return 0;
    }

    SendStatus udp_send(uint32_t dst, uint16_t sport, uint16_t dport, const uint8_t* data, size_t len) {
        if (len > IP_MAX_PAYLOAD - UDP_HDR) { ++stats_.tx_failed; return SendStatus::TOO_BIG; }
        size_t total = UDP_HDR + len;
        wr16(seg_, sport); wr16(seg_ + 2, dport); wr16(seg_ + 4, static_cast<uint16_t>(total)); wr16(seg_ + 6, 0);
        if (len) memmove(seg_ + UDP_HDR, data, len);
        wr16(seg_ + 6, udp_checksum(ip_, dst, seg_, total));
        return ip_send(dst, PROTO_UDP, seg_, total);
    }

    // ------------------------------------------------------------ TCP (RFC 9293, lado cliente)
    // Recebimento so em ordem (fora de ordem: descarta e reconhece rcv_nxt);
    // retransmissao go-back-N com RTO da RFC 6298 e regra de Karn; janela
    // anunciada = espaco livre no buffer de recepcao (sem escala de janela).
    static constexpr int TCP_N = 4;
    static constexpr size_t TCP_RX = 32768, TCP_TX = 4096;
    static constexpr int TCP_SYN_RETRIES = 4, TCP_RETRIES = 7;
    static constexpr uint64_t TCP_RTO_MIN = 200000, TCP_RTO_MAX = 16 * SEC, TCP_TIME_WAIT = 2 * SEC;

    // Abre uma conexao. Retorna o identificador (>= 0) ou -1 sem rede / -2 sem soquete livre.
    int tcp_connect(uint32_t ip, uint16_t port) {
        if (!up() || !port) return -1;
        int id = -1;
        for (int i = 0; i < TCP_N; ++i) if (!tcb_[i].owned) { id = i; break; }
        if (id < 0) {
            // v2.1: sem soquete livre, reutiliza o TIME_WAIT mais antigo.
            // Sem isto, requisicoes sequenciais esgotam os 4 soquetes: cada
            // fechamento ativo retém o soquete por TCP_TIME_WAIT (2 s) e o
            // navegador falha no 5o fetch com "conexoes demais abertas".
            // O reuso é seguro aqui: o ISN é sorteado a cada conexao e o
            // recebimento só aceita segmentos em ordem (segmentos velhos do
            // par, com sequencia antiga, sao descartados).
            uint64_t oldest = ~0ULL;
            for (int i = 0; i < TCP_N; ++i)
                if (tcb_[i].state == TcpState::TIME_WAIT && tcb_[i].tw_until < oldest) { oldest = tcb_[i].tw_until; id = i; }
            if (id < 0) return -2;
        }
        uint16_t lp = ephemeral_port();
        if (!lp) return -2;
        Tcb& t = tcb_[id];
        tcb_reset(t);
        t.owned = true;
        t.rip = ip; t.rport = port; t.lport = lp;
        t.iss = static_cast<uint32_t>(rand());
        t.snd_una = t.iss; t.snd_nxt = t.iss + 1;
        t.state = TcpState::SYN_SENT;
        t.rto_us = SEC;
        t.rtx_at = now_us_ + t.rto_us;
        t.rtt_on = true; t.rtt_seq = t.iss; t.rtt_t0 = now_us_;
        ++tcp_stats_.connects;
        tcp_send_seg(t, TCP_SYN, t.iss, nullptr, 0);
        return id;
    }
    TcpState tcp_state(int id) const { return valid_tcb(id) ? tcb_[id].state : TcpState::CLOSED; }
    const char* tcp_error(int id) const { return valid_tcb(id) ? tcb_[id].error : "soquete invalido"; }
    size_t tcp_available(int id) const { return valid_tcb(id) ? tcb_[id].rx_len : 0; }
    bool tcp_eof(int id) const { return !valid_tcb(id) || (tcb_[id].peer_fin && tcb_[id].rx_len == 0); }
    uint16_t tcp_window(int id) const { return valid_tcb(id) ? tcp_rwnd(tcb_[id]) : 0; }
    uint32_t tcp_rto_us(int id) const { return valid_tcb(id) ? static_cast<uint32_t>(tcb_[id].rto_us) : 0; }
    const TcpStats& tcp_stats() const { return tcp_stats_; }

    // Enfileira dados para envio; retorna quantos bytes couberam no buffer.
    size_t tcp_write(int id, const void* data, size_t n) {
        if (!valid_tcb(id)) return 0;
        Tcb& t = tcb_[id];
        if ((t.state != TcpState::ESTABLISHED && t.state != TcpState::CLOSE_WAIT) || t.fin_queued) return 0;
        size_t room = TCP_TX - t.tx_len;
        if (n > room) n = room;
        memcpy(t.tx + t.tx_len, data, n);
        t.tx_len += static_cast<uint32_t>(n);
        tcp_output(t);
        return n;
    }

    // Retira dados recebidos; reabre a janela anunciada quando libera espaco.
    size_t tcp_read(int id, void* out, size_t n) {
        if (!valid_tcb(id)) return 0;
        Tcb& t = tcb_[id];
        uint16_t before = tcp_rwnd(t);
        size_t got = 0;
        uint8_t* o = static_cast<uint8_t*>(out);
        while (got < n && t.rx_len) {
            size_t chunk = TCP_RX - t.rx_head;
            if (chunk > t.rx_len) chunk = t.rx_len;
            if (chunk > n - got) chunk = n - got;
            memcpy(o + got, t.rx + t.rx_head, chunk);
            got += chunk;
            t.rx_head = static_cast<uint32_t>((t.rx_head + chunk) % TCP_RX);
            t.rx_len -= static_cast<uint32_t>(chunk);
        }
        uint16_t after = tcp_rwnd(t);
        bool open = t.state == TcpState::ESTABLISHED || t.state == TcpState::FIN_WAIT_1 || t.state == TcpState::FIN_WAIT_2;
        if (open && got && (before == 0 || (before < TCP_RX / 2 && after >= TCP_RX / 2)))
            tcp_send_seg(t, TCP_ACK, t.snd_nxt, nullptr, 0);         // atualizacao de janela
        return got;
    }

    // Fechamento normal (FIN depois dos dados pendentes). O soquete e
    // liberado sozinho quando a conexao termina.
    void tcp_close(int id) {
        if (!valid_tcb(id)) return;
        Tcb& t = tcb_[id];
        t.app_closed = true;
        switch (t.state) {
            case TcpState::CLOSED:
            case TcpState::SYN_SENT:
            case TcpState::TIME_WAIT:
                t.state = TcpState::CLOSED; t.owned = false; break;
            case TcpState::ESTABLISHED:
            case TcpState::CLOSE_WAIT:
                t.fin_queued = true; tcp_output(t); break;
            default: break;                                   // ja fechando
        }
    }
    // Encerra na hora (RST) e libera o soquete.
    void tcp_abort(int id) {
        if (!valid_tcb(id)) return;
        Tcb& t = tcb_[id];
        if (t.state != TcpState::CLOSED && t.state != TcpState::SYN_SENT && t.state != TcpState::TIME_WAIT)
            tcp_send_rst(t.rip, t.lport, t.rport, t.snd_nxt, 0, false);
        t.state = TcpState::CLOSED;
        t.owned = false;
    }

    // ------------------------------------------------------------ ICMP eco
    SendStatus ping_send(uint32_t dst, uint16_t seq, size_t payload = 56) {
        if (payload > IP_MAX_PAYLOAD - ICMP_HDR) payload = IP_MAX_PAYLOAD - ICMP_HDR;
        uint8_t* p = seg_;
        p[0] = ICMP_ECHO_REQUEST; p[1] = 0; wr16(p + 2, 0);
        wr16(p + 4, ping_id_); wr16(p + 6, seq);
        for (size_t i = 0; i < payload; ++i) p[ICMP_HDR + i] = static_cast<uint8_t>(0x10 + i + seq);
        wr16(p + 2, checksum(p, ICMP_HDR + payload));
        PingSlot& s = ping_[seq % PING_N];
        s = {seq, PingState::WAITING, 0, dst, now_us_, 0, static_cast<uint16_t>(payload)};
        SendStatus r = ip_send(dst, PROTO_ICMP, p, ICMP_HDR + payload);
        if (static_cast<int8_t>(r) < 0) s.state = PingState::NONE;
        return r;
    }
    PingState ping_state(uint16_t seq, uint32_t* rtt_us = nullptr, uint8_t* ttl = nullptr) const {
        const PingSlot& s = ping_[seq % PING_N];
        if (s.seq != seq) return PingState::NONE;
        if (rtt_us) *rtt_us = s.rtt_us;
        if (ttl) *ttl = s.ttl;
        return s.state;
    }

    // ------------------------------------------------------------ DNS
    // Nao bloqueia: devolve PENDING ate a resposta chegar (chame de novo).
    Resolve resolve(const char* name, uint32_t& ip, const char** err = nullptr) {
        const char* e = nullptr;
        Resolve r = resolve_impl(name, ip, e);
        if (err) *err = e;
        return r;
    }
    void dns_flush() { for (int i = 0; i < DNS_CACHE_N; ++i) dcache_[i].used = 0; }
    uint32_t dns_queries_sent() const { return dns_sent_; }
    uint32_t dns_cache_hits() const { return dns_hits_; }

    // ------------------------------------------------------------ ARP
    const ArpEntry* arp_table() const { return arp_; }
    bool arp_lookup(uint32_t ip, uint8_t* mac_out) const {
        for (int i = 0; i < ARP_N; ++i)
            if (arp_[i].state == ARP_RESOLVED && arp_[i].ip == ip) { if (mac_out) memcpy(mac_out, arp_[i].mac, 6); return true; }
        return false;
    }
    void set_arp_ttl_us(uint64_t t) {
        arp_ttl_us_ = t ? t : 1;
        for (auto& e : arp_)                              // vale tambem para o que ja esta no cache
            if (e.state == ARP_RESOLVED && e.expires_us > now_us_ + arp_ttl_us_) e.expires_us = now_us_ + arp_ttl_us_;
    }
    int arp_queue_len() const { int n = 0; for (int i = 0; i < ARP_QUEUE_N; ++i) n += aq_[i].used; return n; }

    // ------------------------------------------------------------ IPv4
    // `src` 0 = endereco configurado (respostas usam o endereco que foi chamado).
    SendStatus ip_send(uint32_t dst, uint8_t proto, const uint8_t* payload, size_t len, uint32_t src = 0) {
        if (!nic_) return SendStatus::NO_NIC;
        if (len > IP_MAX_PAYLOAD) { ++stats_.tx_failed; return SendStatus::TOO_BIG; }
        size_t tot = IP_HDR + len;
        uint8_t* h = ippkt_;
        h[0] = 0x45; h[1] = 0;
        wr16(h + 2, static_cast<uint16_t>(tot));
        wr16(h + 4, ip_id_++);
        wr16(h + 6, 0x4000);                         // DF: nunca fragmentamos
        h[8] = 64; h[9] = proto;
        wr16(h + 10, 0);
        wr32(h + 12, src ? src : ip_); wr32(h + 16, dst);
        wr16(h + 10, checksum(h, IP_HDR));
        memcpy(h + IP_HDR, payload, len);

        return route_send(h, tot, dst);
    }

    // Envia um datagrama IPv4 JA montado (cabecalho valido), usado pelo NAPT
    // do roteador: escolhe o proximo salto e resolve ARP como ip_send.
    SendStatus ip_send_raw(const uint8_t* pkt, size_t tot) {
        if (!nic_) return SendStatus::NO_NIC;
        if (tot < IP_HDR || tot > ETH_MTU) { ++stats_.tx_failed; return SendStatus::TOO_BIG; }
        memcpy(ippkt_, pkt, tot);
        return route_send(ippkt_, tot, rd32(pkt + 16));
    }

    // Gancho de encaminhamento: recebe todo datagrama IPv4 integro que chega
    // pela placa (antes da entrega local). true = consumido pelo gancho.
    using IpHook = bool (*)(void* ctx, const uint8_t* pkt, size_t len);
    void set_ip_hook(IpHook fn, void* ctx) { hook_ = fn; hook_ctx_ = ctx; }

private:
    SendStatus route_send(uint8_t* h, size_t tot, uint32_t dst) {
        if ((dst >> 24) == 127 || (ip_ && dst == ip_)) return loop_enqueue(h, tot);
        if (dst == IP_BROADCAST || (ip_ && mask_ && dst == (ip_ | ~mask_))) return eth_send(MAC_BROADCAST, ETH_IPV4, h, tot);
        if (!ip_ || !link_) { ++stats_.tx_failed; return SendStatus::NO_ROUTE; }
        uint32_t hop = ((dst & mask_) == (ip_ & mask_)) ? dst : gw_;
        if (!hop) { ++stats_.tx_failed; return SendStatus::NO_ROUTE; }
        uint8_t m[6];
        if (arp_lookup(hop, m)) return eth_send(m, ETH_IPV4, h, tot);
        arp_enqueue(hop, h, tot);
        return SendStatus::QUEUED;
    }

    struct UdpBind { uint16_t port = 0; UdpHandler fn = nullptr; void* ctx = nullptr; };
    struct ArpQueued { uint8_t used = 0; uint32_t hop = 0; uint16_t len = 0; uint64_t t = 0; uint8_t pkt[ETH_MTU]{}; };
    struct LoopPkt { uint16_t len = 0; uint64_t seq = 0; uint8_t pkt[ETH_MTU]{}; };
    struct PingSlot { uint16_t seq = 0; PingState state = PingState::NONE; uint8_t ttl = 0; uint32_t dst = 0; uint64_t sent_us = 0; uint32_t rtt_us = 0; uint16_t payload = 0; };
    struct DnsCache { uint8_t used = 0, negative = 0; uint32_t ip = 0; uint64_t expires_us = 0; char name[dns::NAME_MAX + 1]{}; };
    enum : uint8_t { DQ_FREE = 0, DQ_PENDING = 1, DQ_OK = 2, DQ_FAIL = 3 };
    struct DnsQuery { uint8_t state = DQ_FREE, tries = 0; uint16_t id = 0, port = 0; uint32_t ip = 0; uint64_t next_us = 0, done_us = 0; const char* err = nullptr; char name[dns::NAME_MAX + 1]{}; };

    // ------------------------------------------------------------ utilitarios
    uint64_t rand() {                                // CSPRNG ChaCha20 (RFC 6528 / RFC 5452)
        crypto::Rng& r = crypto::rng();
        if (r.strength() == crypto::Rng::Strength::NONE) r.seed_hardware(nullptr, 0);
        return r.u64();
    }

    void reset() {
        nic_ = nullptr;
        ip_ = mask_ = gw_ = dns_ = 0;
        memset(mac_, 0, sizeof(mac_));
        stats_ = Stats{};
        link_ = false;
        ip_id_ = 1;
        arp_ttl_us_ = 60 * SEC;
        for (auto& e : arp_) e = ArpEntry{};
        for (auto& q : aq_) q.used = 0;
        for (auto& l : loop_) l.len = 0;
        loop_seq_ = 0;
        for (auto& u : udp_) u = UdpBind{};
        for (auto& p : ping_) p = PingSlot{};
        for (auto& c : dcache_) c.used = 0;
        for (auto& q : dq_) q.state = DQ_FREE;
        for (auto& t : tcb_) { tcb_reset(t); t.owned = false; }
        tcp_stats_ = TcpStats{};
        dns_sent_ = dns_hits_ = 0;
        dhcp_state_ = DhcpState::OFF;
        dhcp_xid_ = dhcp_offer_ = dhcp_server_ = 0;
        dhcp_tries_ = 0;
        dhcp_next_us_ = dhcp_start_us_ = dhcp_t1_us_ = dhcp_t2_us_ = dhcp_expire_us_ = 0;
        dhcp_requests_ = dhcp_naks_ = dhcp_bad_ = 0;
    }

    void apply_config(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns_ip) {
        bool changed = ip != ip_ || mask != mask_;
        ip_ = ip; mask_ = mask; gw_ = gw; dns_ = dns_ip;
        if (changed) {
            for (auto& e : arp_) e = ArpEntry{};       // vizinhanca antiga nao vale mais
            for (auto& q : aq_) if (q.used) { q.used = 0; ++stats_.arp_dropped; }
            dns_flush();
            if (ip_) arp_send(1, MAC_BROADCAST, nullptr, ip_);   // ARP gratuito: anuncia o endereco
        }
    }
    void clear_config() { apply_config(0, 0, 0, 0); }

    void link_tick() {
        bool now_up = nic_->link_up();
        if (now_up == link_) return;
        link_ = now_up;
        if (!link_) {                                   // cabo/enlace caiu: endereco deixa de valer
            if (dhcp_state_ != DhcpState::OFF) { clear_config(); dhcp_state_ = DhcpState::INIT; }
        } else if (dhcp_state_ != DhcpState::OFF) {
            dhcp_state_ = DhcpState::INIT;
            dhcp_next_us_ = now_us_;
        }
    }

    // ------------------------------------------------------------ Ethernet
    SendStatus eth_send(const uint8_t* dst, uint16_t type, const uint8_t* payload, size_t len) {
        if (!nic_) return SendStatus::NO_NIC;
        if (len > ETH_MTU) { ++stats_.tx_failed; return SendStatus::TOO_BIG; }
        memcpy(txf_, dst, 6);
        memcpy(txf_ + 6, mac_, 6);
        wr16(txf_ + 12, type);
        memcpy(txf_ + ETH_HDR, payload, len);
        size_t n = ETH_HDR + len;
        if (n < ETH_MIN) { memset(txf_ + n, 0, ETH_MIN - n); n = ETH_MIN; }
        if (!nic_->send(txf_, n)) { ++stats_.tx_failed; return SendStatus::NIC_BUSY; }
        ++stats_.tx_frames;
        stats_.tx_bytes += n;
        return SendStatus::SENT;
    }

    // ------------------------------------------------------------ ARP (RFC 826)
    void arp_send(uint16_t op, const uint8_t* eth_dst, const uint8_t* tha, uint32_t tpa) {
        uint8_t a[28];
        wr16(a, 1); wr16(a + 2, ETH_IPV4); a[4] = 6; a[5] = 4; wr16(a + 6, op);
        memcpy(a + 8, mac_, 6); wr32(a + 14, ip_);
        if (tha) memcpy(a + 18, tha, 6); else memset(a + 18, 0, 6);
        wr32(a + 24, tpa);
        eth_send(eth_dst, ETH_ARP, a, sizeof(a));
    }

    ArpEntry* arp_find(uint32_t ip) {
        for (auto& e : arp_) if (e.state != ARP_FREE && e.ip == ip) return &e;
        return nullptr;
    }
    ArpEntry& arp_slot() {
        ArpEntry* best = nullptr;
        for (auto& e : arp_) if (e.state == ARP_FREE) return e;
        for (auto& e : arp_) if (e.state == ARP_RESOLVED && (!best || e.expires_us < best->expires_us)) best = &e;
        if (best) return *best;
        for (auto& e : arp_) if (!best || e.next_try_us < best->next_try_us) best = &e;
        return *best;
    }
    void arp_learn(uint32_t ip, const uint8_t* m) {
        ArpEntry* e = arp_find(ip);
        if (!e) e = &arp_slot();
        e->ip = ip; memcpy(e->mac, m, 6);
        e->state = ARP_RESOLVED; e->tries = 0;
        e->expires_us = now_us_ + arp_ttl_us_;
        for (auto& q : aq_)                               // libera a fila de espera
            if (q.used && q.hop == ip) { q.used = 0; eth_send(m, ETH_IPV4, q.pkt, q.len); }
    }
    void arp_enqueue(uint32_t hop, const uint8_t* pkt, size_t len) {
        ArpQueued* slot = nullptr;
        for (auto& q : aq_) if (!q.used) { slot = &q; break; }
        if (!slot) {                                      // fila cheia: descarta o mais antigo
            for (auto& q : aq_) if (!slot || q.t < slot->t) slot = &q;
            ++stats_.arp_dropped;
        }
        slot->used = 1; slot->hop = hop; slot->len = static_cast<uint16_t>(len); slot->t = now_us_;
        memcpy(slot->pkt, pkt, len);
        ++stats_.arp_queued;
        ArpEntry* e = arp_find(hop);
        if (e && e->state == ARP_PENDING) return;         // pedido ja em curso
        ArpEntry& n = arp_slot();
        if (n.state == ARP_PENDING)                       // tabela cheia de pedidos: o despejado perde a fila
            for (auto& q : aq_) if (q.used && q.hop == n.ip && q.hop != hop) { q.used = 0; ++stats_.arp_dropped; }
        n = ArpEntry{};
        n.ip = hop; n.state = ARP_PENDING; n.tries = 1; n.next_try_us = now_us_ + ARP_RETRY_US;
        arp_send(1, MAC_BROADCAST, nullptr, hop);
    }
    void arp_input(const uint8_t* a, size_t n) {
        if (n < 28 || rd16(a) != 1 || rd16(a + 2) != ETH_IPV4 || a[4] != 6 || a[5] != 4) { ++stats_.rx_dropped; return; }
        uint16_t op = rd16(a + 6);
        const uint8_t* sha = a + 8;
        uint32_t spa = rd32(a + 14), tpa = rd32(a + 24);
        if ((op != 1 && op != 2) || mac_is_multicast(sha) || mac_eq(sha, mac_)) { ++stats_.rx_dropped; return; }
        bool merged = false;
        if (spa && spa != IP_BROADCAST) {
            ArpEntry* e = arp_find(spa);
            if (e) { arp_learn(spa, sha); merged = true; }
        }
        if (ip_ && tpa == ip_) {
            if (!merged && spa && spa != IP_BROADCAST) arp_learn(spa, sha);
            if (op == 1) arp_send(2, sha, sha, spa);
        }
    }
    void arp_tick() {
        for (auto& e : arp_) {
            if (e.state == ARP_RESOLVED && now_us_ >= e.expires_us) e = ArpEntry{};
            else if (e.state == ARP_PENDING && now_us_ >= e.next_try_us) {
                if (e.tries >= ARP_TRIES) {               // ninguem respondeu: desiste
                    for (auto& q : aq_) if (q.used && q.hop == e.ip) { q.used = 0; ++stats_.arp_dropped; }
                    e = ArpEntry{};
                } else {
                    ++e.tries;
                    e.next_try_us = now_us_ + ARP_RETRY_US;
                    arp_send(1, MAC_BROADCAST, nullptr, e.ip);
                }
            }
        }
    }

    // ------------------------------------------------------------ IPv4 (RFC 791)
    SendStatus loop_enqueue(const uint8_t* pkt, size_t len) {
        for (auto& l : loop_) if (!l.len) { memcpy(l.pkt, pkt, len); l.len = static_cast<uint16_t>(len); l.seq = ++loop_seq_; return SendStatus::SENT; }
        ++stats_.tx_failed;
        return SendStatus::NIC_BUSY;
    }

    void ip_input(const uint8_t* p, size_t n, bool local) {
        if (n < IP_HDR || (p[0] >> 4) != 4) { ++stats_.rx_dropped; return; }
        size_t ihl = static_cast<size_t>(p[0] & 0xF) * 4;
        size_t tot = rd16(p + 2);
        if (ihl < IP_HDR || tot < ihl || tot > n) { ++stats_.rx_dropped; return; }   // n pode ter preenchimento
        if (checksum(p, ihl) != 0) { ++stats_.rx_bad_checksum; return; }
        if (rd16(p + 6) & 0x3FFF) { ++stats_.rx_fragments; return; }                // MF ou deslocamento
        uint32_t src = rd32(p + 12), dst = rd32(p + 16);
        uint8_t proto = p[9], ttl = p[8];
        if (src == IP_BROADCAST || (src >> 28) == 0xE) { ++stats_.rx_dropped; return; } // origem broadcast/multicast
        if (hook_ && !local && hook_(hook_ctx_, p, tot)) return;                      // NAPT do roteador
        bool unicast = local || (ip_ && dst == ip_);
        bool bcast = dst == IP_BROADCAST || (ip_ && mask_ && dst == (ip_ | ~mask_));
        bool unconfigured_udp = !ip_ && proto == PROTO_UDP;                            // respostas DHCP antes do IP
        if (!unicast && !bcast && !unconfigured_udp) { ++stats_.rx_dropped; return; }
        const uint8_t* pl = p + ihl;
        size_t plen = tot - ihl;
        if (proto == PROTO_ICMP) icmp_input(src, dst, pl, plen, ttl, unicast);
        else if (proto == PROTO_UDP) udp_input(src, dst, pl, plen, unicast, p, tot);
        else if (proto == PROTO_TCP) { if (unicast) tcp_input(src, dst, pl, plen); else ++stats_.rx_dropped; }
        else {
            ++stats_.rx_dropped;
            if (unicast) icmp_error(src, ICMP_UNREACH, 2, p, tot);                   // protocolo inalcancavel (TCP ainda nao)
        }
    }

    // Erro ICMP com o cabecalho IP original + 8 bytes (RFC 792).
    void icmp_error(uint32_t dst, uint8_t type, uint8_t code, const uint8_t* orig, size_t orig_len) {
        size_t ihl = static_cast<size_t>(orig[0] & 0xF) * 4;
        size_t take = orig_len < ihl + 8 ? orig_len : ihl + 8;
        uint8_t* p = seg_;
        p[0] = type; p[1] = code; wr16(p + 2, 0); wr32(p + 4, 0);
        memmove(p + ICMP_HDR, orig, take);
        wr16(p + 2, checksum(p, ICMP_HDR + take));
        ip_send(dst, PROTO_ICMP, p, ICMP_HDR + take);
    }

    // ------------------------------------------------------------ ICMP (RFC 792)
    void icmp_input(uint32_t src, uint32_t dst, const uint8_t* p, size_t n, uint8_t ttl, bool unicast) {
        if (n < ICMP_HDR) { ++stats_.rx_dropped; return; }
        if (checksum(p, n) != 0) { ++stats_.rx_bad_checksum; return; }
        uint8_t type = p[0];
        if (type == ICMP_ECHO_REQUEST) {
            if (!unicast) { ++stats_.rx_dropped; return; }   // nao responde eco para broadcast
            memmove(seg_, p, n);
            seg_[0] = ICMP_ECHO_REPLY;
            wr16(seg_ + 2, 0);
            wr16(seg_ + 2, checksum(seg_, n));
            if (static_cast<int8_t>(ip_send(src, PROTO_ICMP, seg_, n, dst)) >= 0) ++stats_.echo_answered;
            return;
        }
        if (type == ICMP_ECHO_REPLY) {
            if (rd16(p + 4) != ping_id_) return;
            uint16_t seq = rd16(p + 6);
            PingSlot& s = ping_[seq % PING_N];
            if (s.seq != seq || s.state != PingState::WAITING || s.dst != src) return;
            bool intact = n == ICMP_HDR + s.payload;
            for (size_t i = 0; intact && i < s.payload; ++i) intact = p[ICMP_HDR + i] == static_cast<uint8_t>(0x10 + i + seq);
            s.state = intact ? PingState::REPLIED : PingState::CORRUPT;
            s.rtt_us = static_cast<uint32_t>(now_us_ - s.sent_us);
            s.ttl = ttl;
            return;
        }
        if (type == ICMP_UNREACH || type == ICMP_TIME_EXCEEDED) {
            if (n < ICMP_HDR + IP_HDR + 8) return;
            const uint8_t* in = p + ICMP_HDR;
            size_t ihl = static_cast<size_t>(in[0] & 0xF) * 4;
            if (ihl < IP_HDR || n < ICMP_HDR + ihl + 8) return;
            const uint8_t* l4 = in + ihl;
            if (in[9] == PROTO_ICMP && l4[0] == ICMP_ECHO_REQUEST && rd16(l4 + 4) == ping_id_) {
                PingSlot& s = ping_[rd16(l4 + 6) % PING_N];
                if (s.seq == rd16(l4 + 6) && s.state == PingState::WAITING) s.state = PingState::UNREACHABLE;
            } else if (in[9] == PROTO_UDP && type == ICMP_UNREACH) {
                uint32_t edst = rd32(in + 16);
                uint16_t sport = rd16(l4), dport = rd16(l4 + 2);
                if (edst == dns_ && dport == dns::PORT) {
                    for (auto& q : dq_) if (q.state == DQ_PENDING && q.port == sport) dns_finish(q, DQ_FAIL, "servidor DNS inalcancavel");
                }
            }
        }
    }

    // ------------------------------------------------------------ UDP (RFC 768)
    void udp_input(uint32_t src, uint32_t dst, const uint8_t* p, size_t n, bool unicast, const uint8_t* ip_pkt, size_t ip_len) {
        if (n < UDP_HDR) { ++stats_.rx_dropped; return; }
        size_t ulen = rd16(p + 4);
        if (ulen < UDP_HDR || ulen > n) { ++stats_.rx_dropped; return; }
        if (!udp_checksum_ok(src, dst, p, ulen)) { ++stats_.rx_bad_checksum; return; }
        uint16_t sport = rd16(p), dport = rd16(p + 2);
        for (auto& u : udp_)
            if (u.port && u.port == dport) { u.fn(u.ctx, src, sport, dport, p + UDP_HDR, ulen - UDP_HDR); return; }
        ++stats_.rx_dropped;
        if (unicast) icmp_error(src, ICMP_UNREACH, 3, ip_pkt, ip_len);                // porta inalcancavel
    }

    // ------------------------------------------------------------ DHCP (RFC 2131)
    static uint64_t dhcp_backoff(uint8_t tries) {
        uint8_t k = tries ? static_cast<uint8_t>(tries - 1) : 0;
        if (k > 4) k = 4;
        return SEC << k;                                  // 1, 2, 4, 8, 16 s
    }

    void dhcp_send(uint8_t type) {
        uint8_t m[dhcp::MIN_MSG + 16];
        bool renewing = dhcp_state_ == DhcpState::RENEWING || dhcp_state_ == DhcpState::REBINDING;
        uint32_t ciaddr = renewing ? ip_ : 0;
        uint32_t req = (type == dhcp::REQUEST && dhcp_state_ == DhcpState::REQUESTING) ? dhcp_offer_ : 0;
        uint32_t sid = (type == dhcp::REQUEST && dhcp_state_ == DhcpState::REQUESTING) ? dhcp_server_ : 0;
        uint64_t secs = (now_us_ - dhcp_start_us_) / SEC;
        size_t len = dhcp::build(m, sizeof(m), type, dhcp_xid_, mac_, static_cast<uint16_t>(secs > 65535 ? 65535 : secs),
                                 ciaddr, req, sid, ip_ == 0);
        uint32_t dst = (dhcp_state_ == DhcpState::RENEWING && dhcp_server_) ? dhcp_server_ : IP_BROADCAST;
        udp_send(dst, dhcp::CLIENT_PORT, dhcp::SERVER_PORT, m, len);
    }

    void dhcp_tick() {
        if (!link_) return;
        switch (dhcp_state_) {
            case DhcpState::OFF: return;
            case DhcpState::INIT:
                if (now_us_ < dhcp_next_us_) return;
                dhcp_xid_ = static_cast<uint32_t>(rand());
                dhcp_start_us_ = now_us_;
                dhcp_state_ = DhcpState::SELECTING;
                dhcp_tries_ = 1;
                dhcp_send(dhcp::DISCOVER);
                dhcp_next_us_ = now_us_ + dhcp_backoff(dhcp_tries_);
                return;
            case DhcpState::SELECTING:
                if (now_us_ < dhcp_next_us_) return;
                if (dhcp_tries_ < 255) ++dhcp_tries_;
                dhcp_send(dhcp::DISCOVER);
                dhcp_next_us_ = now_us_ + dhcp_backoff(dhcp_tries_);
                return;
            case DhcpState::REQUESTING:
                if (now_us_ < dhcp_next_us_) return;
                if (dhcp_tries_ >= 4) { dhcp_state_ = DhcpState::INIT; dhcp_next_us_ = now_us_; return; }   // oferta perdida
                ++dhcp_tries_;
                dhcp_send(dhcp::REQUEST);
                dhcp_next_us_ = now_us_ + dhcp_backoff(dhcp_tries_);
                return;
            case DhcpState::BOUND:
                if (now_us_ < dhcp_t1_us_) return;
                dhcp_state_ = DhcpState::RENEWING;
                dhcp_xid_ = static_cast<uint32_t>(rand());
                dhcp_next_us_ = now_us_;
                [[fallthrough]];
            case DhcpState::RENEWING:
                if (now_us_ >= dhcp_t2_us_) { dhcp_state_ = DhcpState::REBINDING; dhcp_next_us_ = now_us_; }
                else {
                    if (now_us_ < dhcp_next_us_) return;
                    dhcp_send(dhcp::REQUEST);
                    uint64_t half = (dhcp_t2_us_ - now_us_) / 2;
                    dhcp_next_us_ = now_us_ + (half > SEC ? half : SEC);
                    return;
                }
                [[fallthrough]];
            case DhcpState::REBINDING:
                if (now_us_ >= dhcp_expire_us_) {         // concessao expirou: perde o endereco
                    clear_config();
                    dhcp_state_ = DhcpState::INIT;
                    dhcp_next_us_ = now_us_;
                    return;
                }
                if (now_us_ < dhcp_next_us_) return;
                dhcp_send(dhcp::REQUEST);
                {
                    uint64_t half = (dhcp_expire_us_ - now_us_) / 2;
                    dhcp_next_us_ = now_us_ + (half > SEC ? half : SEC);
                }
                return;
        }
    }

    static void dhcp_rx(void* ctx, uint32_t, uint16_t sport, uint16_t, const uint8_t* d, size_t n) {
        static_cast<Stack*>(ctx)->dhcp_input(sport, d, n);
    }

    static bool usable_unicast(uint32_t a) {
        return a && a != IP_BROADCAST && (a >> 24) != 127 && (a >> 24) != 0 && (a >> 28) < 0xE;
    }

    void dhcp_input(uint16_t sport, const uint8_t* d, size_t n) {
        if (sport != dhcp::SERVER_PORT) return;
        dhcp::Reply r;
        if (!dhcp::parse(d, n, mac_, r)) { ++dhcp_bad_; return; }
        if (r.xid != dhcp_xid_) return;                    // resposta de outra transacao
        if (dhcp_state_ == DhcpState::SELECTING) {
            if (r.type != dhcp::OFFER || !usable_unicast(r.yiaddr) || !r.server_id) return;
            dhcp_offer_ = r.yiaddr;
            dhcp_server_ = r.server_id;
            dhcp_state_ = DhcpState::REQUESTING;
            dhcp_tries_ = 1;
            dhcp_send(dhcp::REQUEST);
            dhcp_next_us_ = now_us_ + dhcp_backoff(dhcp_tries_);
            return;
        }
        if (dhcp_state_ != DhcpState::REQUESTING && dhcp_state_ != DhcpState::RENEWING && dhcp_state_ != DhcpState::REBINDING) return;
        if (r.type == dhcp::NAK) {
            if (r.server_id && dhcp_server_ && r.server_id != dhcp_server_ && dhcp_state_ != DhcpState::REBINDING) return;
            ++dhcp_naks_;
            clear_config();
            dhcp_state_ = DhcpState::INIT;
            dhcp_next_us_ = now_us_ + SEC;                 // recomeca do DISCOVER
            return;
        }
        if (r.type != dhcp::ACK || !usable_unicast(r.yiaddr)) return;
        if (dhcp_state_ == DhcpState::REQUESTING && r.yiaddr != dhcp_offer_) return;
        uint32_t mask = r.has_mask ? r.mask : 0xFFFFFF00u;
        int pfx = mask_prefix(mask);
        if (pfx < 8 || pfx > 30) { ++dhcp_bad_; return; }
        uint32_t gw = (usable_unicast(r.router) && (r.router & mask) == (r.yiaddr & mask)) ? r.router : 0;
        uint32_t dns_ip = usable_unicast(r.dns) ? r.dns : 0;
        if (r.server_id) dhcp_server_ = r.server_id;
        uint64_t lease = r.has_lease ? r.lease : 3600;
        if (lease < 10) lease = 10;
        uint64_t t1 = (r.t1 && r.t1 < lease) ? r.t1 : lease / 2;
        uint64_t t2 = (r.t2 && r.t2 < lease && r.t2 > t1) ? r.t2 : lease * 7 / 8;
        dhcp_t1_us_ = now_us_ + t1 * SEC;
        dhcp_t2_us_ = now_us_ + t2 * SEC;
        dhcp_expire_us_ = now_us_ + lease * SEC;
        dhcp_state_ = DhcpState::BOUND;
        apply_config(r.yiaddr, mask, gw, dns_ip);
    }

    // ------------------------------------------------------------ TCP: implementacao
    static constexpr uint8_t TCP_FIN = 0x01, TCP_SYN = 0x02, TCP_RST = 0x04, TCP_PSH = 0x08, TCP_ACK = 0x10;

    struct Tcb {
        TcpState state = TcpState::CLOSED;
        bool     owned = false, app_closed = false;
        bool     fin_queued = false, fin_sent = false, peer_fin = false, rtt_on = false, zero_wnd = false;
        uint8_t  retries = 0;
        uint16_t lport = 0, rport = 0, mss = 536;
        uint32_t rip = 0;
        uint32_t iss = 0, snd_una = 0, snd_nxt = 0, snd_wnd = 0, rcv_nxt = 0;
        uint32_t tx_len = 0;                  // bytes em tx[] a partir de snd_una
        uint32_t rx_head = 0, rx_len = 0;     // anel de recepcao
        uint32_t srtt_us = 0, rttvar_us = 0, rtt_seq = 0;
        uint64_t rto_us = 0, rtx_at = 0, tw_until = 0, rtt_t0 = 0;
        const char* error = nullptr;
        uint8_t  tx[TCP_TX]{};
        uint8_t  rx[TCP_RX]{};
    };

    static bool seq_lt(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) < 0; }
    bool valid_tcb(int id) const { return id >= 0 && id < TCP_N && tcb_[id].owned; }
    bool tcp_port_used(uint16_t p) const { for (const auto& t : tcb_) if (t.owned && t.lport == p) return true; return false; }
    static uint16_t tcp_rwnd(const Tcb& t) { size_t f = TCP_RX - t.rx_len; return static_cast<uint16_t>(f > 65535 ? 65535 : f); }

    // Zera o estado sem tocar nos buffers (36 KiB nao vao para a pilha).
    static void tcb_reset(Tcb& t) {
        t.state = TcpState::CLOSED;
        t.app_closed = t.fin_queued = t.fin_sent = t.peer_fin = t.rtt_on = t.zero_wnd = false;
        t.retries = 0; t.lport = t.rport = 0; t.mss = 536; t.rip = 0;
        t.iss = t.snd_una = t.snd_nxt = t.snd_wnd = t.rcv_nxt = 0;
        t.tx_len = t.rx_head = t.rx_len = 0;
        t.srtt_us = t.rttvar_us = t.rtt_seq = 0;
        t.rto_us = t.rtx_at = t.tw_until = t.rtt_t0 = 0;
        t.error = nullptr;
    }

    void tcp_closed(Tcb& t, const char* err) {
        t.state = TcpState::CLOSED;
        t.rtx_at = 0;
        if (err) t.error = err;
        if (t.app_closed) t.owned = false;
    }

    size_t tcp_build(uint8_t* s, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, uint8_t flags, uint16_t wnd,
                     bool mss_opt, const uint8_t* data, size_t len, uint32_t dst) {
        size_t hl = mss_opt ? 24 : 20;
        wr16(s, sport); wr16(s + 2, dport); wr32(s + 4, seq); wr32(s + 8, ack);
        s[12] = static_cast<uint8_t>((hl / 4) << 4); s[13] = flags;
        wr16(s + 14, wnd); wr16(s + 16, 0); wr16(s + 18, 0);
        if (mss_opt) { s[20] = 2; s[21] = 4; wr16(s + 22, static_cast<uint16_t>(ETH_MTU - IP_HDR - 20)); }
        if (len) memcpy(s + hl, data, len);
        wr16(s + 16, csum_fold(csum_partial(s, hl + len, pseudo_sum(ip_, dst, PROTO_TCP, hl + len))));
        return hl + len;
    }

    void tcp_send_seg(Tcb& t, uint8_t flags, uint32_t seq, const uint8_t* data, size_t len) {
        size_t n = tcp_build(seg_, t.lport, t.rport, seq, (flags & TCP_ACK) ? t.rcv_nxt : 0, flags, tcp_rwnd(t),
                             (flags & TCP_SYN) != 0, data, len, t.rip);
        ++tcp_stats_.segs_out;
        ip_send(t.rip, PROTO_TCP, seg_, n);
    }

    void tcp_send_rst(uint32_t dst, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, bool with_ack) {
        size_t n = tcp_build(seg_, sport, dport, seq, ack, static_cast<uint8_t>(TCP_RST | (with_ack ? TCP_ACK : 0)), 0, false, nullptr, 0, dst);
        ++tcp_stats_.rst_sent;
        ip_send(dst, PROTO_TCP, seg_, n);
    }

    void tcp_rtt_sample(Tcb& t, uint64_t r64) {                // RFC 6298
        uint32_t r = static_cast<uint32_t>(r64 > TCP_RTO_MAX ? TCP_RTO_MAX : r64);
        if (!t.srtt_us) { t.srtt_us = r ? r : 1; t.rttvar_us = r / 2; }
        else {
            uint32_t d = t.srtt_us > r ? t.srtt_us - r : r - t.srtt_us;
            t.rttvar_us = (3 * t.rttvar_us + d) / 4;
            t.srtt_us = (7 * t.srtt_us + r) / 8;
        }
        uint64_t rto = static_cast<uint64_t>(t.srtt_us) + 4ULL * t.rttvar_us;
        t.rto_us = rto < TCP_RTO_MIN ? TCP_RTO_MIN : (rto > TCP_RTO_MAX ? TCP_RTO_MAX : rto);
    }

    void tcp_output(Tcb& t) {
        if (t.state != TcpState::ESTABLISHED && t.state != TcpState::CLOSE_WAIT && t.state != TcpState::FIN_WAIT_1 &&
            t.state != TcpState::CLOSING && t.state != TcpState::LAST_ACK) return;
        for (;;) {
            uint32_t inflight = t.snd_nxt - t.snd_una;
            uint32_t sent = t.fin_sent ? inflight - 1 : inflight;
            if (sent >= t.tx_len || inflight >= t.snd_wnd) break;
            uint32_t n = t.tx_len - sent;
            if (n > t.snd_wnd - inflight) n = t.snd_wnd - inflight;
            if (n > t.mss) n = t.mss;
            tcp_send_seg(t, TCP_ACK | TCP_PSH, t.snd_nxt, t.tx + sent, n);
            if (!t.rtt_on) { t.rtt_on = true; t.rtt_seq = t.snd_nxt; t.rtt_t0 = now_us_; }
            t.snd_nxt += n;
        }
        if (t.fin_queued && !t.fin_sent && t.snd_nxt - t.snd_una == t.tx_len) {
            tcp_send_seg(t, TCP_FIN | TCP_ACK, t.snd_nxt, nullptr, 0);
            t.snd_nxt += 1;
            t.fin_sent = true;
            if (t.state == TcpState::ESTABLISHED) t.state = TcpState::FIN_WAIT_1;
            else if (t.state == TcpState::CLOSE_WAIT) t.state = TcpState::LAST_ACK;
        }
        bool pending = t.snd_nxt != t.snd_una || (t.tx_len && t.snd_wnd == 0);
        if (!pending) t.rtx_at = 0;
        else if (!t.rtx_at) t.rtx_at = now_us_ + t.rto_us;
    }

    void tcp_tick() {
        for (auto& t : tcb_) {
            if (!t.owned && t.state == TcpState::CLOSED) continue;
            if (t.state == TcpState::TIME_WAIT) { if (now_us_ >= t.tw_until) tcp_closed(t, nullptr); continue; }
            if (!t.rtx_at || now_us_ < t.rtx_at) continue;
            ++tcp_stats_.retransmits;
            t.rtt_on = false;                                    // Karn: nao mede o que foi reenviado
            t.rto_us = t.rto_us * 2 > TCP_RTO_MAX ? TCP_RTO_MAX : t.rto_us * 2;
            if (t.state == TcpState::SYN_SENT) {
                if (++t.retries > TCP_SYN_RETRIES) { tcp_closed(t, "tempo esgotado ao conectar (servidor nao respondeu)"); continue; }
                t.rtx_at = now_us_ + t.rto_us;
                tcp_send_seg(t, TCP_SYN, t.iss, nullptr, 0);
                continue;
            }
            if (++t.retries > TCP_RETRIES) {
                tcp_send_rst(t.rip, t.lport, t.rport, t.snd_nxt, 0, false);
                tcp_closed(t, "tempo esgotado (o servidor parou de responder)");
                continue;
            }
            if (t.snd_nxt == t.snd_una && t.tx_len && t.snd_wnd == 0) {   // sonda de janela zero (1 byte)
                tcp_send_seg(t, TCP_ACK, t.snd_una, t.tx, 1);
                t.snd_nxt = t.snd_una + 1;
                t.rtx_at = now_us_ + t.rto_us;
                continue;
            }
            t.snd_nxt = t.snd_una;                               // go-back-N
            t.fin_sent = false;
            t.rtx_at = 0;
            tcp_output(t);
            if (!t.rtx_at && t.snd_nxt != t.snd_una) t.rtx_at = now_us_ + t.rto_us;
        }
    }

    static uint16_t tcp_mss_option(const uint8_t* p, size_t hl) {
        for (size_t i = 20; i < hl;) {
            uint8_t k = p[i];
            if (k == 0) break;
            if (k == 1) { ++i; continue; }
            if (i + 1 >= hl) break;
            uint8_t l = p[i + 1];
            if (l < 2 || i + l > hl) break;
            if (k == 2 && l == 4) {
                uint16_t m = rd16(p + i + 2);
                return m < 64 ? 64 : (m > ETH_MTU - IP_HDR - 20 ? static_cast<uint16_t>(ETH_MTU - IP_HDR - 20) : m);
            }
            i += l;
        }
        return 536;                                              // padrao da RFC 9293
    }

    void tcp_input(uint32_t src, uint32_t dst, const uint8_t* p, size_t n) {
        if (n < 20) { ++stats_.rx_dropped; return; }
        size_t hl = static_cast<size_t>(p[12] >> 4) * 4;
        if (hl < 20 || hl > n) { ++stats_.rx_dropped; return; }
        if (csum_fold(csum_partial(p, n, pseudo_sum(src, dst, PROTO_TCP, n))) != 0) {
            ++stats_.rx_bad_checksum; ++tcp_stats_.bad_checksum; return;
        }
        ++tcp_stats_.segs_in;
        uint16_t sport = rd16(p), dport = rd16(p + 2);
        uint32_t seq = rd32(p + 4), ack = rd32(p + 8);
        uint8_t fl = p[13];
        uint16_t wnd = rd16(p + 14);
        const uint8_t* data = p + hl;
        size_t dlen = n - hl;
        Tcb* t = nullptr;
        for (auto& c : tcb_)
            if (c.owned && c.state != TcpState::CLOSED && c.rip == src && c.rport == sport && c.lport == dport) { t = &c; break; }
        if (!t) {                                                // ninguem nessa porta: RST (nunca em resposta a RST)
            if (fl & TCP_RST) return;
            if (fl & TCP_ACK) tcp_send_rst(src, dport, sport, ack, 0, false);
            else tcp_send_rst(src, dport, sport, 0, seq + static_cast<uint32_t>(dlen) + ((fl & TCP_SYN) ? 1u : 0u) + ((fl & TCP_FIN) ? 1u : 0u), true);
            return;
        }
        if (t->state == TcpState::SYN_SENT) {
            bool ack_ok = (fl & TCP_ACK) && ack == t->iss + 1;
            if ((fl & TCP_ACK) && !ack_ok) { if (!(fl & TCP_RST)) tcp_send_rst(src, dport, sport, ack, 0, false); return; }
            if (fl & TCP_RST) { if (ack_ok) { ++tcp_stats_.rst_in; tcp_closed(*t, "conexao recusada pelo servidor"); } return; }
            if (!(fl & TCP_SYN) || !ack_ok) return;              // abertura simultanea: nao suportada
            t->rcv_nxt = seq + 1;
            t->snd_una = t->snd_nxt = ack;
            t->snd_wnd = wnd;
            t->mss = tcp_mss_option(p, hl);
            if (t->rtt_on && t->retries == 0) tcp_rtt_sample(*t, now_us_ - t->rtt_t0);
            t->rtt_on = false;
            t->retries = 0;
            t->rtx_at = 0;
            t->state = TcpState::ESTABLISHED;
            tcp_send_seg(*t, TCP_ACK, t->snd_nxt, nullptr, 0);
            tcp_output(*t);
            return;
        }
        uint32_t rwnd = tcp_rwnd(*t);
        if (fl & TCP_RST) {                                      // RFC 5961: so aceita RST exato
            if (seq == t->rcv_nxt) { ++tcp_stats_.rst_in; tcp_closed(*t, "conexao reiniciada pelo servidor"); }
            else if (!seq_lt(seq, t->rcv_nxt) && seq_lt(seq, t->rcv_nxt + (rwnd ? rwnd : 1))) tcp_send_seg(*t, TCP_ACK, t->snd_nxt, nullptr, 0);
            return;
        }
        if (fl & TCP_SYN) { tcp_send_seg(*t, TCP_ACK, t->snd_nxt, nullptr, 0); return; }   // ACK de desafio
        if (!(fl & TCP_ACK)) return;
        if (seq_lt(t->snd_nxt, ack)) { tcp_send_seg(*t, TCP_ACK, t->snd_nxt, nullptr, 0); return; }  // reconhece o que nunca enviamos
        if (seq_lt(t->snd_una, ack)) {
            uint32_t acked = ack - t->snd_una;
            bool fin_acked = t->fin_sent && ack == t->snd_nxt;
            uint32_t data_acked = acked - (fin_acked ? 1u : 0u);
            if (data_acked > t->tx_len) data_acked = t->tx_len;
            memmove(t->tx, t->tx + data_acked, t->tx_len - data_acked);
            t->tx_len -= data_acked;
            t->snd_una = ack;
            if (t->rtt_on && seq_lt(t->rtt_seq, ack)) { tcp_rtt_sample(*t, now_us_ - t->rtt_t0); t->rtt_on = false; }
            t->retries = 0;
            t->rtx_at = t->snd_nxt != t->snd_una ? now_us_ + t->rto_us : 0;
            if (fin_acked) {
                if (t->state == TcpState::FIN_WAIT_1) t->state = TcpState::FIN_WAIT_2;
                else if (t->state == TcpState::CLOSING) { t->state = TcpState::TIME_WAIT; t->tw_until = now_us_ + TCP_TIME_WAIT; }
                else if (t->state == TcpState::LAST_ACK) { tcp_closed(*t, nullptr); return; }
            }
        } else if (t->snd_wnd == 0) t->retries = 0;              // resposta a sonda: o servidor esta vivo
        t->snd_wnd = wnd;
        if (wnd == 0 && !t->zero_wnd) ++tcp_stats_.zero_window;
        t->zero_wnd = wnd == 0;

        bool need_ack = false;
        bool fin = (fl & TCP_FIN) != 0;
        if (dlen || fin) {
            need_ack = true;
            bool can_rx = t->state == TcpState::ESTABLISHED || t->state == TcpState::FIN_WAIT_1 || t->state == TcpState::FIN_WAIT_2;
            uint32_t s = seq;
            const uint8_t* d = data;
            size_t l = dlen;
            if (seq_lt(s, t->rcv_nxt)) {                         // reenvio com parte ja recebida
                uint32_t skip = t->rcv_nxt - s;
                if (skip >= l + (fin ? 1u : 0u)) { l = 0; fin = false; s = t->rcv_nxt; }
                else { d += skip; l -= skip; s = t->rcv_nxt; }
            }
            if (s != t->rcv_nxt) ++tcp_stats_.out_of_order;     // buraco: descarta e pede de novo
            else if (can_rx) {
                size_t room = TCP_RX - t->rx_len;
                size_t take = l < room ? l : room;
                size_t at = (t->rx_head + t->rx_len) % TCP_RX;
                size_t first = take < TCP_RX - at ? take : TCP_RX - at;
                memcpy(t->rx + at, d, first);
                memcpy(t->rx, d + first, take - first);
                t->rx_len += static_cast<uint32_t>(take);
                t->rcv_nxt += static_cast<uint32_t>(take);
                if (fin && take == l) {
                    t->rcv_nxt += 1;
                    t->peer_fin = true;
                    if (t->state == TcpState::ESTABLISHED) t->state = TcpState::CLOSE_WAIT;
                    else if (t->state == TcpState::FIN_WAIT_1) t->state = TcpState::CLOSING;
                    else if (t->state == TcpState::FIN_WAIT_2) { t->state = TcpState::TIME_WAIT; t->tw_until = now_us_ + TCP_TIME_WAIT; }
                }
            }
        }
        if (need_ack) tcp_send_seg(*t, TCP_ACK, t->snd_nxt, nullptr, 0);
        tcp_output(*t);
    }

    // ------------------------------------------------------------ DNS (RFC 1035)
    Resolve resolve_impl(const char* name, uint32_t& ip, const char*& err) {
        if (parse_ipv4(name, ip)) return Resolve::DONE;
        char n[dns::NAME_MAX + 1];
        if (!dns::normalize_name(name, n, sizeof(n))) { err = "nome invalido"; return Resolve::FAILED; }
        if (dns::name_eq(n, "localhost")) { ip = ipv4(127, 0, 0, 1); return Resolve::DONE; }
        for (auto& c : dcache_) {
            if (!c.used || !dns::name_eq(c.name, n)) continue;
            if (now_us_ >= c.expires_us) { c.used = 0; break; }
            ++dns_hits_;
            if (c.negative) { err = dns::result_str(dns::Result::NXDOMAIN); return Resolve::FAILED; }
            ip = c.ip;
            return Resolve::DONE;
        }
        for (auto& q : dq_) {
            if (q.state == DQ_FREE || !dns::name_eq(q.name, n)) continue;
            if (q.state == DQ_PENDING) return Resolve::PENDING;
            if (now_us_ - q.done_us > 5 * SEC) { q.state = DQ_FREE; continue; }   // resultado antigo: consulta de novo
            Resolve r = q.state == DQ_OK ? Resolve::DONE : Resolve::FAILED;
            ip = q.ip; err = q.err;
            q.state = DQ_FREE;
            return r;
        }
        if (!up()) { err = "sem conexao de rede"; return Resolve::FAILED; }
        if (!dns_) { err = "nenhum servidor DNS configurado"; return Resolve::FAILED; }
        DnsQuery* q = nullptr;
        for (auto& c : dq_) if (c.state == DQ_FREE) { q = &c; break; }
        if (!q) for (auto& c : dq_) if (c.state != DQ_PENDING && (!q || c.done_us < q->done_us)) q = &c;
        if (!q) { err = "muitas consultas DNS simultaneas"; return Resolve::FAILED; }
        uint16_t port = ephemeral_port();
        if (!port || !udp_bind(port, &Stack::dns_rx, this)) { err = "sem porta UDP livre"; return Resolve::FAILED; }
        *q = DnsQuery{};
        kstd::strcpy_safe(q->name, n, sizeof(q->name));
        q->state = DQ_PENDING;
        q->port = port;
        q->id = static_cast<uint16_t>(rand());
        dns_transmit(*q);
        return Resolve::PENDING;
    }

    void dns_transmit(DnsQuery& q) {
        uint8_t m[dns::HDR + dns::NAME_MAX + 8];
        size_t len = dns::build_query(m, sizeof(m), q.id, q.name);
        ++q.tries;
        q.next_us = now_us_ + (SEC << (q.tries - 1));       // 1, 2, 4 s
        ++dns_sent_;
        if (!len || static_cast<int8_t>(udp_send(dns_, q.port, dns::PORT, m, len)) < 0) dns_finish(q, DQ_FAIL, "falha ao enviar consulta DNS");
    }

    void dns_finish(DnsQuery& q, uint8_t state, const char* err) {
        udp_unbind(q.port);
        q.state = state;
        q.err = err;
        q.done_us = now_us_;
    }

    void dns_tick() {
        for (auto& q : dq_) {
            if (q.state != DQ_PENDING || now_us_ < q.next_us) continue;
            if (q.tries >= DNS_TRIES) dns_finish(q, DQ_FAIL, "tempo esgotado (servidor DNS nao respondeu)");
            else dns_transmit(q);
        }
    }

    static void dns_rx(void* ctx, uint32_t src, uint16_t sport, uint16_t dport, const uint8_t* d, size_t n) {
        static_cast<Stack*>(ctx)->dns_input(src, sport, dport, d, n);
    }

    void dns_cache_put(const char* name, uint32_t ip, uint64_t ttl_us, bool negative) {
        DnsCache* slot = nullptr;
        for (auto& c : dcache_) if (c.used && dns::name_eq(c.name, name)) { slot = &c; break; }
        if (!slot) for (auto& c : dcache_) if (!c.used) { slot = &c; break; }
        if (!slot) for (auto& c : dcache_) if (!slot || c.expires_us < slot->expires_us) slot = &c;
        slot->used = 1; slot->negative = negative ? 1 : 0; slot->ip = ip;
        slot->expires_us = now_us_ + ttl_us;
        kstd::strcpy_safe(slot->name, name, sizeof(slot->name));
    }

    void dns_input(uint32_t src, uint16_t sport, uint16_t dport, const uint8_t* d, size_t n) {
        if (src != dns_ || sport != dns::PORT) return;      // so o servidor configurado
        for (auto& q : dq_) {
            if (q.state != DQ_PENDING || q.port != dport) continue;
            uint32_t ip = 0, ttl = 0;
            dns::Result r = dns::parse_a(d, n, q.id, q.name, ip, ttl);
            if (r == dns::Result::MISMATCH) return;           // atrasada ou forjada: ignora
            if (r == dns::Result::OK) {
                if (ttl < 5) ttl = 5;
                if (ttl > 3600) ttl = 3600;
                dns_cache_put(q.name, ip, ttl * SEC, false);
                q.ip = ip;
                dns_finish(q, DQ_OK, nullptr);
            } else {
                if (r == dns::Result::NXDOMAIN) dns_cache_put(q.name, 0, DNS_NEG_TTL_US, true);
                dns_finish(q, DQ_FAIL, dns::result_str(r));
            }
            return;
        }
    }

    // ------------------------------------------------------------ estado
    Nic*     nic_ = nullptr;
    uint32_t ip_ = 0, mask_ = 0, gw_ = 0, dns_ = 0;
    uint8_t  mac_[6] = {};
    Stats    stats_{};
    bool     link_ = false;
    uint64_t now_us_ = 0;
    int64_t  epoch_base_ = 0;
    // Tudo zero por padrao (o objeto global fica na .bss); attach() da os valores.
    uint64_t rng_ = 0;
    uint16_t ip_id_ = 0;
    uint16_t ping_id_ = 0;
    uint16_t next_port_ = 0;
    IpHook hook_ = nullptr;
    void* hook_ctx_ = nullptr;
    uint64_t arp_ttl_us_ = 0;

    ArpEntry  arp_[ARP_N]{};
    ArpQueued aq_[ARP_QUEUE_N]{};
    LoopPkt   loop_[LOOP_N]{};
    uint64_t  loop_seq_ = 0;
    UdpBind   udp_[UDP_N]{};
    PingSlot  ping_[PING_N]{};
    DnsCache  dcache_[DNS_CACHE_N]{};
    DnsQuery  dq_[DNS_Q_N]{};
    uint32_t  dns_sent_ = 0, dns_hits_ = 0;
    Tcb       tcb_[TCP_N]{};
    TcpStats  tcp_stats_{};

    DhcpState dhcp_state_ = DhcpState::OFF;
    uint32_t  dhcp_xid_ = 0, dhcp_offer_ = 0, dhcp_server_ = 0;
    uint8_t   dhcp_tries_ = 0;
    uint64_t  dhcp_next_us_ = 0, dhcp_start_us_ = 0, dhcp_t1_us_ = 0, dhcp_t2_us_ = 0, dhcp_expire_us_ = 0;
    uint32_t  dhcp_requests_ = 0, dhcp_naks_ = 0, dhcp_bad_ = 0;
    Ipv6State ipv6_{};

    uint8_t rxf_[ETH_MAX]{};      // quadro recebido
    uint8_t txf_[ETH_MAX]{};      // quadro em montagem para envio
    uint8_t ippkt_[ETH_MTU]{};    // pacote IPv4 em montagem
    uint8_t seg_[ETH_MTU]{};      // segmento UDP/ICMP em montagem
    uint8_t lpkt_[ETH_MTU]{};     // pacote local (loopback) em processamento
};

inline Stack& stack() {
    static constinit Stack s{};
    return s;
}

} // namespace net

