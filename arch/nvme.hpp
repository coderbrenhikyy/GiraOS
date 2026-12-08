#pragma once
// NVMe nativo — v1.3. Disco SSD NVMe (PCIe classe 01/08/02) no modo nativo,
// sem os Boot Services do UEFI.
//
// O que faz: desliga e reinicia o controlador (CC.EN, CSTS.RDY com o prazo de
// CAP.TO), monta a fila de administracao (64 entradas), identifica o
// controlador (modelo, serie, firmware, MDTS) e o primeiro namespace ativo
// (tamanho e bloco de LBA), pede 1 par de filas (Set Features 07h), cria a
// fila de E/S 1 (completamento + submissao, 64 entradas) e le/grava blocos
// com PRP (um buffer de 64 KiB no arena DMA com lista de PRP).
//
// Por consulta (polling): sem MSI/MSI-X; cada comando espera o seu
// completamento (bit de fase). Limites (docs/ESTADO-v1.3.md): um namespace,
// uma fila de E/S, transferencias de ate 64 KiB por comando (copia pelo buffer
// DMA), memoria DMA estatica com endereco fisico = virtual (mapa identidade)
// e coerente (QEMU; PCIe nao coerente exigiria manutencao de cache), so
// paginas de 4 KiB (CAP.MPSMIN = 0).
//
// So no modo nativo: no modo firmware o controlador e do driver NVMe do UEFI
// (BlockIo), e mexer nele derrubaria o firmware.
#include "pci_access.hpp"
#include "hal.hpp"
#include "../kernel/spinlock.hpp"

namespace nvme {

inline void mb() {
#if defined(__aarch64__)
    asm volatile("dsb sy" ::: "memory");
#elif defined(__x86_64__)
    asm volatile("mfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

constexpr uint32_t PAGE = 4096;
constexpr uint32_t QN = 64;                 // entradas por fila
constexpr uint32_t BOUNCE = 64 * 1024;      // buffer DMA de transferencia

// Arena DMA estatica por controlador: filas, identify, lista de PRP e buffer.
struct alignas(4096) Dma {
    uint8_t asq[PAGE];            // 64 x 64 B
    uint8_t acq[PAGE];            // 64 x 16 B (usa 1 KiB)
    uint8_t iosq[PAGE];
    uint8_t iocq[PAGE];
    uint8_t ident[PAGE];
    uint8_t prpl[PAGE];           // lista de PRP do buffer
    uint8_t buf[BOUNCE];
};
inline uint64_t phys(const void* p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

struct Sqe {
    uint32_t cdw0, nsid, cdw2, cdw3;
    uint64_t mptr, prp1, prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
};
static_assert(sizeof(Sqe) == 64, "SQE de 64 bytes");
struct Cqe {
    uint32_t dw0, dw1;
    uint16_t sqhd, sqid, cid, status;     // status bit 0 = fase
};
static_assert(sizeof(Cqe) == 16, "CQE de 16 bytes");

enum : uint8_t {
    ADM_CREATE_SQ = 0x01, ADM_CREATE_CQ = 0x05, ADM_IDENTIFY = 0x06, ADM_SET_FEATURES = 0x09,
    IO_FLUSH = 0x00, IO_WRITE = 0x01, IO_READ = 0x02,
};

// Texto ASCII de tamanho fixo do Identify (preenchido com espacos).
inline void id_string(const uint8_t* src, size_t n, char* out, size_t cap) {
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap; ++i) {
        uint8_t c = src[i];
        out[k++] = (c >= 32 && c < 127) ? static_cast<char>(c) : ' ';
    }
    while (k && out[k - 1] == ' ') --k;
    out[k] = '\0';
}

// Monta PRP1/PRP2 para 'bytes' a partir de 'base' (alinhado a 4 KiB) usando
// 'list' (uma pagina) quando passa de duas paginas. Devolve false se nao cabe.
inline bool build_prp(uint64_t base, uint32_t bytes, uint64_t* list, uint64_t& prp1, uint64_t& prp2) {
    uint32_t pages = (bytes + PAGE - 1) / PAGE;
    if (!pages || pages > 1 + PAGE / 8) return false;
    prp1 = base;
    prp2 = 0;
    if (pages == 2) prp2 = base + PAGE;
    else if (pages > 2) {
        for (uint32_t i = 1; i < pages; ++i) list[i - 1] = base + static_cast<uint64_t>(i) * PAGE;
        prp2 = phys(list);
    }
    return true;
}

class Controller {
public:
    char     model[41] = "", serial[21] = "", firmware[9] = "";
    uint16_t vendor = 0, device_id = 0;
    uint32_t nsid = 0, lba_bytes = 0, max_xfer = BOUNCE, nn = 0;
    uint64_t blocks = 0;
    uint64_t reads = 0, writes = 0, rd_blocks = 0, wr_blocks = 0, errors = 0;
    uint16_t last_status = 0;
    char     log[200] = "";

    bool init(pci::ConfigAccess& a, const pci::Device& d) {
        vendor = d.vendor; device_id = d.device;
        if (d.bar_io[0] || !d.bar[0]) return fail("BAR0 invalida");
        dma_ = alloc_dma();
        if (!dma_) return fail("sem arena DMA livre");
        pci::enable(a, d);
        bar_ = static_cast<uintptr_t>(d.bar[0]);
        uint64_t cap = static_cast<uint64_t>(r32(bar_ + 0x00)) | (static_cast<uint64_t>(r32(bar_ + 0x04)) << 32);
        if (cap == 0xFFFFFFFFFFFFFFFFULL) return fail("BAR0 nao responde");
        uint32_t mqes = static_cast<uint32_t>(cap & 0xFFFF) + 1;
        dstrd_ = static_cast<uint32_t>((cap >> 32) & 0xF);
        timeout_ms_ = static_cast<uint32_t>((cap >> 24) & 0xFF) * 500;
        if (timeout_ms_ < 500) timeout_ms_ = 500;
        if (((cap >> 48) & 0xF) != 0) return fail("pagina minima maior que 4 KiB (CAP.MPSMIN)");
        if (!((cap >> 37) & 1)) return fail("sem o conjunto de comandos NVM (CAP.CSS)");
        qn_ = mqes < QN ? mqes : QN;
        if (qn_ < 2) return fail("filas pequenas demais (CAP.MQES)");
        // desliga
        if (r32(bar_ + 0x14) & 1) {
            w32(bar_ + 0x14, r32(bar_ + 0x14) & ~1u);
        }
        if (!wait_rdy(false)) return fail("nao desligou (CSTS.RDY)");
        // fila de administracao
        zero(dma_, sizeof(Dma));
        adm_ = Queue{reinterpret_cast<Sqe*>(dma_->asq), reinterpret_cast<Cqe*>(dma_->acq), static_cast<uint16_t>(qn_), 0, 0, 1, 0, 0, 0};
        io_  = Queue{reinterpret_cast<Sqe*>(dma_->iosq), reinterpret_cast<Cqe*>(dma_->iocq), static_cast<uint16_t>(qn_), 0, 0, 1, 1, 0, 0};
        w32(bar_ + 0x24, ((qn_ - 1) << 16) | (qn_ - 1));                         // AQA
        w64(bar_ + 0x28, phys(dma_->asq));                                       // ASQ
        w64(bar_ + 0x30, phys(dma_->acq));                                       // ACQ
        w32(bar_ + 0x14, (4u << 20) | (6u << 16) | 1u);                          // IOCQES 16 B, IOSQES 64 B, NVM, 4 KiB, EN
        if (!wait_rdy(true)) return fail((r32(bar_ + 0x1C) & 2) ? "falha fatal do controlador (CSTS.CFS)" : "nao ligou (CSTS.RDY)");
        // Identify do controlador
        Sqe c{};
        c.cdw0 = ADM_IDENTIFY;
        c.prp1 = phys(dma_->ident);
        c.cdw10 = 1;
        if (!submit(adm_, c, 2000)) return fail("Identify do controlador falhou");
        const uint8_t* id = dma_->ident;
        id_string(id + 4, 20, serial, sizeof(serial));
        id_string(id + 24, 40, model, sizeof(model));
        id_string(id + 64, 8, firmware, sizeof(firmware));
        uint8_t mdts = id[77];
        nn = static_cast<uint32_t>(id[516] | (id[517] << 8) | (id[518] << 16)) | (static_cast<uint32_t>(id[519]) << 24);
        if (mdts) {
            if (mdts > 16) mdts = 16;
            uint64_t m = static_cast<uint64_t>(PAGE) << mdts;
            if (m < max_xfer) max_xfer = static_cast<uint32_t>(m);
        }
        // primeiro namespace ativo (lista CNS 02h; se o controlador nao a tiver, NSID 1)
        c = Sqe{};
        c.cdw0 = ADM_IDENTIFY;
        c.prp1 = phys(dma_->ident);
        c.cdw10 = 2;
        uint32_t first = 0;
        if (submit(adm_, c, 2000)) first = rd32(dma_->ident);
        if (!first && nn) first = 1;
        if (!first) return fail("sem namespace ativo");
        c = Sqe{};
        c.cdw0 = ADM_IDENTIFY;
        c.nsid = first;
        c.prp1 = phys(dma_->ident);
        c.cdw10 = 0;
        if (!submit(adm_, c, 2000)) return fail("Identify do namespace falhou");
        blocks = rd64(dma_->ident + 0);
        uint8_t flbas = dma_->ident[26] & 0xF;
        uint32_t lbaf = rd32(dma_->ident + 128 + 4 * flbas);
        uint32_t lbads = (lbaf >> 16) & 0xFF;
        if (lbads < 9 || lbads > 12) return fail("tamanho de bloco nao suportado (so 512 B a 4 KiB)");
        if ((lbaf & 0xFFFF) != 0) return fail("namespace com metadados por bloco (nao suportado)");
        lba_bytes = 1u << lbads;
        nsid = first;
        if (!blocks) return fail("namespace vazio");
        // 1 par de filas de E/S
        c = Sqe{};
        c.cdw0 = ADM_SET_FEATURES;
        c.cdw10 = 0x07;
        c.cdw11 = 0;
        submit(adm_, c, 2000);                                    // alguns controladores recusam; segue
        c = Sqe{};
        c.cdw0 = ADM_CREATE_CQ;
        c.prp1 = phys(dma_->iocq);
        c.cdw10 = ((qn_ - 1) << 16) | 1;
        c.cdw11 = 1;                                              // fisicamente contigua, sem interrupcao
        if (!submit(adm_, c, 2000)) return fail("criar fila de completamento de E/S falhou");
        c = Sqe{};
        c.cdw0 = ADM_CREATE_SQ;
        c.prp1 = phys(dma_->iosq);
        c.cdw10 = ((qn_ - 1) << 16) | 1;
        c.cdw11 = (1u << 16) | 1;                                 // CQ 1, contigua
        if (!submit(adm_, c, 2000)) return fail("criar fila de submissao de E/S falhou");
        ready_ = true;
        describe();
        return true;
    }

    bool ready() const { return ready_; }
    uint64_t bytes_total() const { return blocks * lba_bytes; }

    // Le 'count' blocos a partir de 'lba' para 'out' (qualquer alinhamento).
    bool read(uint64_t lba, uint64_t count, void* out) { return xfer(false, lba, count, static_cast<uint8_t*>(out)); }
    bool write(uint64_t lba, uint64_t count, const void* in) { return xfer(true, lba, count, const_cast<uint8_t*>(static_cast<const uint8_t*>(in))); }
    bool flush() {
        if (!ready_) return false;
        Sqe c{};
        c.cdw0 = IO_FLUSH;
        c.nsid = nsid;
        return submit(io_, c, 10000);
    }

private:
    struct Queue {
        Sqe* sq; Cqe* cq; uint16_t n, tail, head; uint8_t phase; uint16_t qid; uint16_t cid; uint16_t pending;
    };

    uintptr_t bar_ = 0;
    uint32_t  dstrd_ = 0, timeout_ms_ = 500, qn_ = QN;
    Dma*      dma_ = nullptr;
    Queue     adm_{}, io_{};
    bool      ready_ = false;
    gira::Spinlock io_lock_{};

    static Dma* alloc_dma() {
        static Dma pool[2];
        static uint32_t used[2] = {};
        for (int i = 0; i < 2; ++i) {
            if (__atomic_exchange_n(&used[i], 1u, __ATOMIC_ACQ_REL) == 0u) return &pool[i];
        }
        return nullptr;
    }
    static void zero(void* p, size_t n) { auto* b = static_cast<volatile uint8_t*>(p); for (size_t i = 0; i < n; ++i) b[i] = 0; }
    static uint32_t r32(uintptr_t a) { return *reinterpret_cast<volatile uint32_t*>(a); }
    static void w32(uintptr_t a, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(a) = v; }
    static void w64(uintptr_t a, uint64_t v) { w32(a, static_cast<uint32_t>(v)); w32(a + 4, static_cast<uint32_t>(v >> 32)); }
    static uint32_t rd32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16)) | (static_cast<uint32_t>(p[3]) << 24); }
    static uint64_t rd64(const uint8_t* p) { return static_cast<uint64_t>(rd32(p)) | (static_cast<uint64_t>(rd32(p + 4)) << 32); }
    uintptr_t sq_db(uint16_t q) const { return bar_ + 0x1000 + (2u * q) * (4u << dstrd_); }
    uintptr_t cq_db(uint16_t q) const { return bar_ + 0x1000 + (2u * q + 1) * (4u << dstrd_); }

    bool wait_rdy(bool on) {
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * timeout_ms_;
        while (((r32(bar_ + 0x1C) & 1) != 0) != on) {
            if (on && (r32(bar_ + 0x1C) & 2)) return false;
            if (hal::read_ticks() > end) return false;
            hal::cpu_relax();
        }
        return true;
    }

    // Envia um comando e espera o completamento dele (bit de fase).
    bool submit(Queue& q, Sqe c, uint32_t ms) {
        if (q.n < 2 || q.pending + 1u >= q.n) { ++errors; last_status = 0xFFFF; return false; }   // SQ cheia
        c.cdw0 = (c.cdw0 & 0xFFFF) | (static_cast<uint32_t>(q.cid) << 16);
        uint16_t cid = q.cid++;
        ++q.pending;
        const uint16_t slot = q.tail;
        q.sq[slot] = c;
        hal::dma_clean(&q.sq[slot], sizeof(Sqe));
        q.tail = static_cast<uint16_t>((q.tail + 1) % q.n);
        mb();
        w32(sq_db(q.qid), q.tail);
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * ms;
        for (;;) {
            hal::dma_invalidate(&q.cq[q.head], sizeof(Cqe));
            volatile Cqe* e = &q.cq[q.head];
            uint16_t st = e->status;
            if ((st & 1) == q.phase) {
                mb();
                uint16_t ecid = e->cid;
                last_status = static_cast<uint16_t>(st >> 1);
                q.head = static_cast<uint16_t>((q.head + 1) % q.n);
                if (!q.head) q.phase ^= 1;
                if (q.pending) --q.pending;
                w32(cq_db(q.qid), q.head);
                if (ecid != cid) { ++errors; continue; }          // completamento atrasado de outro comando
                if (last_status) { ++errors; return false; }
                return true;
            }
            if (hal::read_ticks() > end) { ++errors; last_status = 0xFFFF; return false; }
            hal::cpu_relax();
        }
    }

    // [T-11] Submissao em lote (QD > 1, ate 32 comandos em voo simultaneos na SQ/CQ).
    struct IoReq {
        bool     wr = false;
        uint64_t lba = 0;
        uint32_t nblocks = 0;
        void*    buf = nullptr;
    };
    uint32_t submit_batch(const IoReq* reqs, uint32_t nreq, uint32_t timeout_ms = 10000) {
        if (!ready_ || !reqs || !nreq) return 0;
        gira::IrqSpinGuard guard(io_lock_);
        uint32_t max_qd = io_.n > 1 ? static_cast<uint32_t>(io_.n - 1) : 1;
        if (max_qd > 32) max_qd = 32;
        uint32_t submitted = 0;
        for (uint32_t i = 0; i < nreq && submitted < max_qd; ++i) {
            const auto& r = reqs[i];
            if (!r.buf || !r.nblocks || r.lba >= blocks || r.nblocks > blocks - r.lba) break;
            uint32_t bytes = r.nblocks * lba_bytes;
            if (bytes > max_xfer) break;
            if (r.wr) hal::dma_clean(r.buf, bytes);
            Sqe c{};
            c.cdw0 = r.wr ? IO_WRITE : IO_READ;
            c.nsid = nsid;
            uint16_t cid = ++io_.cid;
            if (!cid) cid = ++io_.cid;
            c.cdw0 |= static_cast<uint32_t>(cid) << 16;
            if (!build_prp(phys(r.buf), bytes, reinterpret_cast<uint64_t*>(dma_->prpl), c.prp1, c.prp2)) break;
            c.cdw10 = static_cast<uint32_t>(r.lba);
            c.cdw11 = static_cast<uint32_t>(r.lba >> 32);
            c.cdw12 = r.nblocks - 1;
            io_.sq[io_.tail] = c;
            hal::dma_clean(&io_.sq[io_.tail], sizeof(Sqe));
            io_.tail = static_cast<uint16_t>((io_.tail + 1) % io_.n);
            ++io_.pending;
            ++submitted;
        }
        if (!submitted) return 0;
        mb();
        w32(sq_db(io_.qid), io_.tail);
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * timeout_ms;
        uint32_t completed = 0;
        while (completed < submitted) {
            hal::dma_invalidate(&io_.cq[io_.head], sizeof(Cqe));
            volatile Cqe* e = &io_.cq[io_.head];
            uint16_t st = e->status;
            if ((st & 1) == io_.phase) {
                mb();
                io_.head = static_cast<uint16_t>((io_.head + 1) % io_.n);
                if (!io_.head) io_.phase ^= 1;
                if (io_.pending) --io_.pending;
                w32(cq_db(io_.qid), io_.head);
                if ((st >> 1) == 0) ++completed;
                else { ++errors; break; }
            } else if (hal::read_ticks() > end) {
                ++errors;
                break;
            } else {
                hal::cpu_relax();
            }
        }
        for (uint32_t i = 0; i < completed; ++i) {
            if (!reqs[i].wr) hal::dma_invalidate(reqs[i].buf, reqs[i].nblocks * lba_bytes);
            if (reqs[i].wr) { ++writes; wr_blocks += reqs[i].nblocks; }
            else { ++reads; rd_blocks += reqs[i].nblocks; }
        }
        return completed;
    }

    bool xfer(bool wr, uint64_t lba, uint64_t count, uint8_t* p) {
        if (!ready_ || !count || lba >= blocks || count > blocks - lba) return false;
        gira::IrqSpinGuard guard(io_lock_);
        uint32_t per = max_xfer / lba_bytes;
        if (!per) return false;
        while (count) {
            uint32_t n = count < per ? static_cast<uint32_t>(count) : per;
            uint32_t bytes = n * lba_bytes;
            if (wr) memcpy(dma_->buf, p, bytes);
            Sqe c{};
            c.cdw0 = wr ? IO_WRITE : IO_READ;
            c.nsid = nsid;
            if (!build_prp(phys(dma_->buf), bytes, reinterpret_cast<uint64_t*>(dma_->prpl), c.prp1, c.prp2)) return false;
            c.cdw10 = static_cast<uint32_t>(lba);
            c.cdw11 = static_cast<uint32_t>(lba >> 32);
            c.cdw12 = n - 1;
            hal::dma_clean(dma_->buf, bytes); hal::dma_clean(dma_->prpl, 4096);
            if (!submit(io_, c, 10000)) return false;
            if (!wr) hal::dma_invalidate(dma_->buf, bytes);
            if (!wr) memcpy(p, dma_->buf, bytes);
            if (wr) { ++writes; wr_blocks += n; } else { ++reads; rd_blocks += n; }
            p += bytes;
            lba += n;
            count -= n;
        }
        return true;
    }

    bool fail(const char* why) {
        kstd::strcpy_safe(log, "falhou: ", sizeof(log));
        kstd::strcat_safe(log, why, sizeof(log));
        return false;
    }

    void describe() {
        log[0] = '\0';
        kstd::strcat_safe(log, model[0] ? model : "NVMe", sizeof(log));
        kstd::strcat_safe(log, ", ", sizeof(log));
        uint64_t mib = bytes_total() >> 20;
        if (mib >= 10240) { kstd::cat_u64(log, mib >> 10, sizeof(log)); kstd::strcat_safe(log, " GiB", sizeof(log)); }
        else { kstd::cat_u64(log, mib, sizeof(log)); kstd::strcat_safe(log, " MiB", sizeof(log)); }
        kstd::strcat_safe(log, " (namespace ", sizeof(log));
        kstd::cat_u64(log, nsid, sizeof(log));
        kstd::strcat_safe(log, ", blocos de ", sizeof(log));
        kstd::cat_u64(log, lba_bytes, sizeof(log));
        kstd::strcat_safe(log, " B)", sizeof(log));
    }
};

struct Bus {
    static constexpr int MAX = 2;
    Controller c[MAX]{};
    int n = 0;
    char desc[240] = "";
    void init(pci::ConfigAccess& a) {
        int seen = 0;
        pci::for_each(a, [&](const pci::Device& d) {
            if (d.cls != 0x01 || d.subcls != 0x08 || d.progif != 0x02 || n >= MAX) return;
            ++seen;
            if (c[n].init(a, d)) ++n;
            else { kstd::strcpy_safe(desc, c[n].log, sizeof(desc)); c[n] = Controller{}; }
        });
        if (n) {
            desc[0] = '\0';
            for (int i = 0; i < n; ++i) {
                if (i) kstd::strcat_safe(desc, "; ", sizeof(desc));
                kstd::strcat_safe(desc, c[i].log, sizeof(desc));
            }
        } else if (!seen) {
            kstd::strcpy_safe(desc, "sem controlador NVMe", sizeof(desc));
        }
    }
};

} // namespace nvme

