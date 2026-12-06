#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Deteccao automatica de chipsets Wi-Fi (PCI/USB).
//
// NAO duplica a base de chips: reusa `wdb::CHIPS` / `wdb::lookup` /
// `wdb::classify_pci` / `wdb::classify_usb` de arch/wireless_db.hpp (v2.0 —
// superset da v1.13: inclui ISDB-T). Este header acrescenta o ESTADO do
// dispositivo e a exigencia de firmware verificada por SHA-256
// (net/fw_verify.hpp). O GiraOS nao embute firmware proprietario.
//
// Fluxo esperado no kernel (ver INTEGRACAO.md):
//   1. boot/driver_mgr chama wifidet::scan_usb() / scan_pci() com os
//      dispositivos enumerados (PCI via pci::Device, USB via BootInfo.usb_fw);
//   2. para cada dispositivo DETECTED com firmware exigido, o driver chama
//      check_firmware() com o hash fixado do manifesto do sistema;
//   3. so com firmware OK o estado vira READY e a associacao pode comecar —
//      associacao WPA2-PSK/CCMP e feita por `wpa2::Handshake` (v2.0,
//      net/wpa2.hpp; 4-Way Handshake + CCMP ja implementados la). Este header
//      NAO reimplementa WPA2, scan de redes 802.11 nem o datapath.
//
// O que este header NAO faz (declarado como NAO TESTADO em hardware fisico):
//   * nao existe driver de radio 802.11 aqui (iwlwifi/rtw88/mt76/ath10k e
//     codigo de referencia Linux, nao portado); sem ele, nenhum chip real
//     transmite. O backend simulado (FakeAdapter) existe so para os testes
//     do host e para a Central de Conectividade mostrar estado.

#include "../include/types.hpp"
#include "../arch/wireless_db.hpp"
#include "fw_verify.hpp"

namespace wifidet {

enum class State : uint8_t {
    ABSENT = 0,         // nenhum dispositivo Wi-Fi encontrado
    DETECTED,           // chip identificado, firmware ainda nao verificado
    FIRMWARE_MISSING,   // firmware exigido nao existe em /disco/firmware/
    FIRMWARE_CORRUPT,   // firmware existe mas o SHA-256 difere do fixado
    FIRMWARE_UNPINNED,  // nao ha hash fixado: recusado por politica (nunca usa)
    READY,              // identificado (+ firmware OK quando exigido): pode associar
    NO_RADIO,           // firmware OK, mas sem driver de radio 802.11 (modulo drivers)
    UNSUPPORTED         // classe conhecida mas sem entrada na tabela e sem driver
};

inline const char* state_name(State s) {
    switch (s) {
        case State::DETECTED:          return "detectado (firmware pendente)";
        case State::FIRMWARE_MISSING:  return "firmware ausente";
        case State::FIRMWARE_CORRUPT:  return "firmware corrompido";
        case State::FIRMWARE_UNPINNED: return "firmware sem hash fixado (recusado)";
        case State::READY:             return "pronto";
        case State::NO_RADIO:          return "pronto (sem driver de radio)";
        case State::UNSUPPORTED:       return "sem suporte";
        default:                       return "ausente";
    }
}

struct Device {
    bool     present = false;
    bool     usb = false;               // false = PCI, true = USB
    uint16_t vid = 0, pid = 0;
    uint8_t  bus = 0, dev = 0, fn = 0;  // PCI: endereco; USB: 0
    char     name[64] = "";
    char     driver[32] = "";           // driver de referencia (Linux), informativo
    char     firmware[96] = "";         // arquivo exigido em /disco/firmware/ ("" = nenhum)
    char     standard[48] = "";         // ex.: "802.11ax 2,4/5/6 GHz, 2x2"
    State    state = State::ABSENT;
    bool     needs_firmware = false;
    bool     has_pinned_sha = false;    // true quando o manifesto fixou o SHA-256
    uint8_t  pinned_sha256[32] = {};    // hash fixado do firmware (quando houver)
    // [FUSAO-M1] Metade Wi-Fi de um combo (modulo drivers): ponteiro para a
    // entrada wdb (nao copiar) + flag combo (kind == WIFI_BT_COMBO).
    bool     combo = false;
    const wdb::Chip* chip = nullptr;
    // [FUSAO-M1] Resultado da ultima verificacao de firmware, no vocabulario
    // do manifesto (fwverify::Reason), para a Central/Shell.
    fwverify::Reason fw_reason = fwverify::Reason::MISSING;
    uint32_t fw_size_bytes = 0;
};

// Preenche `out` a partir de uma entrada da tabela wdb (ou do fallback generico).
inline void from_chip(Device& out, bool usb, uint16_t vid, uint16_t pid,
                      uint8_t bus, uint8_t dev, uint8_t fn, const wdb::Chip* chip) {
    out.present = true;
    out.usb = usb; out.vid = vid; out.pid = pid;
    out.bus = bus; out.dev = dev; out.fn = fn;
    // [FUSAO-M1] from_chip() reescreve TUDO: sem este reset, reutilizar um
    // Device ja preenchido (ex.: scan generico apos AX200) deixava chip/
    // combo/fw_reason velhos — bug encontrado pelo harness integrate-m1.
    out.chip = nullptr;
    out.combo = false;
    out.fw_reason = fwverify::Reason::MISSING;
    out.fw_size_bytes = 0;
    if (chip) {
        kstd::strcpy_safe(out.name, chip->name, sizeof(out.name));
        kstd::strcpy_safe(out.driver, chip->driver, sizeof(out.driver));
        kstd::strcpy_safe(out.firmware, chip->firmware, sizeof(out.firmware));
        kstd::strcpy_safe(out.standard, chip->standard, sizeof(out.standard));
        out.needs_firmware = chip->firmware && chip->firmware[0] != 0;
        out.state = State::DETECTED;
        out.chip = chip;
        out.combo = (chip->kind == wdb::Kind::WIFI_BT_COMBO);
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
// Devolve true quando e Wi-Fi (tabela ou classe 02/80).
inline bool scan_pci_one(uint16_t vid, uint16_t did, uint8_t cls, uint8_t sub,
                         uint8_t bus, uint8_t dev, uint8_t fn, Device& out) {
    const wdb::Chip* chip = nullptr;
    wdb::Kind k = wdb::classify_pci(cls, sub, vid, did, &chip);
    if (!wdb::is_wifi(k)) return false;
    from_chip(out, false, vid, did, bus, dev, fn, chip);
    return true;
}

// Verifica o firmware exigido pelo dispositivo e atualiza o estado.
//   * sem firmware exigido: vira READY direto;
//   * com firmware: so vira READY com fwverify::Status::OK;
//   * qualquer outro resultado recusa o dispositivo (nunca "meio pronto").
// `buf` e um scratch para o blob (firmwares Wi-Fi tipicos tem < 2 MiB; o
// chamador dimensiona; TOO_BIG recusa em vez de truncar).
inline fwverify::Status check_firmware(Device& dev, const fwverify::Reader* reader,
                                       fwverify::Sha256Fn sha256,
                                       uint8_t* buf, size_t buf_cap) {
    // Sem dispositivo presente ou sem driver conhecido, nao ha o que verificar:
    // recusa por politica e nao toca no estado.
    if (!dev.present) return fwverify::Status::MISSING;
    if (dev.state == State::UNSUPPORTED) return fwverify::Status::UNPINNED;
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

// ------------------------------------------------------- backend simulado
// FakeAdapter: reproduz o ciclo de vida DETECTED -> READY e uma varredura de
// redes deterministica, SEM hardware. As redes sao fixas e marcadas como
// simuladas; nunca se afirma que uma rede real foi vista.
struct FakeNetwork {
    char     ssid[32];
    int8_t   rssi_dbm;      // negativo; ex.: -42
    bool     wpa2;          // true = WPA2-PSK (wpa2::Handshake), false = aberta
    uint8_t  channel;
};

struct FakeAdapter {
    Device dev{};
    bool   associated = false;
    char   assoc_ssid[32] = "";

    void attach_intel_ax210_for_test() {
        // Intel Wi-Fi 6E AX210 (PCI 8086:2725) — entrada real da tabela wdb.
        const wdb::Chip* c = wdb::lookup(false, 0x8086, 0x2725);
        from_chip(dev, false, 0x8086, 0x2725, 0, 3, 0, c);
    }
    void attach_generic_usb_for_test() {
        from_chip(dev, true, 0x1234, 0x5678, 0, 0, 0, nullptr);
    }
    // Varredura simulada: sempre as mesmas 3 redes, na mesma ordem.
    static int scan_networks(FakeNetwork* out, int cap) {
        static const FakeNetwork kNets[3] = {
            {"GiraOS-Teste",  -42, true,  6},
            {"GiraOS-Teste-5G", -58, true, 36},
            {"Rede-Aberta-Simulada", -71, false, 11},
        };
        if (!out || cap <= 0) return 0;
        int n = cap < 3 ? cap : 3;
        for (int i = 0; i < n; ++i) out[i] = kNets[i];
        return n;
    }
    // Associacao simulada: so aceita quando READY e a rede existe na lista.
    bool associate_for_test(const char* ssid) {
        if (dev.state != State::READY || !ssid) return false;
        FakeNetwork nets[3];
        int n = scan_networks(nets, 3);
        for (int i = 0; i < n; ++i) {
            if (kstd::streq(nets[i].ssid, ssid)) {
                associated = true;
                kstd::strcpy_safe(assoc_ssid, ssid, sizeof(assoc_ssid));
                return true;
            }
        }
        return false;
    }
    void disassociate() { associated = false; assoc_ssid[0] = 0; }
};


// ---- Extensao do modulo drivers (fundido em integrate-m1) -------------
// Um dispositivo USB por VID/PID (tabela wdb). false quando desconhecido
// ou quando nao e Wi-Fi. (A varredura por registros BootInfo continua
// sendo scan_usb(); esta e a forma por VID/PID usada pelo inventario.)
inline bool scan_usb_one(uint16_t vid, uint16_t pid, Device& out) {
    const wdb::Chip* c = wdb::lookup(true, vid, pid);
    if (!c || !wdb::is_wifi(c->kind)) { out = Device{}; return false; }
    from_chip(out, true, vid, pid, 0, 0, 0, c);
    return true;
}

// Varre uma lista de dispositivos PCI (vid/pid/cls/sub) e devolve quantos
// Wi-Fi foram encontrados (no maximo cap). A lista vem do hw::Inventory.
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

// Sem driver de radio 802.11, um dispositivo READY nao associa: o estado
// honesto e NO_RADIO (nunca "pronto" sem radio). Nao regride NO_RADIO.
inline State check_radio(Device& d, bool has_radio_driver) {
    if (d.state == State::READY && !has_radio_driver) d.state = State::NO_RADIO;
    return d.state;
}

} // namespace wifidet
