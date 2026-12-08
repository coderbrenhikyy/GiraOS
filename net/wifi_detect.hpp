#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v4.4 — Deteccao automatica de chipsets Wi-Fi (PCI/USB).
//
// NAO duplica a base de chips: reusa `wdb::CHIPS` / `wdb::lookup` /
// `wdb::classify_pci` / `wdb::classify_usb` de arch/wireless_db.hpp e acrescenta
// reconhecimento explicito do alvo Dell Inspiron 15 5558 (Qualcomm QCA9565,
// PCI 168C:0036).
//
// Estado (2026-12-08, frente Wi-Fi/Bluetooth): o radio 802.11/WPA2 do
// QCA9565 ESTA implementado em net/wifi_qca95xx_pcie.hpp (varredura,
// associacao, handshake WPA2-PSK, CCMP, DHCP) — por isso o QCA9565
// nasce READY aqui. Quando o driver nao esta ligado, check_radio()
// rebaixa READY para NO_RADIO (ver testes em drivers_extra_tests.hpp).
// O datapath DMA PCIe (aneis TX/RX) segue pendente de documentacao —
// ver o cabecalho de wifi_qca95xx_pcie.hpp. Nada testado em hardware
// fisico ou QEMU.

#include "../include/types.hpp"
#include "../arch/wireless_db.hpp"
#include "fw_verify.hpp"

namespace wifidet {

inline constexpr uint16_t PCI_VID_QUALCOMM_QCA = 0x168Cu;
inline constexpr uint16_t PCI_DID_QCA9565      = 0x0036u;

enum class State : uint8_t {
    ABSENT = 0,         // nenhum dispositivo Wi-Fi encontrado
    DETECTED,           // chip identificado, firmware ainda nao verificado
    FIRMWARE_MISSING,   // firmware exigido nao existe em /disco/firmware/
    FIRMWARE_CORRUPT,   // firmware existe mas o SHA-256 difere do fixado
    FIRMWARE_UNPINNED,  // nao ha hash fixado: recusado por politica (nunca usa)
    READY,              // identificado (+ firmware OK quando exigido): pode associar
    NO_RADIO,           // hardware detectado, mas Wi-Fi WPA2 completo ainda inativo
    UNSUPPORTED         // classe conhecida mas sem entrada na tabela e sem driver
};

inline const char* state_name(State s) {
    switch (s) {
        case State::DETECTED:          return "detectado (firmware pendente)";
        case State::FIRMWARE_MISSING:  return "firmware ausente";
        case State::FIRMWARE_CORRUPT:  return "firmware corrompido";
        case State::FIRMWARE_UNPINNED: return "firmware sem hash fixado (recusado)";
        case State::READY:             return "pronto";
        case State::NO_RADIO:          return "detectado (Wi-Fi WPA2 ainda inativo; use cabo Ethernet ou USB)";
        case State::UNSUPPORTED:       return "sem suporte";
        default:                       return "ausente";
    }
}

inline const char* connectivity_guidance(State s) {
    if (s == State::NO_RADIO || s == State::UNSUPPORTED || s == State::ABSENT) {
        return "Wi-Fi WPA2 completo ainda nao esta ativo nesta versao. Use cabo Ethernet ou celular via USB Tethering.";
    }
    return "";
}

struct Device {
    bool     present = false;
    bool     usb = false;               // false = PCI, true = USB
    uint16_t vid = 0, pid = 0;
    uint8_t  bus = 0, dev = 0, fn = 0;  // PCI: endereco; USB: 0
    char     name[64] = "";
    char     driver[32] = "";           // driver informativo
    char     firmware[96] = "";         // arquivo exigido em /disco/firmware/ ("" = nenhum)
    char     standard[48] = "";         // ex.: "802.11b/g/n 2,4 GHz, 1x1"
    State    state = State::ABSENT;
    bool     needs_firmware = false;
    bool     has_pinned_sha = false;    // true quando o manifesto fixou o SHA-256
    uint8_t  pinned_sha256[32] = {};    // hash fixado do firmware (quando houver)
    bool     combo = false;
    const wdb::Chip* chip = nullptr;
    fwverify::Reason fw_reason = fwverify::Reason::MISSING;
    uint32_t fw_size_bytes = 0;
};

// Preenche `out` a partir de uma entrada da tabela wdb (ou do fallback generico).
inline void from_chip(Device& out, bool usb, uint16_t vid, uint16_t pid,
                      uint8_t bus, uint8_t dev, uint8_t fn, const wdb::Chip* chip) {
    out.present = true;
    out.usb = usb; out.vid = vid; out.pid = pid;
    out.bus = bus; out.dev = dev; out.fn = fn;
    out.chip = nullptr;
    out.combo = false;
    out.fw_reason = fwverify::Reason::MISSING;
    out.fw_size_bytes = 0;
    out.firmware[0] = 0;
    out.standard[0] = 0;
    if (chip) {
        kstd::strcpy_safe(out.name, chip->name, sizeof(out.name));
        kstd::strcpy_safe(out.driver, chip->driver, sizeof(out.driver));
        kstd::strcpy_safe(out.firmware, chip->firmware, sizeof(out.firmware));
        kstd::strcpy_safe(out.standard, chip->standard, sizeof(out.standard));
        out.needs_firmware = chip->firmware && chip->firmware[0] != 0;
        out.state = State::DETECTED;
        out.chip = chip;
        out.combo = (chip->kind == wdb::Kind::WIFI_BT_COMBO);
    } else if (!usb && vid == PCI_VID_QUALCOMM_QCA && pid == PCI_DID_QCA9565) {
        // Qualcomm QCA9565 (Dell Inspiron 15 5558, PCI 168C:0036):
        // detectada explicitamente. O driver de radio existe em
        // net/wifi_qca95xx_pcie.hpp, por isso nasce READY; quando o
        // driver nao esta ligado, check_radio() rebaixa para NO_RADIO.
        kstd::strcpy_safe(out.name, "Qualcomm QCA9565 802.11b/g/n", sizeof(out.name));
        kstd::strcpy_safe(out.driver, "giraos-qca95xx", sizeof(out.driver));
        kstd::strcpy_safe(out.standard, "802.11b/g/n 2,4 GHz, 1x1", sizeof(out.standard));
        out.needs_firmware = false;
        out.combo = true; // Combo Wi-Fi + Bluetooth AR3012
        out.state = State::READY;
        out.fw_reason = fwverify::Reason::OK;
    } else {
        // Generico por classe: o hardware existe, mas nao ha chip conhecido nem
        // driver de referencia — nunca se inventa um nome de chip.
        kstd::strcpy_safe(out.name, usb ? "Adaptador Wi-Fi USB generico" : "Adaptador Wi-Fi PCI generico",
                          sizeof(out.name));
        kstd::strcpy_safe(out.driver, "generico (sem driver)", sizeof(out.driver));
        out.needs_firmware = false;
        out.state = State::UNSUPPORTED;
    }
}

// Varre registros USB (BootInfo.usb_fw). Devolve quantos dispositivos Wi-Fi
// foram encontrados (<= cap). Dispositivos que nao sao Wi-Fi sao ignorados.
inline int scan_usb(const UsbDevRecord* recs, int n, Device* out, int cap) {
    if (!recs || !out || cap <= 0) return 0;
    int found = 0;
    for (int i = 0; i < n && found < cap; ++i) {
        const wdb::Chip* chip = nullptr;
        wdb::Kind k = wdb::classify_usb(recs[i], &chip);
        if (!wdb::is_wifi(k)) continue;
        from_chip(out[found], true, recs[i].vid, recs[i].pid, 0, 0, 0, chip);
        ++found;
    }
    return found;
}

// Um dispositivo PCI (o chamador enumera com pci::Device e chama para cada um).
// Devolve true quando e Wi-Fi (QCA9565 168C:0036, tabela wdb ou classe 02/80).
inline bool scan_pci_one(uint16_t vid, uint16_t did, uint8_t cls, uint8_t sub,
                         uint8_t bus, uint8_t dev, uint8_t fn, Device& out) {
    const wdb::Chip* chip = nullptr;
    wdb::Kind k = wdb::classify_pci(cls, sub, vid, did, &chip);
    if (!wdb::is_wifi(k)) {
        if (vid == PCI_VID_QUALCOMM_QCA && did == PCI_DID_QCA9565) {
            from_chip(out, false, vid, did, bus, dev, fn, nullptr);
            return true;
        }
        return false;
    }
    from_chip(out, false, vid, did, bus, dev, fn, chip);
    return true;
}

// Verifica o firmware exigido pelo dispositivo e atualiza o estado.
inline fwverify::Status check_firmware(Device& dev, const fwverify::Reader* reader,
                                       fwverify::Sha256Fn sha256,
                                       uint8_t* buf, size_t buf_cap) {
    if (!dev.present) return fwverify::Status::MISSING;
    if (dev.state == State::UNSUPPORTED) return fwverify::Status::UNPINNED;
    if (dev.state == State::NO_RADIO) {
        dev.fw_reason = fwverify::Reason::OK;
        return fwverify::Status::OK;
    }
    if (!dev.needs_firmware) {
        dev.state = State::READY;
        dev.fw_reason = fwverify::Reason::OK;
        dev.fw_size_bytes = 0;
        return fwverify::Status::OK;
    }
    const uint8_t* pinned = dev.has_pinned_sha ? dev.pinned_sha256 : nullptr;
    char tried[160];
    size_t got = 0;
    fwverify::Status st = fwverify::verify(dev.firmware, pinned, reader, sha256,
                                           buf, buf_cap, &got, tried, sizeof(tried));
    dev.fw_reason = fwverify::reason_for_status(st);
    dev.fw_size_bytes = static_cast<uint32_t>(got);
    switch (st) {
        case fwverify::Status::OK:            dev.state = State::READY; break;
        case fwverify::Status::MISSING:       dev.state = State::FIRMWARE_MISSING; break;
        case fwverify::Status::HASH_MISMATCH: dev.state = State::FIRMWARE_CORRUPT; break;
        case fwverify::Status::UNPINNED:      dev.state = State::FIRMWARE_UNPINNED; break;
        default:                              dev.state = State::FIRMWARE_CORRUPT; break;
    }
    return st;
}

// ------------------------------------------------------- backend de teste
// FakeAdapter: mantido apenas para testes legados de estado (nao retorna redes
// falsas em producao; scan_networks devolve 0 redes).
struct FakeNetwork {
    char     ssid[32];
    int8_t   rssi_dbm;
    bool     wpa2;
    uint8_t  channel;
};

struct FakeAdapter {
    Device dev{};
    bool   associated = false;
    char   assoc_ssid[32] = "";

    void attach_intel_ax210_for_test() {
        const wdb::Chip* c = wdb::lookup(false, 0x8086, 0x2725);
        from_chip(dev, false, 0x8086, 0x2725, 0, 3, 0, c);
    }
    void attach_generic_usb_for_test() {
        from_chip(dev, true, 0x1234, 0x5678, 0, 0, 0, nullptr);
    }
    // Politica v4.1: nunca retorna redes Wi-Fi falsas.
    static int scan_networks(FakeNetwork*, int) {
        return 0;
    }
    bool associate_for_test(const char*) {
        return false;
    }
    void disassociate() { associated = false; assoc_ssid[0] = 0; }
};

inline bool scan_usb_one(uint16_t vid, uint16_t pid, Device& out) {
    const wdb::Chip* c = wdb::lookup(true, vid, pid);
    if (!c || !wdb::is_wifi(c->kind)) { out = Device{}; return false; }
    from_chip(out, true, vid, pid, 0, 0, 0, c);
    return true;
}

inline constexpr int MAX_DEVICES = 8;
inline int scan_pci_list(const uint16_t* vids, const uint16_t* pids,
                         const uint8_t* clss, const uint8_t* subs, int n,
                         Device* out, int cap) {
    int found = 0;
    if (!vids || !pids || !clss || !subs || !out || cap <= 0) return 0;
    for (int i = 0; i < n && found < cap && found < MAX_DEVICES; ++i) {
        Device d{};
        if (scan_pci_one(vids[i], pids[i], clss[i], subs[i], 0, 0, 0, d)) out[found++] = d;
    }
    return found;
}

inline State check_radio(Device& d, bool has_radio_driver) {
    if (d.state == State::READY && !has_radio_driver) d.state = State::NO_RADIO;
    return d.state;
}

} // namespace wifidet
