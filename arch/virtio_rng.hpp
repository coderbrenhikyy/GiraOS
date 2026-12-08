#pragma once
// GiraOS Elite v2.5 — Driver VirtIO-RNG (virtio-entropy, PCI 1AF4:1044 moderno
// ou 1AF4:1005 transicional com capacidades modernas).
//
// [v2.5] Reescrito. A versao v2.4 deste arquivo era "solta": nenhum HAL a
// incluia, e o codigo nunca registrava a virtqueue no dispositivo (sem
// queue_desc/queue_driver/queue_device, sem DRIVER_OK e sem notify), entao
// read() nunca recebia nada. Agora usa o mesmo transporte virtio 1.x
// (arch/virtio.hpp) de virtio-input/virtio-net e e chamado por
// hal::entropy() quando a CPU nao tem RDSEED/RDRAND (x86_64) ou RNDR (ARM64)
// — exatamente o caso do QEMU com -cpu qemu64 / cortex-a72 / cortex-a15.
#include "virtio.hpp"
#include "hal.hpp"

namespace virtio_rng {

class Device {
public:
    bool init(pci::ConfigAccess& a) {
        if (ready_) return true;
        alignas(4096) static constinit virtio::Queue queue{};
        pci::for_each(a, [&](const pci::Device& d) {
            if (ready_ || d.vendor != 0x1AF4 || (d.device != 0x1044 && d.device != 0x1005)) return;
            if (!dev_.probe(a, d) || !dev_.begin(0)) return;
            q_ = &queue;
            if (!dev_.setup_queue(0, *q_)) return;
            dev_.ready();
            ready_ = true;
        });
        return ready_;
    }

    bool ready() const { return ready_; }

    // Le ate n bytes (blocos de 64 B) com prazo de ~100 ms por bloco.
    size_t read(uint8_t* out, size_t n) {
        if (!ready_ || !out || !n) return 0;
        size_t total = 0;
        while (total < n) {
            size_t req = n - total > sizeof(buf_) ? sizeof(buf_) : n - total;
            uint16_t qs = dev_.qsize(0);
            if (!qs) break;
            uint16_t slot = static_cast<uint16_t>(q_->avail_idx % qs);
            q_->desc[0] = {reinterpret_cast<uintptr_t>(buf_), static_cast<uint32_t>(req), virtio::DESC_WRITE, 0};
            q_->avail_ring[slot] = 0;
            hal::dma_clean(&q_->desc[0], sizeof(virtio::Desc));
            virtio::mb();
            uint16_t before = *reinterpret_cast<volatile uint16_t*>(&q_->used_idx);
            ++q_->avail_idx;
            hal::dma_clean(q_, sizeof(*q_));
            virtio::mb();
            dev_.notify(0);
            uint64_t tps = hal::ticks_per_second();
            uint64_t deadline = tps ? hal::read_ticks() + tps / 10 : 0;
            bool got = false;
            for (uint32_t spin = 0; spin < 50000000u; ++spin) {
                hal::dma_invalidate(&q_->used_idx, sizeof(uint16_t));
                virtio::mb();
                if (*reinterpret_cast<volatile uint16_t*>(&q_->used_idx) != before) { got = true; break; }
                if (deadline && hal::read_ticks() > deadline) break;
                hal::cpu_relax();
            }
            if (!got) break;
            hal::dma_invalidate(q_->used_ring, sizeof(q_->used_ring));
            uint32_t len = q_->used_ring[before % qs].len;
            if (len > req) len = static_cast<uint32_t>(req);
            if (!len) break;
            hal::dma_invalidate(buf_, len);
            memcpy(out + total, buf_, len);
            total += len;
        }
        return total;
    }

private:
    virtio::Device dev_{};
    virtio::Queue* q_ = nullptr;
    alignas(64) uint8_t buf_[64]{};
    bool ready_ = false;
};

inline Device& device() {
    static constinit Device d{};
    return d;
}

} // namespace virtio_rng
