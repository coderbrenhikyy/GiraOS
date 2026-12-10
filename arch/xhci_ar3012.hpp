#pragma once
// GiraOS Elite v4.7 — Ligacao do Bluetooth Atheros AR3012 ao xHCI + linux-firmware (ar3k/).
// 100% autoral e freestanding (-ffreestanding -nostdlib -Wall -Wextra -Werror).
//
// Fecha a pendencia do Dell Inspiron 15 5558 (Qualcomm Atheros AR3012 / QCA9565 combo):
//   1. Ponte xhci::Controller <-> btusb::XhciBtOps + controle de porta (descritor + reenumeracao).
//   2. Fonte de firmware linux-firmware (ar3k/AthrBT_0x<rom>.dfu e ar3k/ramps_0x<rom>_<clk>.dfu)
//      com verificacao obrigatoria por manifesto SHA-256 (net/fw_verify.hpp, politica C1 P1-6).
//   3. Adaptador xHCI -> ath3k::UsbOps (controle fabricante 0xC0/0x40 + bulk OUT EP 0x02).
//   4. Reenumeracao da porta apos REQ_SWITCH_PID (DFU -> HCI classe E0/01/01).
//   5. Adaptador xHCI -> btusb::BtUsbIo (EP0 HCI cmd 0x20, Interrupt IN eventos, Bulk IN/OUT ACL)
//      ligado a btusb::BtUsb e bthci::Transport.
//
// Limite honesto: testado em host contra simulador xHCI + AR3012 + manifesto SHA-256;
// audio SCO isocrono e validacao em silicio fisico no Dell Inspiron 5558 seguem pendentes.

#include "../include/types.hpp"
#include "pci_access.hpp"
#include "xhci.hpp"
#include "btusb.hpp"
#include "../net/ath3k_fw.hpp"
#include "../net/fw_verify.hpp"
#include "../net/bt_detect.hpp"
#include "../net/bt_hci_transport.hpp"

namespace xhci_ar3012 {

// ------------------------------------------------------------------ tabela VID/PID AR3012
struct Ar3012Id {
    uint16_t vid;
    uint16_t pid;
    bool     dell_5558;
};

// IDs conhecidos do AR3012 / WB335 (QCA9565+AR3012).
// No Dell Inspiron 15 5558 aparecem tipicamente 0CF3:3004, 0CF3:E005 ou 0CF3:311D.
inline constexpr Ar3012Id kAr3012Ids[] = {
    {0x0CF3u, 0x3004u, true},   // Atheros AR3012 padrao (DFU / Dell)
    {0x0CF3u, 0xE005u, true},   // Dell Wireless 1707 (QCA9565/AR3012)
    {0x0CF3u, 0xE006u, true},   // Dell Wireless 1707 variante
    {0x0CF3u, 0x311Du, true},   // Qualcomm Atheros QCA9565 / AR3012
    {0x0CF3u, 0x311Eu, false},  // AR3012 variante
    {0x0CF3u, 0x3121u, false},  // AR3012 variante
    {0x0CF3u, 0x0036u, false},  // AR3012 modo pos-patch / combo
    {0x0489u, 0xE057u, false},  // Foxconn / Dell AR3012
    {0x04CAu, 0x3006u, false},  // Lite-On AR3012
    {0x13D3u, 0x3362u, false},  // IMC Networks AR3012
    {0x13D3u, 0x3393u, false},  // IMC Networks AR3012
};

inline bool is_ar3012_id(uint16_t vid, uint16_t pid) {
    for (const auto& id : kAr3012Ids)
        if (id.vid == vid && id.pid == pid) return true;
    return false;
}

// Um AR3012 em modo bootloader/DFU expoe bcdDevice <= 0x0001 e/ou classe fabricante (0xFF)
// em vez de interface HCI padrao (0xE0/0x01/0x01).
inline bool needs_dfu_load(const xhci::Controller::UsbInfo& u) {
    if (!is_ar3012_id(u.vid, u.pid)) return false;
    if (u.bcd <= 0x0001u) return true;
    for (uint8_t i = 0; i < u.nif && i < 6; ++i) {
        if (u.ifc[i][0] == 0xE0u && u.ifc[i][1] == 0x01u && u.ifc[i][2] == 0x01u)
            return false;
    }
    return true;
}

inline uint8_t ep_addr_to_dci(uint8_t ep_addr) {
    uint8_t num = static_cast<uint8_t>(ep_addr & 0x0Fu);
    bool is_in  = (ep_addr & 0x80u) != 0;
    return static_cast<uint8_t>(num * 2u + (is_in ? 1u : 0u));
}

// ------------------------------------------------------------------ ponte xHCI -> XhciBtOps
inline btusb::XhciBtOps make_xhci_bt_ops(xhci::Controller* hc) {
    btusb::XhciBtOps ops{};
    if (!hc) return ops;
    ops.ctx = hc;
    ops.control = [](void* ctx, uint8_t slot, uint8_t rt, uint8_t req, uint16_t val,
                     uint16_t idx, uint16_t len, void* buf) -> bool {
        return static_cast<xhci::Controller*>(ctx)->control_transfer(slot, rt, req, val, idx, len, buf);
    };
    ops.config_endpoint = [](void* ctx, uint8_t slot, uint8_t dci, uint8_t ep_addr,
                             uint16_t mps, uint8_t type, uint8_t interval) -> bool {
        return static_cast<xhci::Controller*>(ctx)->config_endpoint(slot, dci, ep_addr, mps, type, interval);
    };
    ops.transfer_in = [](void* ctx, uint8_t slot, uint8_t dci, uint8_t* buf,
                         uint16_t len, uint16_t* got) -> bool {
        return static_cast<xhci::Controller*>(ctx)->transfer_in(slot, dci, buf, len, got, 25);
    };
    ops.transfer_out = [](void* ctx, uint8_t slot, uint8_t dci, const uint8_t* buf,
                          uint16_t len) -> bool {
        return static_cast<xhci::Controller*>(ctx)->transfer_out(slot, dci, buf, len);
    };
    return ops;
}

// Operacoes de porta e enumeracao (separadas para permitir teste completo em host sem MMIO).
struct PortControlOps {
    void* ctx = nullptr;
    bool (*read_config_desc)(void* ctx, uint8_t slot, uint8_t* out, uint16_t cap, uint16_t* got) = nullptr;
    bool (*reenumerate_port)(void* ctx, uint8_t port, uint8_t old_slot, uint32_t wait_ms,
                             uint8_t* new_slot_out) = nullptr;
    bool (*get_usb_info)(void* ctx, uint8_t slot, xhci::Controller::UsbInfo* out) = nullptr;
};

inline PortControlOps make_xhci_port_ops(xhci::Controller* hc) {
    PortControlOps ops{};
    if (!hc) return ops;
    ops.ctx = hc;
    ops.read_config_desc = [](void* ctx, uint8_t slot, uint8_t* out, uint16_t cap, uint16_t* got) -> bool {
        return static_cast<xhci::Controller*>(ctx)->read_config_descriptor(slot, out, cap, got);
    };
    ops.reenumerate_port = [](void* ctx, uint8_t port, uint8_t old_slot, uint32_t wait_ms,
                              uint8_t* new_slot_out) -> bool {
        return static_cast<xhci::Controller*>(ctx)->reenumerate_port(port, old_slot, wait_ms, new_slot_out);
    };
    ops.get_usb_info = [](void* ctx, uint8_t slot, xhci::Controller::UsbInfo* out) -> bool {
        if (!out) return false;
        const auto* u = static_cast<xhci::Controller*>(ctx)->find_usb_by_slot(slot);
        if (!u) return false;
        *out = *u;
        return true;
    };
    return ops;
}

// ------------------------------------------------------------------ linux-firmware (ar3k/) via manifesto SHA-256
// Le /disco/firmware/manifest.txt (fallback /firmware/manifest.txt), procura o nome pedido
// pelo carregador ath3k (ex.: "ar3k/AthrBT_0x01020201.dfu" ou "ar3k/ramps_0x01020201_40.dfu"),
// le o blob via fwverify::Reader e verifica SHA-256 + tamanho em tempo constante.
// Nunca entrega blob sem hash fixado no manifesto (politica C1 P1-6).
class LinuxFirmwareSource {
public:
    static constexpr size_t MAX_MANIFEST = 16384u;
    static constexpr size_t MAX_BLOB     = 128u * 1024u; // blobs AR3012 tem ~25..65 KiB

    enum class LookupStatus : uint8_t {
        NONE = 0,
        OK,
        NO_READER,
        MANIFEST_MISSING,
        ENTRY_UNPINNED,
        BLOB_MISSING,
        BLOB_TOO_BIG,
        HASH_MISMATCH,
        BAD_NAME,
    };

    static const char* status_name(LookupStatus s) {
        switch (s) {
            case LookupStatus::NONE:             return "nenhum";
            case LookupStatus::OK:               return "ok (SHA-256 conferido)";
            case LookupStatus::NO_READER:        return "sem leitor de arquivos ou SHA-256";
            case LookupStatus::MANIFEST_MISSING: return "manifest.txt ausente em /disco/firmware/ e /firmware/";
            case LookupStatus::ENTRY_UNPINNED:   return "firmware ar3k/ nao fixado em manifest.txt";
            case LookupStatus::BLOB_MISSING:     return "arquivo .dfu ausente em /disco/firmware/ e /firmware/";
            case LookupStatus::BLOB_TOO_BIG:     return "arquivo .dfu excede 128 KiB ou tamanho do manifesto";
            case LookupStatus::HASH_MISMATCH:    return "SHA-256 ou tamanho do .dfu difere do manifesto";
            case LookupStatus::BAD_NAME:         return "nome de firmware invalido";
        }
        return "?";
    }

    void bind(const fwverify::Reader* reader, fwverify::Sha256Fn sha256) {
        reader_ = reader;
        sha256_ = sha256;
        last_status_ = LookupStatus::NONE;
        last_name_[0] = 0;
        last_path_[0] = 0;
        blobs_verified_ = 0;
    }

    ath3k::FwSource as_ath3k_source() {
        ath3k::FwSource s{};
        s.ctx = this;
        s.get = &get_thunk;
        return s;
    }

    LookupStatus last_status() const { return last_status_; }
    const char* last_status_name() const { return status_name(last_status_); }
    const char* last_requested_name() const { return last_name_; }
    const char* last_tried_path() const { return last_path_; }
    uint32_t blobs_verified() const { return blobs_verified_; }

    const uint8_t* fetch_verified(const char* name, size_t* out_len) {
        if (out_len) *out_len = 0;
        if (!name || !*name) { last_status_ = LookupStatus::BAD_NAME; return nullptr; }
        kstd::strcpy_safe(last_name_, name, sizeof(last_name_));
        last_path_[0] = 0;
        if (!fwverify::valid_name(name)) { last_status_ = LookupStatus::BAD_NAME; return nullptr; }
        if (!reader_ || !reader_->read || !sha256_) { last_status_ = LookupStatus::NO_READER; return nullptr; }

        // 1. Ler manifest.txt (tenta /disco/firmware/manifest.txt, depois /firmware/manifest.txt).
        size_t mlen = 0;
        bool mfound = false;
        static constexpr const char* kManifestPaths[2] = {
            "/disco/firmware/manifest.txt",
            "/firmware/manifest.txt",
        };
        for (int i = 0; i < 2 && !mfound; ++i) {
            size_t got = 0;
            if (reader_->read(reader_->ctx, kManifestPaths[i], manifest_buf_, MAX_MANIFEST - 1, &got) && got > 0) {
                mlen = got;
                manifest_buf_[mlen] = 0;
                mfound = true;
            }
        }
        if (!mfound) {
            last_status_ = LookupStatus::MANIFEST_MISSING;
            return nullptr;
        }

        // 2. Procurar entrada exata no manifesto.
        fwverify::Pinned pinned{};
        if (!find_in_manifest(reinterpret_cast<const char*>(manifest_buf_), mlen, name, pinned)) {
            last_status_ = LookupStatus::ENTRY_UNPINNED;
            return nullptr;
        }
        if (pinned.max_bytes == 0 || pinned.max_bytes > MAX_BLOB) {
            last_status_ = LookupStatus::BLOB_TOO_BIG;
            return nullptr;
        }

        // 3. Ler e verificar SHA-256 + tamanho exato (nunca truncar).
        size_t got = 0;
        fwverify::Status st = fwverify::verify(name, pinned.sha256, reader_, sha256_,
                                               blob_buf_, pinned.max_bytes, &got,
                                               last_path_, sizeof(last_path_));
        if (st != fwverify::Status::OK) {
            switch (st) {
                case fwverify::Status::MISSING:
                case fwverify::Status::EMPTY:         last_status_ = LookupStatus::BLOB_MISSING; break;
                case fwverify::Status::TOO_BIG:       last_status_ = LookupStatus::BLOB_TOO_BIG; break;
                case fwverify::Status::HASH_MISMATCH: last_status_ = LookupStatus::HASH_MISMATCH; break;
                default:                              last_status_ = LookupStatus::BAD_NAME; break;
            }
            return nullptr;
        }
        if (got != pinned.max_bytes) {
            last_status_ = LookupStatus::HASH_MISMATCH;
            return nullptr;
        }
        last_status_ = LookupStatus::OK;
        ++blobs_verified_;
        if (out_len) *out_len = got;
        return blob_buf_;
    }

private:
    static bool find_in_manifest(const char* text, size_t len, const char* want_name, fwverify::Pinned& out) {
        size_t pos = 0;
        char line[256];
        while (pos < len) {
            size_t l = 0;
            while (pos < len && text[pos] != '\n' && text[pos] != '\r') {
                if (l + 1 < sizeof(line)) line[l++] = text[pos];
                ++pos;
            }
            while (pos < len && (text[pos] == '\n' || text[pos] == '\r')) ++pos;
            line[l] = 0;
            if (l == 0) continue;
            fwverify::Pinned cand{};
            if (fwverify::parse_manifest_line(line, cand) && kstd::streq(cand.name, want_name)) {
                out = cand;
                return true;
            }
        }
        return false;
    }

    static const uint8_t* get_thunk(void* ctx, const char* name, size_t* len) {
        return static_cast<LinuxFirmwareSource*>(ctx)->fetch_verified(name, len);
    }

    const fwverify::Reader* reader_ = nullptr;
    fwverify::Sha256Fn sha256_ = nullptr;
    LookupStatus last_status_ = LookupStatus::NONE;
    char last_name_[64]{};
    char last_path_[160]{};
    uint32_t blobs_verified_ = 0;
    uint8_t manifest_buf_[MAX_MANIFEST]{};
    uint8_t blob_buf_[MAX_BLOB]{};
};

// ------------------------------------------------------------------ adaptador xHCI -> ath3k::UsbOps
class XhciAth3kTransport {
public:
    static constexpr uint8_t AR3012_DFU_BULK_OUT_EP  = 0x02u;
    static constexpr uint8_t AR3012_DFU_BULK_OUT_DCI = 4u; // EP2 OUT -> 2*2 + 0 = 4

    bool bind(const btusb::XhciBtOps& ops, uint8_t slot, uint16_t bulk_mps = 64u) {
        ops_ = ops;
        slot_ = slot;
        if (!ops_.control || !ops_.config_endpoint || !ops_.transfer_out || slot_ == 0) return false;
        return ops_.config_endpoint(ops_.ctx, slot_, AR3012_DFU_BULK_OUT_DCI,
                                    AR3012_DFU_BULK_OUT_EP, bulk_mps ? bulk_mps : 64u, 2u, 0u);
    }

    ath3k::UsbOps usb_ops() {
        ath3k::UsbOps u{};
        u.ctx = this;
        u.control_in  = &ctrl_in_thunk;
        u.control_out = &ctrl_out_thunk;
        u.bulk_out    = &bulk_out_thunk;
        return u;
    }

private:
    static bool ctrl_in_thunk(void* ctx, uint8_t req, uint16_t val, uint16_t idx, uint8_t* buf, uint16_t len) {
        auto* s = static_cast<XhciAth3kTransport*>(ctx);
        return s->ops_.control(s->ops_.ctx, s->slot_, 0xC0u, req, val, idx, len, buf);
    }
    static bool ctrl_out_thunk(void* ctx, uint8_t req, uint16_t val, uint16_t idx, const uint8_t* buf, uint16_t len) {
        auto* s = static_cast<XhciAth3kTransport*>(ctx);
        return s->ops_.control(s->ops_.ctx, s->slot_, 0x40u, req, val, idx, len, const_cast<uint8_t*>(buf));
    }
    static bool bulk_out_thunk(void* ctx, const uint8_t* buf, uint16_t len) {
        auto* s = static_cast<XhciAth3kTransport*>(ctx);
        return s->ops_.transfer_out(s->ops_.ctx, s->slot_, AR3012_DFU_BULK_OUT_DCI, buf, len);
    }

    btusb::XhciBtOps ops_{};
    uint8_t slot_ = 0;
};

// ------------------------------------------------------------------ adaptador xHCI -> btusb::BtUsbIo
class XhciBtUsbAdapter {
public:
    bool bind(const btusb::XhciBtOps& ops, uint8_t slot, const btusb::EndpointSet& eps) {
        ops_ = ops;
        slot_ = slot;
        eps_ = eps;
        configured_ = false;
        if (!ops_.control || !ops_.config_endpoint || !ops_.transfer_in || !ops_.transfer_out) return false;
        if (!eps_.found || slot_ == 0) return false;

        dci_evt_in_  = ep_addr_to_dci(eps_.evt_in.addr);
        dci_acl_in_  = ep_addr_to_dci(eps_.acl_in.addr);
        dci_acl_out_ = ep_addr_to_dci(eps_.acl_out.addr);

        if (!ops_.config_endpoint(ops_.ctx, slot_, dci_evt_in_, eps_.evt_in.addr,
                                  eps_.evt_in.mps, 3u, eps_.evt_in.interval)) return false;
        if (!ops_.config_endpoint(ops_.ctx, slot_, dci_acl_in_, eps_.acl_in.addr,
                                  eps_.acl_in.mps, 2u, 0u)) return false;
        if (!ops_.config_endpoint(ops_.ctx, slot_, dci_acl_out_, eps_.acl_out.addr,
                                  eps_.acl_out.mps, 2u, 0u)) return false;
        configured_ = true;
        return true;
    }

    bool configured() const { return configured_; }
    uint8_t iface() const { return eps_.iface; }
    uint8_t slot() const { return slot_; }

    btusb::BtUsbIo io() {
        btusb::BtUsbIo u{};
        u.ctx = this;
        u.control_out  = &control_out_thunk;
        u.interrupt_in = &interrupt_in_thunk;
        u.bulk_out     = &bulk_out_thunk;
        u.bulk_in      = &bulk_in_thunk;
        return u;
    }

private:
    // Bluetooth Core Spec Vol 4 Part B §2.2: comandos HCI via EP0 Class Request
    // bmRequestType = 0x20 (Host-to-Device | Class | Interface), bRequest = 0x00, wValue = 0, wIndex = iface.
    static bool control_out_thunk(void* ctx, uint8_t iface, const uint8_t* pkt, size_t len) {
        auto* s = static_cast<XhciBtUsbAdapter*>(ctx);
        if (!s->configured_ || !pkt || len == 0 || len > 258u) return false;
        return s->ops_.control(s->ops_.ctx, s->slot_, 0x20u, 0x00u, 0x0000u, iface,
                               static_cast<uint16_t>(len), const_cast<uint8_t*>(pkt));
    }
    static bool interrupt_in_thunk(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        auto* s = static_cast<XhciBtUsbAdapter*>(ctx);
        if (out_len) *out_len = 0;
        if (!s->configured_ || !buf || cap == 0) return false;
        uint16_t req = cap > 260u ? 260u : static_cast<uint16_t>(cap);
        uint16_t got = 0;
        if (!s->ops_.transfer_in(s->ops_.ctx, s->slot_, s->dci_evt_in_, buf, req, &got) || got == 0)
            return false;
        if (out_len) *out_len = got;
        return true;
    }
    static bool bulk_out_thunk(void* ctx, const uint8_t* pkt, size_t len) {
        auto* s = static_cast<XhciBtUsbAdapter*>(ctx);
        if (!s->configured_ || !pkt || len == 0 || len > 1028u) return false;
        return s->ops_.transfer_out(s->ops_.ctx, s->slot_, s->dci_acl_out_, pkt, static_cast<uint16_t>(len));
    }
    static bool bulk_in_thunk(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        auto* s = static_cast<XhciBtUsbAdapter*>(ctx);
        if (out_len) *out_len = 0;
        if (!s->configured_ || !buf || cap == 0) return false;
        uint16_t req = cap > 1028u ? 1028u : static_cast<uint16_t>(cap);
        uint16_t got = 0;
        if (!s->ops_.transfer_in(s->ops_.ctx, s->slot_, s->dci_acl_in_, buf, req, &got) || got == 0)
            return false;
        if (out_len) *out_len = got;
        return true;
    }

    btusb::XhciBtOps ops_{};
    uint8_t slot_ = 0;
    btusb::EndpointSet eps_{};
    uint8_t dci_evt_in_ = 0, dci_acl_in_ = 0, dci_acl_out_ = 0;
    bool configured_ = false;
};

// ------------------------------------------------------------------ orquestrador completo AR3012
enum class BringupStatus : uint8_t {
    OK = 0,
    NOT_FOUND,
    DFU_ENDPOINT_FAILED,
    FIRMWARE_FAILED,
    REENUM_FAILED,
    CONFIG_DESC_FAILED,
    HCI_EP_FAILED,
    HCI_START_FAILED,
};

inline const char* bringup_status_name(BringupStatus s) {
    switch (s) {
        case BringupStatus::OK:                  return "AR3012 pronto em modo HCI";
        case BringupStatus::NOT_FOUND:           return "AR3012 nao encontrado no barramento xHCI";
        case BringupStatus::DFU_ENDPOINT_FAILED: return "falha ao configurar EP bulk OUT 0x02 (DFU)";
        case BringupStatus::FIRMWARE_FAILED:     return "falha no carregamento de firmware ar3k/";
        case BringupStatus::REENUM_FAILED:       return "falha ao reenumerar porta USB apos troca de PID";
        case BringupStatus::CONFIG_DESC_FAILED:  return "descritor de configuracao HCI invalido";
        case BringupStatus::HCI_EP_FAILED:       return "falha ao configurar endpoints HCI no xHCI";
        case BringupStatus::HCI_START_FAILED:    return "falha ao iniciar transporte HCI (Reset)";
    }
    return "?";
}

struct BringupReport {
    BringupStatus  status = BringupStatus::NOT_FOUND;
    ath3k::Err     ath3k_err = ath3k::Err::OK;
    ath3k::Version version{};
    bool           dfu_performed = false;
    uint16_t       vid = 0, pid = 0;
    uint8_t        port = 0, hci_slot = 0;
    btusb::EndpointSet endpoints{};
};

class Ar3012Bringup {
public:
    // Executa o bring-up completo de um AR3012 ja enumerado no xHCI:
    //   1. Se o dispositivo estiver em modo DFU, carrega AthrBT + ramps do linux-firmware
    //      (verificado por SHA-256 em manifest.txt) e reenumera a porta apos REQ_SWITCH_PID.
    //   2. Le o descritor de configuracao HCI, configura Interrupt IN + Bulk IN/OUT no xHCI.
    //   3. Liga XhciBtUsbAdapter -> btusb::BtUsb -> bthci::Transport::start().
    BringupReport run(const xhci::Controller::UsbInfo& initial_dev,
                      const btusb::XhciBtOps& xhci_ops,
                      const PortControlOps& port_ops,
                      LinuxFirmwareSource& fw_src,
                      btdet::Controller& det,
                      btusb::BtUsb& bt_usb,
                      bthci::Transport& hci_transport) {
        BringupReport rep{};
        if (!is_ar3012_id(initial_dev.vid, initial_dev.pid) || initial_dev.slot == 0) {
            rep.status = BringupStatus::NOT_FOUND;
            return rep;
        }
        rep.vid = initial_dev.vid;
        rep.pid = initial_dev.pid;
        rep.port = initial_dev.port;
        uint8_t cur_slot = initial_dev.slot;
        xhci::Controller::UsbInfo cur_info = initial_dev;

        if (needs_dfu_load(cur_info)) {
            uint16_t mps = (cur_info.speed >= 3) ? 512u : 64u;
            if (!dfu_xport_.bind(xhci_ops, cur_slot, mps)) {
                rep.status = BringupStatus::DFU_ENDPOINT_FAILED;
                return rep;
            }
            ath3k::UsbOps uops = dfu_xport_.usb_ops();
            ath3k::FwSource fsrc = fw_src.as_ath3k_source();
            rep.ath3k_err = ath3k::bring_up(uops, fsrc, &rep.version);
            if (rep.ath3k_err != ath3k::Err::OK) {
                rep.status = BringupStatus::FIRMWARE_FAILED;
                return rep;
            }
            rep.dfu_performed = true;

            uint8_t new_slot = 0;
            if (!port_ops.reenumerate_port ||
                !port_ops.reenumerate_port(port_ops.ctx, cur_info.port, cur_slot, 1500u, &new_slot) ||
                new_slot == 0) {
                rep.status = BringupStatus::REENUM_FAILED;
                return rep;
            }
            cur_slot = new_slot;
            if (port_ops.get_usb_info) {
                port_ops.get_usb_info(port_ops.ctx, cur_slot, &cur_info);
                rep.vid = cur_info.vid;
                rep.pid = cur_info.pid;
            }
        }

        // Ler descritor de configuracao do dispositivo em modo HCI.
        uint8_t cfg[512]{};
        uint16_t cfg_len = 0;
        if (!port_ops.read_config_desc ||
            !port_ops.read_config_desc(port_ops.ctx, cur_slot, cfg, sizeof(cfg), &cfg_len) ||
            cfg_len < 9) {
            rep.status = BringupStatus::CONFIG_DESC_FAILED;
            return rep;
        }
        btusb::EndpointSet eps{};
        if (!btusb::parse_config_descriptor_dev_class(cfg, cfg_len,
                                                      cur_info.cls, cur_info.sub, cur_info.proto, eps)) {
            rep.status = BringupStatus::CONFIG_DESC_FAILED;
            return rep;
        }
        if (!usb_adapter_.bind(xhci_ops, cur_slot, eps)) {
            rep.status = BringupStatus::HCI_EP_FAILED;
            return rep;
        }

        rep.hci_slot = cur_slot;
        rep.endpoints = eps;

        // Atualiza registro de deteccao e liga btusb -> bthci::Transport.
        det.present = true;
        det.vid = rep.vid;
        det.pid = rep.pid;
        det.state = btdet::State::READY;
        kstd::strcpy_safe(det.name, "Qualcomm Atheros AR3012 Bluetooth 4.0", sizeof(det.name));
        kstd::strcpy_safe(det.driver, "xhci-ath3k-btusb", sizeof(det.driver));

        bt_io_ = usb_adapter_.io();
        bt_usb.bind(&bt_io_, eps.iface);
        hci_io_ = bt_usb.hci_io();
        hci_transport.bind(&det, &hci_io_);
        if (!hci_transport.start()) {
            rep.status = BringupStatus::HCI_START_FAILED;
            return rep;
        }
        rep.status = BringupStatus::OK;
        return rep;
    }

    XhciBtUsbAdapter& adapter() { return usb_adapter_; }

private:
    XhciAth3kTransport dfu_xport_{};
    XhciBtUsbAdapter   usb_adapter_{};
    btusb::BtUsbIo     bt_io_{};
    bthci::UsbHciIo    hci_io_{};
};

// Auxiliar de conveniencia para o boot nativo: varre o barramento xhci::Bus procurando o AR3012.
inline bool find_ar3012_on_bus(xhci::Bus& bus, xhci::Controller** out_hc, xhci::Controller::UsbInfo* out_dev) {
    for (int i = 0; i < bus.n; ++i) {
        xhci::Controller& hc = bus.c[i];
        for (int k = 0; k < hc.n_usb_info; ++k) {
            if (is_ar3012_id(hc.usb_info[k].vid, hc.usb_info[k].pid)) {
                if (out_hc) *out_hc = &hc;
                if (out_dev) *out_dev = hc.usb_info[k];
                return true;
            }
        }
    }
    return false;
}

} // namespace xhci_ar3012
