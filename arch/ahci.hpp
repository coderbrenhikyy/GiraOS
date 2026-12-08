#pragma once
// Driver nativo AHCI / SATA (PCI classe 01/06/01) — v4.1.
// Suporta SSDs e HDDs SATA em desktops e notebooks no Modo Nativo, com
// suporte a interrupcao (IRQ/MSI), fallback automatico para polling,
// validacao estrita de bounds de porta/slot/PRD/LBA48 e timeouts finitos.
#include "pci_access.hpp"
#include "hal.hpp"
#include "irq.hpp"
#include "../kernel/block.hpp"
#include "../kernel/spinlock.hpp"

namespace ahci {

inline void mb() {
#if defined(__aarch64__)
    asm volatile("dsb sy" ::: "memory");
#elif defined(__x86_64__)
    asm volatile("mfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

// Limites fisicos e de seguranca AHCI 1.3.1
constexpr uint8_t  MAX_HBA_PORTS     = 32u;
constexpr uint32_t MAX_CMD_SLOTS     = 32u;
constexpr uint64_t LBA48_MAX_SECTORS = (1ULL << 48) - 1ULL;
constexpr uint32_t MAX_STOP_SPINS    = 50000u;
constexpr uint32_t MAX_TFD_SPINS     = 500000u;
constexpr uint32_t MAX_CMD_SPINS     = 2000000u;
constexpr uint32_t MAX_BOHC_SPINS    = 1000000u;

// Registradores HBA (ABAR / BAR5)
enum : uint32_t {
    HBA_CAP  = 0x00,
    HBA_GHC  = 0x04,
    HBA_IS   = 0x08,
    HBA_PI   = 0x0C,
    HBA_VS   = 0x10,
    HBA_CAP2 = 0x24,
    HBA_BOHC = 0x28,
};
constexpr uint32_t CAP_S64A = 1u << 31;
constexpr uint32_t CAP_SNCQ = 1u << 30;
constexpr uint32_t CAP2_BOH = 1u << 0;
constexpr uint32_t BOHC_BOS = 1u << 0;
constexpr uint32_t BOHC_OOS = 1u << 1;
constexpr uint32_t BOHC_BB  = 1u << 4;

// Registradores por porta (base 0x100 + port * 0x80)
enum : uint32_t {
    PX_CLB   = 0x00,
    PX_CLBU  = 0x04,
    PX_FB    = 0x08,
    PX_FBU   = 0x0C,
    PX_IS    = 0x10,
    PX_IE    = 0x14,
    PX_CMD   = 0x18,
    PX_TFD   = 0x20,
    PX_SIG   = 0x24,
    PX_SSTS  = 0x28,
    PX_SCTL  = 0x2C,
    PX_SERR  = 0x30,
    PX_SACT  = 0x34,
    PX_CI    = 0x38,
};

// Assinaturas SATA
constexpr uint32_t SIG_ATA   = 0x00000101u;
constexpr uint32_t SIG_ATAPI = 0xEB140101u;
constexpr uint32_t SIG_SEMB  = 0xC33C0101u;
constexpr uint32_t SIG_PM    = 0x96690101u;

// Comandos ATA LBA48
enum : uint8_t {
    ATA_CMD_READ_DMA_EX     = 0x25,
    ATA_CMD_WRITE_DMA_EX    = 0x35,
    ATA_CMD_FLUSH_CACHE_EXT = 0xEA,
    ATA_CMD_IDENTIFY        = 0xEC,
};

constexpr uint8_t FIS_TYPE_REG_H2D = 0x27;

struct CmdHeader {
    uint16_t flags;       // bits 0..4: CFL (dwords), bit 6: Write, bit 7: Prefetchable
    uint16_t prdtl;       // numero de entradas PRDT
    volatile uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t rsv[4];
};
static_assert(sizeof(CmdHeader) == 32, "AHCI CmdHeader deve ter 32 bytes");

struct PrdtEntry {
    uint32_t dba;
    uint32_t dbau;
    uint32_t rsv;
    uint32_t dbc;         // bit 31 = I (interrupt on completion), bits 0..21 = byte count - 1
};
static_assert(sizeof(PrdtEntry) == 16, "AHCI PrdtEntry deve ter 16 bytes");

struct FisRegH2D {
    uint8_t  fis_type;    // 0x27
    uint8_t  pmport_c;    // bit 7: 1 = comando
    uint8_t  command;
    uint8_t  featurel;
    uint8_t  lba0, lba1, lba2, device;
    uint8_t  lba3, lba4, lba5, featureh;
    uint8_t  countl, counth, icc, control;
    uint8_t  rsv[4];
};
static_assert(sizeof(FisRegH2D) == 20, "FisRegH2D deve ter 20 bytes");

struct alignas(128) CmdTable {
    uint8_t   cfis[64];
    uint8_t   acmd[16];
    uint8_t   rsv[48];
    PrdtEntry prdt[8];
};

constexpr uint32_t BOUNCE_BYTES = 64 * 1024;
static_assert(BOUNCE_BYTES <= (1u << 22) && (BOUNCE_BYTES & 1u) == 0u,
              "BOUNCE_BYTES deve caber em 22 bits do PRDT e ser par");

struct alignas(4096) PortDma {
    CmdHeader clb[32];    // 1 KiB
    uint8_t   fb[256];    // Received FIS
    uint8_t   pad[768];
    CmdTable  ct[1];      // Command Table para slot ativo
    uint8_t   pad2[4096 - 2048 - sizeof(CmdTable)];
    uint8_t   bounce[BOUNCE_BYTES];
};

// Decodifica string ATA de 16-bit big-endian por palavra (swap de pares de bytes).
inline void ata_string(const uint16_t* words, size_t nwords, char* out, size_t cap) {
    if (!out || cap == 0) return;
    size_t k = 0;
    for (size_t i = 0; i < nwords && k + 2 < cap; ++i) {
        char hi = static_cast<char>((words[i] >> 8) & 0xFF);
        char lo = static_cast<char>(words[i] & 0xFF);
        out[k++] = (hi >= 32 && hi < 127) ? hi : ' ';
        if (k + 1 < cap) out[k++] = (lo >= 32 && lo < 127) ? lo : ' ';
    }
    while (k && out[k - 1] == ' ') --k;
    out[k] = '\0';
}

struct Port {
    bool     present = false;
    bool     cap64 = true;
    bool     ncq_supported = false;
    uint32_t num_slots = 1;
    gira::Spinlock port_lock{};
    uint8_t  port_num = 0;
    uint64_t abar = 0;
    uint64_t sectors = 0;
    uint32_t sector_bytes = 512;
    char     model[48] = "";
    char     serial[24] = "";
    PortDma* dma = nullptr;
    volatile uint32_t irq_done = 0;
    bool     irq_enabled = false;

    uint32_t prd32(uint32_t off) const {
        return *reinterpret_cast<const volatile uint32_t*>(
            static_cast<uintptr_t>(abar + 0x100u + static_cast<uint64_t>(port_num) * 0x80u + off));
    }
    void pwr32(uint32_t off, uint32_t v) const {
        *reinterpret_cast<volatile uint32_t*>(
            static_cast<uintptr_t>(abar + 0x100u + static_cast<uint64_t>(port_num) * 0x80u + off)) = v;
    }

    bool stop_cmd() {
        if (!abar || port_num >= MAX_HBA_PORTS) return false;
        uint32_t cmd = prd32(PX_CMD);
        cmd &= ~(1u << 0); // ST
        cmd &= ~(1u << 4); // FRE
        pwr32(PX_CMD, cmd);
        for (uint32_t t = 0; t < MAX_STOP_SPINS; ++t) {
            uint32_t c = prd32(PX_CMD);
            if (!(c & (1u << 14)) && !(c & (1u << 15))) return true; // FR | CR == 0
            hal::cpu_relax();
        }
        return false;
    }

    bool start_cmd() {
        if (!abar || port_num >= MAX_HBA_PORTS) return false;
        uint32_t t = 0;
        for (; t < MAX_STOP_SPINS; ++t) {
            if (!(prd32(PX_CMD) & (1u << 15))) break;
            hal::cpu_relax();
        }
        if (prd32(PX_CMD) & (1u << 15)) return false;
        uint32_t cmd = prd32(PX_CMD);
        cmd |= (1u << 4); // FRE
        cmd |= (1u << 0); // ST
        pwr32(PX_CMD, cmd);
        return true;
    }

    bool init(uint64_t hba_base, uint8_t pnum, PortDma* arena, bool use_irq,
              bool hba_s64a = true, bool hba_sncq = false, uint32_t hba_slots = 1) {
        present = false;
        if (!hba_base || pnum >= MAX_HBA_PORTS || !arena) return false;
        cap64 = hba_s64a;
        ncq_supported = hba_sncq;
        num_slots = (hba_slots >= 1 && hba_slots <= MAX_CMD_SLOTS) ? hba_slots : 1u;
        if (!cap64) {
            uint64_t base_phys = reinterpret_cast<uintptr_t>(arena);
            if (base_phys >= (1ULL << 32) || sizeof(PortDma) > ((1ULL << 32) - base_phys)) {
                hal::dma_record_error();
                return false;
            }
        }
        abar = hba_base;
        port_num = pnum;
        dma = arena;
        irq_enabled = use_irq;
        uint32_t ssts = prd32(PX_SSTS);
        uint8_t det = static_cast<uint8_t>(ssts & 0x0Fu);
        uint8_t ipm = static_cast<uint8_t>((ssts >> 8) & 0x0Fu);
        if (det != 3 || ipm != 1) return false; // dispositivo ausente ou sem energia
        if (prd32(PX_SIG) != SIG_ATA) return false;

        if (!stop_cmd()) return false;
        memset(dma, 0, sizeof(PortDma));
        uint64_t clb_p = reinterpret_cast<uintptr_t>(dma->clb);
        uint64_t fb_p  = reinterpret_cast<uintptr_t>(dma->fb);
        uint64_t ct_p  = reinterpret_cast<uintptr_t>(&dma->ct[0]);
        pwr32(PX_CLB, static_cast<uint32_t>(clb_p & 0xFFFFFFFFu));
        pwr32(PX_CLBU, cap64 ? static_cast<uint32_t>(clb_p >> 32) : 0u);
        pwr32(PX_FB, static_cast<uint32_t>(fb_p & 0xFFFFFFFFu));
        pwr32(PX_FBU, cap64 ? static_cast<uint32_t>(fb_p >> 32) : 0u);
        dma->clb[0].ctba  = static_cast<uint32_t>(ct_p & 0xFFFFFFFFu);
        dma->clb[0].ctbau = cap64 ? static_cast<uint32_t>(ct_p >> 32) : 0u;
        pwr32(PX_IS, 0xFFFFFFFFu);
        pwr32(PX_SERR, 0xFFFFFFFFu);
        pwr32(PX_IE, use_irq ? 0x00000001u : 0u); // DHRS (Device to Host Register FIS Interrupt)
        if (!start_cmd()) return false;

        if (!identify()) return false;
        present = true;
        return true;
    }

    int find_free_slot() const {
        if (!abar || port_num >= MAX_HBA_PORTS) return -1;
        uint32_t limit = (num_slots >= 1u && num_slots <= MAX_CMD_SLOTS) ? num_slots : 1u;
        uint32_t busy = prd32(PX_CI) | prd32(PX_SACT);
        for (uint32_t s = 0; s < limit; ++s) {
            if (!(busy & (1u << s))) return static_cast<int>(s);
        }
        return -1;
    }

    bool issue_cmd(uint8_t ata_cmd, uint64_t lba, uint16_t count, bool write, void* buf, uint32_t bytes) {
        if (!dma || !abar || port_num >= MAX_HBA_PORTS) return false;
        // Validacao estrita de PRD e LBA48: previne DMA overflow em dma->bounce
        if (bytes > BOUNCE_BYTES) return false;
        if (bytes > 0 && (!buf || (bytes & 1u) != 0u)) return false;
        if (lba > LBA48_MAX_SECTORS) return false;

        gira::IrqSpinGuard guard(port_lock);
        const uint64_t tps = hal::ticks_per_second();
        const uint64_t tfd_start = tps ? hal::read_ticks() : 0;
        const uint64_t tfd_limit = tps ? (tps * 2ULL) : 0;
        for (uint32_t t = 0; t < MAX_TFD_SPINS; ++t) {
            if (!(prd32(PX_TFD) & 0x88u)) break; // BSY (0x80) | DRQ (0x08)
            if (tfd_limit && (hal::read_ticks() - tfd_start) >= tfd_limit) break;
            hal::cpu_relax();
        }
        if (prd32(PX_TFD) & 0x88u) return false;

        int slot = find_free_slot();
        if (slot < 0 || static_cast<uint32_t>(slot) >= MAX_CMD_SLOTS ||
            static_cast<uint32_t>(slot) >= num_slots) return false;

        uint64_t ct_p = reinterpret_cast<uintptr_t>(&dma->ct[0]);
        if (!cap64 && ct_p >= (1ULL << 32)) return false;
        dma->clb[slot].ctba  = static_cast<uint32_t>(ct_p & 0xFFFFFFFFu);
        dma->clb[slot].ctbau = cap64 ? static_cast<uint32_t>(ct_p >> 32) : 0u;

        if (write && buf && bytes) { memcpy(dma->bounce, buf, bytes); hal::dma_clean(dma->bounce, bytes); }
        memset(&dma->ct[0], 0, sizeof(CmdTable));

        auto* fis = reinterpret_cast<FisRegH2D*>(dma->ct[0].cfis);
        fis->fis_type = FIS_TYPE_REG_H2D;
        fis->pmport_c = 0x80; // comando
        fis->command  = ata_cmd;
        fis->device   = (ata_cmd == ATA_CMD_IDENTIFY || ata_cmd == ATA_CMD_FLUSH_CACHE_EXT) ? 0 : 0x40; // LBA mode
        fis->lba0     = static_cast<uint8_t>(lba & 0xFF);
        fis->lba1     = static_cast<uint8_t>((lba >> 8) & 0xFF);
        fis->lba2     = static_cast<uint8_t>((lba >> 16) & 0xFF);
        fis->lba3     = static_cast<uint8_t>((lba >> 24) & 0xFF);
        fis->lba4     = static_cast<uint8_t>((lba >> 32) & 0xFF);
        fis->lba5     = static_cast<uint8_t>((lba >> 40) & 0xFF);
        fis->countl   = static_cast<uint8_t>(count & 0xFF);
        fis->counth   = static_cast<uint8_t>((count >> 8) & 0xFF);

        uint16_t prdtl = 0;
        if (bytes > 0) {
            uint64_t bp = reinterpret_cast<uintptr_t>(dma->bounce);
            if (!cap64 && (bp >= (1ULL << 32) || bytes > ((1ULL << 32) - bp))) return false;
            dma->ct[0].prdt[0].dba  = static_cast<uint32_t>(bp & 0xFFFFFFFFu);
            dma->ct[0].prdt[0].dbau = cap64 ? static_cast<uint32_t>(bp >> 32) : 0u;
            dma->ct[0].prdt[0].dbc  = (bytes - 1u) | (1u << 31);
            prdtl = 1;
        }
        dma->clb[slot].flags = static_cast<uint16_t>((sizeof(FisRegH2D) / 4) | (write ? (1u << 6) : 0u));
        dma->clb[slot].prdtl = prdtl;
        dma->clb[slot].prdbc = 0;

        pwr32(PX_IS, 0xFFFFFFFFu);
        __atomic_store_n(&irq_done, 0u, __ATOMIC_RELEASE);
        mb();
        hal::dma_clean(&dma->clb[slot], sizeof(CmdHeader));
        hal::dma_clean(&dma->ct[0], sizeof(CmdTable));
        uint32_t slot_bit = 1u << static_cast<uint32_t>(slot);
        pwr32(PX_CI, slot_bit);

        // Espera finita: respeita tanto deadline por ticks (sem overflow) quanto teto MAX_CMD_SPINS
        const uint64_t cmd_start = tps ? hal::read_ticks() : 0;
        const uint64_t cmd_limit = tps ? (tps * 5ULL) : 0;
        for (uint32_t spin = 0; spin < MAX_CMD_SPINS; ++spin) {
            if (irq_enabled && __atomic_load_n(&irq_done, __ATOMIC_ACQUIRE)) break;
            uint32_t ci = prd32(PX_CI);
            if (!(ci & slot_bit)) break;
            if (prd32(PX_IS) & (1u << 30)) return false; // Task File Error
            if (cmd_limit && (hal::read_ticks() - cmd_start) >= cmd_limit) break;
            hal::cpu_relax();
        }
        if (prd32(PX_CI) & slot_bit) return false;
        if (prd32(PX_TFD) & 0x01u) return false; // ERR bit
        mb();
        if (!write && buf && bytes) { hal::dma_invalidate(dma->bounce, bytes); memcpy(buf, dma->bounce, bytes); }
        return true;
    }

    bool identify() {
        uint16_t id[256]{};
        if (!issue_cmd(ATA_CMD_IDENTIFY, 0, 1, false, id, 512)) return false;
        ata_string(id + 27, 20, model, sizeof(model));
        ata_string(id + 10, 10, serial, sizeof(serial));
        uint64_t lba48 = static_cast<uint64_t>(id[100]) |
                         (static_cast<uint64_t>(id[101]) << 16) |
                         (static_cast<uint64_t>(id[102]) << 32) |
                         (static_cast<uint64_t>(id[103]) << 48);
        uint32_t lba28 = static_cast<uint32_t>(id[60]) | (static_cast<uint32_t>(id[61]) << 16);
        sectors = lba48 ? lba48 : static_cast<uint64_t>(lba28);
        if (sectors > LBA48_MAX_SECTORS) sectors = LBA48_MAX_SECTORS;
        sector_bytes = 512;
        return sectors > 0;
    }

    bool read_blocks(uint64_t lba, uint32_t count, void* buf) {
        if (!present || !buf || count == 0 || sector_bytes == 0 || sector_bytes > BOUNCE_BYTES) return false;
        if (lba >= sectors || count > sectors - lba) return false;
        auto* out = static_cast<uint8_t*>(buf);
        uint32_t max_sec = BOUNCE_BYTES / sector_bytes;
        if (max_sec == 0) return false;
        while (count > 0) {
            uint32_t chunk = count > max_sec ? max_sec : count;
            if (!issue_cmd(ATA_CMD_READ_DMA_EX, lba, static_cast<uint16_t>(chunk), false, out, chunk * sector_bytes))
                return false;
            lba += chunk;
            out += static_cast<size_t>(chunk) * sector_bytes;
            count -= chunk;
        }
        return true;
    }

    bool write_blocks(uint64_t lba, uint32_t count, const void* buf) {
        if (!present || !buf || count == 0 || sector_bytes == 0 || sector_bytes > BOUNCE_BYTES) return false;
        if (lba >= sectors || count > sectors - lba) return false;
        auto* in = static_cast<const uint8_t*>(buf);
        uint32_t max_sec = BOUNCE_BYTES / sector_bytes;
        if (max_sec == 0) return false;
        while (count > 0) {
            uint32_t chunk = count > max_sec ? max_sec : count;
            if (!issue_cmd(ATA_CMD_WRITE_DMA_EX, lba, static_cast<uint16_t>(chunk), true,
                           const_cast<uint8_t*>(in), chunk * sector_bytes))
                return false;
            lba += chunk;
            in += static_cast<size_t>(chunk) * sector_bytes;
            count -= chunk;
        }
        return true;
    }

    bool flush() {
        if (!present) return false;
        return issue_cmd(ATA_CMD_FLUSH_CACHE_EXT, 0, 0, false, nullptr, 0);
    }

    void handle_irq() {
        if (!abar || port_num >= MAX_HBA_PORTS) return;
        uint32_t is = prd32(PX_IS);
        if (is) {
            pwr32(PX_IS, is);
            __atomic_store_n(&irq_done, 1u, __ATOMIC_RELEASE);
        }
    }

    static bool blk_rd(void* ctx, uint64_t lba, uint32_t count, void* buf) {
        return static_cast<Port*>(ctx)->read_blocks(lba, count, buf);
    }
    static bool blk_wr(void* ctx, uint64_t lba, uint32_t count, const void* buf) {
        return static_cast<Port*>(ctx)->write_blocks(lba, count, buf);
    }
    static bool blk_fl(void* ctx) {
        return static_cast<Port*>(ctx)->flush();
    }
};

class Bus {
public:
    static constexpr int MAX_PORTS = 4;
    char desc[128] = "nenhum controlador AHCI/SATA";
    int  controllers_ = 0;
    uint32_t ports_impl_ = 0;
    uint16_t ctrl_vendor_ = 0, ctrl_device_ = 0;

    static void irq_thunk(void* ctx) {
        if (auto* b = static_cast<Bus*>(ctx)) b->on_irq();
    }

    int init(pci::ConfigAccess& pa, bool enable_irq = false, uint64_t msi_addr = 0xFEE00000ULL) {
        active_ports_ = 0; controllers_ = 0; ports_impl_ = 0;
        kstd::strcpy_safe(desc, "nenhum controlador AHCI/SATA", sizeof(desc));
        for (int bus = 0; bus < 8 && active_ports_ < MAX_PORTS; ++bus) {
            for (int dev = 0; dev < 32 && active_ports_ < MAX_PORTS; ++dev) {
                for (int fn = 0; fn < 8 && active_ports_ < MAX_PORTS; ++fn) {
                    uint32_t id = pa.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), static_cast<uint8_t>(fn), 0);
                    if ((id & 0xFFFFu) == 0xFFFFu) { if (fn == 0) break; continue; }
                    uint32_t cc = pa.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), static_cast<uint8_t>(fn), 0x08);
                    uint8_t cls = static_cast<uint8_t>(cc >> 24);
                    uint8_t sub = static_cast<uint8_t>((cc >> 16) & 0xFFu);
                    uint8_t pif = static_cast<uint8_t>((cc >> 8) & 0xFFu);
                    if (cls == 0x01 && sub == 0x06 && pif == 0x01) {
                        pci::Device d{};
                        d.bus = static_cast<uint8_t>(bus); d.dev = static_cast<uint8_t>(dev); d.fn = static_cast<uint8_t>(fn);
                        d.vendor = static_cast<uint16_t>(id); d.device = static_cast<uint16_t>(id >> 16);
                        d.cls = cls; d.subcls = sub; d.progif = pif;
                        pci::decode_bars(pa, d);
                        uint64_t abar = d.bar[5];
                        if (!abar) continue;
                        pci::enable(pa, d);
                        bool irq_ok = false;
                        if (enable_irq && msi_addr) {
                            uint8_t vec = irq::dispatcher().alloc_msi_vector();
                            if (vec && (pci::enable_msi(pa, d, msi_addr, vec) || pci::enable_msix(pa, d, msi_addr, vec))) {
                                irq::dispatcher().register_handler(vec, irq_thunk, this, "AHCI-MSI");
                                msi_vec_ = vec;
                                irq_ok = true;
                            }
                        }
                        // [T-10] 1. BIOS/OS Handoff (BOHC) se CAP2.BOH estiver setado
                        uint32_t cap  = *reinterpret_cast<const volatile uint32_t*>(static_cast<uintptr_t>(abar + HBA_CAP));
                        uint32_t cap2 = *reinterpret_cast<const volatile uint32_t*>(static_cast<uintptr_t>(abar + HBA_CAP2));
                        if (cap2 & CAP2_BOH) {
                            auto* bohc = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(abar + HBA_BOHC));
                            *bohc = *bohc | BOHC_OOS;
                            const uint64_t tps = hal::ticks_per_second();
                            const uint64_t start = tps ? hal::read_ticks() : 0;
                            const uint64_t limit = tps ? (tps * 2ULL) : 0;
                            for (uint32_t w = 0; w < MAX_BOHC_SPINS; ++w) {
                                uint32_t bv = *bohc;
                                if (!(bv & BOHC_BOS) && !(bv & BOHC_BB)) break;
                                if (limit && (hal::read_ticks() - start) >= limit) break;
                                hal::cpu_relax();
                            }
                        }
                        // [T-10] 2. Capacidades: 64-bit DMA (CAP.S64A), NCQ (CAP.SNCQ) e numero de slots
                        bool hba_s64a = (cap & CAP_S64A) != 0;
                        bool hba_sncq = (cap & CAP_SNCQ) != 0;
                        uint32_t hba_slots = ((cap >> 8) & 0x1Fu) + 1u;

                        auto* ghc = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(abar + HBA_GHC));
                        *ghc = *ghc | (1u << 31) | (irq_ok ? (1u << 1) : 0u);
                        uint32_t pi = *reinterpret_cast<const volatile uint32_t*>(static_cast<uintptr_t>(abar + HBA_PI));
                        abar_ = abar;
                        ++controllers_;
                        ctrl_vendor_ = d.vendor; ctrl_device_ = d.device;
                        for (uint8_t q = 0; q < MAX_HBA_PORTS; ++q) if (pi & (1u << q)) ++ports_impl_;
                        for (uint8_t pnum = 0; pnum < MAX_HBA_PORTS && active_ports_ < MAX_PORTS; ++pnum) {
                            if (!(pi & (1u << pnum))) continue;
                            if (ports_[active_ports_].init(abar, pnum, &dma_[active_ports_], irq_ok, hba_s64a, hba_sncq, hba_slots)) {
                                char nm[16] = "sata0";
                                nm[4] = static_cast<char>('0' + active_ports_);
                                block::manager().register_device(
                                    nm, ports_[active_ports_].model, ports_[active_ports_].serial,
                                    block::BusType::AHCI_SATA, ports_[active_ports_].sector_bytes,
                                    ports_[active_ports_].sectors, false, false, irq_ok,
                                    &ports_[active_ports_], Port::blk_rd, Port::blk_wr, Port::blk_fl);
                                ++active_ports_;
                            }
                        }
                    }
                    if (fn == 0 && !((pa.read32(static_cast<uint8_t>(bus), static_cast<uint8_t>(dev), 0, 0x0C) >> 16) & 0x80u)) break;
                }
            }
        }
        if (active_ports_ == 0 && controllers_ > 0) {
            // [v2.6] controlador presente, nenhum disco respondeu: diz isso (antes: "nenhum controlador")
            kstd::strcpy_safe(desc, "controlador AHCI ", sizeof(desc));
            static const char HX[] = "0123456789abcdef";
            char id[10] = {HX[(ctrl_vendor_ >> 12) & 15], HX[(ctrl_vendor_ >> 8) & 15], HX[(ctrl_vendor_ >> 4) & 15], HX[ctrl_vendor_ & 15], ':',
                           HX[(ctrl_device_ >> 12) & 15], HX[(ctrl_device_ >> 8) & 15], HX[(ctrl_device_ >> 4) & 15], HX[ctrl_device_ & 15], 0};
            kstd::strcat_safe(desc, id, sizeof(desc));
            kstd::strcat_safe(desc, " encontrado (", sizeof(desc));
            kstd::cat_u64(desc, ports_impl_, sizeof(desc));
            kstd::strcat_safe(desc, " porta(s)), nenhum disco SATA respondeu", sizeof(desc));
        }
        if (active_ports_ > 0) {
            kstd::strcpy_safe(desc, "AHCI/SATA ativo (", sizeof(desc));
            kstd::cat_u64(desc, static_cast<uint64_t>(active_ports_), sizeof(desc));
            kstd::strcat_safe(desc, msi_vec_ ? " disco(s), MSI IRQ)" : " disco(s))", sizeof(desc));
        }
        return active_ports_;
    }

    void on_irq() {
        if (!abar_) return;
        auto* is = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(abar_ + HBA_IS));
        uint32_t v = *is;
        if (!v) return;
        for (int i = 0; i < active_ports_; ++i) {
            if (ports_[i].port_num < MAX_HBA_PORTS && (v & (1u << ports_[i].port_num))) ports_[i].handle_irq();
        }
        *is = v;
    }

    int count() const { return active_ports_; }
    uint8_t msi_vector() const { return msi_vec_; }
    Port* port(int idx) { return (idx >= 0 && idx < active_ports_) ? &ports_[idx] : nullptr; }

private:
    uint64_t abar_ = 0;
    uint8_t  msi_vec_ = 0;
    int      active_ports_ = 0;
    Port     ports_[MAX_PORTS]{};
    PortDma  dma_[MAX_PORTS]{};
};

inline Bus& bus() {
    static Bus b;
    return b;
}

} // namespace ahci
