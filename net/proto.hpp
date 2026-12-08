#pragma once
// Primitivas de protocolo da pilha de rede: ordem de bytes de rede, soma de
// verificacao da Internet (RFC 1071), constantes de Ethernet/IPv4/UDP/ICMP e
// conversao de enderecos. Sem estado e sem alocacao: tudo aqui e testavel
// isoladamente e usado tanto pelo kernel quanto pelos testes.
#include "../include/types.hpp"

namespace net {

// ---------------------------------------------------------------- ordem de bytes
inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
inline uint32_t rd32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
inline void wr16(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v >> 8); p[1] = static_cast<uint8_t>(v); }
inline void wr32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24); p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);  p[3] = static_cast<uint8_t>(v);
}

// ---------------------------------------------------------------- constantes
constexpr size_t   ETH_HDR = 14;
constexpr size_t   ETH_MIN = 60;          // sem FCS; quadros menores recebem preenchimento
constexpr size_t   ETH_MTU = 1500;
constexpr size_t   ETH_MAX = ETH_HDR + ETH_MTU;
constexpr uint16_t ETH_ARP  = 0x0806;
constexpr uint16_t ETH_IPV4 = 0x0800;

constexpr size_t  IP_HDR = 20;
constexpr size_t  IP_MAX_PAYLOAD = ETH_MTU - IP_HDR;
constexpr uint8_t PROTO_ICMP = 1;
constexpr uint8_t PROTO_TCP  = 6;
constexpr uint8_t PROTO_UDP  = 17;

constexpr size_t UDP_HDR  = 8;
constexpr size_t ICMP_HDR = 8;
constexpr uint8_t ICMP_ECHO_REPLY = 0, ICMP_UNREACH = 3, ICMP_ECHO_REQUEST = 8, ICMP_TIME_EXCEEDED = 11;

constexpr uint32_t IP_BROADCAST = 0xFFFFFFFFu;

inline constexpr uint8_t MAC_BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

inline bool mac_eq(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 6) == 0; }
inline bool mac_is_broadcast(const uint8_t* m) { return mac_eq(m, MAC_BROADCAST); }
inline bool mac_is_multicast(const uint8_t* m) { return (m[0] & 1) != 0; }   // inclui broadcast

// ---------------------------------------------------------------- soma de verificacao (RFC 1071)
// Soma em complemento de um em palavras de 16 bits big-endian. Acumula em 32
// bits: 0xFFFF * 32768 palavras ainda cabe, muito alem de um quadro Ethernet.
inline uint32_t csum_partial(const uint8_t* p, size_t n, uint32_t sum = 0) {
    while (n > 1) { sum += rd16(p); p += 2; n -= 2; }
    if (n) sum += static_cast<uint32_t>(p[0]) << 8;
    return sum;
}
inline uint16_t csum_fold(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<uint16_t>(~sum);
}
// Soma de um bloco. Gerar: escreva o resultado no campo zerado. Verificar:
// sobre o bloco COM o campo preenchido, o resultado e 0 se estiver integro.
inline uint16_t checksum(const uint8_t* p, size_t n) { return csum_fold(csum_partial(p, n)); }

// Pseudo-cabecalho IPv4 de UDP/TCP (RFC 768).
inline uint32_t pseudo_sum(uint32_t src, uint32_t dst, uint8_t proto, size_t len) {
    return (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + proto + static_cast<uint32_t>(len);
}
// Soma do UDP para gravar no cabecalho (0 vira 0xFFFF: zero significa "sem soma").
inline uint16_t udp_checksum(uint32_t src, uint32_t dst, const uint8_t* seg, size_t len) {
    uint16_t c = csum_fold(csum_partial(seg, len, pseudo_sum(src, dst, PROTO_UDP, len)));
    return c == 0 ? 0xFFFF : c;
}
// Verifica um segmento UDP recebido (campo de soma 0 = remetente nao calculou).
inline bool udp_checksum_ok(uint32_t src, uint32_t dst, const uint8_t* seg, size_t len) {
    if (len < UDP_HDR) return false;
    if (rd16(seg + 6) == 0) return true;
    return csum_fold(csum_partial(seg, len, pseudo_sum(src, dst, PROTO_UDP, len))) == 0;
}

// ---------------------------------------------------------------- enderecos
// IPv4 em ordem de host: 10.0.2.15 == 0x0A00020F.
constexpr uint32_t ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(c) << 8) | d;
}

// Converte "a.b.c.d" (decimal estrito, 0..255, sem zeros a esquerda ambiguos).
inline bool parse_ipv4(const char* s, uint32_t& out) {
    if (!s) return false;
    uint32_t v = 0;
    for (int part = 0; part < 4; ++part) {
        if (*s < '0' || *s > '9') return false;
        uint32_t o = 0;
        int digits = 0;
        const char* start = s;
        while (*s >= '0' && *s <= '9') {
            o = o * 10 + static_cast<uint32_t>(*s - '0');
            if (++digits > 3 || o > 255) return false;
            ++s;
        }
        if (digits > 1 && *start == '0') return false;   // "010" seria octal em outros sistemas
        v = (v << 8) | o;
        if (part < 3) { if (*s != '.') return false; ++s; }
    }
    if (*s) return false;
    out = v;
    return true;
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

// Comprimento do prefixo de uma mascara contigua; -1 se nao for contigua.
inline int mask_prefix(uint32_t mask) {
    int n = 0;
    while (n < 32 && (mask & (0x80000000u >> n))) ++n;
    uint32_t want = n == 0 ? 0 : (0xFFFFFFFFu << (32 - n));
    return mask == want ? n : -1;
}

} // namespace net

