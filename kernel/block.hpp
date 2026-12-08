#pragma once
// Camada unificada de dispositivos de bloco + Cache LRU (v1.8).
// Unifica NVMe, AHCI/SATA, USB Mass Storage (BBB/SCSI) e discos em RAM sob uma
// unica interface freestanding (sem RTTI, sem excecoes, sem stdlib).
#include "../include/types.hpp"
#include "heap.hpp"

namespace block {

enum class BusType : uint8_t {
    UNKNOWN = 0,
    NVME,
    AHCI_SATA,
    USB_MSC,
    VIRTIO_BLK,
    RAM_DISK
};

inline const char* bus_type_str(BusType t) {
    switch (t) {
        case BusType::NVME:       return "NVMe PCIe";
        case BusType::AHCI_SATA:  return "SATA AHCI";
        case BusType::USB_MSC:    return "USB Mass Storage";
        case BusType::VIRTIO_BLK: return "VirtIO-Blk";
        case BusType::RAM_DISK:   return "RAM Disk";
        default:                  return "Desconhecido";
    }
}

using ReadFn  = bool (*)(void* ctx, uint64_t lba, uint32_t count, void* buf);
using WriteFn = bool (*)(void* ctx, uint64_t lba, uint32_t count, const void* buf);
using FlushFn = bool (*)(void* ctx);

// Cache LRU de blocos de 512 bytes (256 entradas = 128 KiB sob demanda)
// para leitura/escrita sob demanda sem copiar particoes inteiras para a RAM.
class SectorCache {
public:
    static constexpr uint32_t SLOTS = 256;
    static constexpr uint32_t SEC_SIZE = 512;

    struct Slot {
        uint64_t lba = 0;
        uint64_t stamp = 0;
        bool     valid = false;
        bool     dirty = false;
    };

    void init(void* ctx, ReadFn rd, WriteFn wr, FlushFn fl, uint32_t sector_bytes) {
        ctx_ = ctx; rd_ = rd; wr_ = wr; fl_ = fl;
        sec_bytes_ = sector_bytes ? sector_bytes : 512;
        if (!buf_) buf_ = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(SLOTS) * SEC_SIZE));
        invalidate();
    }

    void release() {
        if (buf_) { kfree(buf_); buf_ = nullptr; }
        invalidate();
    }

    void invalidate() {
        for (uint32_t i = 0; i < SLOTS; ++i) slots_[i] = Slot{};
        clock_ = 0;
    }

    bool read_sector(uint64_t lba, uint8_t out[512]) {
        if (!rd_) return false;
        if (sec_bytes_ != 512 || !buf_) return rd_(ctx_, lba, 1, out);
        int idx = find(lba);
        if (idx >= 0) {
            ++hits_;
            slots_[idx].stamp = ++clock_;
            memcpy(out, buf_ + static_cast<size_t>(idx) * SEC_SIZE, SEC_SIZE);
            return true;
        }
        ++misses_;
        uint32_t ev = pick_victim();
        if (slots_[ev].valid && slots_[ev].dirty) {
            if (!flush_slot(ev)) return false;
        }
        if (!rd_(ctx_, lba, 1, buf_ + static_cast<size_t>(ev) * SEC_SIZE)) return false;
        slots_[ev].lba = lba;
        slots_[ev].stamp = ++clock_;
        slots_[ev].valid = true;
        slots_[ev].dirty = false;
        memcpy(out, buf_ + static_cast<size_t>(ev) * SEC_SIZE, SEC_SIZE);
        return true;
    }

    bool write_sector(uint64_t lba, const uint8_t in[512]) {
        if (!wr_) return false;
        if (sec_bytes_ != 512 || !buf_) return wr_(ctx_, lba, 1, in);
        int idx = find(lba);
        uint32_t slot = (idx >= 0) ? static_cast<uint32_t>(idx) : pick_victim();
        if (idx < 0 && slots_[slot].valid && slots_[slot].dirty) {
            if (!flush_slot(slot)) return false;
        }
        memcpy(buf_ + static_cast<size_t>(slot) * SEC_SIZE, in, SEC_SIZE);
        slots_[slot].lba = lba;
        slots_[slot].stamp = ++clock_;
        slots_[slot].valid = true;
        slots_[slot].dirty = true;
        return true;
    }

    bool flush_all() {
        if (!buf_) return fl_ ? fl_(ctx_) : true;
        for (uint32_t i = 0; i < SLOTS; ++i) {
            if (slots_[i].valid && slots_[i].dirty) {
                if (!flush_slot(i)) return false;
            }
        }
        return fl_ ? fl_(ctx_) : true;
    }

    uint64_t hits() const { return hits_; }
    uint64_t misses() const { return misses_; }

private:
    int find(uint64_t lba) const {
        for (uint32_t i = 0; i < SLOTS; ++i)
            if (slots_[i].valid && slots_[i].lba == lba) return static_cast<int>(i);
        return -1;
    }

    uint32_t pick_victim() const {
        uint32_t best = 0;
        uint64_t oldest = ~0ULL;
        for (uint32_t i = 0; i < SLOTS; ++i) {
            if (!slots_[i].valid) return i;
            if (slots_[i].stamp < oldest) { oldest = slots_[i].stamp; best = i; }
        }
        return best;
    }

    bool flush_slot(uint32_t i) {
        if (!wr_) return false;
        if (!wr_(ctx_, slots_[i].lba, 1, buf_ + static_cast<size_t>(i) * SEC_SIZE)) return false;
        slots_[i].dirty = false;
        return true;
    }

    void*    ctx_ = nullptr;
    ReadFn   rd_ = nullptr;
    WriteFn  wr_ = nullptr;
    FlushFn  fl_ = nullptr;
    uint32_t sec_bytes_ = 512;
    uint8_t* buf_ = nullptr;
    Slot     slots_[SLOTS]{};
    uint64_t clock_ = 0;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
};

struct Device {
    char     name[24] = "";       // ex.: "nvme0", "sata0", "usb0", "ram0"
    char     model[48] = "";
    char     serial[24] = "";
    BusType  bus = BusType::UNKNOWN;
    uint32_t sector_bytes = 512;
    uint64_t sector_count = 0;
    bool     removable = false;
    bool     read_only = false;
    bool     active = false;
    bool     irq_driven = false;  // true quando operando por MSI/IOAPIC/GIC
    void*    ctx = nullptr;
    ReadFn   rd = nullptr;
    WriteFn  wr = nullptr;
    FlushFn  fl = nullptr;
    SectorCache cache{};

    uint64_t total_bytes() const { return sector_count * static_cast<uint64_t>(sector_bytes); }
    uint64_t size_mib() const { return total_bytes() >> 20; }

    bool read(uint64_t lba, uint32_t count, void* buf) {
        if (!active || !rd || !buf || count == 0) return false;
        if (lba >= sector_count || count > sector_count - lba) return false;
        if (count == 1 && sector_bytes == 512) return cache.read_sector(lba, static_cast<uint8_t*>(buf));
        // Garante coerencia com cache antes de leitura multi-setor direta
        if (!cache.flush_all()) return false;
        return rd(ctx, lba, count, buf);
    }

    bool write(uint64_t lba, uint32_t count, const void* buf) {
        if (!active || read_only || !wr || !buf || count == 0) return false;
        if (lba >= sector_count || count > sector_count - lba) return false;
        if (count == 1 && sector_bytes == 512) return cache.write_sector(lba, static_cast<const uint8_t*>(buf));
        // Antes: cache.invalidate() descartava setores sujos ainda nao gravados (perda de dados
        // em qualquer escrita multi-setor feita apos escritas de 1 setor). Grava-os primeiro.
        if (!cache.flush_all()) return false;
        cache.invalidate();
        return wr(ctx, lba, count, buf);
    }

    bool flush() {
        if (!active) return false;
        return cache.flush_all();
    }
    void invalidate_cache() { cache.invalidate(); }
};

// Disco de bloco em RAM (para testes de instalador, FAT32 R/W e discos virtuais).
struct RamDisk {
    uint8_t* data = nullptr;
    uint64_t sectors = 0;
    uint32_t sector_bytes = 512;
    bool     owns_mem = false;

    bool init(uint64_t num_sectors, uint32_t sec_bytes = 512) {
        release();
        if (num_sectors == 0 || sec_bytes < 512) return false;
        if (num_sectors > (~static_cast<size_t>(0)) / sec_bytes) return false;  // [S-07]
        size_t total = static_cast<size_t>(num_sectors) * sec_bytes;
        data = static_cast<uint8_t*>(kmalloc(total));
        if (!data) return false;
        memset(data, 0, total);
        sectors = num_sectors;
        sector_bytes = sec_bytes;
        owns_mem = true;
        return true;
    }

    void attach_external(uint8_t* buf, uint64_t num_sectors, uint32_t sec_bytes = 512) {
        release();
        data = buf;
        sectors = num_sectors;
        sector_bytes = sec_bytes;
        owns_mem = false;
    }

    void release() {
        if (owns_mem && data) kfree(data);
        data = nullptr;
        sectors = 0;
        owns_mem = false;
    }

    static bool rd_cb(void* ctx, uint64_t lba, uint32_t count, void* buf) {
        auto* d = static_cast<RamDisk*>(ctx);
        if (!d || !d->data || lba >= d->sectors || count > d->sectors - lba) return false;
        memcpy(buf, d->data + lba * d->sector_bytes, static_cast<size_t>(count) * d->sector_bytes);
        return true;
    }

    static bool wr_cb(void* ctx, uint64_t lba, uint32_t count, const void* buf) {
        auto* d = static_cast<RamDisk*>(ctx);
        if (!d || !d->data || lba >= d->sectors || count > d->sectors - lba) return false;
        memcpy(d->data + lba * d->sector_bytes, buf, static_cast<size_t>(count) * d->sector_bytes);
        return true;
    }

    static bool fl_cb(void*) { return true; }
};

class Manager {
public:
    static constexpr int MAX_DEVS = 16;

    void reset() {
        for (int i = 0; i < count_; ++i) devs_[i].cache.release();
        count_ = 0;
        boot_idx_ = -1;
    }

    int register_device(const char* name, const char* model, const char* serial,
                        BusType bus, uint32_t sector_bytes, uint64_t sector_count,
                        bool removable, bool read_only, bool irq_driven,
                        void* ctx, ReadFn rd, WriteFn wr, FlushFn fl) {
        if (count_ >= MAX_DEVS || !name || !rd || sector_count == 0) return -1;
        // Evita duplicata por nome
        for (int i = 0; i < count_; ++i) {
            if (kstd::streq(devs_[i].name, name)) {
                devs_[i].cache.release();
                setup_slot(devs_[i], name, model, serial, bus, sector_bytes, sector_count,
                           removable, read_only, irq_driven, ctx, rd, wr, fl);
                return i;
            }
        }
        int idx = count_++;
        setup_slot(devs_[idx], name, model, serial, bus, sector_bytes, sector_count,
                   removable, read_only, irq_driven, ctx, rd, wr, fl);
        return idx;
    }

    int count() const { return count_; }
    void flush_all() {
        for (int i = 0; i < count_; ++i) {
            if (devs_[i].active && !devs_[i].read_only) devs_[i].flush();
        }
    }
    Device* get(int idx) { return (idx >= 0 && idx < count_) ? &devs_[idx] : nullptr; }
    const Device* get(int idx) const { return (idx >= 0 && idx < count_) ? &devs_[idx] : nullptr; }

    Device* find_by_name(const char* name) {
        if (!name) return nullptr;
        for (int i = 0; i < count_; ++i)
            if (devs_[i].active && kstd::streq(devs_[i].name, name)) return &devs_[i];
        return nullptr;
    }

    void set_boot_device(int idx) { boot_idx_ = (idx >= 0 && idx < count_) ? idx : -1; }
    Device* boot_device() { return get(boot_idx_); }

    // Lista discos elegiveis para instalacao (NVMe ou SATA nao removiveis, ou qualquer disco >= 64 MiB).
    int list_install_targets(int* out_indices, int max_out) const {
        int n = 0;
        for (int i = 0; i < count_ && n < max_out; ++i) {
            if (!devs_[i].active || devs_[i].read_only) continue;
            if (i == boot_idx_) continue;                         // nunca o disco/pendrive de onde o sistema iniciou
            if (devs_[i].total_bytes() < (36ULL << 20)) continue; // minimo 36 MiB (ESP FAT32 >= 65525 clusters)
            out_indices[n++] = i;
        }
        return n;
    }

private:
    static void setup_slot(Device& d, const char* name, const char* model, const char* serial,
                           BusType bus, uint32_t sector_bytes, uint64_t sector_count,
                           bool removable, bool read_only, bool irq_driven,
                           void* ctx, ReadFn rd, WriteFn wr, FlushFn fl) {
        d = Device{};
        kstd::strcpy_safe(d.name, name, sizeof(d.name));
        kstd::strcpy_safe(d.model, model ? model : "Disco Generico", sizeof(d.model));
        kstd::strcpy_safe(d.serial, serial ? serial : "", sizeof(d.serial));
        d.bus = bus;
        d.sector_bytes = sector_bytes ? sector_bytes : 512;
        d.sector_count = sector_count;
        d.removable = removable;
        d.read_only = read_only;
        d.irq_driven = irq_driven;
        d.active = true;
        d.ctx = ctx;
        d.rd = rd;
        d.wr = wr;
        d.fl = fl;
        d.cache.init(ctx, rd, wr, fl, d.sector_bytes);
    }

    Device devs_[MAX_DEVS]{};
    int    count_ = 0;
    int    boot_idx_ = -1;
};

inline Manager& manager() {
    static Manager m;
    return m;
}

} // namespace block

