#pragma once
// Driver USB Mass Storage Class (Bulk-Only Transport / BBB + SCSI SBC-3) — v1.8.
// Permite ler e gravar pendrives USB diretamente no Modo Nativo sobre xHCI
// (sem Boot Services do UEFI) e registra o pendrive no block::Manager.
#include "../include/types.hpp"
#include "../kernel/block.hpp"

namespace usb_msc {

constexpr uint32_t CBW_SIGNATURE = 0x43425355u; // "USBC"
constexpr uint32_t CSW_SIGNATURE = 0x53425355u; // "USBS"

constexpr uint8_t CBW_FLAG_OUT = 0x00;
constexpr uint8_t CBW_FLAG_IN  = 0x80;

// Comandos SCSI SBC-3 / SPC-4
enum : uint8_t {
    SCSI_TEST_UNIT_READY = 0x00,
    SCSI_REQUEST_SENSE   = 0x03,
    SCSI_INQUIRY         = 0x12,
    SCSI_READ_CAPACITY10 = 0x25,
    SCSI_READ10          = 0x28,
    SCSI_WRITE10         = 0x2A,
    SCSI_SYNC_CACHE10    = 0x35,
};

struct __attribute__((packed)) Cbw {
    uint32_t signature;
    uint32_t tag;
    uint32_t data_transfer_len;
    uint8_t  flags;
    uint8_t  lun;
    uint8_t  cb_len;
    uint8_t  cb[16];
};
static_assert(sizeof(Cbw) == 31, "USB MSC CBW deve ter 31 bytes");

struct __attribute__((packed)) Csw {
    uint32_t signature;
    uint32_t tag;
    uint32_t data_residue;
    uint8_t  status;   // 0 = Passed, 1 = Failed, 2 = Phase Error
};
static_assert(sizeof(Csw) == 13, "USB MSC CSW deve ter 13 bytes");

// Transporte Bulk abstrato (implementado pelo xHCI nativo ou por mock em testes).
struct BulkTransport {
    void* ctx = nullptr;
    bool (*bulk_out)(void* ctx, const void* data, uint32_t len, uint32_t* xferred) = nullptr;
    bool (*bulk_in)(void* ctx, void* data, uint32_t len, uint32_t* xferred) = nullptr;
    bool (*reset_recovery)(void* ctx) = nullptr;
};

inline uint32_t rd_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |  static_cast<uint32_t>(p[3]);
}
inline void wr_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}
inline void wr_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

class Drive {
public:
    bool init(const BulkTransport& tp, uint8_t lun = 0) {
        tp_ = tp;
        lun_ = lun;
        tag_ = 1;
        ready_ = false;
        if (!tp_.bulk_out || !tp_.bulk_in) return false;

        // 1. INQUIRY (36 bytes)
        uint8_t inq[36]{};
        uint8_t cdb_inq[6] = {SCSI_INQUIRY, 0, 0, 0, 36, 0};
        if (!scsi_cmd(cdb_inq, 6, inq, sizeof(inq), false)) return false;
        // Extrai vendor (8..15) + product (16..31)
        size_t k = 0;
        for (int i = 8; i < 32 && k + 1 < sizeof(model_); ++i) {
            // fabricante com 8 letras (sem espaco final): separa do produto
            if (i == 16 && k && model_[k - 1] != ' ' && k + 1 < sizeof(model_)) model_[k++] = ' ';
            char c = (inq[i] >= 32 && inq[i] < 127) ? static_cast<char>(inq[i]) : ' ';
            if (c == ' ' && (k == 0 || model_[k - 1] == ' ')) continue;
            model_[k++] = c;
        }
        while (k && model_[k - 1] == ' ') --k;
        model_[k] = '\0';
        if (!model_[0]) kstd::strcpy_safe(model_, "Pendrive USB", sizeof(model_));

        // 2. TEST UNIT READY (ate 3 tentativas; dispositivos reais podem reportar Unit Attention no 1o comando)
        uint8_t cdb_tur[6] = {SCSI_TEST_UNIT_READY, 0, 0, 0, 0, 0};
        for (int tries = 0; tries < 3; ++tries) {
            if (scsi_cmd(cdb_tur, 6, nullptr, 0, false)) break;
            uint8_t sense[18]{};
            uint8_t cdb_rs[6] = {SCSI_REQUEST_SENSE, 0, 0, 0, 18, 0};
            scsi_cmd(cdb_rs, 6, sense, sizeof(sense), false);
        }

        // 3. READ CAPACITY(10)
        uint8_t cap[8]{};
        uint8_t cdb_cap[10] = {SCSI_READ_CAPACITY10, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        if (!scsi_cmd(cdb_cap, 10, cap, sizeof(cap), false)) return false;
        uint32_t last_lba = rd_be32(cap);
        uint32_t blk_len  = rd_be32(cap + 4);
        if (blk_len == 0 || (blk_len & (blk_len - 1)) != 0 || blk_len > 4096) return false;
        sectors_ = static_cast<uint64_t>(last_lba) + 1ULL;
        sector_bytes_ = blk_len;
        ready_ = true;
        return true;
    }

    bool ready() const { return ready_; }
    uint64_t sectors() const { return sectors_; }
    uint32_t sector_bytes() const { return sector_bytes_; }
    const char* model() const { return model_; }

    bool read_blocks(uint64_t lba, uint32_t count, void* buf) {
        if (!ready_ || !buf || count == 0 || lba + count > sectors_ || lba > 0xFFFFFFFFULL) return false;
        auto* out = static_cast<uint8_t*>(buf);
        while (count > 0) {
            uint16_t chunk = count > 64 ? 64 : static_cast<uint16_t>(count);
            uint8_t cdb[10]{};
            cdb[0] = SCSI_READ10;
            wr_be32(cdb + 2, static_cast<uint32_t>(lba));
            wr_be16(cdb + 7, chunk);
            if (!scsi_cmd(cdb, 10, out, static_cast<uint32_t>(chunk) * sector_bytes_, false)) return false;
            lba += chunk;
            out += static_cast<size_t>(chunk) * sector_bytes_;
            count -= chunk;
        }
        return true;
    }

    bool write_blocks(uint64_t lba, uint32_t count, const void* buf) {
        if (!ready_ || !buf || count == 0 || lba + count > sectors_ || lba > 0xFFFFFFFFULL) return false;
        auto* in = static_cast<const uint8_t*>(buf);
        while (count > 0) {
            uint16_t chunk = count > 64 ? 64 : static_cast<uint16_t>(count);
            uint8_t cdb[10]{};
            cdb[0] = SCSI_WRITE10;
            wr_be32(cdb + 2, static_cast<uint32_t>(lba));
            wr_be16(cdb + 7, chunk);
            if (!scsi_cmd(cdb, 10, const_cast<uint8_t*>(in), static_cast<uint32_t>(chunk) * sector_bytes_, true))
                return false;
            lba += chunk;
            in += static_cast<size_t>(chunk) * sector_bytes_;
            count -= chunk;
        }
        return true;
    }

    bool flush() {
        if (!ready_) return false;
        uint8_t cdb[10]{};
        cdb[0] = SCSI_SYNC_CACHE10;
        scsi_cmd(cdb, 10, nullptr, 0, false); // best-effort (alguns pendrives nao implementam SYNC_CACHE)
        return true;
    }

    int register_in_block_manager(const char* name = "usb0") {
        if (!ready_) return -1;
        return block::manager().register_device(
            name, model_, "USB-BBB", block::BusType::USB_MSC,
            sector_bytes_, sectors_, true, false, false,
            this, blk_rd, blk_wr, blk_fl);
    }

    static bool blk_rd(void* ctx, uint64_t lba, uint32_t count, void* buf) {
        return static_cast<Drive*>(ctx)->read_blocks(lba, count, buf);
    }
    static bool blk_wr(void* ctx, uint64_t lba, uint32_t count, const void* buf) {
        return static_cast<Drive*>(ctx)->write_blocks(lba, count, buf);
    }
    static bool blk_fl(void* ctx) {
        return static_cast<Drive*>(ctx)->flush();
    }

private:
    bool scsi_cmd(const uint8_t* cdb, uint8_t cdb_len, void* data, uint32_t data_len, bool is_out) {
        Cbw cbw{};
        cbw.signature = CBW_SIGNATURE;
        cbw.tag = tag_++;
        cbw.data_transfer_len = data_len;
        cbw.flags = is_out ? CBW_FLAG_OUT : CBW_FLAG_IN;
        cbw.lun = lun_;
        cbw.cb_len = cdb_len;
        memcpy(cbw.cb, cdb, cdb_len);

        uint32_t xf = 0;
        if (!tp_.bulk_out(tp_.ctx, &cbw, sizeof(cbw), &xf) || xf != sizeof(cbw)) {
            if (tp_.reset_recovery) tp_.reset_recovery(tp_.ctx);
            return false;
        }
        if (data_len > 0 && data) {
            bool ok = is_out ? tp_.bulk_out(tp_.ctx, data, data_len, &xf)
                             : tp_.bulk_in(tp_.ctx, data, data_len, &xf);
            if (!ok) {
                if (tp_.reset_recovery) tp_.reset_recovery(tp_.ctx);
                return false;
            }
        }
        Csw csw{};
        xf = 0;
        if (!tp_.bulk_in(tp_.ctx, &csw, sizeof(csw), &xf) || xf != sizeof(csw)) {
            if (tp_.reset_recovery) tp_.reset_recovery(tp_.ctx);
            return false;
        }
        if (csw.signature != CSW_SIGNATURE || csw.tag != cbw.tag) {
            if (tp_.reset_recovery) tp_.reset_recovery(tp_.ctx);
            return false;
        }
        if (csw.status == 2 && tp_.reset_recovery) tp_.reset_recovery(tp_.ctx);
        return csw.status == 0;
    }

    BulkTransport tp_{};
    uint8_t       lun_ = 0;
    uint32_t      tag_ = 1;
    bool          ready_ = false;
    uint64_t      sectors_ = 0;
    uint32_t      sector_bytes_ = 512;
    char          model_[48] = "";
};

} // namespace usb_msc

