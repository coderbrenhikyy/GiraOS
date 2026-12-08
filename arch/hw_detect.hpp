#pragma once
// GiraOS Elite v1.4 — Inventario real e deteccao automatica de hardware.
//
// Varre os barramentos e tabelas reais expostos ao kernel (PCI/PCIe, ACPI,
// SMBIOS, CPUID/MIDR, GOP, USB xHCI, NVMe, audio, rede e entrada) sem presumir
// nem inventar dispositivos ausentes. Usado por:
//   * kernel/driver_mgr.hpp (casamento de drivers, download/instalacao e
//     otimizacao automatica para o dispositivo detectado);
//   * ui/device_class.hpp (adaptacao da interface por categoria de dispositivo);
//   * Ajustes > Dispositivos e Drivers e comando 'drivers' / 'hw' do Terminal.
#include "pci_access.hpp"
#include "acpi.hpp"
#include "soc.hpp"
#include "hal.hpp"
#include "power.hpp"
#include "wireless_db.hpp"
#include "../include/boot_info.hpp"
#include "../kernel/block.hpp"

namespace hw {

enum class Category : uint8_t {
    CPU = 0, GPU, NET_ETH, NET_WIFI, STORAGE, USB, AUDIO, INPUT,
    BLUETOOTH, CAMERA, DISPLAY, POWER, TV_RADIO, OTHER
};

enum class DriverState : uint8_t {
    ACTIVE = 0,       // driver nativo carregado e ativo
    FIRMWARE,         // gerenciado pelo firmware UEFI (modo firmware)
    BUILTIN_READY,    // driver embutido compativel disponivel
    ONLINE_PKG,       // perfil/pacote .gdrv baixado e instalado
    NO_DRIVER         // hardware detectado sem driver nativo bare-metal
};

// Categoria fisica detectada (SMBIOS Chassis + ACPI FADT PM_Profile + tela/toque).
enum class FormFactor : uint8_t {
    UNKNOWN = 0, DESKTOP, NOTEBOOK, TABLET, PHONE, TV, HYBRID, VM
};

struct DeviceEntry {
    Category    cat = Category::OTHER;
    DriverState state = DriverState::NO_DRIVER;
    uint16_t    vendor = 0;
    uint16_t    device = 0;
    uint8_t     bus = 0, dev = 0, fn = 0;
    uint8_t     cls = 0, subcls = 0, progif = 0;
    bool        is_pci = false;
    bool        optimized = false;
    char        name[64] = "";
    char        driver[40] = "";
    char        hw_id[28] = "";   // ex.: "pci:8086:100e" ou "soc:broadcom"
};

inline const char* cat_name(Category c) {
    switch (c) {
        case Category::CPU:       return "Processador";
        case Category::GPU:       return "Vídeo / GPU";
        case Category::NET_ETH:   return "Rede Ethernet";
        case Category::NET_WIFI:  return "Rede Wi-Fi";
        case Category::STORAGE:   return "Armazenamento";
        case Category::USB:       return "USB";
        case Category::AUDIO:     return "Áudio";
        case Category::INPUT:     return "Entrada";
        case Category::BLUETOOTH: return "Bluetooth";
        case Category::CAMERA:    return "Câmera";
        case Category::DISPLAY:   return "Monitor / Tela";
        case Category::POWER:     return "Energia / Bateria";
        case Category::TV_RADIO:  return "Rádio / TV";
        default:                  return "Periférico";
    }
}

inline const char* state_name(DriverState s) {
    switch (s) {
        case DriverState::ACTIVE:        return "Ativo (nativo)";
        case DriverState::FIRMWARE:      return "Ativo (UEFI)";
        case DriverState::BUILTIN_READY: return "Disponível";
        case DriverState::ONLINE_PKG:    return "Instalado (.gdrv)";
        default:                         return "Sem driver nativo";
    }
}

inline const char* form_name(FormFactor f) {
    switch (f) {
        case FormFactor::DESKTOP:  return "Computador desktop";
        case FormFactor::NOTEBOOK: return "Notebook";
        case FormFactor::TABLET:   return "Tablet";
        case FormFactor::PHONE:    return "Celular";
        case FormFactor::TV:       return "Televisão";
        case FormFactor::HYBRID:   return "Dispositivo híbrido";
        case FormFactor::VM:       return "Máquina virtual";
        default:                   return "Plataforma genérica";
    }
}

inline const char* vendor_name(uint16_t v) {
    switch (v) {
        case 0x8086: return "Intel";
        case 0x1022: return "AMD";
        case 0x1002: return "AMD/ATI";
        case 0x10DE: return "NVIDIA";
        case 0x10EC: return "Realtek";
        case 0x14E4: return "Broadcom";
        case 0x168C: case 0x17CB: case 0x5143: return "Qualcomm";
        case 0x1AF4: return "VirtIO (Red Hat)";
        case 0x1234: return "QEMU/Bochs";
        case 0x1B36: return "Red Hat/QEMU";
        case 0x144D: return "Samsung";
        case 0x15B7: return "SanDisk/WD";
        case 0xC0A9: return "Micron/Crucial";
        case 0x106B: return "Apple";
        case 0x14C3: return "MediaTek";
        case 0x80EE: return "VirtualBox";
        case 0x15AD: return "VMware";
        default:     return "PCI";
    }
}

inline void fmt_hex4(uint16_t v, char* out, size_t cap) {
    static constexpr char H[] = "0123456789abcdef";
    char s[5] = {H[(v >> 12) & 15], H[(v >> 8) & 15], H[(v >> 4) & 15], H[v & 15], 0};
    kstd::strcat_safe(out, s, cap);
}

inline void fmt_pci_id(uint16_t v, uint16_t d, char* out, size_t cap) {
    kstd::strcpy_safe(out, "pci:", cap);
    fmt_hex4(v, out, cap);
    kstd::strcat_safe(out, ":", cap);
    fmt_hex4(d, out, cap);
}

inline Category classify_pci(uint8_t cls, uint8_t sub, uint8_t pi, uint16_t v, uint16_t d) {
    if (cls == 0x02) {
        if (sub == 0x80 || (v == 0x8086 && (d == 0x2723 || d == 0x2725 || d == 0x51F0 || d == 0x24FB)) ||
            v == 0x168C || v == 0x14C3) return Category::NET_WIFI;
        return Category::NET_ETH;
    }
    if (cls == 0x01) return Category::STORAGE;
    if (cls == 0x03) return Category::GPU;
    if (cls == 0x04) {
        if (sub == 0x00) return Category::TV_RADIO;  // captura de video / TV
        return Category::AUDIO;
    }
    if (cls == 0x0C && sub == 0x03) return Category::USB;
    if (cls == 0x09) return Category::INPUT;
    if (cls == 0x0D && sub == 0x11) return Category::BLUETOOTH;
    if (v == 0x1AF4 && (d == 0x1052)) return Category::INPUT;
    if (v == 0x1AF4 && (d == 0x1050)) return Category::GPU;
    if (v == 0x1AF4 && (d == 0x1041 || d == 0x1000)) return Category::NET_ETH;
    if (v == 0x1AF4 && (d == 0x1042 || d == 0x1001)) return Category::STORAGE;
    (void)pi;
    return Category::OTHER;
}

inline const char* pci_device_desc(const pci::Device& d) {
    if (d.vendor == 0x1AF4) {
        switch (d.device) {
            case 0x1000: case 0x1041: return "VirtIO Ethernet";
            case 0x1001: case 0x1042: return "VirtIO Bloco";
            case 0x1050: return "VirtIO GPU";
            case 0x1052: return "VirtIO Entrada (teclado/tablet)";
            case 0x1059: return "VirtIO Áudio";
            default: return "Dispositivo VirtIO";
        }
    }
    if (d.vendor == 0x8086) {
        switch (d.device) {
            case 0x100E: return "Intel 82540EM Gigabit Ethernet";
            case 0x100F: return "Intel 82545EM Gigabit Ethernet";
            case 0x10D3: return "Intel 82574L Gigabit Ethernet";
            case 0x153A: case 0x15B7: case 0x15B8: return "Intel I217/I219 Ethernet";
            case 0x1616: return "Intel HD Graphics 5500 (Broadwell-U)";
            case 0x160C: return "Intel Broadwell-U HDMI Áudio";
            case 0x9CA0: return "Intel Wildcat Point-LP HD Audio (ALC3234)";
            case 0x9CA2: return "Intel Wildcat Point-LP SMBus";
            case 0x2668: case 0x293E: return "Intel HD Audio (ICH)";
            case 0x2415: return "Intel AC'97 Áudio";
            case 0x2723: case 0x2725: case 0x51F0: return "Intel Wi-Fi 6/6E (AX200/AX210)";
            default: break;
        }
    }
    if (d.vendor == 0x1B36 && d.device == 0x000D) return "QEMU xHCI USB 3.0";
    if (d.vendor == 0x1B36 && d.device == 0x0010) return "QEMU NVMe PCIe";
    if (d.vendor == 0x1234 && d.device == 0x1111) return "QEMU/Bochs VGA Linear";
    if (d.cls == 0x01 && d.subcls == 0x08 && d.progif == 0x02) return "Controlador NVMe PCIe";
    if (d.cls == 0x01 && d.subcls == 0x06) return "Controlador SATA AHCI";
    if (d.cls == 0x0C && d.subcls == 0x03 && d.progif == 0x30) return "Controlador USB 3.x xHCI";
    if (d.cls == 0x0C && d.subcls == 0x03 && d.progif == 0x20) return "Controlador USB 2.0 EHCI";
    if (d.cls == 0x0C && d.subcls == 0x03) return "Controlador USB";
    if (d.cls == 0x04 && d.subcls == 0x03) return "Controlador HD Audio";
    if (d.cls == 0x04 && d.subcls == 0x01) return "Controlador de Áudio";
    if (d.cls == 0x02 && d.subcls == 0x00) return "Adaptador Ethernet";
    if (d.cls == 0x02 && d.subcls == 0x80) return "Adaptador Wi-Fi";
    if (d.cls == 0x03) return "Adaptador de Vídeo";
    return nullptr;
}

// v1.9: radio detectado (Wi-Fi, Bluetooth, TV, radio FM/SDR) com a ficha do chip.
struct RadioDev {
    wdb::Kind        kind = wdb::Kind::NONE;
    bool             usb = false;
    uint16_t         vid = 0, pid = 0;
    const wdb::Chip* chip = nullptr;     // nullptr = reconhecido so pela classe
    char             name[64] = "";
    char             hw_id[28] = "";
};

class Inventory {
public:
    static constexpr size_t MAX_DEVS = 64;
    static constexpr int MAX_RADIOS = 16;
    int radio_count() const { return nradio_; }
    const RadioDev& radio(int i) const { return radio_[i]; }
    int radio_count_of(bool (*pred)(wdb::Kind)) const { int n = 0; for (int i = 0; i < nradio_; ++i) if (pred(radio_[i].kind)) ++n; return n; }

    void scan(const BootInfo& bi, bool fw_mode) {
        count_ = 0; nradio_ = 0;
        has_wifi_hw_ = has_bt_hw_ = has_camera_hw_ = has_battery_ = has_tv_hw_ = false;
        has_eth_hw_ = has_nvme_hw_ = has_xhci_hw_ = has_audio_hw_ = false;
        fw_mode_ = fw_mode;

        soc_ = soc::classify(bi.smbios_cpu, bi.smbios_maker, bi.smbios_product,
                             (bi.midr >> 24) & 0xFF, (bi.midr >> 4) & 0xFFF);

        // 1. Determina categoria fisica real (ACPI FADT PM_Profile + SMBIOS Chassis + SoC)
        pm_profile_ = acpi_pm_profile(bi.acpi_rsdp);
        form_ = detect_form_factor(bi, pm_profile_, soc_);

        // 2. CPU / SoC
        {
            DeviceEntry e{};
            e.cat = Category::CPU;
            e.state = DriverState::ACTIVE;
            kstd::strcpy_safe(e.name, bi.cpu_vendor[0] ? bi.cpu_vendor : hal::arch_name(), sizeof(e.name));
            kstd::strcpy_safe(e.driver, hal::arch_name(), sizeof(e.driver));
            kstd::strcpy_safe(e.hw_id, "arch:", sizeof(e.hw_id));
            kstd::strcat_safe(e.hw_id, bi.arch == CpuArch::ARM64 ? "arm64" : (bi.arch == CpuArch::ARM32 ? "armv7" : "x86_64"), sizeof(e.hw_id));
            e.optimized = true;
            add(e);
        }

        // 3. Tela / GOP
        {
            DeviceEntry e{};
            e.cat = Category::DISPLAY;
            e.state = bi.fb.base_addr ? DriverState::ACTIVE : DriverState::FIRMWARE;
            kstd::strcpy_safe(e.name, "Monitor GOP ", sizeof(e.name));
            kstd::cat_u64(e.name, bi.fb.width, sizeof(e.name));
            kstd::strcat_safe(e.name, "x", sizeof(e.name));
            kstd::cat_u64(e.name, bi.fb.height, sizeof(e.name));
            kstd::strcpy_safe(e.driver, bi.fb.base_addr ? "Compositor VRAM linear" : "UEFI GOP.Blt", sizeof(e.driver));
            kstd::strcpy_safe(e.hw_id, bi.fb.base_addr ? "disp:gop-linear" : "disp:gop-blt", sizeof(e.hw_id));
            e.optimized = true;
            add(e);
        }

        // 4. Varredura real do barramento PCI/PCIe (ignora pontes host/ISA genericas)
        if (pci::ConfigAccess* pa = pci::system_access(bi)) {
            pci::for_each(*pa, [&](const pci::Device& d) {
                if (d.cls == 0x06) return; // pontes PCI/host/ISA
                Category cat = classify_pci(d.cls, d.subcls, d.progif, d.vendor, d.device);
                const wdb::Chip* chip = nullptr;
                wdb::Kind wk = wdb::classify_pci(d.cls, d.subcls, d.vendor, d.device, &chip);
                if (wdb::is_wifi(wk)) cat = Category::NET_WIFI;
                else if (wdb::is_bt(wk)) cat = Category::BLUETOOTH;
                else if (wdb::is_tv(wk)) cat = Category::TV_RADIO;
                DeviceEntry e{};
                e.cat = cat;
                e.vendor = d.vendor;
                e.device = d.device;
                e.bus = d.bus; e.dev = d.dev; e.fn = d.fn;
                e.cls = d.cls; e.subcls = d.subcls; e.progif = d.progif;
                e.is_pci = true;
                fmt_pci_id(d.vendor, d.device, e.hw_id, sizeof(e.hw_id));

                if (chip) {
                    kstd::strcpy_safe(e.name, chip->name, sizeof(e.name));
                } else if (const char* desc = pci_device_desc(d)) {
                    kstd::strcpy_safe(e.name, desc, sizeof(e.name));
                } else {
                    kstd::strcpy_safe(e.name, vendor_name(d.vendor), sizeof(e.name));
                    kstd::strcat_safe(e.name, " ", sizeof(e.name));
                    kstd::strcat_safe(e.name, cat_name(cat), sizeof(e.name));
                }

                // Determina driver real vinculado
                if (cat == Category::NET_ETH) {
                    has_eth_hw_ = true;
                    if (fw_mode) { e.state = DriverState::FIRMWARE; kstd::strcpy_safe(e.driver, "UEFI SNP", sizeof(e.driver)); }
                    else if (d.vendor == 0x1AF4 && (d.device == 0x1041 || d.device == 0x1000)) { e.state = DriverState::ACTIVE; kstd::strcpy_safe(e.driver, "virtio-net", sizeof(e.driver)); e.optimized = true; }
                    else if (d.vendor == 0x8086 && (d.device == 0x100E || d.device == 0x100F || d.device == 0x1004 || d.device == 0x10D3 || d.device == 0x10EA || d.device == 0x153A || d.device == 0x15B7 || d.device == 0x15B8)) {
                        e.state = DriverState::ACTIVE; kstd::strcpy_safe(e.driver, "Intel Gigabit Ethernet nativo", sizeof(e.driver)); e.optimized = true;
                    } else { e.state = DriverState::NO_DRIVER; kstd::strcpy_safe(e.driver, "nenhum (use modo UEFI)", sizeof(e.driver)); }
                } else if (cat == Category::NET_WIFI) {
                    has_wifi_hw_ = true;
                    if (wdb::is_bt(wk)) has_bt_hw_ = true;   // combo: a metade BT costuma aparecer no USB interno
                    e.state = fw_mode ? DriverState::FIRMWARE : DriverState::NO_DRIVER;
                    kstd::strcpy_safe(e.driver, fw_mode ? "UEFI SNP (se houver)" : (chip ? chip->driver : "requer firmware Wi-Fi"), sizeof(e.driver));
                } else if (cat == Category::STORAGE) {
                    if (d.cls == 0x01 && d.subcls == 0x08 && d.progif == 0x02) {
                        has_nvme_hw_ = true;
                        e.state = fw_mode ? DriverState::FIRMWARE : (hal::nvme_bus() ? DriverState::ACTIVE : DriverState::BUILTIN_READY);
                        kstd::strcpy_safe(e.driver, fw_mode ? "UEFI BlockIO" : "NVMe nativo", sizeof(e.driver));
                        e.optimized = !fw_mode && hal::nvme_bus() != nullptr;
                    } else if (d.cls == 0x01 && d.subcls == 0x06 && d.progif == 0x01) {
                        // [v2.6] AHCI tem driver nativo (arch/ahci.hpp); antes aparecia como "sem driver"
                        int sata = 0;
                        for (int k = 0; k < block::manager().count(); ++k)
                            if (block::Device* bd = block::manager().get(k)) if (bd->bus == block::BusType::AHCI_SATA) ++sata;
                        e.state = fw_mode ? DriverState::FIRMWARE : (sata ? DriverState::ACTIVE : DriverState::BUILTIN_READY);
                        kstd::strcpy_safe(e.driver, fw_mode ? "UEFI BlockIO" : (sata ? "AHCI nativo" : "AHCI nativo (sem disco)"), sizeof(e.driver));
                        e.optimized = !fw_mode && sata > 0;
                    } else if (d.cls == 0x01 && (d.subcls == 0x01 || d.subcls == 0x04)) {
                        // Dell/Intel: "SATA Operation" em ATA (IDE legado) ou RAID (Intel RST) esconde o AHCI
                        e.state = fw_mode ? DriverState::FIRMWARE : DriverState::NO_DRIVER;
                        kstd::strcpy_safe(e.driver, fw_mode ? "UEFI BlockIO" :
                                          (d.subcls == 0x01 ? "AVISO: SATA em modo ATA/IDE; mude para AHCI no setup (F2)" : "AVISO: SATA em modo RAID/RST; mude para AHCI no setup (F2)"), sizeof(e.driver));
                    } else {
                        e.state = fw_mode ? DriverState::FIRMWARE : DriverState::NO_DRIVER;
                        kstd::strcpy_safe(e.driver, fw_mode ? "UEFI BlockIO" : "sem driver nativo", sizeof(e.driver));
                    }
                } else if (cat == Category::USB) {
                    if (d.progif == 0x30) {
                        has_xhci_hw_ = true;
                        e.state = fw_mode ? DriverState::FIRMWARE : DriverState::ACTIVE;
                        kstd::strcpy_safe(e.driver, fw_mode ? "UEFI USB" : "xHCI nativo", sizeof(e.driver));
                        e.optimized = !fw_mode;
                    } else {
                        e.state = fw_mode ? DriverState::FIRMWARE : DriverState::NO_DRIVER;
                        kstd::strcpy_safe(e.driver, fw_mode ? "UEFI USB" : "UHCI/EHCI (modo UEFI)", sizeof(e.driver));
                    }
                } else if (cat == Category::AUDIO) {
                    has_audio_hw_ = true;
                    bool active = hal::audio_sink() != nullptr;
                    if (d.subcls == 0x03) { e.state = active ? DriverState::ACTIVE : DriverState::BUILTIN_READY; kstd::strcpy_safe(e.driver, "Intel HDA nativo", sizeof(e.driver)); e.optimized = active; }
                    else if (d.vendor == 0x8086 && d.device == 0x2415) { e.state = active ? DriverState::ACTIVE : DriverState::BUILTIN_READY; kstd::strcpy_safe(e.driver, "AC'97 nativo", sizeof(e.driver)); e.optimized = active; }
                    else { e.state = DriverState::NO_DRIVER; kstd::strcpy_safe(e.driver, "sem driver nativo", sizeof(e.driver)); }
                } else if (cat == Category::GPU) {
                    e.state = bi.fb.base_addr ? DriverState::ACTIVE : DriverState::FIRMWARE;
                    kstd::strcpy_safe(e.driver, bi.fb.base_addr ? "GOP Linear + SIMD" : "UEFI GOP.Blt", sizeof(e.driver));
                    e.optimized = bi.fb.base_addr != 0;
                } else if (cat == Category::INPUT) {
                    e.state = fw_mode ? DriverState::FIRMWARE : DriverState::ACTIVE;
                    kstd::strcpy_safe(e.driver, fw_mode ? "UEFI HID" : "virtio-input", sizeof(e.driver));
                    e.optimized = true;
                } else if (cat == Category::BLUETOOTH) {
                    has_bt_hw_ = true;
                    e.state = DriverState::NO_DRIVER;
                    kstd::strcpy_safe(e.driver, "sem pilha Bluetooth", sizeof(e.driver));
                } else if (cat == Category::TV_RADIO) {
                    has_tv_hw_ = true;
                    e.state = DriverState::NO_DRIVER;
                    kstd::strcpy_safe(e.driver, "sem driver TV/Rádio", sizeof(e.driver));
                } else {
                    e.state = DriverState::NO_DRIVER;
                    kstd::strcpy_safe(e.driver, "genérico", sizeof(e.driver));
                }
                if (wk != wdb::Kind::NONE) add_radio(wk, false, d.vendor, d.device, chip, e.name, e.hw_id);
                add(e);
            }, 8);
        } else {
            // Simulador hospedeiro ou plataforma sem PCI direto: reporta apenas subsistemas reais da HAL
            if (hal::net_nic()) {
                has_eth_hw_ = true;
                DeviceEntry e{};
                e.cat = Category::NET_ETH;
                e.state = DriverState::ACTIVE;
                e.vendor = 0x1AF4; e.device = 0x1041;
                kstd::strcpy_safe(e.name, hal::net_nic()->name(), sizeof(e.name));
                kstd::strcpy_safe(e.driver, "virtio-net", sizeof(e.driver));
                kstd::strcpy_safe(e.hw_id, "pci:1af4:1041", sizeof(e.hw_id));
                e.optimized = true;
                add(e);
            }
            if (hal::audio_sink()) {
                has_audio_hw_ = true;
                DeviceEntry e{};
                e.cat = Category::AUDIO;
                e.state = DriverState::ACTIVE;
                kstd::strcpy_safe(e.name, hal::audio_sink()->name(), sizeof(e.name));
                kstd::strcpy_safe(e.driver, "Mixer PCM", sizeof(e.driver));
                kstd::strcpy_safe(e.hw_id, "audio:pcm48k", sizeof(e.hw_id));
                e.optimized = true;
                add(e);
            }
        }

        // 4b. v1.9: USB — inventario do firmware (BootInfo, antes de ExitBootServices) e do
        //     xHCI nativo, sem duplicar o mesmo VID:PID. Classifica Bluetooth/Wi-Fi/TV/radio.
        {
            UsbDevRecord recs[MAX_USB_RECORDS * 2];
            int nr = 0;
            for (uint32_t i = 0; i < bi.usb_fw_count && i < MAX_USB_RECORDS; ++i) recs[nr++] = bi.usb_fw[i];
            nr += hal::usb_devices(recs + nr, static_cast<int>(MAX_USB_RECORDS));
            usb_seen_ = 0;
            for (int i = 0; i < nr; ++i) {
                bool dup = false;
                for (int j = 0; j < i && !dup; ++j) {
                    if (recs[j].vid != recs[i].vid || recs[j].pid != recs[i].pid) continue;
                    // mesmo dispositivo: so conta de novo se esta interface muda a classificacao
                    dup = wdb::classify_usb(recs[j]) == wdb::classify_usb(recs[i]) || wdb::classify_usb(recs[i]) == wdb::Kind::NONE;
                }
                if (dup) continue;
                ++usb_seen_;
                const wdb::Chip* chip = nullptr;
                wdb::Kind wk = wdb::classify_usb(recs[i], &chip);
                if (wk == wdb::Kind::NONE) continue;
                DeviceEntry e{};
                e.cat = wdb::is_wifi(wk) ? Category::NET_WIFI : (wdb::is_bt(wk) ? Category::BLUETOOTH : Category::TV_RADIO);
                e.vendor = recs[i].vid; e.device = recs[i].pid;
                kstd::strcpy_safe(e.hw_id, "usb:", sizeof(e.hw_id));
                char hx[12]; fmt_pci_id(recs[i].vid, recs[i].pid, hx, sizeof(hx));
                kstd::strcat_safe(e.hw_id, hx, sizeof(e.hw_id));
                kstd::strcpy_safe(e.name, chip ? chip->name : (wk == wdb::Kind::BLUETOOTH ? "Adaptador Bluetooth USB (HCI)" : "Sintonizador de TV USB"), sizeof(e.name));
                e.state = DriverState::NO_DRIVER;
                kstd::strcpy_safe(e.driver, chip ? chip->driver : "Bluetooth USB HCI (genérico)", sizeof(e.driver));
                if (wdb::is_wifi(wk)) has_wifi_hw_ = true;
                if (wdb::is_bt(wk)) has_bt_hw_ = true;
                if (wdb::is_tv(wk) || wdb::is_radio(wk)) has_tv_hw_ = true;
                add_radio(wk, true, recs[i].vid, recs[i].pid, chip, e.name, e.hw_id);
                add(e);
            }
        }

        // 5. Dispositivos de entrada ativos reportados pela HAL
        {
            DeviceEntry e{};
            e.cat = Category::INPUT;
            e.state = fw_mode ? DriverState::FIRMWARE : DriverState::ACTIVE;
            kstd::strcpy_safe(e.name, hal::hw_bus_info(), sizeof(e.name));
            kstd::strcpy_safe(e.driver, fw_mode ? "UEFI HID/Console" : "Thread Entrada 2 ms", sizeof(e.driver));
            kstd::strcpy_safe(e.hw_id, "input:system", sizeof(e.hw_id));
            e.optimized = true;
            add(e);
        }

        // 6. Bateria / Energia real (SMBIOS Tipo 22, ACPI DSDT/SSDT, UEFI Battery Protocol, DTS)
        {
            const auto& ps = power::manager().snapshot();
            has_battery_ = ps.has_battery;
            DeviceEntry e{};
            e.cat = Category::POWER;
            if (ps.has_battery) {
                e.state = ps.source == power::Source::UEFI_BATTERY_PROTO ? DriverState::FIRMWARE : DriverState::ACTIVE;
                kstd::strcpy_safe(e.name, ps.model[0] ? ps.model : "Bateria do sistema", sizeof(e.name));
                kstd::strcpy_safe(e.driver, power::source_name(ps.source), sizeof(e.driver));
                kstd::strcpy_safe(e.hw_id, ps.source == power::Source::SMBIOS_TYPE22 ? "smbios:bat22" : "acpi:pnp0c0a", sizeof(e.hw_id));
            } else {
                e.state = DriverState::ACTIVE;
                kstd::strcpy_safe(e.name, "Alimentação AC (sem bateria)", sizeof(e.name));
                kstd::strcpy_safe(e.driver, "Gestor de Energia v1.5", sizeof(e.driver));
                kstd::strcpy_safe(e.hw_id, "power:ac", sizeof(e.hw_id));
            }
            e.optimized = true;
            add(e);
            if (ps.has_ec) {
                DeviceEntry ec{};
                ec.cat = Category::POWER;
                ec.state = DriverState::FIRMWARE;
                kstd::strcpy_safe(ec.name, "Controlador Embarcado ACPI (EC)", sizeof(ec.name));
                kstd::strcpy_safe(ec.driver, "ACPI PNP0C09/ECDT", sizeof(ec.driver));
                kstd::strcpy_safe(ec.hw_id, "acpi:pnp0c09", sizeof(ec.hw_id));
                add(ec);
            }
            if (ps.has_lid) {
                DeviceEntry lid{};
                lid.cat = Category::POWER;
                lid.state = DriverState::FIRMWARE;
                kstd::strcpy_safe(lid.name, "Sensor de Tampa (Lid Switch)", sizeof(lid.name));
                kstd::strcpy_safe(lid.driver, "ACPI PNP0C0D", sizeof(lid.driver));
                kstd::strcpy_safe(lid.hw_id, "acpi:pnp0c0d", sizeof(lid.hw_id));
                add(lid);
            }
        }
    }

    size_t count() const { return count_; }
    const DeviceEntry& at(size_t i) const { return devs_[i]; }
    DeviceEntry& at_mut(size_t i) { return devs_[i]; }
    FormFactor form_factor() const { return form_; }
    const soc::Info& soc_info() const { return soc_; }
    uint8_t pm_profile() const { return pm_profile_; }

    bool has_eth() const { return has_eth_hw_; }
    bool has_wifi() const { return has_wifi_hw_; }
    bool has_bt() const { return has_bt_hw_; }
    bool has_camera() const { return has_camera_hw_; }
    bool has_audio() const { return has_audio_hw_; }
    bool has_nvme() const { return has_nvme_hw_; }
    bool has_xhci() const { return has_xhci_hw_; }
    bool has_battery() const { return has_battery_; }
    bool has_tv() const { return has_tv_hw_; }

    size_t active_drivers() const {
        size_t n = 0;
        for (size_t i = 0; i < count_; ++i)
            if (devs_[i].state == DriverState::ACTIVE || devs_[i].state == DriverState::FIRMWARE || devs_[i].state == DriverState::ONLINE_PKG) ++n;
        return n;
    }

    bool matches_hw_id(const char* id) const {
        if (!id || !*id) return false;
        if (kstd::streq(id, "all") || kstd::streq(id, "*")) return true;
        for (size_t i = 0; i < count_; ++i)
            if (kstd::streq(devs_[i].hw_id, id)) return true;
        return false;
    }

    void mark_package_installed(const char* hw_id, const char* drv_name) {
        for (size_t i = 0; i < count_; ++i) {
            if (kstd::streq(devs_[i].hw_id, hw_id) || kstd::streq(hw_id, "all")) {
                devs_[i].optimized = true;
                if (drv_name && *drv_name && devs_[i].state != DriverState::ACTIVE) {
                    devs_[i].state = DriverState::ONLINE_PKG;
                    kstd::strcpy_safe(devs_[i].driver, drv_name, sizeof(devs_[i].driver));
                }
            }
        }
    }

private:
    static uint8_t acpi_pm_profile(uint64_t rsdp) {
        const uint8_t* f = acpi::find_table(rsdp, "FACP");
        if (!f || acpi::rd32(f + 4) < 46) return 0;
        return f[45]; // Preferred_PM_Profile: 1=Desktop, 2=Mobile, 3=Workstation, 8=Tablet
    }

    static FormFactor detect_form_factor(const BootInfo& bi, uint8_t pm, const soc::Info& si) {
        // SMBIOS Chassis Type (quando lido pelo carregador)
        if (bi.smbios_chassis) {
            switch (bi.smbios_chassis) {
                case 3: case 4: case 5: case 6: case 7: case 13: case 15: case 16: return FormFactor::DESKTOP;
                case 8: case 9: case 10: case 14: return FormFactor::NOTEBOOK;
                case 11: return FormFactor::PHONE;
                case 30: return FormFactor::TABLET;
                case 31: case 32: return FormFactor::HYBRID;
                default: break;
            }
        }
        if (pm == 2) return FormFactor::NOTEBOOK;
        if (pm == 8) return FormFactor::TABLET;
        if (si.vendor == soc::Vendor::VIRTUAL || soc::has(bi.smbios_product, "qemu") || soc::has(bi.firmware_vendor, "edk ii"))
            return FormFactor::VM;
        if (bi.fb.width >= 3840 && bi.fb.height >= 2160 && pm == 6) return FormFactor::TV;
        if (pm == 1 || pm == 3) return FormFactor::DESKTOP;
        return FormFactor::DESKTOP;
    }

    void add_radio(wdb::Kind k, bool usb, uint16_t v, uint16_t p, const wdb::Chip* c, const char* name, const char* id) {
        if (nradio_ >= MAX_RADIOS) return;
        RadioDev& r = radio_[nradio_++];
        r = RadioDev{};
        r.kind = k; r.usb = usb; r.vid = v; r.pid = p; r.chip = c;
        kstd::strcpy_safe(r.name, name, sizeof(r.name));
        kstd::strcpy_safe(r.hw_id, id, sizeof(r.hw_id));
    }
public:
    int usb_seen() const { return usb_seen_; }
private:
    void add(const DeviceEntry& e) {
        if (count_ < MAX_DEVS) devs_[count_++] = e;
    }

    DeviceEntry devs_[MAX_DEVS]{};
    size_t      count_ = 0;
    FormFactor  form_ = FormFactor::UNKNOWN;
    soc::Info   soc_{};
    uint8_t     pm_profile_ = 0;
    bool        fw_mode_ = false;
    bool        has_eth_hw_ = false, has_wifi_hw_ = false, has_bt_hw_ = false;
    bool        has_camera_hw_ = false, has_audio_hw_ = false, has_nvme_hw_ = false;
    bool        has_xhci_hw_ = false, has_battery_ = false, has_tv_hw_ = false;
    RadioDev    radio_[MAX_RADIOS]{};
    int         nradio_ = 0;
    int         usb_seen_ = 0;
};

inline Inventory& inventory() {
    static constinit Inventory inv{};
    return inv;
}

} // namespace hw

