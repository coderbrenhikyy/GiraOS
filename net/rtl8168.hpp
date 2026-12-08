#pragma once
// GiraOS Elite v4.1 — Driver Nativo Ethernet Realtek PCIe FE/GbE (RTL810xE / RTL8168)
// 100% freestanding (sem <string.h>) e integrado a interface net::Nic.
//
// PCI IDs alvo no Dell Inspiron 15 5558 e notebooks modernos:
//   - 10EC:8136 (RTL810xE PCI Express Fast Ethernet 100 Mbps; subsys 06AE:1028, rev 07)
//   - 10EC:8168 (RTL8111/8168/8411 PCI Express Gigabit Ethernet 1000 Mbps)
//   - 10EC:8125 (RTL8125 2.5GbE)

#include "../include/types.hpp"
#include "nic.hpp"

namespace rtl8168 {

inline constexpr uint16_t PCI_VENDOR_REALTEK    = 0x10ECu;
inline constexpr uint16_t DEV_RTL810XE          = 0x8136u; // RTL810xE/FE 10/100 Mbps
inline constexpr uint16_t DEV_RTL8168           = 0x8168u; // RTL8111/8168 10/100/1000 Mbps
inline constexpr uint16_t DEV_RTL8125           = 0x8125u; // RTL8125 2.5GbE

// Hardware alvo Dell Inspiron 15 5558 (PCI 10EC:8136, subsys 06AE:1028, rev 07)
inline constexpr uint16_t SUBSYS_DELL_5558_VID  = 0x1028u;
inline constexpr uint16_t SUBSYS_DELL_5558_DID  = 0x06AEu;
inline constexpr uint8_t  REV_DELL_5558_RTL8136 = 0x07u;

// Registradores MMIO RTL810xE / RTL8168
inline constexpr uint32_t REG_MAC0              = 0x00u;
inline constexpr uint32_t REG_MAC4              = 0x04u;
inline constexpr uint32_t REG_TNPDS_LO          = 0x20u; // TX Normal Priority Descriptor Base Low
inline constexpr uint32_t REG_TNPDS_HI          = 0x24u; // TX Base High (64-bit DMA)
inline constexpr uint32_t REG_CR                = 0x37u; // Command Register (Reset=0x10, RE=0x08, TE=0x04)
inline constexpr uint32_t REG_TPPOLL            = 0x38u; // TX Priority Polling (NPQ=0x40)
inline constexpr uint32_t REG_IMR               = 0x3Cu; // Interrupt Mask
inline constexpr uint32_t REG_ISR               = 0x3Eu; // Interrupt Status
inline constexpr uint32_t REG_TXCONFIG          = 0x40u;
inline constexpr uint32_t REG_RXCONFIG          = 0x44u;
inline constexpr uint32_t REG_9346CR            = 0x50u; // EEPROM/Config Write Unlock (0xC0=unlock, 0x00=lock)
inline constexpr uint32_t REG_PHYSTATUS         = 0x6Cu; // LinkSts=0x02, 1000MF=0x10, 100M=0x08, 10M=0x04
inline constexpr uint32_t REG_RMS               = 0xDAu; // RX Max Packet Size (16-bit)
inline constexpr uint32_t REG_RDSAR_LO          = 0xE4u; // RX Descriptor Start Addr Low
inline constexpr uint32_t REG_RDSAR_HI          = 0xE8u; // RX Descriptor Start Addr High (64-bit DMA)
inline constexpr uint32_t REG_MTPS              = 0xECu; // Max TX Packet Size (unidades de 128 bytes)

// Bits de controle de descritor DMA 64-bit
inline constexpr uint32_t DESC_OWN              = 1u << 31;
inline constexpr uint32_t DESC_EOR              = 1u << 30;
inline constexpr uint32_t DESC_FS               = 1u << 29;
inline constexpr uint32_t DESC_LS               = 1u << 28;
inline constexpr uint32_t DESC_LEN_MASK         = 0x3FFFu;

struct MmioOps {
    void* ctx = nullptr;
    uint8_t  (*rd8)(void* ctx, uint32_t reg) = nullptr;
    void     (*wr8)(void* ctx, uint32_t reg, uint8_t val) = nullptr;
    uint32_t (*rd32)(void* ctx, uint32_t reg) = nullptr;
    void     (*wr32)(void* ctx, uint32_t reg, uint32_t val) = nullptr;
};

struct alignas(16) Desc64 {
    uint32_t opts1 = 0; // OWN (bit 31), EOR (bit 30), FS (29), LS (28), len [13:0]
    uint32_t opts2 = 0;
    uint64_t buf_addr = 0;
};
static_assert(sizeof(Desc64) == 16, "Desc64 Realtek deve ter 16 bytes");

class RealtekNic : public net::Nic {
public:
    static constexpr size_t RING_SIZE     = 16u;
    static constexpr size_t MIN_FRAME     = 14u;
    static constexpr size_t MIN_WIRE_LEN  = 60u;
    static constexpr size_t MAX_FRAME     = 1536u;

    static bool is_supported_pci(uint16_t vendor, uint16_t device) {
        // RTL8125 (2.5GbE) possui mapa de registradores proprio e nao e ativado neste driver
        return vendor == PCI_VENDOR_REALTEK &&
               (device == DEV_RTL810XE || device == DEV_RTL8168);
    }

    bool init(uint16_t vendor, uint16_t device, const MmioOps& mmio,
              uint64_t tx_ring_phys, uint64_t rx_ring_phys) {
        return init_pci(vendor, device, 0u, 0u, 0u, mmio, tx_ring_phys, rx_ring_phys);
    }

    bool init_pci(uint16_t vendor, uint16_t device,
                  uint16_t subsys_vendor, uint16_t subsys_device, uint8_t rev_id,
                  const MmioOps& mmio, uint64_t tx_ring_phys, uint64_t rx_ring_phys) {
        if (!is_supported_pci(vendor, device) || !mmio.rd8 || !mmio.wr8 || !mmio.rd32 || !mmio.wr32) {
            return false;
        }
        ready_ = false;
        device_id_ = device;
        subsys_vendor_ = subsys_vendor;
        subsys_device_ = subsys_device;
        rev_id_ = rev_id;
        mmio_ = mmio;

        // Soft reset com espera limitada pelo bit RST (0x10)
        mmio_.wr8(mmio_.ctx, REG_CR, 0x10u);
        for (uint32_t spins = 0; spins < 1024u; ++spins) {
            if ((mmio_.rd8(mmio_.ctx, REG_CR) & 0x10u) == 0u) break;
        }

        // Desabilita interrupcoes (operacao segura por polling)
        mmio_.wr32(mmio_.ctx, REG_IMR, 0x00000000u);

        // Leitura do endereco MAC de 6 bytes
        const uint32_t m0 = mmio_.rd32(mmio_.ctx, REG_MAC0);
        const uint32_t m4 = mmio_.rd32(mmio_.ctx, REG_MAC4);
        mac_[0] = static_cast<uint8_t>(m0 & 0xFFu);
        mac_[1] = static_cast<uint8_t>((m0 >> 8) & 0xFFu);
        mac_[2] = static_cast<uint8_t>((m0 >> 16) & 0xFFu);
        mac_[3] = static_cast<uint8_t>((m0 >> 24) & 0xFFu);
        mac_[4] = static_cast<uint8_t>(m4 & 0xFFu);
        mac_[5] = static_cast<uint8_t>((m4 >> 8) & 0xFFu);

        // Inicializa aneis TX/RX antes de programar registradores DMA e habilitar RE | TE
        for (size_t i = 0; i < RING_SIZE; ++i) {
            tx_ring_[i] = Desc64{};
            tx_ring_[i].buf_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tx_bufs_[i]));

            rx_ring_[i] = Desc64{};
            rx_ring_[i].buf_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rx_bufs_[i]));
            const uint32_t eor = (i + 1u == RING_SIZE) ? DESC_EOR : 0u;
            rx_ring_[i].opts1 = DESC_OWN | eor | static_cast<uint32_t>(MAX_FRAME & DESC_LEN_MASK);
        }
        tx_idx_ = 0;
        rx_idx_ = 0;
        tx_packets_ = 0;
        tx_bytes_ = 0;
        rx_packets_ = 0;
        rx_bytes_ = 0;
        asm volatile("" ::: "memory");

        // Desbloqueia registradores de configuracao (9346CR = 0xC0)
        mmio_.wr8(mmio_.ctx, REG_9346CR, 0xC0u);

        // Configura aneis DMA de 64 bits (alinhados em 256B; fallback identidade quando 0)
        const uint64_t tx_phys = tx_ring_phys ? tx_ring_phys : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tx_ring_));
        const uint64_t rx_phys = rx_ring_phys ? rx_ring_phys : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rx_ring_));
        mmio_.wr32(mmio_.ctx, REG_TNPDS_LO, static_cast<uint32_t>(tx_phys & 0xFFFFFFFFULL));
        mmio_.wr32(mmio_.ctx, REG_TNPDS_HI, static_cast<uint32_t>(tx_phys >> 32));
        mmio_.wr32(mmio_.ctx, REG_RDSAR_LO, static_cast<uint32_t>(rx_phys & 0xFFFFFFFFULL));
        mmio_.wr32(mmio_.ctx, REG_RDSAR_HI, static_cast<uint32_t>(rx_phys >> 32));

        // Tamanho maximo de quadro RX (RMS 16-bit LE em 0xDA) e TX (MTPS)
        mmio_.wr8(mmio_.ctx, REG_RMS, static_cast<uint8_t>(MAX_FRAME & 0xFFu));
        mmio_.wr8(mmio_.ctx, REG_RMS + 1u, static_cast<uint8_t>((MAX_FRAME >> 8) & 0xFFu));
        mmio_.wr8(mmio_.ctx, REG_MTPS, 0x0Cu); // 12 * 128 = 1536 bytes

        // Habilita RX + TX conforme familia: RTL810xE (FE) vs RTL8168/8125 (GbE)
        const uint32_t rx_cfg = (device_id_ == DEV_RTL810XE)
                                    ? 0x0000E70Eu // APM | AM | AB + MXDMA/RXFTH para RTL810xE
                                    : 0x0000E70Au;
        const uint32_t tx_cfg = 0x03000700u; // IFG padrao + MXDMA ilimitado
        mmio_.wr32(mmio_.ctx, REG_RXCONFIG, rx_cfg);
        mmio_.wr32(mmio_.ctx, REG_TXCONFIG, tx_cfg);

        // Re-bloqueia registradores de configuracao e ativa RE | TE
        mmio_.wr8(mmio_.ctx, REG_9346CR, 0x00u);
        asm volatile("" ::: "memory");
        mmio_.wr8(mmio_.ctx, REG_CR, 0x0Cu); // RE | TE

        ready_ = true;
        return true;
    }

    const char* name() const override {
        switch (device_id_) {
            case DEV_RTL810XE: return "Realtek RTL810xE/FE (10EC:8136)";
            case DEV_RTL8168:  return "Realtek RTL8168/8111 (10EC:8168)";
            case DEV_RTL8125:  return "Realtek RTL8125 (10EC:8125)";
            default:           return "Realtek Ethernet";
        }
    }

    const uint8_t* mac() const override { return mac_; }

    bool link_up() const override {
        if (!ready_) return false;
        return (mmio_.rd8(mmio_.ctx, REG_PHYSTATUS) & 0x02u) != 0u;
    }

    uint32_t link_speed_mbps() const {
        if (!ready_) return 0u;
        const uint8_t ps = mmio_.rd8(mmio_.ctx, REG_PHYSTATUS);
        if ((ps & 0x02u) == 0u) return 0u;
        // RTL810xE (10EC:8136) e Fast Ethernet (10/100 Mbps)
        if (device_id_ == DEV_RTL810XE) {
            if (ps & 0x08u) return 100u;
            if (ps & 0x04u) return 10u;
            return 100u;
        }
        if (ps & 0x10u) return 1000u;
        if (ps & 0x08u) return 100u;
        if (ps & 0x04u) return 10u;
        return 100u;
    }

    uint32_t speed_mbps() const override { return link_speed_mbps(); }

    bool send_frame(const uint8_t* frame, size_t len) {
        if (!ready_ || !frame || len < MIN_FRAME || len > MAX_FRAME) return false;
        Desc64& d = tx_ring_[tx_idx_];
        if ((d.opts1 & DESC_OWN) != 0u) return false;
        uint8_t* dst = tx_bufs_[tx_idx_];
        copy_bytes(dst, frame, len);
        size_t wire_len = len;
        if (wire_len < MIN_WIRE_LEN) {
            zero_bytes(dst + wire_len, MIN_WIRE_LEN - wire_len);
            wire_len = MIN_WIRE_LEN;
        }
        const uint32_t eor = (tx_idx_ + 1u == RING_SIZE) ? DESC_EOR : 0u;
        asm volatile("" ::: "memory");
        d.opts1 = DESC_OWN | eor | DESC_FS | DESC_LS | static_cast<uint32_t>(wire_len & DESC_LEN_MASK);
        asm volatile("" ::: "memory");
        mmio_.wr8(mmio_.ctx, REG_TPPOLL, 0x40u); // NPQ
        tx_idx_ = (tx_idx_ + 1u) % RING_SIZE;
        ++tx_packets_;
        tx_bytes_ += len;
        return true;
    }

    bool send(const uint8_t* frame, size_t len) override {
        return send_frame(frame, len);
    }

    size_t recv(uint8_t* out, size_t max_len) override {
        if (!ready_ || !out || max_len == 0u) return 0u;
        volatile Desc64& d = rx_ring_[rx_idx_];
        // Bit OWN=1 indica que o descritor ainda pertence a placa (nada recebido)
        const uint32_t opts = d.opts1;
        if ((opts & DESC_OWN) != 0u) return 0u;
        const bool frame_ok = ((opts & (DESC_FS | DESC_LS)) == (DESC_FS | DESC_LS)) &&
                              ((opts & (1u << 21)) == 0u);
        const size_t frame_len = static_cast<size_t>(opts & DESC_LEN_MASK);
        size_t copied = 0u;
        if (frame_ok && frame_len >= MIN_FRAME && frame_len <= MAX_FRAME && frame_len <= max_len) {
            copy_bytes(out, rx_bufs_[rx_idx_], frame_len);
            copied = frame_len;
            ++rx_packets_;
            rx_bytes_ += frame_len;
        }

        // Devolve o descritor RX para o hardware
        const uint32_t eor = (rx_idx_ + 1u == RING_SIZE) ? DESC_EOR : 0u;
        d.opts2 = 0u;
        asm volatile("" ::: "memory");
        d.opts1 = DESC_OWN | eor | static_cast<uint32_t>(MAX_FRAME & DESC_LEN_MASK);
        rx_idx_ = (rx_idx_ + 1u) % RING_SIZE;
        return copied;
    }

    // Auxiliar para testes unitarios: simula entrega DMA de um quadro no slot RX atual.
    bool inject_rx_for_test(const uint8_t* frame, size_t len) {
        if (!ready_ || !frame || len < MIN_FRAME || len > MAX_FRAME) return false;
        Desc64& d = rx_ring_[rx_idx_];
        if ((d.opts1 & DESC_OWN) == 0u) return false; // slot ja ocupado
        copy_bytes(rx_bufs_[rx_idx_], frame, len);
        const uint32_t eor = (rx_idx_ + 1u == RING_SIZE) ? DESC_EOR : 0u;
        d.opts1 = eor | DESC_FS | DESC_LS | static_cast<uint32_t>(len & DESC_LEN_MASK);
        return true;
    }

    bool ready() const { return ready_; }
    bool is_rtl810xe() const { return device_id_ == DEV_RTL810XE; }
    uint16_t device_id() const { return device_id_; }
    uint16_t subsys_vendor() const { return subsys_vendor_; }
    uint16_t subsys_device() const { return subsys_device_; }
    uint8_t  rev_id() const { return rev_id_; }
    uint64_t tx_packets() const { return tx_packets_; }
    uint64_t tx_bytes() const { return tx_bytes_; }
    uint64_t rx_packets() const { return rx_packets_; }
    uint64_t rx_bytes() const { return rx_bytes_; }

private:
    static void copy_bytes(uint8_t* dst, const uint8_t* src, size_t n) {
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    }
    static void zero_bytes(uint8_t* dst, size_t n) {
        for (size_t i = 0; i < n; ++i) dst[i] = 0u;
    }

    bool ready_ = false;
    uint16_t device_id_ = 0;
    uint16_t subsys_vendor_ = 0;
    uint16_t subsys_device_ = 0;
    uint8_t  rev_id_ = 0;
    MmioOps mmio_{};
    uint8_t mac_[6]{};
    alignas(256) Desc64 tx_ring_[RING_SIZE]{};
    alignas(256) Desc64 rx_ring_[RING_SIZE]{};
    uint8_t tx_bufs_[RING_SIZE][MAX_FRAME]{};
    uint8_t rx_bufs_[RING_SIZE][MAX_FRAME]{};
    size_t tx_idx_ = 0;
    size_t rx_idx_ = 0;
    uint64_t tx_packets_ = 0;
    uint64_t tx_bytes_ = 0;
    uint64_t rx_packets_ = 0;
    uint64_t rx_bytes_ = 0;
};

inline RealtekNic& nic() {
    static RealtekNic n;
    return n;
}

} // namespace rtl8168
