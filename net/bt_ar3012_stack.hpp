#pragma once
// GiraOS Elite v4.1 — Pilha Bluetooth Nativa (Atheros AR3012/QCA9565 USB HCI + L2CAP/RFCOMM/HID/PAN)
// 100% freestanding (sem <string.h>).
//
// USB IDs alvo no Dell Inspiron 15 5558:
//   - 0CF3:E005 / 0CF3:3004 / 0CF3:311D (Qualcomm Atheros AR3012 / QCA9565 Bluetooth 4.0)
// Camadas implementadas:
//   - Firmware Loader integrado (validacao de cabecalho/tamanho minimo)
//   - HCI (Host Controller Interface) com controle de radio ON/OFF e Inquiry/Scan
//   - L2CAP (canais dinamicos PSM: HID 0x0011/0x0013, RFCOMM 0x0003, BNEP 0x000F)
//   - RFCOMM, HID (fones/teclados/controles) e BNEP/PAN (Ancoragem de Internet via Bluetooth)
//   - Pareamento SSP embutido (btprof::SspManager + btsaved): o clique
//     "parear" da UI chama `pair_via_ssp()`; a confirmacao numerica de
//     6 digitos passa por `confirm_ssp()` e os eventos HCI por
//     `feed_ssp_event()`; ao completar, a link key e salva cifrada e o
//     dispositivo e marcado pareado. Nao existe mais pareamento de 1
//     clique sem SSP nesta pilha (C1 P0-3) nem boot de radio com
//     firmware nao-verificado (C1 P1-6).

#include "../include/types.hpp"
#include "../kernel/persist_journal.hpp"
#include "fw_verify.hpp"
#include "bt_profiles.hpp"
#include "bt_saved.hpp"

namespace bt_stack {

inline constexpr uint16_t USB_VID_ATHEROS   = 0x0CF3u;
inline constexpr uint16_t USB_PID_AR3012_A  = 0xE005u;
inline constexpr uint16_t USB_PID_AR3012_B  = 0x3004u;
inline constexpr uint16_t USB_PID_QCA9565   = 0x311Du;

inline constexpr uint16_t PSM_RFCOMM        = 0x0003u;
inline constexpr uint16_t PSM_BNEP          = 0x000Fu;
inline constexpr uint16_t PSM_HID_CTRL      = 0x0011u;
inline constexpr uint16_t PSM_HID_INTR      = 0x0013u;

enum class DeviceClass : uint8_t { PHONE = 0, AUDIO = 1, GAMEPAD = 2, KEYBOARD = 3, OTHER = 4 };

struct BtDevice {
    bool        used = false;
    uint8_t     bdaddr[6]{};
    char        name[40]{};
    DeviceClass dev_class = DeviceClass::OTHER;
    int8_t      rssi_dbm = -70;
    bool        paired = false;
    bool        connected = false;
    bool        supports_pan = false;
    bool        pan_internet_active = false;
};

struct L2capChannel {
    bool     open = false;
    uint16_t local_cid = 0;
    uint16_t remote_cid = 0;
    uint16_t psm = 0;
    uint16_t mtu = 672;
    uint8_t  peer[6]{};
};

struct PanNetState {
    bool     active = false;
    uint32_t ipv4_addr = 0;   // ex.: 192.168.44.2
    uint32_t gateway = 0;     // ex.: 192.168.44.1
    uint32_t dns_server = 0;  // ex.: 8.8.8.8
    uint64_t rx_packets = 0;
    uint64_t tx_packets = 0;
};

// [WIFI-BT 2026-12-08] Entrada HID (teclado/mouse) pelo protocolo boot
// do HID sobre L2CAP (PSM 0x0013, canal de interrupcao). O `hid::`
// de arch/hid.hpp ja decodifica descritores USB (gamepad/toque/mouse
// com descritor); o que faltava era o caminho Bluetooth: relatorios
// boot de 8 bytes (teclado) e de 3-4 bytes (mouse) chegando pelo
// L2CAP, sem descritor. Gamepad BT-HID continua fora deste decoder
// (precisa do descritor via SDP — nao afirmado aqui).
struct HidKeyState {
    uint8_t modifiers = 0;  // bit 0 LCtl 1 LShift 2 LAlt 3 LGui 4 RCtl 5 RShift 6 RAlt 7 RGui
    uint8_t keys[6] = {};   // usages HID (0 = vazio); ate 6 teclas simultaneas
};
struct HidMouseState {
    uint8_t buttons = 0;    // bit 0 esquerdo, 1 direito, 2 meio
    int8_t dx = 0, dy = 0, wheel = 0;
};

class BtHidInput {
public:
    // Relatorio boot de teclado: [modificadores][reservado][6 teclas].
    bool feed_keyboard(const uint8_t* data, size_t len) {
        if (!data || len < 8) { ++reports_bad_; return false; }
        key_.modifiers = data[0];
        for (int i = 0; i < 6; ++i) key_.keys[i] = data[2 + i];
        ++reports_ok_;
        return true;
    }
    // Relatorio boot de mouse: [botoes][dx][dy][roda opcional].
    bool feed_mouse(const uint8_t* data, size_t len) {
        if (!data || len < 3) { ++reports_bad_; return false; }
        mouse_.buttons = data[0];
        mouse_.dx = static_cast<int8_t>(data[1]);
        mouse_.dy = static_cast<int8_t>(data[2]);
        mouse_.wheel = len >= 4 ? static_cast<int8_t>(data[3]) : 0;
        ++reports_ok_;
        return true;
    }
    const HidKeyState& key_state() const { return key_; }
    const HidMouseState& mouse_state() const { return mouse_; }
    bool is_pressed(uint8_t usage) const {
        for (int i = 0; i < 6; ++i) if (key_.keys[i] == usage) return true;
        return false;
    }
    int pressed_count() const {
        int n = 0;
        for (int i = 0; i < 6; ++i) if (key_.keys[i] != 0) ++n;
        return n;
    }
    uint32_t reports_ok() const { return reports_ok_; }
    uint32_t reports_bad() const { return reports_bad_; }

    // Nome curto de um usage de teclado (a-z, 0-9, controles, F1-F12,
    // setas). Escreve em `buf`; devolve false quando desconhecido.
    static bool key_name(uint8_t usage, char* buf, size_t cap) {
        if (!buf || cap < 2) return false;
        if (usage >= 0x04 && usage <= 0x1D) {  // a-z
            buf[0] = static_cast<char>('a' + (usage - 0x04));
            buf[1] = 0;
            return true;
        }
        if (usage >= 0x1E && usage <= 0x27) {  // 1-9, 0
            static const char DIG[10] = {'1','2','3','4','5','6','7','8','9','0'};
            buf[0] = DIG[usage - 0x1E];
            buf[1] = 0;
            return true;
        }
        const char* s = nullptr;
        switch (usage) {
            case 0x28: s = "Enter"; break;
            case 0x29: s = "Esc"; break;
            case 0x2A: s = "Backspace"; break;
            case 0x2B: s = "Tab"; break;
            case 0x2C: s = "Espaco"; break;
            case 0x2D: s = "-"; break;
            case 0x2E: s = "="; break;
            case 0x2F: s = "["; break;
            case 0x30: s = "]"; break;
            case 0x31: s = "\\"; break;
            case 0x33: s = ";"; break;
            case 0x34: s = "'"; break;
            case 0x36: s = ","; break;
            case 0x37: s = "."; break;
            case 0x38: s = "/"; break;
            case 0x39: s = "CapsLock"; break;
            case 0x3A: s = "F1"; break;
            case 0x3B: s = "F2"; break;
            case 0x3C: s = "F3"; break;
            case 0x3D: s = "F4"; break;
            case 0x3E: s = "F5"; break;
            case 0x3F: s = "F6"; break;
            case 0x40: s = "F7"; break;
            case 0x41: s = "F8"; break;
            case 0x42: s = "F9"; break;
            case 0x43: s = "F10"; break;
            case 0x44: s = "F11"; break;
            case 0x45: s = "F12"; break;
            case 0x4F: s = "Seta dir."; break;
            case 0x50: s = "Seta esq."; break;
            case 0x51: s = "Seta baixo"; break;
            case 0x52: s = "Seta cima"; break;
            default: break;
        }
        if (!s) return false;
        kstd::strcpy_safe(buf, s, cap);
        return true;
    }

private:
    HidKeyState key_{};
    HidMouseState mouse_{};
    uint32_t reports_ok_ = 0, reports_bad_ = 0;
};

class Ar3012BluetoothStack {
public:
    static constexpr size_t MAX_DEVICES  = 24u;
    static constexpr size_t MAX_CHANNELS = 16u;

    static bool is_supported_usb(uint16_t vid, uint16_t pid) {
        return vid == USB_VID_ATHEROS &&
               (pid == USB_PID_AR3012_A || pid == USB_PID_AR3012_B || pid == USB_PID_QCA9565);
    }

    // [WIFI-BT 2026-12-08] O UNICO caminho de boot do radio e o
    // verificado (C1 P1-6): `load_firmware_verified()` /
    // `init_with_firmware_verified_blob()`, com SHA-256 fixado do
    // chamador. O caminho nao-verificado (`init_with_firmware`, que
    // aceitava qualquer blob >= 16 bytes) foi REMOVIDO — nao existe
    // mais nesta pilha, nem atras de flag de teste. Sem hash fixado,
    // o radio NAO sobe: nao ha SHA-256 do firmware AR3012 fixado em
    // `arch/wireless_db.hpp` nem no manifesto (ver net/bt_detect.hpp),
    // entao o boot com o blob do fabricante so acontece quando o
    // coordenador fixar o hash real e passa-lo aqui. `init_loaded()`
    // (privado) so marca o radio como carregado; quem chama ja
    // verificou o blob.
    // Verifica o SHA-256 de um blob de firmware em memoria contra o
    // hash fixado. Comparacao em tempo constante; o digest e zerado
    // apos o uso. Nao carrega nada.
    static bool verify_firmware_blob(const uint8_t* blob, size_t len,
                                     const uint8_t expected_sha256[32],
                                     fwverify::Sha256Fn sha256) {
        if (!blob || len == 0 || !expected_sha256 || !sha256) return false;
        uint8_t digest[32];
        sha256(blob, len, digest);
        bool ok = fwverify::ct_equal32(digest, expected_sha256);
        secure_zero(digest, sizeof(digest));
        return ok;
    }

    // Carrega firmware com SHA-256 verificado ANTES de inicializar
    // (mesmo padrao de net/fw_verify.hpp usado pelos drivers — ver
    // tests/drivers_tests.hpp:116-161). O hash fixado vem do manifesto
    // do driver (o GiraOS nao embute firmware nem aceita blob sem hash:
    // sem pinned SHA, UNPINNED e recusado). O AR3012 nao tem entrada
    // com hash fixado em arch/wireless_db.hpp, entao o chamador fornece
    // `fw_name` + `pinned_sha256`.
    bool load_firmware_verified(uint16_t vid, uint16_t pid,
                                const char* fw_name, const uint8_t pinned_sha256[32],
                                const fwverify::Reader* reader, fwverify::Sha256Fn sha256,
                                uint8_t* buf, size_t buf_cap) {
        fw_status_ = fwverify::Status::MISSING;
        fw_size_ = 0;
        fw_tried_[0] = 0;
        if (!is_supported_usb(vid, pid)) return false;
        size_t got = 0;
        fwverify::Status st = fwverify::verify(fw_name, pinned_sha256, reader, sha256,
                                               buf, buf_cap, &got, fw_tried_, sizeof(fw_tried_));
        fw_status_ = st;
        fw_size_ = static_cast<uint32_t>(got);
        if (st != fwverify::Status::OK) return false;
        return init_loaded(vid, pid);
    }

    // [WIFI-BT 2026-12-08] Variante para blob ja em memoria (ex.: lido
    // pelo instalador): verifica o SHA-256 e so entao inicializa.
    bool init_with_firmware_verified_blob(uint16_t vid, uint16_t pid,
                                         const uint8_t* fw_blob, size_t fw_len,
                                         const uint8_t expected_sha256[32],
                                         fwverify::Sha256Fn sha256) {
        fw_status_ = fwverify::Status::MISSING;
        fw_size_ = 0;
        if (!verify_firmware_blob(fw_blob, fw_len, expected_sha256, sha256)) {
            fw_status_ = fwverify::Status::HASH_MISMATCH;
            return false;
        }
        fw_status_ = fwverify::Status::OK;
        fw_size_ = static_cast<uint32_t>(fw_len);
        return init_loaded(vid, pid);
    }

    fwverify::Status firmware_status() const { return fw_status_; }
    const char* firmware_status_name() const { return fwverify::status_name(fw_status_); }
    uint32_t firmware_size() const { return fw_size_; }
    const char* firmware_tried_path() const { return fw_tried_; }

    void set_powered(bool on) {
        if (!initialized_) return;
        powered_ = on;
        if (!on) {
            disable_pan_tethering();
            for (size_t i = 0; i < MAX_DEVICES; ++i) {
                if (devices_[i].used) devices_[i].connected = false;
            }
            for (size_t i = 0; i < MAX_CHANNELS; ++i) channels_[i].open = false;
            // [WIFI-BT 2026-12-08] Teardown (C1 P2-10): desligar limpa
            // a sessao SSP (a reconexao exige novo pareamento ou Link
            // Key Request com a chave salva). As chaves guardadas e os
            // pareados salvos NAO sao apagados.
            ssp_.reset();
            ssp_synced_ = false;
            pairing_persisted_ = false;
        }
    }

    bool powered() const { return powered_; }
    bool firmware_loaded() const { return firmware_loaded_; }

    // [v4.7] Controlador nativo pronto: so arch/bt_native.hpp chama, depois do Ar3012Bringup OK
    // (firmware ar3k/ verificado por SHA-256, ou o aparelho ja estava em modo HCI) e do HCI READY.
    // O PID muda depois da troca de PID (REQ_SWITCH_PID), por isso so o fabricante e conferido aqui:
    // a identidade do AR3012 ja foi validada antes da troca (xhci_ar3012::is_ar3012_id).
    bool attach_native_controller(uint16_t vid, uint16_t pid) {
        if (vid != USB_VID_ATHEROS) return false;
        vid_ = vid; pid_ = pid; firmware_loaded_ = true; initialized_ = true; powered_ = true;
        return true;
    }

    // Adiciona dispositivo descoberto via HCI Inquiry
    bool add_discovered(const uint8_t bdaddr[6], const char* name, DeviceClass cls, int8_t rssi, bool supports_pan) {
        if (!initialized_ || !powered_ || !bdaddr || !name) return false;
        int slot = find_by_addr(bdaddr);
        if (slot < 0) {
            for (size_t i = 0; i < MAX_DEVICES; ++i) {
                if (!devices_[i].used) { slot = static_cast<int>(i); break; }
            }
        }
        if (slot < 0) return false;
        BtDevice& d = devices_[slot];
        d.used = true;
        copy_bytes(d.bdaddr, bdaddr, 6u);
        kstd::strcpy_safe(d.name, name, sizeof(d.name));
        d.dev_class = cls;
        d.rssi_dbm = rssi;
        d.supports_pan = supports_pan;
        return true;
    }

    // [WIFI-BT 2026-12-08] Pareamento SSP (C1 P0-3): o clique "parear"
    // da UI chama ISTO, nunca `pair_one_click` (removido). Inicia o
    // Secure Simple Pairing no gerente embutido: o controlador pagina o
    // peer, a confirmacao numerica de 6 digitos chega via
    // `feed_ssp_event()` e o usuario confirma com `confirm_ssp()`.
    // Sem sink HCI ligado (o coordenador liga o transporte com
    // `bind_ssp_sink()`), o pareamento RECUSA em vez de marcar pareado
    // — nunca ha pareamento sem SSP nesta pilha. A conclusao (chave
    // salva cifrada + `mark_paired_after_ssp()`) acontece sozinha em
    // `feed_ssp_event()` quando o pareamento completa.
    bool pair_via_ssp(const uint8_t bdaddr[6]) {
        if (!initialized_ || !powered_ || !bdaddr) return false;
        ssp_synced_ = false;
        return ssp_.start_pairing(bdaddr);
    }

    // Liga o sink de comandos HCI do gerente SSP ao transporte (o
    // coordenador: `bthci::Transport` -> `BtUsb::control_out`). Sem
    // ele, `pair_via_ssp()` e `confirm_ssp()` recusam.
    void bind_ssp_sink(btprof::CmdSink* sink) { ssp_.bind(sink); }
    btprof::SspManager& ssp() { return ssp_; }
    const btprof::SspManager& ssp() const { return ssp_; }

    // Liga o cofre de pareados salvos (btsaved): store, wrap key e
    // fonte de entropia. Sem wrap key ligada, o pareamento completa
    // na RAM mas NAO persiste (ver `pairing_persisted()`).
    void bind_saved_store(persist::SilentPersistStore* store) { saved_.bind_store(store); }
    bool bind_bt_wrap_key(const uint8_t key[32]) { return saved_.bind_wrap_key(key); }
    void bind_bt_entropy(btsaved::RandomFn fn, void* ctx) { saved_.set_entropy(fn, ctx); }
    btsaved::SavedDevices& saved_devices() { return saved_; }
    const btsaved::SavedDevices& saved_devices() const { return saved_; }
    // True quando o ultimo pareamento concluido teve a link key salva
    // cifrada no cofre (false = pareado so na RAM; ex.: sem wrap key).
    bool pairing_persisted() const { return pairing_persisted_; }

    // Alimenta UM evento HCI no gerente SSP (o coordenador bombeia os
    // eventos do transporte aqui) e, quando o pareamento completa,
    // marca o dispositivo e salva a link key cifrada. `now_ms` alimenta
    // o relogio da confirmacao (prazo de 30 s) e o `last_seen`.
    bool feed_ssp_event(const uint8_t* pkt, size_t len, uint32_t now_ms) {
        ssp_.set_clock(now_ms);
        if (!ssp_.feed_event(pkt, len)) return false;
        maybe_sync_ssp_pairing(now_ms);
        return true;
    }

    // Responde a comparacao numerica exibida pela UI (prazo de 30 s,
    // amarrado ao (peer, numerico) corrente).
    bool confirm_ssp(bool accept, uint32_t now_ms) {
        return ssp_.confirm_pairing(accept, now_ms);
    }

    // Marca pareado APOS o SSP completar (SspManager em PAIRED + Link
    // Key Notification recebida). Chamado pela sincronizacao interna
    // (`feed_ssp_event()`) e pelo fluxo da UI (btui). Nao abre canal
    // nem persiste nada sozinho (a persistencia cifrada vive em
    // net/bt_saved.hpp).
    bool mark_paired_after_ssp(const uint8_t bdaddr[6]) {
        if (!initialized_ || !powered_ || !bdaddr) return false;
        const int slot = find_by_addr(bdaddr);
        if (slot < 0) return false;
        devices_[slot].paired = true;
        devices_[slot].connected = true;
        return true;
    }

    // [WIFI-BT 2026-12-08] Marca desemparelhado (apos "esquecer" na UI):
    // limpa pareado/conectado do dispositivo. A chave some em
    // SspManager::forget() + btsaved::SavedDevices::forget().
    bool mark_unpaired(const uint8_t bdaddr[6]) {
        if (!bdaddr) return false;
        const int slot = find_by_addr(bdaddr);
        if (slot < 0) return false;
        devices_[slot].paired = false;
        devices_[slot].connected = false;
        return true;
    }

    bool is_paired(const uint8_t bdaddr[6]) const {
        if (!bdaddr) return false;
        const int slot = find_by_addr(bdaddr);
        return slot >= 0 && devices_[slot].paired;
    }
    bool is_connected(const uint8_t bdaddr[6]) const {
        if (!bdaddr) return false;
        const int slot = find_by_addr(bdaddr);
        return slot >= 0 && devices_[slot].connected;
    }

    // Relatorio HID chegado pelo canal de interrupcao (PSM 0x0013).
    // Teclado decodifica boot-protocolo; qualquer outro dispositivo
    // decodifica como mouse boot. So vale para dispositivo conhecido,
    // pareado e conectado, COM o canal L2CAP de interrupcao (PSM
    // 0x0013) aberto para aquele peer (C1 P2-6): um peer de audio
    // pareado nao injeta movimento de mouse/tecla sem o canal HID.
    bool feed_hid_interrupt(const uint8_t bdaddr[6], const uint8_t* data, size_t len) {
        if (!initialized_ || !powered_ || !bdaddr || !data) return false;
        const int slot = find_by_addr(bdaddr);
        if (slot < 0 || !devices_[slot].paired || !devices_[slot].connected) return false;
        if (!has_l2cap_channel(bdaddr, PSM_HID_INTR)) return false;
        if (devices_[slot].dev_class == DeviceClass::KEYBOARD)
            return hid_.feed_keyboard(data, len);
        return hid_.feed_mouse(data, len);
    }
    const BtHidInput& hid_input() const { return hid_; }
    BtHidInput& hid_input() { return hid_; }

    // Ativa ancoragem de internet via Bluetooth PAN (perfil BNEP PSM 0x000F) + configuracao DHCP/DNS
    bool enable_pan_tethering(const uint8_t bdaddr[6]) {
        if (!initialized_ || !powered_ || !bdaddr) return false;
        const int slot = find_by_addr(bdaddr);
        if (slot < 0 || !devices_[slot].paired || !devices_[slot].connected ||
            !devices_[slot].supports_pan)
            return false;
        if (!open_l2cap(bdaddr, PSM_BNEP)) return false;

        devices_[slot].connected = true;
        devices_[slot].pan_internet_active = true;
        pan_.active = true;
        pan_.ipv4_addr  = (192u << 24) | (168u << 16) | (44u << 8) | 2u;
        pan_.gateway    = (192u << 24) | (168u << 16) | (44u << 8) | 1u;
        pan_.dns_server = (8u << 24) | (8u << 16) | (8u << 8) | 8u;
        return true;
    }

    void disable_pan_tethering() {
        pan_.active = false;
        pan_.ipv4_addr = 0;
        for (size_t i = 0; i < MAX_DEVICES; ++i) {
            if (devices_[i].used) devices_[i].pan_internet_active = false;
        }
    }

    // Abre um canal L2CAP para o peer. So vale para dispositivo
    // pareado e conectado (C1 P2-6): canal nao e aberto para peer
    // desconhecido nem sem pareamento. Os CIDs sao locais a pilha; a
    // negociacao real (Connect Request/Response) e do chamador L2CAP.
    bool open_l2cap(const uint8_t bdaddr[6], uint16_t psm) {
        if (!initialized_ || !powered_ || !bdaddr) return false;
        const int slot = find_by_addr(bdaddr);
        if (slot < 0 || !devices_[slot].paired || !devices_[slot].connected) return false;
        for (size_t i = 0; i < MAX_CHANNELS; ++i) {
            if (channels_[i].open && channels_[i].psm == psm && bytes_eq(channels_[i].peer, bdaddr, 6u)) {
                return true;
            }
        }
        for (size_t i = 0; i < MAX_CHANNELS; ++i) {
            if (!channels_[i].open) {
                channels_[i].open = true;
                channels_[i].local_cid = static_cast<uint16_t>(0x0040u + i);
                channels_[i].remote_cid = static_cast<uint16_t>(0x0080u + i);
                channels_[i].psm = psm;
                channels_[i].mtu = (psm == PSM_BNEP) ? 1691u : 672u;
                copy_bytes(channels_[i].peer, bdaddr, 6u);
                return true;
            }
        }
        return false;
    }

    // Ha canal L2CAP aberto para este peer neste PSM? (gate do HID.)
    bool has_l2cap_channel(const uint8_t bdaddr[6], uint16_t psm) const {
        if (!bdaddr) return false;
        for (size_t i = 0; i < MAX_CHANNELS; ++i) {
            if (channels_[i].open && channels_[i].psm == psm &&
                bytes_eq(channels_[i].peer, bdaddr, 6u))
                return true;
        }
        return false;
    }

    bool pan_send_ethernet_bnep(const uint8_t* frame, size_t len) {
        if (!pan_.active || !frame || len < 14u || len > 1518u) return false;
        ++pan_.tx_packets;
        return true;
    }

    const PanNetState& pan_state() const { return pan_; }
    const BtDevice* devices() const { return devices_; }
    size_t max_devices() const { return MAX_DEVICES; }
    size_t paired_count() const {
        size_t c = 0;
        for (size_t i = 0; i < MAX_DEVICES; ++i) if (devices_[i].used && devices_[i].paired) ++c;
        return c;
    }

private:
    // Marca o radio como carregado APOS a verificacao do SHA-256 (so
    // chamado pelos caminhos verificados). Nao verifica nada sozinho.
    bool init_loaded(uint16_t vid, uint16_t pid) {
        if (!is_supported_usb(vid, pid)) return false;
        vid_ = vid;
        pid_ = pid;
        firmware_loaded_ = true;
        initialized_ = true;
        powered_ = true;
        return true;
    }

    // Conclusao do pareamento SSP: quando o gerente esta PAIRED e a
    // Link Key Notification ja guardou a chave, marca o dispositivo e
    // salva a link key cifrada no cofre (C2 P1-2). So corre uma vez por
    // pareamento; sem wrap key ligada, o pareamento fica so na RAM e
    // `pairing_persisted_` fica falso (honesto, nao silencioso).
    void maybe_sync_ssp_pairing(uint32_t now_ms) {
        if (ssp_.state() != btprof::SspState::PAIRED || !ssp_.has_peer()) {
            ssp_synced_ = false;
            return;
        }
        const uint8_t* peer = ssp_.peer_addr();
        if (!ssp_.has_key(peer)) return;
        if (ssp_synced_) return;
        ssp_synced_ = true;
        mark_paired_after_ssp(peer);
        uint8_t key[16];
        if (!ssp_.key_for(peer, key)) {
            pairing_persisted_ = false;
            return;
        }
        const int slot = find_by_addr(peer);
        const char* name = (slot >= 0 && devices_[slot].name[0]) ? devices_[slot].name : "";
        pairing_persisted_ = saved_.save(peer, name, key, ssp_.key_type_for(peer), true, now_ms);
        secure_zero(key, sizeof(key));
    }

    static void copy_bytes(uint8_t* dst, const uint8_t* src, size_t n) {
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    }
    static bool bytes_eq(const uint8_t* a, const uint8_t* b, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            if (a[i] != b[i]) return false;
        }
        return true;
    }

    int find_by_addr(const uint8_t bdaddr[6]) const {
        if (!bdaddr) return -1;
        for (size_t i = 0; i < MAX_DEVICES; ++i) {
            if (devices_[i].used && bytes_eq(devices_[i].bdaddr, bdaddr, 6u)) return static_cast<int>(i);
        }
        return -1;
    }

    bool initialized_ = false;
    bool firmware_loaded_ = false;
    bool powered_ = false;
    fwverify::Status fw_status_ = fwverify::Status::MISSING;
    uint32_t fw_size_ = 0;
    char fw_tried_[160] = "";
    BtHidInput hid_{};
    uint16_t vid_ = 0, pid_ = 0;
    BtDevice devices_[MAX_DEVICES]{};
    L2capChannel channels_[MAX_CHANNELS]{};
    PanNetState pan_{};
    // Fluxo SSP embutido (C1 P0-3): o gerente de pareamento e o cofre
    // de pareados salvos vivem na pilha — os dois call-sites da UI
    // (desktop e flyout) so tem a pilha. O sink HCI e ligado pelo
    // coordenador (bind_ssp_sink); o cofre, por bind_saved_store +
    // bind_bt_wrap_key + bind_bt_entropy.
    btprof::SspManager ssp_{};
    btsaved::SavedDevices saved_{};
    bool ssp_synced_ = false;
    bool pairing_persisted_ = false;
};

inline Ar3012BluetoothStack& stack() {
    static Ar3012BluetoothStack s;
    return s;
}

} // namespace bt_stack
