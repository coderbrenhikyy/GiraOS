#pragma once
// Pilha de rede do GiraOS Elite 1.0 — INTERFACE E ESTADO.
//
// SITUACAO: os drivers (virtio-net no modo nativo, SNP do firmware no modo
// firmware) e os protocolos (ARP/IPv4/ICMP/UDP/DHCP/DNS/TCP/HTTP) AINDA NAO
// FORAM IMPLEMENTADOS. Esta camada expoe o estado da conexao para a interface
// (Configuracoes > Rede, Navegador) e responde honestamente "sem conexao".
#include "../include/types.hpp"

namespace net {

struct Stats { uint64_t rx_frames = 0, tx_frames = 0, rx_bytes = 0, tx_bytes = 0; };

class Stack {
public:
    bool has_nic() const { return nic_ != 0; }
    bool up() const { return has_nic() && ip_ != 0; }
    const char* nic_name() const { return has_nic() ? nic_name_ : "Nenhuma placa de rede suportada (driver em desenvolvimento)"; }
    uint32_t ip() const { return ip_; }
    uint32_t mask() const { return mask_; }
    uint32_t gateway() const { return gw_; }
    uint32_t dns() const { return dns_; }
    const uint8_t* mac() const { return mac_; }
    const Stats& stats() const { return stats_; }
    void request_dhcp() { ++dhcp_requests_; }
    uint32_t dhcp_requests() const { return dhcp_requests_; }
    void poll(uint64_t) {}

private:
    int      nic_ = 0;
    char     nic_name_[48] = "";
    uint32_t ip_ = 0, mask_ = 0, gw_ = 0, dns_ = 0;
    uint8_t  mac_[6] = {};
    Stats    stats_{};
    uint32_t dhcp_requests_ = 0;
};

inline Stack& stack() {
    static constinit Stack s{};
    return s;
}

inline void format_ip(uint32_t ip, char* out, size_t n) {
    out[0] = 0;
    for (int i = 3; i >= 0; --i) {
        kstd::cat_u64(out, (ip >> (i * 8)) & 0xFF, n);
        if (i) kstd::strcat_safe(out, ".", n);
    }
}

inline void format_mac(const uint8_t* m, char* out, size_t n) {
    static constexpr char H[] = "0123456789abcdef";
    size_t k = 0;
    for (int i = 0; i < 6 && k + 3 < n; ++i) {
        out[k++] = H[m[i] >> 4];
        out[k++] = H[m[i] & 15];
        if (i < 5) out[k++] = ':';
    }
    out[k] = 0;
}
} // namespace net
