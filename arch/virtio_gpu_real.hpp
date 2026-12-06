#pragma once
// GiraOS Elite v2.2 — VirtIO-GPU 2D REAL: transporte sobre a virtqueue.
//
// Liga o protocolo 2D de `arch/virtio_gpu.hpp` (que na v2.1 so tinha o
// `FakeTransport` e o `QueueTransport` com `QueueOps` abstrato) ao
// transporte VirtIO real de `arch/virtio.hpp` (o mesmo usado pelo
// virtio-net): a fila de controle e a fila 0 do `virtio::Device`.
//
//   * `QueueTransportReal : virtio_gpu::Transport`: `submit()` monta
//     DOIS descritores encadeados — o comando (somente leitura pelo
//     dispositivo) e a resposta (somente escrita) —, publica no
//     avail ring, notifica a fila 0 e espera a resposta no used ring
//     com teto de giros (`timeout_spins_`). Valida TUDO o que vem do
//     dispositivo antes de copiar: id do descritor usado (tem de ser
//     o head 0), comprimento usado (<= capacidade da resposta) e
//     fence (o `VirtioGpu` ja valida o tipo da resposta). Dispositivo
//     que nao responde -> timeout, false, sem tocar na resposta.
//   * `Driver`: procura a virtio-gpu no PCI (1AF4:1050 moderna; ou
//     1AF4:1000 transicional com subsistema 16), negocia VIRTIO 1.0,
//     monta a fila 0, faz GET_DISPLAY_INFO e expoe
//     `setup_display()` / `present_dirty()` / `present_full()` para
//     o compositor.
//   * `FakeVirtioGpuDevice`: o lado dispositivo do protocolo, em
//     memoria, para os testes do host: consome o avail ring,
//     responde GET_DISPLAY_INFO (scanout configuravel) e OK_NODATA
//     aos demais comandos, com os fences ecoados. Modos de falha
//     programaveis: erro 0x1205 no proximo comando, nunca responder
//     (timeout) e used id corrompido. Nenhum QEMU e tocado.
//
// Sincronia: `submit()` e sincrono (bloqueia ate a resposta, como o
// `VirtioGpu` espera). No kernel, o dispositivo preenche o used ring
// sozinho; nos testes single-thread, `set_pump()` registra um
// callback chamado a cada giro de espera — o teste registra o
// `FakeVirtioGpuDevice::process()` ali. O pump e SO do harness: no
// kernel ele fica nulo.
//
// Freestanding: "virtio.hpp" e "virtio_gpu.hpp". Sem headers da std.
#include "virtio.hpp"
#include "virtio_gpu.hpp"

namespace virtio_gpu_real {

// Memoria de DMA do driver (filas + buffers de comando/resposta).
// Fica fora do objeto para cair na .bss, como `virtio_net::Rings`.
struct Rings {
    virtio::Queue ctrl{};
    alignas(64) uint8_t cmd_buf[4096]{};
    alignas(64) uint8_t resp_buf[4096]{};
};

class QueueTransportReal : public virtio_gpu::Transport {
public:
    void bind(virtio::Device* dev, virtio::Queue* q, uint16_t qsize,
              uint8_t* cmd_buf, size_t cmd_cap, uint8_t* resp_buf, size_t resp_cap) {
        dev_ = dev;
        q_ = q;
        qsize_ = qsize;
        cmd_buf_ = cmd_buf;
        cmd_cap_ = cmd_cap;
        resp_buf_ = resp_buf;
        resp_cap_ = resp_cap;
        last_used_ = 0;
    }
    // Callback de espera (so para o harness de teste single-thread).
    void set_pump(void (*pump)(void*), void* ctx) { pump_ = pump; pump_ctx_ = ctx; }
    void set_timeout_spins(uint32_t n) { timeout_spins_ = n; }
    uint32_t submits() const { return submits_; }
    uint32_t timeouts() const { return timeouts_; }
    uint32_t bad_used() const { return bad_used_; }

    bool submit(const void* cmd, uint32_t cmd_len, void* resp, uint32_t resp_len) override {
        ++submits_;
        if (!q_ || !cmd_buf_ || !resp_buf_ || !cmd || !resp) return false;
        if (cmd_len == 0 || cmd_len > cmd_cap_ || resp_len == 0 || resp_len > resp_cap_) return false;
        if (qsize_ == 0 || qsize_ > virtio::QSIZE) return false;
        memcpy(cmd_buf_, cmd, cmd_len);
        memset(resp_buf_, 0, resp_len);
        // Dois descritores: [0] comando (leitura), [1] resposta (escrita).
        q_->desc[0] = {reinterpret_cast<uintptr_t>(cmd_buf_), cmd_len, virtio::DESC_NEXT, 1};
        q_->desc[1] = {reinterpret_cast<uintptr_t>(resp_buf_), resp_len, virtio::DESC_WRITE, 0};
        virtio::mb();
        uint16_t ai = q_->avail_idx;
        q_->avail_ring[ai % qsize_] = 0;
        virtio::mb();
        q_->avail_idx = static_cast<uint16_t>(ai + 1);
        virtio::mb();
        // [v2.2-DRIVERS 2026-12-06] `dev_ == nullptr` so existe no
        // harness de teste single-thread (o pump do FakeVirtioGpuDevice
        // faz o trabalho do dispositivo): pula a notificacao MMIO.
        // No kernel o Driver sempre liga um `virtio::Device` real.
        if (dev_) dev_->notify(0);
        // Espera a resposta no used ring, com teto.
        for (uint32_t spin = 0; spin < timeout_spins_; ++spin) {
            if (pump_) pump_(pump_ctx_);
            uint16_t used = *reinterpret_cast<volatile uint16_t*>(&q_->used_idx);
            if (used == last_used_) continue;
            virtio::mb();
            volatile virtio::Used* e = &q_->used_ring[last_used_ % qsize_];
            uint32_t id = e->id, len = e->len;
            ++last_used_;
            if (id != 0) { ++bad_used_; return false; }  // head errado
            if (len > resp_len) { ++bad_used_; return false; }  // resposta maior que o buffer
            memcpy(resp, resp_buf_, len);
            if (len < resp_len) memset(static_cast<uint8_t*>(resp) + len, 0, resp_len - len);
            return true;
        }
        ++timeouts_;
        return false;
    }

private:
    virtio::Device* dev_ = nullptr;
    virtio::Queue* q_ = nullptr;
    uint16_t qsize_ = 0;
    uint8_t* cmd_buf_ = nullptr;
    uint8_t* resp_buf_ = nullptr;
    size_t cmd_cap_ = 0, resp_cap_ = 0;
    uint16_t last_used_ = 0;
    uint32_t timeout_spins_ = 1000000;
    uint32_t submits_ = 0, timeouts_ = 0, bad_used_ = 0;
    void (*pump_)(void*) = nullptr;
    void* pump_ctx_ = nullptr;
};

// ------------------------------------------------------------------ driver
class Driver {
public:
    bool attach(pci::ConfigAccess& a, Rings& mem) {
        mem_ = &mem;
        bool found = false;
        pci::for_each(a, [&](const pci::Device& d) {
            if (found || d.vendor != 0x1AF4) return;
            // Moderna: 0x1050 (0x1040 + 16, tipo GPU). Transicional:
            // 0x1000 com subsistema 16 (mesmo padrao do virtio-net,
            // que usa subsistema 1 para o tipo rede).
            bool gpu = d.device == 0x1050 ||
                       (d.device == 0x1000 && pci::read16(a, d, 0x2E) == 16);
            if (!gpu) return;
            if (init_device(a, d)) found = true;
        });
        return found;
    }

    bool ready() const { return ready_; }
    virtio_gpu::VirtioGpu& gpu() { return gpu_; }
    const virtio_gpu::VirtioGpu& gpu() const { return gpu_; }
    QueueTransportReal& transport() { return transport_; }
    uint32_t width() const { return gpu_.width(); }
    uint32_t height() const { return gpu_.height(); }

    // Cria o recurso 2D do tamanho da tela, anexa o backbuffer
    // (paginas fisicas, coalescidas) e mostra no scanout 0.
    bool setup_display(const uint64_t* pages, uint32_t page_count) {
        if (!ready_) return false;
        uint32_t w = gpu_.width(), h = gpu_.height();
        if (w == 0 || h == 0) return false;
        if (!gpu_.create_2d(1, w, h)) return false;
        if (!gpu_.attach_backing_coalesced(1, pages, page_count)) return false;
        virtio_gpu::Rect r{0, 0, w, h};
        if (!gpu_.set_scanout(0, 1, r)) return false;
        return true;
    }
    bool present_dirty(const virtio_gpu::Rect* rects, int count) {
        if (!ready_) return false;
        return gpu_.present_rects(1, rects, count);
    }
    bool present_full() {
        if (!ready_) return false;
        return gpu_.present_full(1);
    }

private:
    bool init_device(pci::ConfigAccess& a, const pci::Device& d) {
        if (!dev_.probe(a, d) || !dev_.begin(0)) return false;
        if (!dev_.setup_queue(0, mem_->ctrl)) return false;
        qsize_ = dev_.qsize(0);
        if (!qsize_ || qsize_ > virtio::QSIZE) return false;
        transport_.bind(&dev_, &mem_->ctrl, qsize_, mem_->cmd_buf, sizeof(mem_->cmd_buf),
                        mem_->resp_buf, sizeof(mem_->resp_buf));
        dev_.ready();
        if (!gpu_.init(&transport_)) return false;
        ready_ = true;
        return true;
    }

    Rings* mem_ = nullptr;
    virtio::Device dev_{};
    QueueTransportReal transport_{};
    virtio_gpu::VirtioGpu gpu_{};
    uint16_t qsize_ = 0;
    bool ready_ = false;
};

// ------------------------------------------------------------------ fake
// Lado dispositivo do protocolo, em memoria (so para testes do host).
// Consome o avail ring da fila 0 e responde no used ring. O scanout
// anunciado e configuravel (padrao 1920x1080).
struct FakeVirtioGpuDevice {
    Rings* mem = nullptr;
    uint16_t qsize = 0;
    uint32_t disp_w = 1920, disp_h = 1080;
    uint16_t avail_seen = 0;
    uint16_t used_idx = 0;
    uint32_t fail_next_err = 0;  // 0 = sem falha; ex.: 0x1205
    bool never_respond = false;
    bool corrupt_used_id = false;
    uint32_t commands_seen = 0;
    uint32_t last_cmd_type = 0;

    void bind(Rings* m, uint16_t qs) {
        mem = m;
        qsize = qs;
        avail_seen = 0;
        used_idx = 0;
    }
    static void pump_thunk(void* ctx) {
        static_cast<FakeVirtioGpuDevice*>(ctx)->process();
    }
    // Processa todos os comandos pendentes no avail ring.
    void process() {
        if (!mem || qsize == 0 || never_respond) return;
        virtio::Queue& q = mem->ctrl;
        while (avail_seen != q.avail_idx) {
            uint16_t head = q.avail_ring[avail_seen % qsize];
            ++avail_seen;
            if (head >= virtio::QSIZE) continue;
            ++commands_seen;
            const virtio::Desc& d0 = q.desc[head];
            const virtio::Desc& d1 = q.desc[d0.next];
            if (d0.len < sizeof(virtio_gpu::CtrlHdr) || d1.len == 0) continue;
            const auto* hdr = reinterpret_cast<const virtio_gpu::CtrlHdr*>(mem->cmd_buf);
            last_cmd_type = hdr->type;
            uint8_t* resp = mem->resp_buf;
            uint32_t resp_len = 0;
            if (fail_next_err) {
                auto* rh = reinterpret_cast<virtio_gpu::CtrlHdr*>(resp);
                *rh = virtio_gpu::CtrlHdr{};
                rh->type = fail_next_err;
                rh->fence_id = hdr->fence_id;
                resp_len = sizeof(virtio_gpu::CtrlHdr);
                fail_next_err = 0;
            } else if (hdr->type == virtio_gpu::CMD_GET_DISPLAY_INFO) {
                auto* r = reinterpret_cast<virtio_gpu::RespDisplayInfo*>(resp);
                *r = virtio_gpu::RespDisplayInfo{};
                r->hdr.type = virtio_gpu::RESP_OK_DISPLAY_INFO;
                r->hdr.fence_id = hdr->fence_id;
                r->modes[0].rect = virtio_gpu::Rect{0, 0, disp_w, disp_h};
                r->modes[0].enabled = 1;
                resp_len = sizeof(virtio_gpu::RespDisplayInfo);
            } else {
                auto* rh = reinterpret_cast<virtio_gpu::CtrlHdr*>(resp);
                *rh = virtio_gpu::CtrlHdr{};
                rh->type = virtio_gpu::RESP_OK_NODATA;
                rh->fence_id = hdr->fence_id;
                resp_len = sizeof(virtio_gpu::CtrlHdr);
            }
            if (resp_len > d1.len) resp_len = d1.len;
            virtio::mb();
            uint32_t id = corrupt_used_id ? 99u : head;
            corrupt_used_id = false;
            q.used_ring[used_idx % qsize] = {id, resp_len};
            virtio::mb();
            ++used_idx;
            *reinterpret_cast<volatile uint16_t*>(&q.used_idx) = used_idx;
        }
    }
};

}  // namespace virtio_gpu_real
