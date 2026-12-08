#pragma once
// Transporte virtio 1.x sobre PCI ("modern") + fila virtqueue dividida.
// Usado por virtio-input (teclado/tablet) e virtio-net. Memoria das filas
// vem de buffers estaticos (identidade fisica = virtual sob UEFI).
#include "hal.hpp"  // [S-05] setup_queue() limpa a fila para o dispositivo (dma_clean)
#include "pci_access.hpp"

namespace virtio {

inline void mb() {
#if defined(__x86_64__)
    asm volatile("mfence" ::: "memory");
#elif defined(__aarch64__)
    asm volatile("dmb sy" ::: "memory");
#elif defined(__arm__)
    asm volatile("dmb" ::: "memory");
#else
    __sync_synchronize();
#endif
}

struct Desc  { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; };
struct Used  { uint32_t id; uint32_t len; };
constexpr uint16_t DESC_NEXT = 1, DESC_WRITE = 2;
constexpr uint16_t QSIZE = 64;

// Uma virtqueue com tudo contiguo e alinhado (desc 16 B, avail 2 B, used 4 B).
struct alignas(4096) Queue {
    Desc     desc[QSIZE];
    uint16_t avail_flags;
    uint16_t avail_idx;
    uint16_t avail_ring[QSIZE];
    uint16_t avail_event;
    alignas(4) uint16_t used_flags;
    uint16_t used_idx;
    Used     used_ring[QSIZE];
    uint16_t used_event;
};

class Device {
public:
    bool probe(pci::ConfigAccess& a, const pci::Device& d) {
        acc_ = &a; dev_ = d;
        uint16_t status = pci::read16(a, d, 0x06);
        if (!(status & 0x10)) return false; // sem lista de capacidades
        uint8_t cap = static_cast<uint8_t>(a.read32(d.bus, d.dev, d.fn, 0x34) & 0xFC);
        for (int guard = 0; cap && guard < 48; ++guard) {
            uint32_t h = a.read32(d.bus, d.dev, d.fn, cap);
            uint8_t id = static_cast<uint8_t>(h), next = static_cast<uint8_t>(h >> 8);
            if (id == 0x09) { // vendor-specific (virtio_pci_cap)
                uint8_t type = static_cast<uint8_t>(h >> 24);
                uint8_t bar = static_cast<uint8_t>(a.read32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 4)));
                uint32_t off = a.read32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 8));
                if (bar < 6 && !d.bar_io[bar] && d.bar[bar]) {
                    uintptr_t base = static_cast<uintptr_t>(d.bar[bar] + off);
                    if (type == 1) common_ = base;
                    else if (type == 2) { notify_ = base; notify_mul_ = a.read32(d.bus, d.dev, d.fn, static_cast<uint16_t>(cap + 16)); }
                    else if (type == 4) devcfg_ = base;
                }
            }
            cap = next & 0xFC;
        }
        return common_ && notify_;
    }

    // Reset + negociacao (somente VIRTIO_F_VERSION_1 e os bits pedidos).
    bool begin(uint32_t want_lo = 0) {
        pci::enable(*acc_, dev_);
        w8(0x14, 0);
        for (int i = 0; i < 100000 && r8(0x14) != 0; ++i) {}
        w8(0x14, 1);           // ACKNOWLEDGE
        w8(0x14, 1 | 2);       // DRIVER
        w32(0x00, 0); uint32_t f0 = r32(0x04);
        w32(0x00, 1); uint32_t f1 = r32(0x04);
        if (!(f1 & 1)) return false; // dispositivo legado: nao suportado
        w32(0x08, 0); w32(0x0C, f0 & want_lo);
        w32(0x08, 1); w32(0x0C, 1);
        w8(0x14, 1 | 2 | 8);   // FEATURES_OK
        if (!(r8(0x14) & 8)) return false;
        features_lo_ = f0 & want_lo;
        return true;
    }

    bool setup_queue(uint16_t qi, Queue& q) {
        w16(0x16, qi);
        uint16_t max = r16(0x18);
        if (max == 0) return false;
        uint16_t n = max < QSIZE ? max : QSIZE;
        w16(0x18, n);
        memset(&q, 0, sizeof(q));
        // [S-05/H-01] A fila zerada tem de CHEGAR ao dispositivo: num DMA
        // nao-coerente (ARM64) o memset pode ficar so na cache da CPU e o
        // dispositivo ler descritores/avail velhos. Clean da fila inteira
        // (uma pagina alignas(4096)) antes de entregar os enderecos.
        hal::dma_clean(&q, sizeof(q));
        qsize_[qi & 3] = n;
        w64(0x20, reinterpret_cast<uintptr_t>(&q.desc[0]));
        w64(0x28, reinterpret_cast<uintptr_t>(&q.avail_flags));
        w64(0x30, reinterpret_cast<uintptr_t>(&q.used_flags));
        notify_off_[qi & 3] = r16(0x1E);
        w16(0x1C, 1);
        return true;
    }

    void ready() { w8(0x14, 1 | 2 | 4 | 8); } // DRIVER_OK
    uint16_t qsize(uint16_t qi) const { return qsize_[qi & 3]; }

    void notify(uint16_t qi) {
        mb();
        *reinterpret_cast<volatile uint16_t*>(notify_ + static_cast<uintptr_t>(notify_off_[qi & 3]) * notify_mul_) = qi;
    }

    uint8_t  cfg8(uint32_t off) const  { return *reinterpret_cast<volatile uint8_t*>(devcfg_ + off); }
    uint32_t cfg32(uint32_t off) const { return *reinterpret_cast<volatile uint32_t*>(devcfg_ + off); }
    void cfg_w8(uint32_t off, uint8_t v) { *reinterpret_cast<volatile uint8_t*>(devcfg_ + off) = v; }
    bool has_devcfg() const { return devcfg_ != 0; }
    uint32_t features_lo() const { return features_lo_; }
    const pci::Device& pci_dev() const { return dev_; }

private:
    uint8_t  r8(uint32_t o) const  { return *reinterpret_cast<volatile uint8_t*>(common_ + o); }
    uint16_t r16(uint32_t o) const { return *reinterpret_cast<volatile uint16_t*>(common_ + o); }
    uint32_t r32(uint32_t o) const { return *reinterpret_cast<volatile uint32_t*>(common_ + o); }
    void w8(uint32_t o, uint8_t v)   { *reinterpret_cast<volatile uint8_t*>(common_ + o) = v; }
    void w16(uint32_t o, uint16_t v) { *reinterpret_cast<volatile uint16_t*>(common_ + o) = v; }
    void w32(uint32_t o, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(common_ + o) = v; }
    void w64(uint32_t o, uint64_t v) { w32(o, static_cast<uint32_t>(v)); w32(o + 4, static_cast<uint32_t>(v >> 32)); }

    pci::ConfigAccess* acc_ = nullptr;
    pci::Device dev_{};
    uintptr_t common_ = 0, notify_ = 0, devcfg_ = 0;
    uint32_t  notify_mul_ = 0;
    uint16_t  notify_off_[4]{};
    uint16_t  qsize_[4]{};
    uint32_t  features_lo_ = 0;
};
} // namespace virtio

