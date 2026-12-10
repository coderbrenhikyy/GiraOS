#pragma once
// GiraOS Elite v4.1 — Ancoragem de Internet via USB (RNDIS, CDC-ECM e CDC-NCM)
// 100% freestanding (sem <string.h>), integrado a net::Nic e com validacao rigorosa
// de limites de pacote/frame para RNDIS, CDC-ECM e CDC-NCM.

#include "../include/types.hpp"
#include "../kernel/spinlock.hpp"
#include "nic.hpp"

namespace usb_tether {

// Classes USB padrao para ancoragem de rede
inline constexpr uint8_t USB_CLASS_WIRELESS  = 0xE0u; // RNDIS (subclass 0x01, proto 0x03)
inline constexpr uint8_t USB_CLASS_MISC      = 0xEFu; // RNDIS via IAD (subclass 0x04, proto 0x01)
inline constexpr uint8_t USB_CLASS_CDC       = 0x02u; // CDC-ECM (subclass 0x06), CDC-NCM (subclass 0x0D)

// Limites de quadro Ethernet e encapsulamento USB
inline constexpr size_t ETH_MIN_FRAME        = 14u;
inline constexpr size_t ETH_MAX_FRAME        = 1518u; // 1514 + 4 bytes 802.1Q VLAN
inline constexpr size_t RNDIS_HEADER_LEN     = 44u;
inline constexpr uint32_t RNDIS_PACKET_MSG   = 0x00000001u;
inline constexpr size_t NCM_NTH16_LEN        = 12u;
inline constexpr size_t NCM_NDP16_MIN_LEN    = 16u;
inline constexpr size_t NCM_HDR_TOTAL        = NCM_NTH16_LEN + NCM_NDP16_MIN_LEN;
inline constexpr size_t MAX_USB_TRANSFER     = 2048u;

enum class TetherProto : uint8_t { NONE = 0, RNDIS = 1, CDC_ECM = 2, CDC_NCM = 3 };

inline const char* proto_name(TetherProto p) {
    switch (p) {
        case TetherProto::RNDIS:   return "USB RNDIS";
        case TetherProto::CDC_ECM: return "USB CDC-ECM";
        case TetherProto::CDC_NCM: return "USB CDC-NCM";
        default:                   return "Desconectado";
    }
}

struct IpConfig {
    bool     dhcp_bound = false;
    uint32_t ipv4 = 0;       // ex.: 192.168.42.129
    uint32_t netmask = 0;    // ex.: 255.255.255.0
    uint32_t gateway = 0;    // ex.: 192.168.42.1
    uint32_t dns = 0;        // ex.: 1.1.1.1
    bool     ipv6_ready = false;
    uint8_t  ipv6_ll[16]{};  // fe80::...
};

class UsbTetheringDriver : public net::Nic {
public:
    static constexpr size_t RX_QUEUE_CAP = 4u;

    static TetherProto classify_usb_interface(uint8_t cls, uint8_t sub, uint8_t proto) {
        if ((cls == USB_CLASS_WIRELESS && sub == 0x01u && proto == 0x03u) ||
            (cls == USB_CLASS_MISC && sub == 0x04u && proto == 0x01u)) {
            return TetherProto::RNDIS;
        }
        if (cls == USB_CLASS_CDC && sub == 0x02u && proto == 0xFFu) return TetherProto::RNDIS;   // RNDIS "no formato CDC" (QEMU usb-net)
        if (cls == USB_CLASS_CDC && sub == 0x06u) return TetherProto::CDC_ECM;
        if (cls == USB_CLASS_CDC && sub == 0x0Du) return TetherProto::CDC_NCM;
        return TetherProto::NONE;
    }

    bool attach(uint8_t cls, uint8_t sub, uint8_t proto, const uint8_t mac[6]) {
        const TetherProto p = classify_usb_interface(cls, sub, proto);
        if (p == TetherProto::NONE || !mac) return false;
        gira::IrqSpinGuard g(lk_);
        proto_ = p;
        copy_bytes(mac_, mac, 6u);
        connected_ = true;
        rx_head_ = 0u;
        rx_tail_ = 0u;
        rx_count_ = 0u;

        // v4.8: sem IPv4 inventado (antes: 192.168.42.129 fixo, com link "ativo" sem nenhum I/O USB). O IPv4 vem do
        // DHCP que a pilha de rede roda sobre esta NIC; o link so sobe quando o transporte USB esta pronto (set_ready).
        ready_ = false;
        // Link-local IPv6 EUI-64 (fe80::...)
        zero_bytes(ip_.ipv6_ll, sizeof(ip_.ipv6_ll));
        ip_.ipv6_ll[0] = 0xFEu; ip_.ipv6_ll[1] = 0x80u;
        ip_.ipv6_ll[8] = static_cast<uint8_t>(mac_[0] ^ 0x02u);
        ip_.ipv6_ll[9] = mac_[1];
        ip_.ipv6_ll[10] = mac_[2];
        ip_.ipv6_ll[11] = 0xFFu; ip_.ipv6_ll[12] = 0xFEu;
        ip_.ipv6_ll[13] = mac_[3]; ip_.ipv6_ll[14] = mac_[4]; ip_.ipv6_ll[15] = mac_[5];
        ip_.ipv6_ready = true;
        return true;
    }

    // Transporte USB (v4.8): o xHCI registra a funcao que escreve no endpoint bulk OUT e avisa quando o handshake terminou.
    using TxFn = bool (*)(void* ctx, const uint8_t* usb_pkt, size_t usb_len);
    void bind_transport(void* ctx, TxFn tx) { gira::IrqSpinGuard g(lk_); tx_ctx_ = ctx; tx_fn_ = tx; }
    void set_ready(bool r) { gira::IrqSpinGuard g(lk_); ready_ = connected_ && r; }
    bool ready() const { return ready_; }

    void detach() {
        gira::IrqSpinGuard g(lk_);
        ready_ = false;
        tx_fn_ = nullptr; tx_ctx_ = nullptr;
        connected_ = false;
        proto_ = TetherProto::NONE;
        ip_ = IpConfig{};
        zero_bytes(mac_, sizeof(mac_));
        rx_head_ = 0u;
        rx_tail_ = 0u;
        rx_count_ = 0u;
    }

    // Encapsula quadro Ethernet conforme protocolo ativo (RNDIS 44B / NCM NTH16+NDP16 / ECM raw)
    // com checagem estrita de limites e anti-overflow.
    bool encapsulate_tx(const uint8_t* eth_frame, size_t eth_len,
                        uint8_t* usb_out, size_t usb_cap, size_t* out_len) const {
        if (!connected_ || !eth_frame || !usb_out || !out_len) return false;
        if (eth_len < ETH_MIN_FRAME || eth_len > ETH_MAX_FRAME) return false;

        if (proto_ == TetherProto::CDC_ECM) {
            if (eth_len > usb_cap || eth_len > MAX_USB_TRANSFER) return false;
            copy_bytes(usb_out, eth_frame, eth_len);
            *out_len = eth_len;
            return true;
        }

        if (proto_ == TetherProto::RNDIS) {
            const size_t total = RNDIS_HEADER_LEN + eth_len;
            if (total > usb_cap || total > MAX_USB_TRANSFER) return false;
            zero_bytes(usb_out, RNDIS_HEADER_LEN);
            write_le32(usb_out + 0u, RNDIS_PACKET_MSG);
            write_le32(usb_out + 4u, static_cast<uint32_t>(total));
            write_le32(usb_out + 8u, 36u); // DataOffset relativo ao byte 8 (8 + 36 = 44)
            write_le32(usb_out + 12u, static_cast<uint32_t>(eth_len));
            copy_bytes(usb_out + RNDIS_HEADER_LEN, eth_frame, eth_len);
            *out_len = total;
            return true;
        }

        if (proto_ == TetherProto::CDC_NCM) {
            const size_t total = NCM_HDR_TOTAL + eth_len;
            if (total > usb_cap || total > MAX_USB_TRANSFER) return false;
            zero_bytes(usb_out, NCM_HDR_TOTAL);
            // NTH16 ("NCMH")
            usb_out[0] = 'N'; usb_out[1] = 'C'; usb_out[2] = 'M'; usb_out[3] = 'H';
            write_le16(usb_out + 4u, static_cast<uint16_t>(NCM_NTH16_LEN));
            write_le16(usb_out + 6u, 0u); // sequence
            write_le16(usb_out + 8u, static_cast<uint16_t>(total));
            write_le16(usb_out + 10u, static_cast<uint16_t>(NCM_NTH16_LEN)); // wNdpIndex
            // NDP16 ("NCM0")
            uint8_t* ndp = usb_out + NCM_NTH16_LEN;
            ndp[0] = 'N'; ndp[1] = 'C'; ndp[2] = 'M'; ndp[3] = '0';
            write_le16(ndp + 4u, static_cast<uint16_t>(NCM_NDP16_MIN_LEN));
            write_le16(ndp + 6u, 0u); // wNextNdpIndex
            write_le16(ndp + 8u, static_cast<uint16_t>(NCM_HDR_TOTAL)); // wDatagramIndex[0]
            write_le16(ndp + 10u, static_cast<uint16_t>(eth_len));      // wDatagramLength[0]
            copy_bytes(usb_out + NCM_HDR_TOTAL, eth_frame, eth_len);
            *out_len = total;
            return true;
        }

        return false;
    }

    // Desencapsula pacote USB recebido validando cabecalhos, offsets e limites sem overflow.
    bool decapsulate_rx(const uint8_t* usb_pkt, size_t usb_len,
                        uint8_t* eth_out, size_t eth_cap, size_t* out_len) const {
        if (!connected_ || !usb_pkt || !eth_out || !out_len) return false;
        if (usb_len == 0u || usb_len > MAX_USB_TRANSFER) return false;

        if (proto_ == TetherProto::CDC_ECM) {
            if (usb_len < ETH_MIN_FRAME || usb_len > ETH_MAX_FRAME || usb_len > eth_cap) return false;
            copy_bytes(eth_out, usb_pkt, usb_len);
            *out_len = usb_len;
            return true;
        }

        if (proto_ == TetherProto::RNDIS) {
            if (usb_len < RNDIS_HEADER_LEN) return false;
            const uint32_t msg_type = read_le32(usb_pkt + 0u);
            const uint32_t msg_len  = read_le32(usb_pkt + 4u);
            const uint32_t data_off = read_le32(usb_pkt + 8u);
            const uint32_t data_len = read_le32(usb_pkt + 12u);
            if (msg_type != RNDIS_PACKET_MSG) return false;
            if (msg_len < RNDIS_HEADER_LEN || msg_len > usb_len) return false;
            if (data_len < ETH_MIN_FRAME || data_len > ETH_MAX_FRAME || data_len > eth_cap) return false;
            // Evita integer overflow em 8 + data_off + data_len
            if (data_off > msg_len - 8u) return false;
            const size_t payload_start = 8u + static_cast<size_t>(data_off);
            if (payload_start < RNDIS_HEADER_LEN) return false;
            if (static_cast<size_t>(data_len) > static_cast<size_t>(msg_len) - payload_start) return false;
            copy_bytes(eth_out, usb_pkt + payload_start, data_len);
            *out_len = data_len;
            return true;
        }

        if (proto_ == TetherProto::CDC_NCM) {
            if (usb_len < NCM_HDR_TOTAL) return false;
            if (usb_pkt[0] != 'N' || usb_pkt[1] != 'C' || usb_pkt[2] != 'M' || usb_pkt[3] != 'H') return false;
            const uint16_t nth_len   = read_le16(usb_pkt + 4u);
            const uint16_t block_len = read_le16(usb_pkt + 8u);
            const uint16_t ndp_idx   = read_le16(usb_pkt + 10u);
            if (nth_len < NCM_NTH16_LEN || block_len > usb_len) return false;
            if (ndp_idx < nth_len || static_cast<size_t>(ndp_idx) + NCM_NDP16_MIN_LEN > block_len) return false;
            const uint8_t* ndp = usb_pkt + ndp_idx;
            if (ndp[0] != 'N' || ndp[1] != 'C' || ndp[2] != 'M' || ndp[3] != '0') return false;
            const uint16_t ndp_len = read_le16(ndp + 4u);
            if (ndp_len < NCM_NDP16_MIN_LEN || static_cast<size_t>(ndp_idx) + ndp_len > block_len) return false;
            const uint16_t dg_idx = read_le16(ndp + 8u);
            const uint16_t dg_len = read_le16(ndp + 10u);
            if (dg_len < ETH_MIN_FRAME || dg_len > ETH_MAX_FRAME || dg_len > eth_cap) return false;
            if (dg_idx < nth_len || dg_idx > block_len ||
                static_cast<size_t>(dg_len) > static_cast<size_t>(block_len) - dg_idx) {
                return false;
            }
            const size_t dg_end  = static_cast<size_t>(dg_idx) + static_cast<size_t>(dg_len);
            const size_t ndp_end = static_cast<size_t>(ndp_idx) + static_cast<size_t>(ndp_len);
            if (static_cast<size_t>(dg_idx) < ndp_end && static_cast<size_t>(ndp_idx) < dg_end) {
                return false;
            }
            copy_bytes(eth_out, usb_pkt + dg_idx, dg_len);
            *out_len = dg_len;
            return true;
        }

        return false;
    }

    // Encapsula (RNDIS 44-byte header / NCM NTH16 / ECM raw) e transmite quadro Ethernet
    bool send_ethernet(const uint8_t* frame, size_t len) {
        if (!connected_ || !frame || len < ETH_MIN_FRAME || len > ETH_MAX_FRAME) return false;
        size_t usb_len = 0u;
        if (!encapsulate_tx(frame, len, tx_scratch_, sizeof(tx_scratch_), &usb_len)) return false;
        TxFn fn = nullptr; void* ctx = nullptr;
        {   // le o transporte sob trava; a chamada ao xHCI fica FORA dela (o xHCI tem a propria trava)
            gira::IrqSpinGuard g(lk_);
            if (ready_) { fn = tx_fn_; ctx = tx_ctx_; }
        }
        if (!fn || !fn(ctx, tx_scratch_, usb_len)) return false;   // so conta se transmitiu de verdade
        ++tx_packets_;
        tx_bytes_ += len;
        return true;
    }

    bool receive_ethernet(const uint8_t* frame, size_t len) {
        if (!frame || len < ETH_MIN_FRAME || len > ETH_MAX_FRAME) return false;
        gira::IrqSpinGuard g(lk_);
        if (!connected_ || rx_count_ >= RX_QUEUE_CAP) return false;
        copy_bytes(rx_queue_[rx_tail_], frame, len);
        rx_lens_[rx_tail_] = len;
        rx_tail_ = (rx_tail_ + 1u) % RX_QUEUE_CAP;
        ++rx_count_;
        ++rx_packets_;
        rx_bytes_ += len;
        return true;
    }

    // Desencapsula pacote USB bruto e enfileira o quadro Ethernet resultante para recv()
    bool ingest_usb_packet(const uint8_t* usb_pkt, size_t usb_len) {
        uint8_t frame[ETH_MAX_FRAME]{};
        size_t flen = 0u;
        if (!decapsulate_rx(usb_pkt, usb_len, frame, sizeof(frame), &flen)) return false;
        return receive_ethernet(frame, flen);
    }

    // Implementacao net::Nic
    const char* name() const override { return proto_name(proto_); }
    const uint8_t* mac() const override { return mac_; }
    bool link_up() const override { return connected_ && ready_; }
    uint32_t speed_mbps() const override { return link_up() ? 480u : 0u; }
    bool send(const uint8_t* frame, size_t len) override { return send_ethernet(frame, len); }

    size_t recv(uint8_t* out, size_t max_len) override {
        if (!out || max_len == 0u) return 0u;
        gira::IrqSpinGuard g(lk_);
        if (!connected_ || rx_count_ == 0u) return 0u;
        const size_t flen = rx_lens_[rx_head_];
        size_t copied = 0u;
        if (flen >= ETH_MIN_FRAME && flen <= ETH_MAX_FRAME && flen <= max_len) {
            copy_bytes(out, rx_queue_[rx_head_], flen);
            copied = flen;
        }
        rx_head_ = (rx_head_ + 1u) % RX_QUEUE_CAP;
        --rx_count_;
        return copied;
    }

    bool connected() const { return connected_; }
    TetherProto protocol() const { return proto_; }
    const IpConfig& ip() const { return ip_; }
    uint64_t tx_packets() const { return tx_packets_; }
    uint64_t rx_packets() const { return rx_packets_; }
    uint64_t tx_bytes() const { return tx_bytes_; }
    uint64_t rx_bytes() const { return rx_bytes_; }

private:
    static void copy_bytes(uint8_t* dst, const uint8_t* src, size_t n) {
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    }
    static void zero_bytes(uint8_t* dst, size_t n) {
        for (size_t i = 0; i < n; ++i) dst[i] = 0u;
    }
    static void write_le16(uint8_t* p, uint16_t v) {
        p[0] = static_cast<uint8_t>(v & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    }
    static void write_le32(uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    }
    static uint16_t read_le16(const uint8_t* p) {
        return static_cast<uint16_t>(p[0]) | static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
    }
    static uint32_t read_le32(const uint8_t* p) {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }

    gira::Spinlock lk_{};   // protege fila de recepcao e estado de conexao (threads: entrada xHCI x pilha)
    bool connected_ = false, ready_ = false;
    TxFn tx_fn_ = nullptr; void* tx_ctx_ = nullptr;
    TetherProto proto_ = TetherProto::NONE;
    uint8_t mac_[6]{};
    IpConfig ip_{};
    uint8_t tx_scratch_[MAX_USB_TRANSFER]{};
    uint8_t rx_queue_[RX_QUEUE_CAP][ETH_MAX_FRAME]{};
    size_t  rx_lens_[RX_QUEUE_CAP]{};
    size_t  rx_head_ = 0u;
    size_t  rx_tail_ = 0u;
    size_t  rx_count_ = 0u;
    uint64_t tx_packets_ = 0, rx_packets_ = 0;
    uint64_t tx_bytes_ = 0, rx_bytes_ = 0;
};

inline UsbTetheringDriver& driver() {
    static UsbTetheringDriver d;
    return d;
}

} // namespace usb_tether
