#pragma once
// virtio-net (virtio 1.x sobre PCI): placa de rede das maquinas virtuais
// (QEMU/KVM, Cloud Hypervisor, Firecracker com PCI). Fila 0 = RX, fila 1 = TX.
//
// Recursos negociados: VIRTIO_NET_F_MAC (5) e VIRTIO_NET_F_STATUS (16).
// Sem checksum offload, sem GSO e sem MRG_RXBUF: cada buffer de RX comporta
// um quadro inteiro (cabecalho virtio de 12 bytes + 1514).
//
// O dispositivo e tratado como nao confiavel: indices e tamanhos vindos do
// anel "used" sao conferidos antes de qualquer copia.
#include "virtio.hpp"
#include "../net/nic.hpp"

namespace virtio_net {

constexpr uint32_t F_CSUM = 1u << 0, F_MAC = 1u << 5, F_MRG_RXBUF = 1u << 15, F_STATUS = 1u << 16;
constexpr uint16_t RXQ = 0, TXQ = 1;
constexpr size_t   HDR = 12;                 // virtio_net_hdr com num_buffers (sempre presente na v1)
constexpr size_t   BUF = 2048;               // >= HDR + 1514
constexpr size_t   FRAME_MAX = 1514;

// Limpeza de cache para DMA (ARM64 nao garante coerencia em todo hardware).
// [cache-l1l2l3, Passo 6 / Bug 2 / GAP-10] Mesma correcao que em e1000.hpp:
// dma_sync() unico era invalidate-only e era usado no TX. Dois helpers com
// direcao explicita: to_device = dma_clean (CPU escreveu, dispositivo le),
// from_device = dma_invalidate (dispositivo escreveu, CPU le).
inline void dma_sync_to_device(const void* p, size_t n) { hal::dma_clean(p, n); }
inline void dma_sync_from_device(const void* p, size_t n) { hal::dma_invalidate(p, n); }

// Memoria de DMA da placa (filas + buffers, ~270 KiB). Fica fora do objeto
// polimorfico para cair na .bss: dentro dele (vtable != 0) iria inteira para
// a .data e engordaria a imagem EFI com zeros.
//
// [S-05/H-01] Sincronizacao da FILA (desc/avail/used), nao so do buffer:
// o padrao e o de virtio_rng.hpp (dma_clean no descritor e na fila,
// dma_invalidate no used antes de ler). Em ARM64 nao-coerente, sem isto
// o dispositivo le descritor/avail velho e a CPU le used velho. No x86
// o DMA e coerente e os syncs sao so fences (+ contadores em hal::dma_stats).
inline void dma_sync_queue_to_device(const virtio::Queue& q) { hal::dma_clean(&q, sizeof(q)); }
inline void dma_sync_used_from_device(const virtio::Queue& q) {
    hal::dma_invalidate(&q.used_idx, sizeof(q.used_idx));
    hal::dma_invalidate(&q.used_ring, sizeof(q.used_ring));
}
struct Rings {
    virtio::Queue rx{};
    virtio::Queue tx{};
    // [cache-l1l2l3, Passo 4, S-09] Buffers DMA alinhados a 128 B (isola linhas de ate 128 B),
    // pelo mesmo motivo que em e1000::Rings: sem false sharing entre
    // buffers vizinhos em CPU com linha de 128 B.
    alignas(128) uint8_t rxbuf[virtio::QSIZE][BUF]{};
    alignas(128) uint8_t txbuf[virtio::QSIZE][BUF]{};
};

class Driver : public net::Nic {
public:
    // bad: indice ou tamanho invalido devolvido pelo dispositivo
    struct Stats { uint64_t rx = 0, tx = 0, bad = 0, tx_full = 0; };

    // Procura a primeira virtio-net (1AF4:1041 moderna, ou 1AF4:1000
    // transicional com subsistema 1) e a inicializa.
    // skip = quantas placas compativeis pular (v2.6: 1 = segunda placa, LAN do roteador).
    bool attach(pci::ConfigAccess& a, Rings& mem, int skip = 0) {
        m_ = &mem;
        bool found = false;
        pci::for_each(a, [&](const pci::Device& d) {
            if (found || d.vendor != 0x1AF4) return;
            bool net = d.device == 0x1041 || (d.device == 0x1000 && pci::read16(a, d, 0x2E) == 1);
            if (!net) return;
            if (skip > 0) { --skip; return; }
            if (init_device(a, d)) found = true;
        });
        return found;
    }

    // ------------------------------------------------------------ net::Nic
    const char* name() const override { return name_; }
    const uint8_t* mac() const override { return mac_; }
    bool link_up() const override {
        if (!ready_) return false;
        if (!(dev_.features_lo() & F_STATUS)) return true;          // sem STATUS: assume enlace ativo
        return (dev_.cfg8(6) & 1) != 0;                              // VIRTIO_NET_S_LINK_UP
    }

    bool send(const uint8_t* frame, size_t len) override {
        if (!ready_ || len > FRAME_MAX || len < 14) return false;
        reclaim_tx();
        if (!tx_free_n_) { ++stats_.tx_full; return false; }
        uint16_t id = tx_free_[--tx_free_n_];
        uint8_t* b = m_->txbuf[id];
        memset(b, 0, HDR);
        memcpy(b + HDR, frame, len);
        dma_sync_to_device(b, HDR + len);
        m_->tx.desc[id] = {reinterpret_cast<uintptr_t>(b), static_cast<uint32_t>(HDR + len), 0, 0};
        uint16_t ai = m_->tx.avail_idx;
        m_->tx.avail_ring[ai % qn_[TXQ]] = id;
        virtio::mb();
        m_->tx.avail_idx = static_cast<uint16_t>(ai + 1);
        // [S-05] O descritor, o avail_ring e o avail_idx escritos acima
        // tem de chegar ao dispositivo ANTES do kick: clean da fila
        // inteira (o mb() ordena, nao limpa a cache).
        dma_sync_queue_to_device(m_->tx);
        virtio::mb();
        kick(TXQ);
        ++stats_.tx;
        return true;
    }

    size_t recv(uint8_t* out, size_t cap) override {
        if (!ready_) return 0;
        for (uint32_t guard = 0; guard < virtio::QSIZE; ++guard) {
            // [S-05] used_idx/used_ring sao escritos pelo dispositivo:
            // invalidar antes de ler, senao a CPU pode ver valores velhos.
            dma_sync_used_from_device(m_->rx);
            uint16_t used = *reinterpret_cast<volatile uint16_t*>(&m_->rx.used_idx);
            if (used == rx_last_) return 0;
            virtio::mb();
            Used u = load_used(m_->rx, rx_last_ % qn_[RXQ]);
            ++rx_last_;
            if (u.id >= qn_[RXQ]) { ++stats_.bad; continue; }    // indice invalido: nao repostar
            uint8_t* b = m_->rxbuf[u.id];
            dma_sync_from_device(b, BUF);
            size_t len = 0;
            bool ok = u.len > HDR && u.len <= BUF;
            if (ok) {
                len = u.len - HDR;
                if (len > cap || len > FRAME_MAX) { ok = false; len = 0; }
                else memcpy(out, b + HDR, len);
            }
            post_rx(static_cast<uint16_t>(u.id));
            kick(RXQ);
            if (ok) { ++stats_.rx; return len; }
            ++stats_.bad;
        }
        return 0;
    }

    // ------------------------------------------------------------ diagnostico / simulador
    bool ready() const { return ready_; }
    const Stats& stats() const { return stats_; }
    uint32_t features() const { return dev_.features_lo(); }
    virtio::Queue& rx_ring() { return m_->rx; }
    virtio::Queue& tx_ring() { return m_->tx; }
    uint16_t ring_size(uint16_t q) const { return qn_[q & 1]; }

private:
    struct Used { uint32_t id, len; };
    static Used load_used(virtio::Queue& q, uint16_t i) {
        volatile virtio::Used* e = &q.used_ring[i];
        return {e->id, e->len};
    }

    bool init_device(pci::ConfigAccess& a, const pci::Device& d) {
        if (!dev_.probe(a, d) || !dev_.begin(F_MAC | F_STATUS)) return false;
        if (!dev_.setup_queue(RXQ, m_->rx) || !dev_.setup_queue(TXQ, m_->tx)) return false;
        qn_[RXQ] = dev_.qsize(RXQ);
        qn_[TXQ] = dev_.qsize(TXQ);
        if (!qn_[RXQ] || !qn_[TXQ] || qn_[RXQ] > virtio::QSIZE || qn_[TXQ] > virtio::QSIZE) return false;
        if ((dev_.features_lo() & F_MAC) && dev_.has_devcfg()) {
            for (int i = 0; i < 6; ++i) mac_[i] = dev_.cfg8(static_cast<uint32_t>(i));
        } else {
            // sem MAC do dispositivo: endereco administrado localmente e unicast
            uint8_t m[6] = {0x02, 0x47, 0x49, d.bus, d.dev, d.fn};
            memcpy(mac_, m, 6);
        }
        for (uint16_t i = 0; i < qn_[RXQ]; ++i) post_rx(i);
        tx_free_n_ = 0;
        for (uint16_t i = qn_[TXQ]; i > 0; --i) tx_free_[tx_free_n_++] = static_cast<uint16_t>(i - 1);
        tx_last_ = rx_last_ = 0;
        name_[0] = 0;
        kstd::strcpy_safe(name_, "virtio-net (PCI ", sizeof(name_));
        auto hex2 = [&](uint8_t v) { char h[3] = {"0123456789abcdef"[v >> 4], "0123456789abcdef"[v & 15], 0}; kstd::strcat_safe(name_, h, sizeof(name_)); };
        hex2(d.bus); kstd::strcat_safe(name_, ":", sizeof(name_)); hex2(d.dev); kstd::strcat_safe(name_, ".", sizeof(name_));
        char f[2] = {static_cast<char>('0' + d.fn), 0}; kstd::strcat_safe(name_, f, sizeof(name_));
        kstd::strcat_safe(name_, ")", sizeof(name_));
        dev_.ready();
        ready_ = true;
        kick(RXQ);
        return true;
    }

    void post_rx(uint16_t id) {
        // Buffer devolvido ao dispositivo: clean empurra linhas sujas
        // antigas para a memoria, para elas nao sobrescreverem os dados
        // que o dispositivo vai escrever depois.
        dma_sync_to_device(m_->rxbuf[id], BUF);
        m_->rx.desc[id] = {reinterpret_cast<uintptr_t>(m_->rxbuf[id]), static_cast<uint32_t>(BUF), virtio::DESC_WRITE, 0};
        uint16_t ai = m_->rx.avail_idx;
        m_->rx.avail_ring[ai % qn_[RXQ]] = id;
        virtio::mb();
        m_->rx.avail_idx = static_cast<uint16_t>(ai + 1);
        // [S-05] Idem ao send(): descritor/avail tem de chegar ao
        // dispositivo antes do proximo kick(RXQ) do chamador.
        dma_sync_queue_to_device(m_->rx);
    }

    void reclaim_tx() {
        for (uint32_t guard = 0; guard < virtio::QSIZE; ++guard) {
            // [S-05] used e escrito pelo dispositivo: invalidar antes de ler.
            dma_sync_used_from_device(m_->tx);
            uint16_t used = *reinterpret_cast<volatile uint16_t*>(&m_->tx.used_idx);
            if (used == tx_last_) return;
            virtio::mb();
            Used u = load_used(m_->tx, tx_last_ % qn_[TXQ]);
            ++tx_last_;
            if (u.id >= qn_[TXQ] || tx_free_n_ >= qn_[TXQ]) { ++stats_.bad; continue; }
            bool dup = false;
            for (uint16_t i = 0; i < tx_free_n_; ++i) if (tx_free_[i] == u.id) dup = true;
            if (!dup) tx_free_[tx_free_n_++] = static_cast<uint16_t>(u.id);
        }
    }

    void kick(uint16_t q) {
        virtio::mb();
        // [S-05] used_flags e escrito pelo dispositivo: invalidar antes
        // de ler, senao o NO_NOTIFY pode ser lido velho.
        const virtio::Queue& qq = q == RXQ ? m_->rx : m_->tx;
        hal::dma_invalidate(&qq.used_flags, sizeof(qq.used_flags));
        volatile uint16_t* flags = q == RXQ ? &m_->rx.used_flags : &m_->tx.used_flags;
        if (!(*flags & 1)) dev_.notify(q);                           // VIRTQ_USED_F_NO_NOTIFY
    }

    Rings* m_ = nullptr;
    virtio::Device dev_{};
    uint16_t qn_[2] = {};
    uint16_t tx_free_[virtio::QSIZE] = {};
    uint16_t tx_free_n_ = 0;
    uint16_t tx_last_ = 0, rx_last_ = 0;
    uint8_t  mac_[6] = {};
    bool     ready_ = false;
    char     name_[40] = "virtio-net";
    Stats    stats_{};
};

} // namespace virtio_net

