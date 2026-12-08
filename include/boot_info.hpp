#pragma once
#include "versao.hpp"

#include "types.hpp"

// BootInfo::cfg_flags (giraos.cfg). teclado=abnt2|us define o layout inicial
// quando nao ha configuracao salva na NVRAM (a escolha salva sempre vence).
constexpr uint32_t CFG_KB_MASK = 3, CFG_KB_ABNT2 = 1, CFG_KB_US = 2;
// v1.3: rotacao=0|90|180|270 (bits 2-3 = quartos de volta no sentido horario).
constexpr uint32_t CFG_ROT_SHIFT = 2, CFG_ROT_MASK = 3u << CFG_ROT_SHIFT;
// v4.5 GiraLink L1: gira_link=off desliga o agente remoto (bit 4).
constexpr uint32_t CFG_GIRALINK_OFF = 1u << 4;

// Contrato entre o bootloader UEFI e o kernel (v1.0).

enum class CpuArch : uint32_t {
    UNKNOWN = 0,
    X86_64  = 1,
    ARM64   = 2,
    ARM32   = 3,
    RISCV64 = 4
};

// Modo de operacao escolhido pelo bootloader.
//  NATIVE  : ExitBootServices + drivers proprios (PS/2, virtio, HDA, serial).
//  FIRMWARE: Boot Services continuam ativos; teclado/mouse USB, disco e rede
//            vem dos drivers do proprio firmware UEFI (Raspberry Pi 4/5,
//            notebooks sem 8042, placas ARM com UEFI/U-Boot).
enum class BootMode : uint32_t { NATIVE = 0, FIRMWARE = 1 };

enum class PixelOrder : uint32_t {
    RGBX = 0,
    BGRX = 1
};

struct FramebufferInfo {
    uint64_t   base_addr;
    uint64_t   size_bytes;
    uint32_t   width;
    uint32_t   height;
    uint32_t   pixels_per_scanline;
    PixelOrder pixel_order;
    // GOP sem framebuffer linear (ex.: virtio-gpu, PixelBltOnly): base_addr = 0 e a imagem
    // vai por EFI_GRAPHICS_OUTPUT_PROTOCOL.Blt, que so existe no modo firmware.
    uint64_t   blt_gop;    // EFI_GRAPHICS_OUTPUT_PROTOCOL*, ou 0 se o framebuffer e linear
};

// Tipos EFI relevantes (UEFI 2.10, Tabela 7-6).
namespace EfiMem {
constexpr uint32_t RESERVED        = 0;
constexpr uint32_t LOADER_CODE     = 1;
constexpr uint32_t LOADER_DATA     = 2;
constexpr uint32_t BS_CODE         = 3;
constexpr uint32_t BS_DATA         = 4;
constexpr uint32_t RT_CODE         = 5;
constexpr uint32_t RT_DATA         = 6;
constexpr uint32_t CONVENTIONAL    = 7;
constexpr uint32_t UNUSABLE        = 8;
constexpr uint32_t ACPI_RECLAIM    = 9;
constexpr uint32_t ACPI_NVS        = 10;
constexpr uint32_t MMIO            = 11;
constexpr uint32_t MMIO_PORT       = 12;
constexpr uint32_t PAL_CODE        = 13;
constexpr uint32_t PERSISTENT      = 14;

// Somente tipos que sao RAM fisica real entram no total (MMIO nao!).
inline bool is_ram(uint32_t t) {
    return (t >= LOADER_CODE && t <= CONVENTIONAL) || t == ACPI_RECLAIM ||
           t == ACPI_NVS || t == PERSISTENT;
}
} // namespace EfiMem

struct MemoryRegion {
    uint64_t base;
    uint64_t pages;
    uint32_t efi_type;
    uint32_t usable; // 1 = livre para o kernel (EfiConventionalMemory)
};

struct WallTime {
    uint16_t year;
    uint8_t  month, day, hour, minute, second;
    uint8_t  valid;
    int16_t  efi_timezone; // minutos; 2047 = nao especificado
};

// Configuracoes persistidas na NVRAM (variavel UEFI "GiraOSEliteCfg").
// v2 (GiraOS 1.0): 32 bytes. Variaveis v1 (16 bytes) sao migradas.
struct PersistedSettings {
    uint32_t magic;          // 0x4743_4647 "GCFG"
    uint16_t version;
    int16_t  tz_offset_min;
    uint8_t  kb_layout;      // 0 = ABNT2, 1 = US
    uint8_t  accent;         // indice da cor de destaque
    uint8_t  show_fps;
    uint8_t  theme;          // 0 = escuro, 1 = claro
    uint8_t  wallpaper;      // indice do papel de parede
    uint8_t  ui_scale;       // 0 = automatica, 1 = 100%, 2 = 125%, 3 = 150%, 4 = 200%
    uint8_t  dock_magnify;   // ampliacao do dock (0 = desligada)
    uint8_t  volume;         // 0..100
    uint8_t  transparency;   // efeitos Mica/Acrylic
    uint8_t  animations;
    uint8_t  mouse_speed;    // 1..10
    uint8_t  ui_font;        // v3: 0 = Inter (contorno), 1 = GiraSans (autoral)
    uint8_t  touch_mode;     // v3: 0 = automatico, 1 = sempre, 2 = nunca
    uint8_t  search_engine;  // v4: 0 = Google, 1 = DuckDuckGo, 2 = Bing
    uint8_t  power_profile;  // v5: 0 = Equilibrado, 1 = Economia, 2 = Alto Desempenho
    uint8_t  night_light;    // v6: luz noturna 0 = desligada, 1..100 = intensidade
    uint8_t  color_filter;   // v6: 0 nenhum, 1 tons de cinza, 2 cores invertidas, 3 alto contraste, 4 deuteranopia
    uint8_t  night_mode;     // v7: 0 manual, 1 horario fixo, 2 por do sol
    uint8_t  night_from;     // v7: inicio em passos de 15 min (0..95)
    uint8_t  night_to;       // v7: fim em passos de 15 min (0..95)
    int8_t   night_lat;      // v7: latitude em graus (-90..90)
    uint8_t  night_lon_lo;   // v7: longitude em graus (int16, -180..180), byte baixo
    uint8_t  night_lon_hi;   //     byte alto
    uint8_t  zoom_smooth;    // v7: lupa com interpolacao bilinear (1) ou vizinho mais proximo (0)
    // v8 (GiraOS 2.3): +16 bytes (total 48 bytes; registros v1=16B e v2..v7=32B migrados).
    uint8_t  goose_enabled;  // v8: 0 = desligado, 1 = ativo no desktop
    uint8_t  console_wrap;   // v8: 1 = quebra por palavras no Console
    uint8_t  safe_mode_strikes; // v8: falhas consecutivas de boot (3 -> Modo Seguro)
    uint8_t  eco_mode;       // v8: perfil GiraEco (0 = adaptativo, 1 = maximo, 2 = ultra)
    uint8_t  giradrop_vis;   // v8: visibilidade GiraDrop (0 = desligado, 1 = contatos, 2 = todos)
    uint8_t  ram_wipe_lock;  // v8: 1 = limpa buffers sensiveis em Win+L
    uint8_t  reserved_v8[10];
};
static_assert(sizeof(PersistedSettings) == 48, "PersistedSettings deve ter 48 bytes");
constexpr uint32_t SETTINGS_MAGIC = 0x47434647u;

constexpr size_t MAX_MEM_REGIONS = 256;

// Arquivo/pasta lido do volume FAT de boot (EFI_SIMPLE_FILE_SYSTEM_PROTOCOL)
// antes do ExitBootServices. Os dados ficam em memoria EfiLoaderData, que o
// kernel nunca usa como heap, e sao copiados para /disco no OmniFS.
struct DiskEntry {
    char     path[240];   // relativo a raiz importada, separador '/', UTF-8
    uint64_t data;        // endereco fisico dos bytes (0 para pastas)
    uint64_t size;
    uint32_t is_dir;
    uint32_t truncated;   // 1 se o arquivo excedeu o limite e nao foi carregado
};

// v1.5: SMBIOS Tipo 22 (Portable Battery) lida pelo carregador UEFI.
struct SmbiosBattery {
    uint8_t  present;             // 1 se tabela SMBIOS Tipo 22 valida encontrada
    uint8_t  chemistry;           // 1=Other, 2=Unknown, 3=LeadAcid, 4=NiCd, 5=NiMH, 6=LiIon, 7=ZnAir, 8=LiPoly
    uint8_t  design_cap_mult;     // multiplicador SMBIOS 2.2+ (0 = 1)
    uint8_t  reserved;
    uint16_t design_cap_raw;      // capacidade nominal bruta (mWh)
    uint16_t design_volt_mv;      // tensao nominal (mV)
    uint32_t design_cap_mwh;      // design_cap_raw * mult (mWh)
    char     manufacturer[32];
    char     device_name[32];
    char     location[24];
};

// v1.5: leitura instantanea do EFI_BATTERY_CHARGING_PROTOCOL (quando exposto pelo firmware).
struct EfiBatterySnap {
    uint8_t  present;             // 1 se protocolo UEFI de bateria respondeu
    uint8_t  soc_pct;             // 0..100 (ou 0xFF desconhecido)
    uint8_t  charging;            // 1 carregando (corrente > 0)
    uint8_t  ac_online;           // 1 conectado a fonte externa
    int32_t  charge_current_ma;   // corrente (mA, positivo = carga, negativo = descarga)
    uint32_t rated_cap_mwh;       // capacidade nominal reportada pelo firmware (mWh)
};

// v1.9: dispositivo USB visto pelo firmware (EFI_USB_IO_PROTOCOL, um registro por interface).
struct UsbDevRecord {
    uint16_t vid, pid;
    uint8_t  dev_class, dev_sub, dev_proto;
    uint8_t  if_class, if_sub, if_proto, if_num, reserved;
};
constexpr uint32_t MAX_USB_RECORDS = 24;

struct BootInfo {
    uint64_t          magic;               // 0x474952414F53454C ("GIRAOSEL")
    CpuArch           arch;
    uint32_t          arm_exception_level; // 1 (EL1) ou 2 (EL2) em ARM64
    char              cpu_vendor[64];
    char              firmware_vendor[48];
    uint32_t          firmware_revision;
    uint32_t          gop_mode_count;
    uint64_t          kernel_image_base;
    uint64_t          kernel_image_size;
    uint64_t          boot_stack_ptr;      // SP real capturado em efi_main
    uint64_t          total_ram_bytes;     // somente tipos de RAM (sem MMIO)
    uint64_t          usable_ram_bytes;    // EfiConventionalMemory
    uint64_t          reclaimable_bytes;   // BootServices Code/Data
    uint32_t          region_count;
    uint32_t          regions_truncated;
    MemoryRegion      regions[MAX_MEM_REGIONS];
    FramebufferInfo   fb;
    uint64_t          acpi_rsdp;
    uint64_t          dtb_addr;
    uint64_t          runtime_services;    // EFI_RUNTIME_SERVICES* (modo fisico)
    WallTime          boot_time;           // RTC lido via GetTime() antes do EBS
    PersistedSettings saved_settings;
    uint32_t          settings_loaded;
    uint32_t          ebs_attempts;
    uint64_t          disk_entries;        // DiskEntry* (EfiLoaderData)
    uint32_t          disk_entry_count;
    uint32_t          disk_from_subdir;    // 1 = /giraos_disk, 0 = raiz do volume
    uint64_t          disk_total_bytes;
    uint32_t          disk_skipped;        // arquivos ignorados por limite
    uint32_t          disk_status;         // 0 ok, 1 sem SFS, 2 erro ao abrir volume
    // ---- v1.0
    BootMode          boot_mode;
    uint32_t          boot_mode_reason;    // ver boot_mode_reason_str()
    uint64_t          efi_system_table;    // EFI_SYSTEM_TABLE* (modo firmware)
    uint64_t          efi_image_handle;
    uint64_t          efi_boot_device;     // handle do volume de boot (gravacao em modo firmware)
    uint32_t          cfg_ui_scale;        // giraos.cfg: escala=100|125|150|200 (0 = auto)
    uint32_t          cfg_flags;           // CFG_* abaixo (giraos.cfg)
    // ---- v1.1: identificacao da plataforma (SMBIOS do firmware + MIDR)
    char              smbios_cpu[64];      // tipo 4: versao do processador ("Snapdragon(R) X Elite ...")
    char              smbios_maker[48];    // tipo 1: fabricante
    char              smbios_product[64];  // tipo 1: produto
    uint32_t          midr;                // MIDR_EL1 do nucleo de boot (ARM)
    uint32_t          dczid;               // DCZID_EL0 (ARM64)
    // ---- v1.2: semente do EFI_RNG_PROTOCOL (lida antes do ExitBootServices)
    uint8_t           rng_seed[64];
    uint32_t          rng_seed_len;        // 0 = firmware sem gerador
    // ---- v1.4: tipo de chassi SMBIOS (tipo 3, byte 5: desktop/notebook/tablet/hibrido)
    uint8_t           smbios_chassis;
    // ---- v1.5: bateria real (SMBIOS Tipo 22 + UEFI Battery Charging Protocol)
    SmbiosBattery     smbios_battery;
    EfiBatterySnap    efi_battery;
    // ---- v1.8.1: copia do proprio \EFI\BOOT\BOOTX64.EFI lida do volume de boot
    // (EfiLoaderData, preservada apos ExitBootServices) para o instalador gravar no disco.
    uint64_t          boot_efi_image;      // ponteiro (0 = indisponivel)
    uint64_t          boot_efi_size;
    // ---- v1.9: identidade da particao de boot (no HD do device path UEFI, tipo 4/subtipo 1)
    // usada pelo kernel para montar a ESP certa quando ha varios discos.
    uint8_t           boot_part_sig[16];   // GUID da particao (GPT) ou assinatura MBR nos 4 1os bytes
    uint8_t           boot_part_sig_type;  // 0 = desconhecido, 1 = MBR, 2 = GPT
    uint8_t           boot_part_reserved[7];
    uint64_t          boot_part_start;     // LBA inicial da particao de boot
    uint64_t          boot_part_size;      // setores
    // ---- v1.9: particao "GiraOS Data" (/disco) indicada por dados=<GUID> no giraos.cfg
    uint64_t          efi_data_device;     // handle SFS da particao de dados (0 = /disco na ESP)
    uint8_t           data_part_sig[16];   // GUID unico da particao de dados
    uint8_t           data_part_valid;     // 1 = /disco foi importado da particao de dados
    uint8_t           data_part_reserved[7];
    // ---- v1.9: inventario USB do firmware (antes de ExitBootServices)
    uint32_t          usb_fw_count;
    uint32_t          usb_fw_reserved;
    UsbDevRecord      usb_fw[MAX_USB_RECORDS];
    // ---- v2.6: conta criada pelo instalador (giraos.cfg: nome=, usuario=, hostname=, senha=, fuso=)
    char              cfg_name[48];
    char              cfg_user[32];
    char              cfg_host[32];
    char              cfg_pw[128];          // pbkdf2-sha256$iter$sal$chave (vazio = sem senha)
    int16_t           cfg_tz_min;
    uint8_t           cfg_tz_valid;
    uint8_t           cfg_dualboot;
    uint8_t           cfg_open_installer;   // v2.6: giraos.cfg instalador=1 (vindo do GiraOS Setup.exe, modo "substituir o Windows")
    uint8_t           cfg_reserved[3];
    // ---- v2.6: diagnostico (relatorio GiraOS-Logs/diagnostico-*.md)
    char              smbios_bios_vendor[32];   // SMBIOS tipo 0: fabricante do BIOS
    char              smbios_bios_version[32];  // tipo 0: versao (ex.: Dell "A17")
    char              smbios_bios_date[16];     // tipo 0: data
    char              smbios_serial[32];        // tipo 1: numero de serie (Service Tag na Dell)
    uint8_t           secure_boot;              // 0 desligado, 1 ligado, 0xFF desconhecido
    uint8_t           setup_mode;               // 1 = firmware em Setup Mode (sem PK)
    uint8_t           diag_reserved[2];
    uint32_t          uefi_revision;            // SystemTable->Hdr.Revision
    uint32_t          loader_log_len;
    char              loader_log[4096];         // registro do carregador UEFI (texto, linhas com \n)
};

inline const char* boot_mode_reason_str(uint32_t r) {
    switch (r) {
        case 1:  return "giraos.cfg: modo=nativo";
        case 2:  return "giraos.cfg: modo=firmware";
        case 3:  return "controlador PS/2 8042 presente";
        case 4:  return "sem 8042: entrada USB pelo firmware";
        case 5:  return "virtio-input detectado";
        case 6:  return "placa ARM sem virtio: entrada USB pelo firmware";
        case 7:  return "ExitBootServices recusado: modo firmware";
        case 8:  return "video so por Blt (ex.: virtio-gpu): modo firmware";
        case 9:  return "teclado/mouse/toque USB sem virtio: entrada pelo firmware";
        case 10: return "maquina virtual com HID USB em xHCI: driver xHCI nativo";
        default: return "padrao";
    }
}

extern "C" void kernel_main(BootInfo* boot_info);

