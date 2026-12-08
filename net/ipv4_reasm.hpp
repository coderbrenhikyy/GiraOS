#pragma once
// GiraOS Elite v2.4 (T-22 / T-31) — Remontagem de fragmentos IPv4 (com limite de memoria,
// timeout e defesa contra sobreposicao) e TCP Listener com SYN cookies.
#include "../include/types.hpp"
#include "../kernel/crypto/sha2.hpp"

namespace net_hardening {

// ============================================================ 1. Remontagem IPv4
class Ipv4Reassembler {
public:
    static constexpr size_t   MAX_SLOTS    = 8;
    static constexpr size_t   MAX_SLOTS_PER_SRC = 2;
    static constexpr size_t   MAX_PKT_SIZE = 4096;
    static constexpr uint64_t TIMEOUT_MS   = 15000;

    struct Slot {
        bool     active = false;
        uint32_t src_ip = 0;
        uint32_t dst_ip = 0;
        uint16_t ip_id  = 0;
        uint8_t  proto  = 0;
        uint64_t start_ms = 0;
        uint16_t total_len = 0; // conhecido quando MF==0 chega
        uint16_t max_end   = 0; // maior offset+plen ja recebido
        bool     have_last = false;
        uint8_t  data[MAX_PKT_SIZE]{};
        uint8_t  present[MAX_PKT_SIZE / 8]{}; // bitmap de bytes presentes (defesa contra sobreposicao)
    };

    void expire(uint64_t now_ms) {
        for (auto& s : slots_) {
            if (s.active && now_ms >= s.start_ms && (now_ms - s.start_ms) > TIMEOUT_MS) {
                s.active = false;
                ++timeouts_;
            }
        }
    }

    // Insere um fragmento. Retorna tamanho total remontado (>0) quando completo, ou 0 se incompleto/rejeitado.
    size_t feed(uint32_t src_ip, uint32_t dst_ip, uint16_t ip_id, uint8_t proto,
                uint16_t frag_offset_bytes, bool more_frags,
                const uint8_t* payload, size_t plen, uint64_t now_ms,
                uint8_t* out_buf, size_t out_cap) {
        expire(now_ms);
        if (!payload || plen == 0) return 0;
        if (more_frags && (plen & 7u) != 0) { ++rejected_malformed_; return 0; } // RFC 791: multiplos de 8
        if (static_cast<size_t>(frag_offset_bytes) + plen > MAX_PKT_SIZE) {
            ++rejected_overflow_;
            return 0;
        }
        Slot* s = nullptr;
        for (auto& sl : slots_) {
            if (sl.active && sl.src_ip == src_ip && sl.dst_ip == dst_ip && sl.ip_id == ip_id && sl.proto == proto) {
                s = &sl;
                break;
            }
        }
        // RFC 791: offset de fragmento deve ser multiplo de 8 bytes.
        // Se colidir com slot ativo, contabiliza overlap (Teardrop) antes de rejeitar.
        if ((frag_offset_bytes & 7u) != 0) {
            if (s) {
                for (size_t i = 0; i < plen; ++i) {
                    size_t pos = frag_offset_bytes + i;
                    if (s->present[pos >> 3] & (1u << (pos & 7u))) {
                        s->active = false;
                        ++rejected_overlap_;
                        return 0;
                    }
                }
            }
            ++rejected_malformed_;
            return 0;
        }
        if (!s) {
            // Anti-DoS: limite maximo de 2 slots por src_ip.
            size_t src_slots = 0;
            for (const auto& sl : slots_) {
                if (sl.active && sl.src_ip == src_ip) ++src_slots;
            }
            if (src_slots >= MAX_SLOTS_PER_SRC) { ++dropped_full_; return 0; }
            Slot* victim = nullptr;
            for (auto& sl : slots_) {
                if (!sl.active) { s = &sl; break; }
                if (!victim || sl.start_ms < victim->start_ms) victim = &sl;
            }
            if (!s) {
                // Tabela cheia: despeja o slot mais antigo (min start_ms) em vez de descartar trafego novo.
                s = victim;
                ++dropped_full_;
            }
            *s = Slot{};
            s->active = true;
            s->src_ip = src_ip; s->dst_ip = dst_ip; s->ip_id = ip_id; s->proto = proto;
            s->start_ms = now_ms;
        }
        uint16_t end = static_cast<uint16_t>(frag_offset_bytes + plen);
        if (s->have_last && end > s->total_len) {
            s->active = false;
            ++rejected_malformed_;
            return 0;
        }
        if (!more_frags) {
            if ((s->have_last && s->total_len != end) || s->max_end > end) {
                s->active = false;
                ++rejected_overlap_;
                return 0;
            }
        }
        // Defesa contra sobreposicao (RFC 5722 / Teardrop): rejeita pacote inteiro se qualquer byte colidir!
        for (size_t i = 0; i < plen; ++i) {
            size_t pos = frag_offset_bytes + i;
            if (s->present[pos >> 3] & (1u << (pos & 7u))) {
                s->active = false;
                ++rejected_overlap_;
                return 0;
            }
        }
        for (size_t i = 0; i < plen; ++i) {
            size_t pos = frag_offset_bytes + i;
            s->data[pos] = payload[i];
            s->present[pos >> 3] |= static_cast<uint8_t>(1u << (pos & 7u));
        }
        if (end > s->max_end) s->max_end = end;
        if (!more_frags) {
            s->total_len = end;
            s->have_last = true;
        }
        if (!s->have_last) return 0;
        for (uint16_t i = 0; i < s->total_len; ++i) {
            if (!(s->present[i >> 3] & (1u << (i & 7u)))) return 0;
        }
        size_t res = s->total_len;
        if (out_buf && out_cap >= res) memcpy(out_buf, s->data, res);
        else res = 0;
        s->active = false;
        ++reassembled_;
        return res;
    }

    uint64_t reassembled() const { return reassembled_; }
    uint64_t rejected_overlap() const { return rejected_overlap_; }
    uint64_t timeouts() const { return timeouts_; }

private:
    Slot     slots_[MAX_SLOTS]{};
    uint64_t reassembled_ = 0;
    uint64_t rejected_overlap_ = 0;
    uint64_t rejected_overflow_ = 0;
    uint64_t rejected_malformed_ = 0;
    uint64_t dropped_full_ = 0;
    uint64_t timeouts_ = 0;
};

// ============================================================ 2. TCP Listener + SYN Cookies
enum class TcpSrvState : uint8_t { CLOSED, LISTEN, ESTABLISHED, FIN_WAIT, TIME_WAIT };

class TcpServerListener {
public:
    static constexpr size_t BACKLOG = 8;

    struct Conn {
        bool        used = false;
        TcpSrvState st = TcpSrvState::CLOSED;
        uint32_t    peer_ip = 0;
        uint16_t    peer_port = 0;
        uint16_t    local_port = 0;
        uint32_t    snd_nxt = 0;
        uint32_t    rcv_nxt = 0;
        uint64_t    time_wait_until_ms = 0;
    };

    void init(const uint8_t secret_key[32], uint16_t port) {
        memcpy(secret_, secret_key, 32);
        local_port_ = port;
        listening_ = true;
        for (auto& c : conns_) c = Conn{};
    }

    // Gera SYN cookie stateless (HMAC-SHA256 truncado para 32 bits com epoca de 64s).
    uint32_t make_syn_cookie(uint32_t src_ip, uint16_t src_port, uint32_t client_isn, uint32_t epoch_64s) const {
        uint8_t msg[16]{};
        memcpy(msg + 0, &src_ip, 4);
        memcpy(msg + 4, &src_port, 2);
        memcpy(msg + 6, &local_port_, 2);
        memcpy(msg + 8, &client_isn, 4);
        memcpy(msg + 12, &epoch_64s, 4);
        uint8_t mac[32]{};
        crypto::Hmac<crypto::Sha256>::mac(secret_, 32, msg, sizeof(msg), mac);
        return (uint32_t(mac[0]) << 24) | (uint32_t(mac[1]) << 16) | (uint32_t(mac[2]) << 8) | mac[3];
    }

    // Valida ACK final do handshake (aceita epoca atual ou anterior para evitar falha na borda de 64s).
    int accept_ack(uint32_t src_ip, uint16_t src_port, uint32_t client_seq, uint32_t ack_num, uint32_t epoch_64s) {
        if (!listening_) return -1;
        uint32_t client_isn = client_seq - 1u;
        uint32_t expected_cur  = make_syn_cookie(src_ip, src_port, client_isn, epoch_64s) + 1u;
        uint32_t expected_prev = epoch_64s ? (make_syn_cookie(src_ip, src_port, client_isn, epoch_64s - 1u) + 1u) : expected_cur;
        if (ack_num != expected_cur && ack_num != expected_prev) {
            ++invalid_cookies_;
            return -1;
        }
        // Fecha replay de SYN cookie: impede alocar novo slot se ja existe conexao ativa para a mesma tupla.
        for (size_t i = 0; i < BACKLOG; ++i) {
            if (conns_[i].used && conns_[i].peer_ip == src_ip &&
                conns_[i].peer_port == src_port && conns_[i].local_port == local_port_) {
                return -1;
            }
        }
        for (size_t i = 0; i < BACKLOG; ++i) {
            if (!conns_[i].used) {
                conns_[i] = Conn{true, TcpSrvState::ESTABLISHED, src_ip, src_port, local_port_, ack_num, client_seq, 0};
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void on_fin(int idx, uint64_t now_ms) {
        if (idx >= 0 && static_cast<size_t>(idx) < BACKLOG && conns_[idx].used) {
            conns_[idx].st = TcpSrvState::TIME_WAIT;
            conns_[idx].time_wait_until_ms = now_ms + 30000ULL;
        }
    }
    void on_rst(int idx) {
        if (idx >= 0 && static_cast<size_t>(idx) < BACKLOG) conns_[idx] = Conn{};
    }
    void tick(uint64_t now_ms) {
        for (auto& c : conns_) {
            if (c.used && c.st == TcpSrvState::TIME_WAIT && now_ms >= c.time_wait_until_ms) c = Conn{};
        }
    }
    uint64_t invalid_cookies() const { return invalid_cookies_; }

private:
    uint8_t  secret_[32]{};
    uint16_t local_port_ = 0;
    bool     listening_ = false;
    Conn     conns_[BACKLOG]{};
    uint64_t invalid_cookies_ = 0;
};

} // namespace net_hardening
