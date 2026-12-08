#pragma once
// GiraOS Elite v4.1 — Driver PCIe Autoral Wi-Fi Qualcomm QCA95xx (QCA9565)
// 100% autoral e freestanding (sem <string.h>).
//
// Hardware alvo no Dell Inspiron 15 5558:
//   - Qualcomm QCA9565 802.11b/g/n (PCI 168C:0036, subsys 020E:1028, rev 01)
//
// Politica de honestidade tecnica desta versao:
//   - Detecta e inicializa a interface PCIe/MMIO basica da QCA9565 (168C:0036).
//   - Reporta explicitamente que a pilha de radio/WPA2 completa ainda nao esta
//     ativa nesta versao e orienta usar cabo Ethernet (Realtek 8136) ou
//     celular via USB Tethering.
//   - NUNCA gera, injeta ou retorna redes Wi-Fi falsas.

#include "../include/types.hpp"
#include "../kernel/persist_journal.hpp"

namespace wifi_qca95xx {

inline constexpr uint16_t PCI_VENDOR_QUALCOMM    = 0x168Cu;
inline constexpr uint16_t PCI_DEV_QCA9565        = 0x0036u;
inline constexpr uint16_t PCI_DEV_QCA9485        = 0x0032u;
inline constexpr uint16_t PCI_DEV_QCA9462        = 0x0034u;

// Hardware alvo Dell Inspiron 15 5558 (PCI 168C:0036, subsys 020E:1028, rev 01)
inline constexpr uint16_t SUBSYS_DELL_5558_VID   = 0x1028u;
inline constexpr uint16_t SUBSYS_DELL_5558_DID   = 0x020Eu;
inline constexpr uint8_t  REV_DELL_5558_QCA9565  = 0x01u;

// Offsets MMIO da controladora QCA95xx (nomenclatura autoral GiraOS)
inline constexpr uint32_t REG_MAC_CTRL           = 0x0008u;
inline constexpr uint32_t REG_DMA_CFG            = 0x0014u;
inline constexpr uint32_t REG_IRQ_ENABLE         = 0x0024u;
inline constexpr uint32_t REG_POWER_RESET        = 0x7040u;
inline constexpr uint32_t REG_POWER_STATUS       = 0x7044u;
inline constexpr uint32_t REG_MAC_ADDR_LO        = 0x8000u;
inline constexpr uint32_t REG_MAC_ADDR_HI        = 0x8004u;

enum class Security : uint8_t { OPEN = 0, WPA2_PSK = 1, WPA3_SAE = 2 };

struct MmioOps {
    void* ctx = nullptr;
    uint32_t (*rd32)(void* ctx, uint32_t reg) = nullptr;
    void     (*wr32)(void* ctx, uint32_t reg, uint32_t val) = nullptr;
};

struct NetworkInfo {
    char     ssid[33]{};
    uint8_t  bssid[6]{};
    int8_t   rssi_dbm = -90;
    uint8_t  channel = 1;
    Security security = Security::WPA2_PSK;
    bool     connected = false;
    bool     saved = false;
};

struct SavedProfile {
    bool     used = false;
    char     ssid[33]{};
    char     passphrase[65]{};
    Security security = Security::WPA2_PSK;
    bool     auto_connect = true;
};

class Qca95xxPcieDriver {
public:
    static constexpr size_t MAX_SCAN  = 32u;
    static constexpr size_t MAX_SAVED = 16u;

    static bool is_supported_pci(uint16_t vendor, uint16_t device) {
        return vendor == PCI_VENDOR_QUALCOMM &&
               (device == PCI_DEV_QCA9565 || device == PCI_DEV_QCA9485 || device == PCI_DEV_QCA9462);
    }

    bool init(uint16_t vendor, uint16_t device, const MmioOps& mmio, const uint8_t mac[6]) {
        return init_pci(vendor, device, 0u, 0u, 0u, mmio, mac);
    }

    bool init_pci(uint16_t vendor, uint16_t device,
                  uint16_t subsys_vendor, uint16_t subsys_device, uint8_t rev_id,
                  const MmioOps& mmio, const uint8_t mac[6]) {
        if (!is_supported_pci(vendor, device) || !mmio.rd32 || !mmio.wr32 || !mac) return false;
        device_id_ = device;
        subsys_vendor_ = subsys_vendor;
        subsys_device_ = subsys_device;
        rev_id_ = rev_id;
        mmio_ = mmio;
        copy_bytes(mac_, mac, 6u);

        // Sequencia inicial de reset de energia e configuracao do endereco MAC
        mmio_.wr32(mmio_.ctx, REG_POWER_RESET, 0x00000001u);
        mmio_.wr32(mmio_.ctx, REG_IRQ_ENABLE, 0x00000000u);

        const uint32_t lo = static_cast<uint32_t>(mac_[0]) |
                            (static_cast<uint32_t>(mac_[1]) << 8) |
                            (static_cast<uint32_t>(mac_[2]) << 16) |
                            (static_cast<uint32_t>(mac_[3]) << 24);
        const uint32_t hi = static_cast<uint32_t>(mac_[4]) |
                            (static_cast<uint32_t>(mac_[5]) << 8);
        mmio_.wr32(mmio_.ctx, REG_MAC_ADDR_LO, lo);
        mmio_.wr32(mmio_.ctx, REG_MAC_ADDR_HI, hi);

        initialized_ = true;
        hardware_detected_ = true;
        radio_enabled_ = false; // Radio/WPA2 completo ainda inativo nesta versao
        connected_ = false;
        scan_count_ = 0u;
        active_ssid_[0] = 0;
        return true;
    }

    void set_radio_enabled(bool on) {
        if (!initialized_) return;
        radio_enabled_ = on;
        if (!on) {
            disconnect();
            mmio_.wr32(mmio_.ctx, REG_IRQ_ENABLE, 0u);
        } else {
            // Mantem interrupcoes desligadas enquanto o datapath 802.11/WPA2 nao esta ativo
            mmio_.wr32(mmio_.ctx, REG_IRQ_ENABLE, 0u);
        }
    }

    bool radio_enabled() const { return radio_enabled_; }
    bool initialized() const { return initialized_; }
    bool hardware_detected() const { return hardware_detected_; }
    bool wpa2_active() const { return false; }

    const char* status_message() const {
        if (hardware_detected_ && device_id_ == PCI_DEV_QCA9565) {
            return "Qualcomm QCA9565 (168C:0036) detectada. Wi-Fi WPA2 completo ainda nao esta ativo nesta versao; use cabo Ethernet ou celular via USB.";
        }
        if (hardware_detected_) {
            return "Placa Wi-Fi Qualcomm QCA95xx detectada. Wi-Fi WPA2 completo ainda nao esta ativo nesta versao; use cabo Ethernet ou celular via USB.";
        }
        return "Nenhuma placa Wi-Fi QCA95xx detectada. Use cabo Ethernet ou celular via USB.";
    }

    const char* fallback_guidance() const {
        return "Conecte um cabo Ethernet (Realtek 8136) ou compartilhe a internet do celular via USB Tethering.";
    }

    // Politica estrita: NUNCA aceita nem expoe redes Wi-Fi falsas enquanto o radio real nao estiver ativo.
    bool feed_scan_result(const char*, const uint8_t[6], int8_t, uint8_t, Security) {
        return false;
    }

    // Nao simula associacao WPA2 sem pilha de radio ativa; nunca registra senhas em log.
    bool connect(const char*, const char*, bool, uint32_t, persist::SilentPersistStore* = nullptr) {
        return false;
    }

    bool reconnect_auto(uint32_t, persist::SilentPersistStore* = nullptr) {
        return false;
    }

    void disconnect() {
        for (size_t i = 0; i < scan_count_; ++i) scan_[i].connected = false;
        active_ssid_[0] = 0;
        connected_ = false;
    }

    bool forget_network(const char* ssid, uint32_t now_ms, persist::SilentPersistStore* pstore = nullptr) {
        if (!ssid || !ssid[0]) return false;
        const int p = find_saved(ssid);
        if (p < 0) return false;
        if (connected_ && kstd::streq(active_ssid_, ssid)) disconnect();
        secure_zero(saved_[p].passphrase, sizeof(saved_[p].passphrase));
        saved_[p] = SavedProfile{};
        if (pstore && pstore->is_mounted_rw()) {
            char key[64] = "wifi.";
            kstd::strcat_safe(key, ssid, sizeof(key));
            pstore->remove_silent(key, now_ms);
        }
        return true;
    }

    bool connected() const { return false; }
    const char* active_ssid() const { return active_ssid_; }
    size_t scan_count() const { return 0u; }
    const NetworkInfo* scan_list() const { return scan_; }
    size_t saved_count() const {
        size_t c = 0u;
        for (size_t i = 0; i < MAX_SAVED; ++i) if (saved_[i].used) ++c;
        return c;
    }
    const SavedProfile* saved_list() const { return saved_; }
    uint16_t device_id() const { return device_id_; }
    uint16_t subsys_vendor() const { return subsys_vendor_; }
    uint16_t subsys_device() const { return subsys_device_; }
    uint8_t  rev_id() const { return rev_id_; }
    const uint8_t* mac() const { return mac_; }

private:
    static void copy_bytes(uint8_t* dst, const uint8_t* src, size_t n) {
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    }

    int find_saved(const char* ssid) const {
        if (!ssid) return -1;
        for (size_t i = 0; i < MAX_SAVED; ++i) {
            if (saved_[i].used && kstd::streq(saved_[i].ssid, ssid)) return static_cast<int>(i);
        }
        return -1;
    }

    bool initialized_ = false;
    bool hardware_detected_ = false;
    bool radio_enabled_ = false;
    bool connected_ = false;
    uint16_t device_id_ = 0;
    uint16_t subsys_vendor_ = 0;
    uint16_t subsys_device_ = 0;
    uint8_t  rev_id_ = 0;
    uint8_t mac_[6]{};
    MmioOps mmio_{};
    NetworkInfo scan_[MAX_SCAN]{};
    size_t scan_count_ = 0;
    SavedProfile saved_[MAX_SAVED]{};
    char active_ssid_[33]{};
};

inline Qca95xxPcieDriver& qca9565() {
    static Qca95xxPcieDriver d;
    return d;
}

} // namespace wifi_qca95xx
