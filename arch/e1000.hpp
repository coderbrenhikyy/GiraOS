#pragma once
// Driver Ethernet Intel e1000 / e1000e (82540EM, 82545EM, 82574L, I217/I219)
// sobre PCI MMIO, implementando net::Nic para o modo nativo (x86_64 e ARM64).
//
// Operacao por consulta (sem IRQ/MSI), com anel de 32 descritores RX e 32 TX
// estaticos na .bss (estrutura Rings fora do objeto polimorfico). Valida todos
// os tamanhos e indices vindos do hardware antes de copiar quadros.
#include "pci_access.hpp"
#include "../net/nic.hpp"

namespace e1000 {

constexpr size_t NDESC     = 32;
constexpr size_t BUF_SIZE  = 2048;
constexpr size_t FRAME_MAX = 1514;

// Registradores MMIO (Intel 8254x / 82574 SDM)
constexpr uint32_t REG_CTRL    = 0x0000;
constexpr uint32_t REG_STATUS  = 0x0008;
constexpr uint32_t REG_EERD    = 0x0014;
constexpr uint32_t REG_IMC     = 0x00D8;
constexpr uint32_t REG_RCTL    = 0x0100;
constexpr uint32_t REG_TCTL    = 0x0400;
constexpr uint32_t REG_TIPG    = 0x0410;
constexpr uint32_t REG_RDBAL   = 0x2800;
constexpr uint32_t REG_RDBAH   = 0x2804;
constexpr uint32_t REG_RDLEN   = 0x2808;
constexpr uint32_t REG_RDH     = 0x2810;
constexpr uint32_t REG_RDT     = 0x2818;
constexpr uint32_t REG_TDBAL   = 0x3800;
constexpr uint32_t REG_TDBAH   = 0x3804;
constexpr uint32_t REG_TDLEN   = 0x3808;
constexpr uint32_t REG_TDH     = 0x3810;
constexpr uint32_t REG_TDT     = 0x3818;
constexpr uint32_t REG_MTA     = 0x5200; // 128 dwords
constexpr uint32_t REG_RAL0    = 0x5400;
constexpr uint32_t REG_RAH0    = 0x5404;

struct alignas(16) RxDesc {
    uint64_t addr;
    uint16_t length;
    uint16_t csum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
};
static_assert(sizeof(RxDesc) == 16);

struct alignas(16) TxDesc {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
};
static_assert(sizeof(TxDesc) == 16);

// [cache-l1l2l3, Passo 6 / Bug 2 / GAP-10] Coerencia DMA com DIRECAO
// explicita — o antigo dma_sync() era so dma_invalidate() e era usado
// nos dois sentidos, o que esta ERRADO no TX: depois de a CPU escrever
// o buffer, o dispositivo precisa LER dado novo, e invalidate descarta
// a linha suja em vez de escreve-la (bug latente no ARM64; inofensivo no
// x86, que e cache-coerente). Regra:
//   dma_sync_to_device():   dma_clean()     — CPU escreveu, dispositivo le;
//   dma_sync_from_device(): dma_invalidate() — dispositivo escreveu, CPU le.
// Descritores seguem a mesma regra: antes de LER o status/DD que o
// dispositivo escreveu -> from_device; depois de ESCREVER o descritor
// que o dispositivo vai ler -> to_device.
inline void dma_sync_to_device(const void* p, size_t n) { hal::dma_clean(p, n); }
inline void dma_sync_from_device(const void* p, size_t n) { hal::dma_invalidate(p, n); }

struct Rings {
    alignas(128) RxDesc rx[NDESC]{};
    alignas(128) TxDesc tx[NDESC]{};
    // [cache-l1l2l3, Passo 4, S-09] Buffers DMA alinhados a 128 B (isola linhas de ate 128 B):
    // um buffer nunca divide a linha com o vizinho, mesmo em CPU com
    // linha de 128 B — sem isso, o dma_clean/invalidate de um buffer
    // tocaria a linha do buffer ao lado.
    alignas(128) uint8_t rxbuf[NDESC][BUF_SIZE]{};
    alignas(128) uint8_t txbuf[NDESC][BUF_SIZE]{};
};

class Driver : public net::Nic {
public:
    struct Stats { uint64_t rx = 0, tx = 0, bad = 0, tx_full = 0; };

    static bool is_supported_id(uint16_t vendor, uint16_t dev) {
        if (vendor != 0x8086) return false;
        switch (dev) {
            case 0x100E: case 0x100F: case 0x1004: case 0x1019: case 0x107C:
            case 0x109A: case 0x10D3: case 0x10EA: case 0x1502: case 0x1503:
            case 0x153A: case 0x15B7: case 0x15B8: case 0x10F5: case 0x10BD:
                return true;
            default: return false;
        }
    }

    bool attach(pci::ConfigAccess& a, Rings& mem, int skip = 0) {
        m_ = &mem;
        bool found = false;
        pci::for_each(a, [&](const pci::Device& d) {
            if (found || !is_supported_id(d.vendor, d.device)) return;
            if (skip > 0) { --skip; return; }
            if (init_device(a, d)) found = true;
        });
        return found;
    }

    const char* name() const override { return name_; }
    const uint8_t* mac() const override { return mac_; }
    bool link_up() const override {
        if (!ready_) return false;
        return (r32(REG_STATUS) & 0x02u) != 0; // STATUS.LU
    }

    bool send(const uint8_t* frame, size_t len) override {
        if (!ready_ || !frame || len < 14 || len > FRAME_MAX) return false;
        uint32_t cur = tx_tail_;
        TxDesc& d = m_->tx[cur];
        dma_sync_from_device(&d, sizeof(d));
        if (!(d.status & 0x01u)) { ++stats_.tx_full; return false; } // DD ainda nao concluido
        uint8_t* buf = m_->txbuf[cur];
        memcpy(buf, frame, len);
        dma_sync_to_device(buf, len);
        d.addr   = reinterpret_cast<uintptr_t>(buf);
        d.length = static_cast<uint16_t>(len);
        d.cso    = 0;
        d.cmd    = 0x0Bu; // EOP | IFCS | RS
        d.status = 0;
        d.css    = 0;
        d.special = 0;
        dma_sync_to_device(&d, sizeof(d));
        tx_tail_ = (cur + 1) % NDESC;
        w32(REG_TDT, tx_tail_);
        ++stats_.tx;
        return true;
    }

    size_t recv(uint8_t* out, size_t cap) override {
        if (!ready_ || !out || !cap) return 0;
        for (size_t guard = 0; guard < NDESC; ++guard) {
            uint32_t cur = rx_cur_;
            RxDesc& d = m_->rx[cur];
            dma_sync_from_device(&d, sizeof(d));
            if (!(d.status & 0x01u)) return 0; // DD = 0: nada recebido
            uint16_t len = d.length;
            uint8_t err = d.errors;
            uint8_t st = d.status;
            size_t got = 0;
            bool ok = (st & 0x02u) != 0 && err == 0 && len >= 14 && len <= FRAME_MAX && len <= cap;
            if (ok) {
                dma_sync_from_device(m_->rxbuf[cur], len);
                memcpy(out, m_->rxbuf[cur], len);
                got = len;
            }
            d.status = 0;
            d.errors = 0;
            d.length = 0;
            dma_sync_to_device(&d, sizeof(d));
            w32(REG_RDT, cur);
            rx_cur_ = (cur + 1) % NDESC;
            if (ok) { ++stats_.rx; return got; }
            ++stats_.bad;
        }
        return 0;
    }

    bool ready() const { return ready_; }
    const Stats& stats() const { return stats_; }

private:
    uint32_t r32(uint32_t off) const { return *reinterpret_cast<volatile uint32_t*>(mmio_ + off); }
    void     w32(uint32_t off, uint32_t v) const { *reinterpret_cast<volatile uint32_t*>(mmio_ + off) = v; }

    bool read_eeprom(uint16_t addr, uint16_t& val, bool shift2) const {
        uint32_t req = shift2 ? ((static_cast<uint32_t>(addr) << 2) | 1u) : ((static_cast<uint32_t>(addr) << 8) | 1u);
        uint32_t done_bit = shift2 ? 0x02u : 0x10u;
        w32(REG_EERD, req);
        for (int i = 0; i < 10000; ++i) {
            uint32_t v = r32(REG_EERD);
            if (v & done_bit) { val = static_cast<uint16_t>(v >> 16); return true; }
            asm volatile("" ::: "memory");
        }
        return false;
    }

    void read_mac(const pci::Device& d) {
        // 1. Tenta RAL0/RAH0 (QEMU e muitos firmwares ja gravam o MAC aqui)
        uint32_t ral = r32(REG_RAL0);
        uint32_t rah = r32(REG_RAH0);
        if ((ral != 0 && ral != 0xFFFFFFFFu) || ((rah & 0xFFFFu) != 0 && (rah & 0xFFFFu) != 0xFFFFu)) {
            mac_[0] = static_cast<uint8_t>(ral);
            mac_[1] = static_cast<uint8_t>(ral >> 8);
            mac_[2] = static_cast<uint8_t>(ral >> 16);
            mac_[3] = static_cast<uint8_t>(ral >> 24);
            mac_[4] = static_cast<uint8_t>(rah);
            mac_[5] = static_cast<uint8_t>(rah >> 8);
            if ((mac_[0] & 1) == 0) return;
        }
        // 2. EEPROM (8254x shift 8 ou 8257x shift 2)
        uint16_t w0 = 0, w1 = 0, w2 = 0;
        bool shift2 = (d.device == 0x10D3 || d.device == 0x10EA || d.device >= 0x1500);
        if (read_eeprom(0, w0, shift2) && read_eeprom(1, w1, shift2) && read_eeprom(2, w2, shift2)) {
            uint8_t m[6] = {
                static_cast<uint8_t>(w0), static_cast<uint8_t>(w0 >> 8),
                static_cast<uint8_t>(w1), static_cast<uint8_t>(w1 >> 8),
                static_cast<uint8_t>(w2), static_cast<uint8_t>(w2 >> 8)
            };
            if ((m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) != 0 && (m[0] & 1) == 0 && m[0] != 0xFF) {
                memcpy(mac_, m, 6);
                return;
            }
        }
        // 3. Fallback administrado localmente
        uint8_t fb[6] = {0x02, 0x47, 0x45, d.bus, d.dev, d.fn};
        memcpy(mac_, fb, 6);
    }

    bool init_device(pci::ConfigAccess& a, const pci::Device& d) {
        if (!d.bar[0] || d.bar_io[0]) return false;
        pci::enable(a, d);
        mmio_ = static_cast<uintptr_t>(d.bar[0]);

        // Desliga interrupcoes e reinicia o controlador
        w32(REG_IMC, 0xFFFFFFFFu);
        w32(REG_RCTL, 0);
        w32(REG_TCTL, 0);
        w32(REG_CTRL, r32(REG_CTRL) | (1u << 26)); // CTRL.RST
        for (int i = 0; i < 50000; ++i) {
            if (!(r32(REG_CTRL) & (1u << 26))) break;
            asm volatile("" ::: "memory");
        }
        w32(REG_IMC, 0xFFFFFFFFu);
        // Link up (SLU = bit 6, ASDE = bit 5)
        w32(REG_CTRL, (r32(REG_CTRL) | 0x60u) & ~(1u << 31));

        read_mac(d);
        uint32_t ral = static_cast<uint32_t>(mac_[0]) | (static_cast<uint32_t>(mac_[1]) << 8) |
                       (static_cast<uint32_t>(mac_[2]) << 16) | (static_cast<uint32_t>(mac_[3]) << 24);
        uint32_t rah = static_cast<uint32_t>(mac_[4]) | (static_cast<uint32_t>(mac_[5]) << 8) | (1u << 31); // AV=1
        w32(REG_RAL0, ral);
        w32(REG_RAH0, rah);
        for (uint32_t i = 0; i < 128; ++i) w32(REG_MTA + i * 4, 0);

        // Anel RX
        memset(m_->rx, 0, sizeof(m_->rx));
        for (size_t i = 0; i < NDESC; ++i) m_->rx[i].addr = reinterpret_cast<uintptr_t>(m_->rxbuf[i]);
        dma_sync_to_device(m_->rx, sizeof(m_->rx));
        uint64_t rdb = reinterpret_cast<uintptr_t>(m_->rx);
        w32(REG_RDBAL, static_cast<uint32_t>(rdb));
        w32(REG_RDBAH, static_cast<uint32_t>(rdb >> 32));
        w32(REG_RDLEN, static_cast<uint32_t>(sizeof(m_->rx)));
        w32(REG_RDH, 0);
        w32(REG_RDT, NDESC - 1);
        rx_cur_ = 0;

        // Anel TX (status = DD=1 em todos os slots livres)
        memset(m_->tx, 0, sizeof(m_->tx));
        for (size_t i = 0; i < NDESC; ++i) {
            m_->tx[i].addr = reinterpret_cast<uintptr_t>(m_->txbuf[i]);
            m_->tx[i].status = 0x01u;
        }
        dma_sync_to_device(m_->tx, sizeof(m_->tx));
        uint64_t tdb = reinterpret_cast<uintptr_t>(m_->tx);
        w32(REG_TDBAL, static_cast<uint32_t>(tdb));
        w32(REG_TDBAH, static_cast<uint32_t>(tdb >> 32));
        w32(REG_TDLEN, static_cast<uint32_t>(sizeof(m_->tx)));
        w32(REG_TDH, 0);
        w32(REG_TDT, 0);
        tx_tail_ = 0;

        // Habilita RX (EN | MPE para IPv6 multicast | BAM | BSIZE=2048 | SECRC) e TX (EN | PSP | CT=0x10 | COLD=0x40)
        w32(REG_RCTL, (1u << 1) | (1u << 4) | (1u << 15) | (1u << 26));
        w32(REG_TIPG, 0x0060200Au);
        w32(REG_TCTL, (1u << 1) | (1u << 3) | (0x10u << 4) | (0x40u << 12));

        name_[0] = 0;
        kstd::strcpy_safe(name_, d.device == 0x10D3 ? "Intel e1000e (PCI " : "Intel e1000 (PCI ", sizeof(name_));
        auto hex2 = [&](uint8_t v) { char h[3] = {"0123456789abcdef"[v >> 4], "0123456789abcdef"[v & 15], 0}; kstd::strcat_safe(name_, h, sizeof(name_)); };
        hex2(d.bus); kstd::strcat_safe(name_, ":", sizeof(name_)); hex2(d.dev); kstd::strcat_safe(name_, ".", sizeof(name_));
        char f[2] = {static_cast<char>('0' + d.fn), 0}; kstd::strcat_safe(name_, f, sizeof(name_));
        kstd::strcat_safe(name_, ")", sizeof(name_));
        ready_ = true;
        return true;
    }

    Rings*    m_ = nullptr;
    uintptr_t mmio_ = 0;
    uint32_t  rx_cur_ = 0, tx_tail_ = 0;
    uint8_t   mac_[6]{};
    char      name_[48] = "Intel e1000";
    bool      ready_ = false;
    Stats     stats_{};
};

} // namespace e1000

