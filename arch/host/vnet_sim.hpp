#pragma once
// virtio-net simulada para o simulador hospedeiro.
//
//   FakePci   espaco de configuracao PCI de uma funcao 1AF4:1041 com as
//             capacidades virtio (comum, notificacao, dispositivo) e uma BAR
//             de 64 bits apontando para memoria do hospedeiro. Assim o
//             Driver::attach() de verdade (descoberta PCI, leitura das
//             capacidades, negociacao de recursos, montagem das filas, MAC
//             lido do espaco do dispositivo) roda sem alteracao.
//   Device    o "outro lado" das virtqueues: consome o anel avail de TX,
//             entrega cada quadro ao roteador virtual e preenche os buffers
//             de RX com o que o roteador devolve, escrevendo o anel used.
//   SimNic    o proprio virtio_net::Driver; send/recv apenas dao um passo no
//             dispositivo antes (no hardware ele roda em paralelo).
//
// Limitacao conhecida: memoria comum em vez de MMIO, entao a BAR nao reage a
// leituras/escritas como um dispositivo real (ex.: queue_select). O
// dispositivo simulado obtem os enderecos das filas pelo proprio driver.
#include "../virtio_net.hpp"
#include "vrouter.hpp"

namespace vnet {

struct FakePci : pci::ConfigAccess {
    static constexpr uint8_t BUS = 0, DEV = 3;
    uint32_t cfg[64] = {};          // 256 bytes de configuracao
    uint8_t* bar = nullptr;

    void build(uint8_t* bar_mem) {
        bar = bar_mem;
        memset(cfg, 0, sizeof(cfg));
        cfg[0] = 0x1041u << 16 | 0x1AF4u;                  // device:vendor
        cfg[1] = 0x0010u << 16;                            // status: lista de capacidades
        cfg[2] = 0x02000001u;                              // classe 02 (rede) subclasse 00, revisao 1
        uint64_t a = reinterpret_cast<uintptr_t>(bar_mem);
        cfg[4] = static_cast<uint32_t>(a & 0xFFFFFFF0u) | 0x4;   // BAR0 memoria 64 bits
        cfg[5] = static_cast<uint32_t>(a >> 32);
        cfg[11] = 0x0001u << 16 | 0x1AF4u;                 // subsistema 1 (rede)
        cfg[13] = 0x40;                                    // ponteiro de capacidades
        auto cap = [&](uint8_t at, uint8_t next, uint8_t type, uint32_t off, uint32_t len, uint8_t clen) {
            cfg[at / 4] = uint32_t(type) << 24 | uint32_t(clen) << 16 | uint32_t(next) << 8 | 0x09;
            cfg[at / 4 + 1] = 0;                           // BAR 0
            cfg[at / 4 + 2] = off;
            cfg[at / 4 + 3] = len;
        };
        cap(0x40, 0x50, 1, 0x000, 0x38, 16);               // configuracao comum
        cap(0x50, 0x64, 2, 0x100, 0x04, 20);               // notificacao
        cfg[0x60 / 4] = 4;                                 // notify_off_multiplier
        cap(0x64, 0x00, 4, 0x200, 0x08, 16);               // configuracao do dispositivo
    }
    uint32_t read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) override {
        if (b != BUS || d != DEV || f != 0 || o >= 256) return 0xFFFFFFFFu;
        return cfg[o / 4];
    }
    void write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) override {
        if (b == BUS && d == DEV && f == 0 && o < 256 && (o == 0x04)) cfg[1] = (cfg[1] & 0xFFFF0000u) | (v & 0xFFFF);
    }
    uint16_t command() const { return static_cast<uint16_t>(cfg[1]); }
};

class Device {
public:
    Router router;
    uint64_t tx_frames = 0, rx_frames = 0, rx_no_buffer = 0, bad_desc = 0;

    void bind(virtio_net::Driver& drv) { drv_ = &drv; tx_last_ = rx_last_ = 0; }

    void step(uint64_t now) {
        if (!drv_ || !drv_->ready()) return;
        virtio::Queue& tx = drv_->tx_ring();
        uint16_t tn = drv_->ring_size(virtio_net::TXQ);
        while (tx_last_ != tx.avail_idx) {
            uint16_t id = tx.avail_ring[tx_last_ % tn];
            ++tx_last_;
            if (id >= tn) { ++bad_desc; continue; }
            const virtio::Desc& d = tx.desc[id];
            if (d.len > virtio_net::HDR && d.len <= virtio_net::HDR + 1514 && !(d.flags & virtio::DESC_WRITE)) {
                const uint8_t* p = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(d.addr));
                router.input(p + virtio_net::HDR, d.len - virtio_net::HDR, now);
                ++tx_frames;
            } else ++bad_desc;
            push_used(tx, tn, id, 0);
        }
        virtio::Queue& rx = drv_->rx_ring();
        uint16_t rn = drv_->ring_size(virtio_net::RXQ);
        uint8_t f[1514];
        size_t n = 0;
        while (rx_last_ != rx.avail_idx) {
            if (!router.pop(now, f, n)) break;
            uint16_t id = rx.avail_ring[rx_last_ % rn];
            ++rx_last_;
            const virtio::Desc& d = rx.desc[id < rn ? id : 0];
            if (id >= rn || !(d.flags & virtio::DESC_WRITE) || d.len < virtio_net::HDR + n) { ++bad_desc; continue; }
            uint8_t* p = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(d.addr));
            memset(p, 0, virtio_net::HDR);
            p[10] = 1;                                     // num_buffers = 1
            memcpy(p + virtio_net::HDR, f, n);
            push_used(rx, rn, id, static_cast<uint32_t>(virtio_net::HDR + n));
            ++rx_frames;
        }
        if (router.queued() && rx_last_ == rx.avail_idx) ++rx_no_buffer;
    }

    // Testes de robustez: o "dispositivo" pega o proximo buffer de RX e o
    // devolve com indice invalido (bad_id) ou com tamanho `len` invalido.
    bool inject_bad_rx(bool bad_id, uint32_t len) {
        virtio::Queue& rx = drv_->rx_ring();
        uint16_t rn = drv_->ring_size(virtio_net::RXQ);
        if (rx_last_ == rx.avail_idx) return false;
        uint16_t id = rx.avail_ring[rx_last_ % rn];
        ++rx_last_;
        push_used(rx, rn, bad_id ? 999u : id, len);
        return true;
    }

private:
    static void push_used(virtio::Queue& q, uint16_t n, uint32_t id, uint32_t len) {
        q.used_ring[q.used_idx % n] = {id, len};
        virtio::mb();
        q.used_idx = static_cast<uint16_t>(q.used_idx + 1);
    }
    virtio_net::Driver* drv_ = nullptr;
    uint16_t tx_last_ = 0, rx_last_ = 0;
};

class SimNic : public virtio_net::Driver {
public:
    Device* dev = nullptr;
    uint64_t (*clock_us)() = nullptr;
    bool send(const uint8_t* f, size_t n) override {
        bool ok = virtio_net::Driver::send(f, n);
        if (dev && clock_us) dev->step(clock_us());
        return ok;
    }
    size_t recv(uint8_t* out, size_t cap) override {
        if (dev && clock_us) dev->step(clock_us());
        return virtio_net::Driver::recv(out, cap);
    }
    bool link_up() const override { return virtio_net::Driver::link_up() && (!dev || dev->router.link); }
};

// Conjunto completo: PCI falsa + BAR + dispositivo + driver.
struct Bench {
    alignas(4096) uint8_t bar[4096] = {};
    FakePci pci;
    Device  dev;
    SimNic  nic;
    virtio_net::Rings rings;

    bool init(uint64_t (*clock_us)(), const uint8_t mac[6]) {
        memset(bar, 0, sizeof(bar));
        pci.build(bar);
        put32le(0x04, (1u << 5) | (1u << 16));             // device_feature: MAC | STATUS (+ VERSION_1 no alto)
        put16le(0x12, 2);                                  // num_queues
        put16le(0x18, 64);                                 // queue_size maximo
        memcpy(bar + 0x200, mac, 6);
        bar[0x206] = 1;                                    // VIRTIO_NET_S_LINK_UP
        dev.router.reset();
        nic.dev = &dev;
        nic.clock_us = clock_us;
        if (!nic.attach(pci, rings)) return false;
        dev.bind(nic);
        return true;
    }
    uint8_t status() const { return bar[0x14]; }        // 15 = ACK|DRIVER|DRIVER_OK|FEATURES_OK

private:
    // Memoria comum: o seletor de recursos nao muda o valor lido, entao o bit 0
    // (VERSION_1 na palavra alta) precisa estar presente tambem na palavra baixa.
    void put32le(size_t o, uint32_t v) { v |= 1; memcpy(bar + o, &v, 4); }
    void put16le(size_t o, uint16_t v) { memcpy(bar + o, &v, 2); }
};

} // namespace vnet

