#pragma once
// GiraOS Elite v1.9 — Base de chips sem fio e de radiodifusao (Wi-Fi, Bluetooth, TV/radio).
//
// Identifica pelo ID real (PCI vendor:device ou USB VID:PID) e, quando o ID nao esta
// na tabela, pela classe padrao (PCI 02/80 = rede "outra" = Wi-Fi na pratica;
// USB E0/01/01 = controlador Bluetooth HCI, Bluetooth Core spec Vol 4 Part B).
// Para cada chip diz o driver de referencia (nome do modulo Linux) e o arquivo de
// firmware que ele carrega: chips Wi-Fi/BT modernos nao funcionam sem esse blob.
// O GiraOS nao embute firmware proprietario; a deteccao e real, o driver nao.
#include "../include/types.hpp"
#include "../include/boot_info.hpp"

namespace wdb {

enum class Kind : uint8_t { NONE = 0, WIFI, BLUETOOTH, WIFI_BT_COMBO, TV_TUNER, FM_RADIO, SDR };

inline const char* kind_name(Kind k) {
    switch (k) {
        case Kind::WIFI:          return "Wi-Fi";
        case Kind::BLUETOOTH:     return "Bluetooth";
        case Kind::WIFI_BT_COMBO: return "Wi-Fi + Bluetooth";
        case Kind::TV_TUNER:      return "Sintonizador de TV";
        case Kind::FM_RADIO:      return "Rádio FM";
        case Kind::SDR:           return "Rádio definido por software (SDR)";
        default:                  return "—";
    }
}

struct Chip {
    uint16_t    vid, pid;
    bool        usb;            // false = PCI
    Kind        kind;
    const char* name;
    const char* driver;         // driver de referencia (Linux)
    const char* firmware;       // arquivo de firmware exigido ("" = nenhum)
    const char* standard;       // padrao/banda
};

// IDs conferidos nas tabelas de dispositivos dos drivers Linux (iwlwifi, rtw88/rtw89,
// mt76, ath9k/ath10k/ath11k, brcmfmac, btusb, dvb-usb) e no usb.ids/pci.ids.
inline constexpr Chip CHIPS[] = {
    // ---------------- Wi-Fi PCIe
    {0x8086, 0x2723, false, Kind::WIFI_BT_COMBO, "Intel Wi-Fi 6 AX200",            "iwlwifi",  "iwlwifi-cc-a0-*.ucode",          "802.11ax 2,4/5 GHz, 2x2"},
    {0x8086, 0x2725, false, Kind::WIFI_BT_COMBO, "Intel Wi-Fi 6E AX210",           "iwlwifi",  "iwlwifi-ty-a0-gf-a0-*.ucode",    "802.11ax 2,4/5/6 GHz, 2x2"},
    {0x8086, 0x51F0, false, Kind::WIFI_BT_COMBO, "Intel Wi-Fi 6E AX211 (CNVi)",    "iwlwifi",  "iwlwifi-so-a0-gf-a0-*.ucode",    "802.11ax 2,4/5/6 GHz, 2x2"},
    {0x8086, 0xA0F0, false, Kind::WIFI_BT_COMBO, "Intel Wi-Fi 6 AX201 (CNVi)",     "iwlwifi",  "iwlwifi-QuZ-a0-hr-b0-*.ucode",   "802.11ax 2,4/5 GHz, 2x2"},
    {0x8086, 0x2526, false, Kind::WIFI_BT_COMBO, "Intel Wireless-AC 9260",         "iwlwifi",  "iwlwifi-9260-th-b0-jf-b0-*.ucode","802.11ac 2,4/5 GHz, 2x2"},
    {0x8086, 0x24FB, false, Kind::WIFI_BT_COMBO, "Intel Dual Band Wireless-AC 3168","iwlwifi", "iwlwifi-3168-*.ucode",           "802.11ac 2,4/5 GHz, 1x1"},
    {0x8086, 0x24F3, false, Kind::WIFI_BT_COMBO, "Intel Dual Band Wireless 8260",  "iwlwifi",  "iwlwifi-8000C-*.ucode",          "802.11ac 2,4/5 GHz, 2x2"},
    {0x10EC, 0xB822, false, Kind::WIFI_BT_COMBO, "Realtek RTL8822BE",              "rtw88",    "rtw88/rtw8822b_fw.bin",          "802.11ac 2,4/5 GHz, 2x2"},
    {0x10EC, 0xC822, false, Kind::WIFI_BT_COMBO, "Realtek RTL8822CE",              "rtw88",    "rtw88/rtw8822c_fw.bin",          "802.11ac 2,4/5 GHz, 2x2"},
    {0x10EC, 0xC821, false, Kind::WIFI_BT_COMBO, "Realtek RTL8821CE",              "rtw88",    "rtw88/rtw8821c_fw.bin",          "802.11ac 2,4/5 GHz, 1x1"},
    {0x10EC, 0x8852, false, Kind::WIFI_BT_COMBO, "Realtek RTL8852AE",              "rtw89",    "rtw89/rtw8852a_fw.bin",          "802.11ax 2,4/5 GHz, 2x2"},
    {0x10EC, 0xB852, false, Kind::WIFI_BT_COMBO, "Realtek RTL8852BE",              "rtw89",    "rtw89/rtw8852b_fw.bin",          "802.11ax 2,4/5 GHz, 2x2"},
    {0x14C3, 0x7961, false, Kind::WIFI_BT_COMBO, "MediaTek MT7921 (Wi-Fi 6)",      "mt7921e",  "mediatek/WIFI_RAM_CODE_MT7961_1.bin", "802.11ax 2,4/5 GHz, 2x2"},
    {0x14C3, 0x0608, false, Kind::WIFI_BT_COMBO, "MediaTek MT7921K / RZ608 (Wi-Fi 6E)", "mt7921e", "mediatek/WIFI_RAM_CODE_MT7961_1.bin", "802.11ax 2,4/5/6 GHz, 2x2"},
    {0x14C3, 0x7922, false, Kind::WIFI_BT_COMBO, "MediaTek MT7922 (Wi-Fi 6E)",     "mt7921e",  "mediatek/WIFI_RAM_CODE_MT7922_1.bin", "802.11ax 2,4/5/6 GHz, 2x2"},
    {0x14C3, 0x0616, false, Kind::WIFI_BT_COMBO, "MediaTek MT7922 / RZ616",        "mt7921e",  "mediatek/WIFI_RAM_CODE_MT7922_1.bin", "802.11ax 2,4/5/6 GHz, 2x2"},
    {0x168C, 0x003E, false, Kind::WIFI_BT_COMBO, "Qualcomm Atheros QCA6174",       "ath10k",   "ath10k/QCA6174/hw3.0/firmware-6.bin", "802.11ac 2,4/5 GHz, 2x2"},
    {0x168C, 0x0032, false, Kind::WIFI,          "Qualcomm Atheros AR9485",        "ath9k",    "",                               "802.11n 2,4 GHz, 1x1"},
    {0x168C, 0x002B, false, Kind::WIFI,          "Qualcomm Atheros AR9285",        "ath9k",    "",                               "802.11n 2,4 GHz, 1x1"},
    {0x17CB, 0x1101, false, Kind::WIFI_BT_COMBO, "Qualcomm QCA6390",               "ath11k",   "ath11k/QCA6390/hw2.0/amss.bin",  "802.11ax 2,4/5 GHz, 2x2"},
    {0x17CB, 0x1103, false, Kind::WIFI_BT_COMBO, "Qualcomm WCN6855 / FastConnect 6900", "ath11k", "ath11k/WCN6855/hw2.0/amss.bin", "802.11ax 2,4/5/6 GHz, 2x2"},
    {0x14E4, 0x43A0, false, Kind::WIFI,          "Broadcom BCM4360",               "wl (proprietário)", "",                      "802.11ac 2,4/5 GHz, 3x3"},
    {0x14E4, 0x4464, false, Kind::WIFI_BT_COMBO, "Broadcom BCM4364",               "brcmfmac", "brcm/brcmfmac4364-pcie.bin",     "802.11ac 2,4/5 GHz, 3x3"},
    // ---------------- Bluetooth USB (inclusive a metade BT dos combos acima)
    {0x8087, 0x0029, true,  Kind::BLUETOOTH, "Intel AX200 Bluetooth 5",            "btusb/btintel", "intel/ibt-20-1-3.sfi",        "Bluetooth 5.2"},
    {0x8087, 0x0032, true,  Kind::BLUETOOTH, "Intel AX210 Bluetooth 5.3",          "btusb/btintel", "intel/ibt-0041-0041.sfi",     "Bluetooth 5.3"},
    {0x8087, 0x0033, true,  Kind::BLUETOOTH, "Intel AX211 Bluetooth 5.3",          "btusb/btintel", "intel/ibt-0040-0041.sfi",     "Bluetooth 5.3"},
    {0x8087, 0x0026, true,  Kind::BLUETOOTH, "Intel AX201 Bluetooth 5",            "btusb/btintel", "intel/ibt-19-0-4.sfi",        "Bluetooth 5.1"},
    {0x8087, 0x0025, true,  Kind::BLUETOOTH, "Intel 9260 Bluetooth 5",             "btusb/btintel", "intel/ibt-18-16-1.sfi",       "Bluetooth 5.1"},
    {0x8087, 0x0AAA, true,  Kind::BLUETOOTH, "Intel 9460/9560 Bluetooth 5",        "btusb/btintel", "intel/ibt-17-16-1.sfi",       "Bluetooth 5.0"},
    {0x8087, 0x0A2B, true,  Kind::BLUETOOTH, "Intel 8265/8275 Bluetooth 4.2",      "btusb/btintel", "intel/ibt-12-16.sfi",         "Bluetooth 4.2"},
    {0x0A12, 0x0001, true,  Kind::BLUETOOTH, "CSR8510 A10 (adaptador USB genérico)","btusb",        "",                            "Bluetooth 4.0"},
    {0x0BDA, 0x8771, true,  Kind::BLUETOOTH, "Realtek RTL8761B",                   "btusb/btrtl",   "rtl_bt/rtl8761b_fw.bin",      "Bluetooth 5.1"},
    {0x2357, 0x0604, true,  Kind::BLUETOOTH, "TP-Link UB500 (RTL8761B)",           "btusb/btrtl",   "rtl_bt/rtl8761b_fw.bin",      "Bluetooth 5.1"},
    {0x0B05, 0x190E, true,  Kind::BLUETOOTH, "ASUS USB-BT500 (RTL8761B)",          "btusb/btrtl",   "rtl_bt/rtl8761b_fw.bin",      "Bluetooth 5.1"},
    {0x0E8D, 0x0608, true,  Kind::BLUETOOTH, "MediaTek MT7921 Bluetooth",          "btusb/btmtk",   "mediatek/BT_RAM_CODE_MT7961_1_2_hdr.bin", "Bluetooth 5.2"},
    // ---------------- Wi-Fi USB
    {0x0BDA, 0x8179, true,  Kind::WIFI, "Realtek RTL8188EUS",                      "r8188eu",  "rtlwifi/rtl8188eufw.bin",        "802.11n 2,4 GHz, 1x1"},
    {0x2357, 0x010C, true,  Kind::WIFI, "TP-Link TL-WN722N v2/v3 (RTL8188EUS)",    "r8188eu",  "rtlwifi/rtl8188eufw.bin",        "802.11n 2,4 GHz, 1x1"},
    {0x0BDA, 0x8176, true,  Kind::WIFI, "Realtek RTL8188CUS",                      "rtl8192cu","rtlwifi/rtl8192cufw.bin",        "802.11n 2,4 GHz, 1x1"},
    {0x0BDA, 0xB812, true,  Kind::WIFI, "Realtek RTL8812BU",                       "rtw88_8822bu", "rtw88/rtw8822b_fw.bin",      "802.11ac 2,4/5 GHz, 2x2"},
    {0x0BDA, 0xC811, true,  Kind::WIFI, "Realtek RTL8811CU",                       "rtw88_8821cu", "rtw88/rtw8821c_fw.bin",      "802.11ac 2,4/5 GHz, 1x1"},
    {0x148F, 0x5370, true,  Kind::WIFI, "Ralink RT5370",                           "rt2800usb","rt2870.bin",                     "802.11n 2,4 GHz, 1x1"},
    {0x148F, 0x7601, true,  Kind::WIFI, "MediaTek MT7601U",                        "mt7601u",  "mt7601u.bin",                    "802.11n 2,4 GHz, 1x1"},
    {0x0E8D, 0x7612, true,  Kind::WIFI, "MediaTek MT7612U",                        "mt76x2u",  "mediatek/mt7662u.bin",           "802.11ac 2,4/5 GHz, 2x2"},
    {0x0E8D, 0x7961, true,  Kind::WIFI, "MediaTek MT7921AU",                       "mt7921u",  "mediatek/WIFI_RAM_CODE_MT7961_1.bin", "802.11ax 2,4/5 GHz, 2x2"},
    {0x0CF3, 0x9271, true,  Kind::WIFI, "Qualcomm Atheros AR9271",                 "ath9k_htc","ath9k_htc/htc_9271-1.4.0.fw",    "802.11n 2,4 GHz, 1x1"},
    // ---------------- TV / radio USB
    {0x0BDA, 0x2838, true,  Kind::SDR,      "Realtek RTL2832U (DVB-T / SDR)",      "dvb_usb_rtl28xxu / rtl-sdr", "",              "DVB-T, FM e SDR 24–1766 MHz"},
    {0x0BDA, 0x2832, true,  Kind::SDR,      "Realtek RTL2832U",                    "dvb_usb_rtl28xxu / rtl-sdr", "",              "DVB-T, FM e SDR"},
    {0x15A4, 0x9016, true,  Kind::TV_TUNER, "Afatech AF9015 (DVB-T)",              "dvb_usb_af9015", "dvb-usb-af9015.fw",         "DVB-T"},
    {0x048D, 0x9135, true,  Kind::TV_TUNER, "ITE IT9135 (DVB-T)",                  "dvb_usb_it913x", "dvb-usb-it9135-02.fw",      "DVB-T"},
    {0x10C4, 0x818A, true,  Kind::FM_RADIO, "Silicon Labs Si470x (rádio FM USB)",  "radio-si470x", "",                           "FM 76–108 MHz + RDS"},
    {0x077D, 0x627A, true,  Kind::FM_RADIO, "Griffin radioSHARK",                  "radio-shark", "",                            "AM/FM"},
    // ---------------- TV digital brasileira ISDB-T / SBTVD-T USB (drivers Linux dvb-usb/siano)
    {0x187F, 0x0201, true,  Kind::TV_TUNER, "Siano SMS1130 (ISDB-T / SBTVD-T)",    "smsusb",         "isdbt_nova_12mhz_b0.inp",  "ISDB-T Brasil 1-seg/Full-seg"},
    {0x187F, 0x0202, true,  Kind::TV_TUNER, "Siano SMS2270 (ISDB-T / SBTVD-T)",    "smsusb",         "isdbt_rio.inp",            "ISDB-T Brasil 1-seg/Full-seg"},
    {0x10B8, 0x1E14, true,  Kind::TV_TUNER, "DiBcom DiB8000 (ISDB-T / SBTVD-T)",   "dvb_usb_dib0700","dvb-usb-dib0700-1.20.fw",  "ISDB-T Brasil 6 MHz"},
    {0x1F4D, 0xD220, true,  Kind::TV_TUNER, "Geniatech/MyGica S870 (ISDB-T)",      "dvb_usb_dib0700","dvb-usb-dib0700-1.20.fw",  "ISDB-T Brasil Full-seg"},
};

// Frequencia central (kHz) do canal ISDB-T / SBTVD-T no Brasil (ABNT NBR 15601, faixa de 6 MHz + 1/7 MHz = 143 kHz).
// VHF alto: canais 7..13 (177,143..213,143 MHz). UHF: canais 14..51 (473,143..695,143 MHz). Retorna 0 se invalido.
inline uint32_t isdbt_br_channel_khz(int ch) {
    if (ch >= 7 && ch <= 13)  return 177143u + static_cast<uint32_t>(ch - 7)  * 6000u;
    if (ch >= 14 && ch <= 51) return 473143u + static_cast<uint32_t>(ch - 14) * 6000u;
    return 0;
}

inline const Chip* lookup(bool usb, uint16_t vid, uint16_t pid) {
    for (const Chip& c : CHIPS) if (c.usb == usb && c.vid == vid && c.pid == pid) return &c;
    return nullptr;
}

// Classificacao por classe quando o ID nao esta na tabela.
inline Kind classify_usb(const UsbDevRecord& r, const Chip** chip_out = nullptr) {
    const Chip* c = lookup(true, r.vid, r.pid);
    if (chip_out) *chip_out = c;
    if (c) return c->kind;
    // Bluetooth HCI: classe "Wireless Controller" E0, subclasse 01, protocolo 01
    if ((r.dev_class == 0xE0 && r.dev_sub == 0x01 && r.dev_proto == 0x01) ||
        (r.if_class == 0xE0 && r.if_sub == 0x01 && r.if_proto == 0x01)) return Kind::BLUETOOTH;
    if (r.vid == 0x2040) return Kind::TV_TUNER;     // Hauppauge WinTV (toda a linha USB)
    return Kind::NONE;
}

inline Kind classify_pci(uint8_t cls, uint8_t sub, uint16_t vid, uint16_t did, const Chip** chip_out = nullptr) {
    const Chip* c = lookup(false, vid, did);
    if (chip_out) *chip_out = c;
    if (c) return c->kind;
    if (cls == 0x02 && sub == 0x80) return Kind::WIFI;             // rede "outra": Wi-Fi na pratica
    if (cls == 0x0D && sub == 0x11) return Kind::BLUETOOTH;        // controlador sem fio Bluetooth
    if (cls == 0x04 && sub == 0x00) return Kind::TV_TUNER;         // captura de video (placas de TV)
    return Kind::NONE;
}

inline bool is_wifi(Kind k) { return k == Kind::WIFI || k == Kind::WIFI_BT_COMBO; }
inline bool is_bt(Kind k)   { return k == Kind::BLUETOOTH || k == Kind::WIFI_BT_COMBO; }
inline bool is_tv(Kind k)   { return k == Kind::TV_TUNER || k == Kind::SDR; }
inline bool is_radio(Kind k){ return k == Kind::FM_RADIO || k == Kind::SDR; }

} // namespace wdb

