#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Deteccao automatica de controladores Bluetooth (USB/PCI).
//
// Reusa `wdb::CHIPS` / `wdb::lookup` / `wdb::classify_usb` / `wdb::classify_pci`
// de arch/wireless_db.hpp (v2.0) — inclusive a metade Bluetooth dos combos
// Wi-Fi+BT (Intel AX200/AX210, Realtek RTL8822, MediaTek MT7921). Este header
// acrescenta o ESTADO do controlador e a exigencia de firmware verificada por
// SHA-256 (net/fw_verify.hpp). O GiraOS nao embute firmware proprietario.
//
// Fluxo esperado no kernel (ver INTEGRACAO.md):
//   1. boot/driver_mgr chama btdet::scan_usb() / scan_pci_one() com os
//      dispositivos enumerados (USB via BootInfo.usb_fw; PCI via pci::Device);
//   2. para cada controlador DETECTED com firmware exigido, check_firmware()
//      com o hash fixado do manifesto; so com OK o estado vira READY;
//   3. com READY, o transporte HCI e `bt::HciController` (v2.0,
//      arch/bt_hci.hpp — ja implementado la, NAO duplicado aqui):
//        cmd_reset() -> cmd_read_local_version() -> cmd_read_bd_addr()
//        -> cmd_write_scan_enable(0x03) -> cmd_inquiry(duracao, max_resp)
//      e os eventos chegam por feed_event() (Inquiry Result / RSSI / EIR).
//      A2DP/SBC usa o parser SBC do mesmo header; perfis HFP/A2DP-Sink e
//      pareamento (SSP) NAO existem nesta entrega (ver INTEGRACAO.md §6).
//
// NAO TESTADO em hardware fisico: nenhum controlador BT real foi ligado com
// este codigo. O backend simulado (FakeController) existe so para os testes
// do host e para a Central de Conectividade mostrar estado.

#include "../include/types.hpp"
#include "../arch/wireless_db.hpp"
#include "fw_verify.hpp"

namespace btdet {

enum class State : uint8_t {
    ABSENT = 0,
    DETECTED,
    FIRMWARE_MISSING,
    FIRMWARE_CORRUPT,
    FIRMWARE_UNPINNED,  // sem hash fixado: recusado por politica
    READY,              // identificado (+ firmware OK): HCI pode iniciar
    NO_TRANSPORT,       // firmware OK, mas sem transporte HCI ligado (modulo drivers)
    UNSUPPORTED
};

inline const char* state_name(State s) {
    switch (s) {
        case State::DETECTED:          return "detectado (firmware pendente)";
        case State::FIRMWARE_MISSING:  return "firmware ausente";
        case State::FIRMWARE_CORRUPT:  return "firmware corrompido";
        case State::FIRMWARE_UNPINNED: return "firmware sem hash fixado (recusado)";
        case State::READY:             return "pronto";
        case State::NO_TRANSPORT:      return "pronto (sem transporte HCI)";
        case State::UNSUPPORTED:       return "sem suporte";
        default:                       return "ausente";
    }
}

struct Controller {
    bool     present = false;
    bool     usb = false;
    uint16_t vid = 0, pid = 0;
    char     name[64] = "";
    char     driver[32] = "";
    char     firmware[96] = "";
    char     standard[48] = "";         // ex.: "Bluetooth 5.3"
    State    state = State::ABSENT;
    bool     needs_firmware = false;
    bool     has_pinned_sha = false;
    uint8_t  pinned_sha256[32] = {};
    // [FUSAO-M1] Metade BT de um combo (modulo drivers): ponteiro para a
    // entrada wdb (nao copiar) + flag combo (kind == WIFI_BT_COMBO).
    bool     combo = false;
    const wdb::Chip* chip = nullptr;
    // [FUSAO-M1] Resultado da ultima verificacao de firmware, no vocabulario
    // do manifesto (fwverify::Reason), para a Central/Shell.
    fwverify::Reason fw_reason = fwverify::Reason::MISSING;
    uint32_t fw_size_bytes = 0;
    // Preenchidos pelo HCI depois de READY (bt::HciController::feed_event).
    uint8_t  hci_version = 0;           // 9 = 5.0, 10 = 5.1, 11 = 5.2, 12 = 5.3
    uint16_t manufacturer = 0;
    uint8_t  bd_addr[6] = {};
    bool     has_addr = false;
};

// Nome da versao HCI (espelha bt::hci_version_name, sem incluir bt_hci.hpp aqui
// para manter este header livre de dependencias alem de types/wdb/fw_verify).
inline const char* hci_version_name(uint8_t ver) {
    switch (ver) {
        case 6:  return "4.0";
        case 7:  return "4.1";
        case 8:  return "4.2";
        case 9:  return "5.0";
        case 10: return "5.1";
        case 11: return "5.2";
        case 12: return "5.3";
        case 13: return "5.4";
        default: return "legado";
    }
}

inline void from_chip(Controller& out, bool usb, uint16_t vid, uint16_t pid,
                      const wdb::Chip* chip) {
    out.present = true;
    out.usb = usb; out.vid = vid; out.pid = pid;
    // [FUSAO-M1] from_chip() reescreve TUDO: sem este reset, reutilizar um
    // Controller ja preenchido deixava chip/combo/fw_reason velhos — bug
    // encontrado pelo harness integrate-m1 (mesmo caso do Wi-Fi).
    // [WIFI-BT 2026-12-08] O reset inclui o hash fixado: sem ele, um
    // Controller reutilizado manteria `has_pinned_sha` de outro chip e
    // `check_firmware()` aceitaria um hash que nao e deste controlador.
    out.chip = nullptr;
    out.combo = false;
    out.fw_reason = fwverify::Reason::MISSING;
    out.fw_size_bytes = 0;
    out.has_pinned_sha = false;
    for (int i = 0; i < 32; ++i) out.pinned_sha256[i] = 0;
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
        // Generico por classe (USB E0/01/01 = HCI, ou PCI 0D/11): existe um
        // controlador, mas sem entrada na tabela — nao se inventa nome nem
        // versao; o HCI dira a versao real com Read_Local_Version.
        kstd::strcpy_safe(out.name, usb ? "Controlador Bluetooth USB generico (HCI)"
                                        : "Controlador Bluetooth PCI generico (HCI)",
                          sizeof(out.name));
        kstd::strcpy_safe(out.driver, "btusb generico (sem firmware conhecido)", sizeof(out.driver));
        out.needs_firmware = false;
        out.state = State::UNSUPPORTED;
    }
}

// Varre registros USB (BootInfo.usb_fw). Devolve quantos controladores BT
// foram encontrados (<= cap). Inclui a metade BT dos combos Wi-Fi+BT.
inline int scan_usb(const UsbDevRecord* recs, int n, Controller* out, int cap) {
    if (!recs || !out || cap <= 0) return 0;
    int found = 0;
    for (int i = 0; i < n && found < cap; ++i) {
        const wdb::Chip* chip = nullptr;
        wdb::Kind k = wdb::classify_usb(recs[i], &chip);
        if (!wdb::is_bt(k)) continue;
        from_chip(out[found], true, recs[i].vid, recs[i].pid, chip);
        ++found;
    }
    return found;
}

// Um dispositivo PCI. Devolve true quando e Bluetooth (tabela ou classe 0D/11).
inline bool scan_pci_one(uint16_t vid, uint16_t did, uint8_t cls, uint8_t sub,
                         Controller& out) {
    const wdb::Chip* chip = nullptr;
    wdb::Kind k = wdb::classify_pci(cls, sub, vid, did, &chip);
    if (!wdb::is_bt(k)) return false;
    from_chip(out, false, vid, did, chip);
    return true;
}

// Verifica o firmware exigido e atualiza o estado (mesma politica do Wi-Fi:
// so READY com SHA-256 OK; sem firmware exigido, READY direto).
//
// [WIFI-BT 2026-12-08] Hash fixado do AR3012 (C1 P1-6): NAO EXISTE nenhum
// SHA-256 fixado do firmware AR3012 nesta arvore — `arch/wireless_db.hpp`
// nao tem entrada para o AR3012 (0CF3:E005/3004/311D) e `wdb::Chip` nao
// tem campo de hash; o manifesto de firmware (`docs/MANIFESTO-FIRMWARE.md`)
// so traz vetores de exemplo (NIST), nunca o hash real do blob do
// fabricante. Por isso `has_pinned_sha` nunca e ligado por `from_chip()`
// e `check_firmware()` devolve UNPINNED para um controlador que exige
// firmware — e o radio NAO deve subir nesse caso. Para ligar o AR3012
// de verdade: (1) obter o blob oficial do fabricante com a origem
// registrada; (2) fixar o SHA-256 real no manifesto
// (`/disco/firmware/manifest.txt`, procedimento em
// docs/MANIFESTO-FIRMWARE.md §3); (3) o boot ler o manifesto e passar
// o hash para `load_firmware_verified()` (net/bt_ar3012_stack.hpp).
// NUNCA inventar um hash nem carregar o blob sem verificar: o caminho
// nao-verificado (`init_with_firmware`) foi REMOVIDO da pilha.
inline fwverify::Status check_firmware(Controller& ctl, const fwverify::Reader* reader,
                                       fwverify::Sha256Fn sha256,
                                       uint8_t* buf, size_t buf_cap) {
    if (!ctl.present) return fwverify::Status::MISSING;
    if (ctl.state == State::UNSUPPORTED) return fwverify::Status::UNPINNED;
    if (!ctl.needs_firmware) {
        ctl.state = State::READY;
        ctl.fw_reason = fwverify::Reason::OK;
        ctl.fw_size_bytes = 0;
        return fwverify::Status::OK;
    }
    const uint8_t* pinned = ctl.has_pinned_sha ? ctl.pinned_sha256 : nullptr;
    char tried[160];
    size_t got = 0;
    fwverify::Status st = fwverify::verify(ctl.firmware, pinned, reader, sha256,
                                           buf, buf_cap, &got, tried, sizeof(tried));
    ctl.fw_reason = fwverify::reason_for_status(st);
    ctl.fw_size_bytes = static_cast<uint32_t>(got);
    switch (st) {
        case fwverify::Status::OK:            ctl.state = State::READY; break;
        case fwverify::Status::MISSING:       ctl.state = State::FIRMWARE_MISSING; break;
        case fwverify::Status::HASH_MISMATCH: ctl.state = State::FIRMWARE_CORRUPT; break;
        case fwverify::Status::UNPINNED:      ctl.state = State::FIRMWARE_UNPINNED; break;
        default:                              ctl.state = State::FIRMWARE_CORRUPT; break;
    }
    return st;
}

// Formata BD_ADDR no formato habitual "AA:BB:CC:DD:EE:FF" (MSB primeiro).
inline void format_bdaddr(const uint8_t a[6], char out[18]) {
    static const char hx[] = "0123456789ABCDEF";
    int p = 0;
    for (int i = 5; i >= 0; --i) {
        out[p++] = hx[a[i] >> 4];
        out[p++] = hx[a[i] & 0x0F];
        if (i > 0) out[p++] = ':';
    }
    out[p] = 0;
}

// ------------------------------------------------------- backend simulado
struct FakePeer {
    uint8_t addr[6];
    char    name[48];
    int8_t  rssi_dbm;
    uint32_t cod;   // Class of Device
};

struct FakeController {
    Controller ctl{};
    bool       inquiry_done = false;

    void attach_intel_ax210_bt_for_test() {
        // Intel AX210 Bluetooth 5.3 (USB 8087:0032) — entrada real da tabela wdb.
        const wdb::Chip* c = wdb::lookup(true, 0x8087, 0x0032);
        from_chip(ctl, true, 0x8087, 0x0032, c);
        ctl.hci_version = 12;            // 5.3, como diz a tabela
        ctl.manufacturer = 2;            // Intel
        const uint8_t a[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB};
        for (int i = 0; i < 6; ++i) ctl.bd_addr[i] = a[i];
        ctl.has_addr = true;
    }
    void attach_generic_hci_for_test() {
        from_chip(ctl, true, 0x1234, 0x5678, nullptr);
    }
    // Inquiry simulada: sempre os mesmos 2 pares, na mesma ordem.
    static int inquiry(FakePeer* out, int cap) {
        static const FakePeer kPeers[2] = {
            {{0x10, 0x20, 0x30, 0x40, 0x50, 0x60}, "Fone Simulado", -55, 0x240404},
            {{0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}, "Teclado Simulado", -67, 0x050C80},
        };
        if (!out || cap <= 0) return 0;
        int n = cap < 2 ? cap : 2;
        for (int i = 0; i < n; ++i) out[i] = kPeers[i];
        return n;
    }
};


// ---- Extensao do modulo drivers (fundido em integrate-m1) -------------
// Um controlador USB por VID/PID + classes (dispositivo e interface).
// Tabela wdb primeiro; sem entrada, vale a classe HCI USB (E0/01/01) como
// controlador generico. false quando nem tabela nem classe HCI.
inline bool scan_usb_one(uint16_t vid, uint16_t pid,
                         uint8_t dev_class, uint8_t dev_sub, uint8_t dev_proto,
                         uint8_t if_class, uint8_t if_sub, uint8_t if_proto,
                         Controller& out) {
    const wdb::Chip* c = wdb::lookup(true, vid, pid);
    if (c && wdb::is_bt(c->kind)) { from_chip(out, true, vid, pid, c); return true; }
    bool hci_class = (dev_class == 0xE0 && dev_sub == 0x01 && dev_proto == 0x01) ||
                     (if_class == 0xE0 && if_sub == 0x01 && if_proto == 0x01);
    if (hci_class) { from_chip(out, true, vid, pid, nullptr); return true; }
    out = Controller{};
    return false;
}

// Sem transporte HCI ligado, um controlador READY nao escaneia nem pareia:
// o estado honesto e NO_TRANSPORT (nunca "pronto" sem transporte).
inline State check_transport(Controller& c, bool has_transport) {
    if (c.state == State::READY && !has_transport) c.state = State::NO_TRANSPORT;
    return c.state;
}

} // namespace btdet
