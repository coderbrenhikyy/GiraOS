// GiraOS Elite v1.0 — Bootloader UEFI 2.10 puro (x86_64, ARM64 e ARMv7).
#include "../include/boot_info.hpp"
#include "../include/efi.hpp"

namespace {
constinit BootInfo g_boot_info{};
alignas(16) uint8_t g_mmap_static[64 * 1024];

// Limite de resolucao escolhida automaticamente (giraos.cfg pode definir resolucao explicita).
constinit uint32_t g_max_w = 1920;
constinit uint32_t g_max_h = 1080;
constinit bool     g_res_explicit = false;

void con_print(EFI_SYSTEM_TABLE* st, const char16_t* msg) {
    if (st->ConOut) st->ConOut->OutputString(st->ConOut, reinterpret_cast<const uint16_t*>(msg));
}
void con_debug(EFI_SYSTEM_TABLE* st, bool verbose, const char16_t* msg) {
    if (verbose) con_print(st, msg);
}

// v2.6: registro do carregador, guardado em BootInfo::loader_log e gravado pelo kernel no
// relatorio de diagnostico (GiraOS-Logs/diagnostico-*.md). So memoria estatica: pode ser
// usado ate depois do ExitBootServices.
void ldlog(const char* a, const char* b = nullptr, const char* c = nullptr, const char* d = nullptr,
           const char* e = nullptr, const char* f = nullptr) {
    BootInfo& bi = g_boot_info;
    const char* parts[6] = {a, b, c, d, e, f};
    for (const char* t : parts) {
        if (!t) continue;
        while (*t && bi.loader_log_len + 2 < sizeof(bi.loader_log)) bi.loader_log[bi.loader_log_len++] = *t++;
    }
    if (bi.loader_log_len + 1 < sizeof(bi.loader_log)) bi.loader_log[bi.loader_log_len++] = '\n';
    bi.loader_log[bi.loader_log_len] = 0;
}
const char* ldnum(uint64_t v, char* buf, size_t n, bool hex = false) {
    char t[24]; int i = 0;
    if (!v) t[i++] = '0';
    while (v && i < 23) { uint32_t dgt = static_cast<uint32_t>(hex ? (v & 15) : (v % 10)); t[i++] = static_cast<char>(dgt < 10 ? '0' + dgt : 'A' + dgt - 10); v = hex ? v >> 4 : v / 10; }
    size_t k = 0;
    if (hex && k + 2 < n) { buf[k++] = '0'; buf[k++] = 'x'; }
    while (i && k + 1 < n) buf[k++] = t[--i];
    buf[k] = 0;
    return buf;
}

uint64_t current_stack_pointer() {
    uintptr_t sp = 0;
#if defined(__x86_64__)
    asm volatile("mov %%rsp, %0" : "=r"(sp));
#elif defined(__aarch64__) || defined(__arm__)
    asm volatile("mov %0, sp" : "=r"(sp));
#elif defined(__riscv)
    asm volatile("mv %0, sp" : "=r"(sp));
#endif
    return sp;
}

#if defined(__x86_64__)
inline uint8_t port_inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
#endif

// Le strings da tabela SMBIOS (tipos 1 e 4): identifica SoC/sistema
// (Snapdragon, Dimensity, Exynos, Tensor, Raspberry Pi...).
void read_smbios(const uint8_t* table, size_t len, size_t count, BootInfo& info) {
    if (!table || !len) return;
    auto str = [](const uint8_t* s, const uint8_t* end, uint8_t idx, char* out, size_t n) {
        out[0] = 0;
        if (!idx) return;
        for (uint8_t k = 1; s < end && *s; ++k) {
            const uint8_t* e = s;
            while (e < end && *e) ++e;
            if (k == idx) {
                size_t m = 0;
                while (s < e && m + 1 < n) { uint8_t c = *s++; out[m++] = (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?'; }
                out[m] = 0;
                while (m && out[m - 1] == ' ') out[--m] = 0;
                return;
            }
            s = e + 1;
        }
    };
    const uint8_t* p = table;
    const uint8_t* end = table + len;
    for (size_t n = 0; p + 4 <= end && (count == 0 || n < count); ++n) {
        uint8_t type = p[0], hl = p[1];
        if (hl < 4 || p + hl > end) break;
        const uint8_t* strings = p + hl;
        const uint8_t* q = strings;
        while (q + 1 < end && (q[0] || q[1])) ++q;   // fim: dois NUL
        if (type == 1 && hl >= 6) { str(strings, q, p[4], info.smbios_maker, sizeof(info.smbios_maker)); str(strings, q, p[5], info.smbios_product, sizeof(info.smbios_product)); }
        if (type == 1 && hl >= 8) str(strings, q, p[7], info.smbios_serial, sizeof(info.smbios_serial));
        if (type == 0 && hl >= 9 && !info.smbios_bios_version[0]) {   // v2.6: BIOS (fabricante, versao, data)
            str(strings, q, p[4], info.smbios_bios_vendor, sizeof(info.smbios_bios_vendor));
            str(strings, q, p[5], info.smbios_bios_version, sizeof(info.smbios_bios_version));
            str(strings, q, p[8], info.smbios_bios_date, sizeof(info.smbios_bios_date));
        }
        if (type == 3 && hl >= 6 && !info.smbios_chassis) info.smbios_chassis = static_cast<uint8_t>(p[5] & 0x7Fu);
        if (type == 4 && hl > 0x10 && !info.smbios_cpu[0]) str(strings, q, p[0x10], info.smbios_cpu, sizeof(info.smbios_cpu));
        if (type == 22 && hl >= 0x10 && !info.smbios_battery.present) {
            auto& b = info.smbios_battery;
            b.present = 1;
            str(strings, q, p[0x04], b.location, sizeof(b.location));
            str(strings, q, p[0x05], b.manufacturer, sizeof(b.manufacturer));
            str(strings, q, p[0x08], b.device_name, sizeof(b.device_name));
            b.chemistry = p[0x09];
            uint16_t dcap = 0, dvolt = 0;
            memcpy(&dcap, p + 0x0A, 2);
            memcpy(&dvolt, p + 0x0C, 2);
            b.design_cap_raw = dcap;
            b.design_volt_mv = dvolt;
            b.design_cap_mult = (hl >= 0x16 && p[0x15]) ? p[0x15] : 1;
            b.design_cap_mwh = static_cast<uint32_t>(dcap) * static_cast<uint32_t>(b.design_cap_mult);
        }
        if (type == 127) break;
        p = q + 2;
    }
}

[[maybe_unused]] const char* arm_part_name(uint32_t implementer, uint32_t part) {
    if (implementer == 0x41) {
        switch (part) {
            case 0xC07: return "ARM Cortex-A7";
            case 0xC09: return "ARM Cortex-A9";
            case 0xC0F: return "ARM Cortex-A15";
            case 0xD03: return "ARM Cortex-A53";
            case 0xD04: return "ARM Cortex-A35";
            case 0xD05: return "ARM Cortex-A55";
            case 0xD07: return "ARM Cortex-A57";
            case 0xD08: return "ARM Cortex-A72";
            case 0xD09: return "ARM Cortex-A73";
            case 0xD0A: return "ARM Cortex-A75";
            case 0xD0B: return "ARM Cortex-A76";
            case 0xD0C: return "ARM Neoverse-N1";
            case 0xD0D: return "ARM Cortex-A77";
            case 0xD40: return "ARM Neoverse-V1";
            case 0xD41: return "ARM Cortex-A78";
            case 0xD44: return "ARM Cortex-X1";
            case 0xD46: return "ARM Cortex-A510 (ARMv9)";
            case 0xD47: return "ARM Cortex-A710 (ARMv9)";
            case 0xD48: return "ARM Cortex-X2 (ARMv9)";
            case 0xD49: return "ARM Neoverse-N2 (ARMv9)";
            case 0xD4D: return "ARM Cortex-A715 (ARMv9)";
            case 0xD4E: return "ARM Cortex-X3 (ARMv9)";
            case 0xD4F: return "ARM Neoverse-V2 (ARMv9)";
            case 0xD80: return "ARM Cortex-A520 (ARMv9.2)";
            case 0xD81: return "ARM Cortex-A720 (ARMv9.2)";
            case 0xD82: return "ARM Cortex-X4 (ARMv9.2)";
            case 0xD87: return "ARM Cortex-A725 (ARMv9.2)";
            case 0xD85: return "ARM Cortex-X925 (ARMv9.2)";
            default:    return "ARM Cortex";
        }
    }
    switch (implementer) {
        case 0x51: return part == 0x001 ? "Qualcomm Oryon" : (part == 0x804 ? "Qualcomm Kryo 4xx Gold" : (part == 0x805 ? "Qualcomm Kryo 4xx Silver" : "Qualcomm Kryo"));
        case 0x53: return "Samsung Exynos (Mongoose)";
        case 0x61: return "Apple Silicon";
        case 0x46: return "Fujitsu A64FX";
        case 0xC0: return "Ampere";
        case 0x48: return "HiSilicon";
        case 0x4E: return "NVIDIA";
        case 0x6D: return "Microsoft";
        default:   return nullptr;
    }
}

void detect_cpu_identity(BootInfo& info) {
#if defined(__x86_64__)
    info.arch = CpuArch::X86_64;
    uint32_t eax, ebx, ecx, edx;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0), "c"(0));
    memcpy(&info.cpu_vendor[0], &ebx, 4);
    memcpy(&info.cpu_vendor[4], &edx, 4);
    memcpy(&info.cpu_vendor[8], &ecx, 4);
    info.cpu_vendor[12] = '\0';

    // Brand string (0x80000002..4) quando disponivel: "AMD Ryzen 7 ..." etc.
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0));
    if (eax >= 0x80000004u) {
        char brand[49];
        for (uint32_t leaf = 0; leaf < 3; ++leaf) {
            uint32_t r[4];
            asm volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(0x80000002u + leaf), "c"(0));
            memcpy(brand + leaf * 16, r, 16);
        }
        brand[48] = '\0';
        const char* b = brand;
        while (*b == ' ') ++b;
        if (*b) kstd::strcpy_safe(info.cpu_vendor, b, sizeof(info.cpu_vendor));
    }
#elif defined(__aarch64__)
    info.arch = CpuArch::ARM64;
    uint64_t cur_el = 0;
    asm volatile("mrs %0, CurrentEL" : "=r"(cur_el));
    info.arm_exception_level = static_cast<uint32_t>((cur_el >> 2) & 0x3);
    uint64_t midr = 0, dczid = 0;
    asm volatile("mrs %0, midr_el1" : "=r"(midr));
    asm volatile("mrs %0, dczid_el0" : "=r"(dczid));
    info.midr = static_cast<uint32_t>(midr);
    info.dczid = static_cast<uint32_t>(dczid);
    const char* name = arm_part_name((midr >> 24) & 0xFF, (midr >> 4) & 0xFFF);
    kstd::strcpy_safe(info.cpu_vendor, name ? name : "AArch64", sizeof(info.cpu_vendor));
    kstd::strcat_safe(info.cpu_vendor, info.arm_exception_level == 2 ? " [EL2]" : " [EL1]", sizeof(info.cpu_vendor));
#elif defined(__arm__)
    info.arch = CpuArch::ARM32;
    uint32_t midr = 0;
    asm volatile("mrc p15, 0, %0, c0, c0, 0" : "=r"(midr));
    const char* name = arm_part_name((midr >> 24) & 0xFF, (midr >> 4) & 0xFFF);
    kstd::strcpy_safe(info.cpu_vendor, name ? name : "ARMv7-A", sizeof(info.cpu_vendor));
    kstd::strcat_safe(info.cpu_vendor, " [AArch32]", sizeof(info.cpu_vendor));
#elif defined(__riscv)
    info.arch = CpuArch::RISCV64;
    kstd::strcpy_safe(info.cpu_vendor, "RISC-V 64 (RV64GC)", sizeof(info.cpu_vendor));
#else
    info.arch = CpuArch::UNKNOWN;
    kstd::strcpy_safe(info.cpu_vendor, "ISA desconhecida", sizeof(info.cpu_vendor));
#endif
}

void setup_graphics(EFI_BOOT_SERVICES* bs, BootInfo& info) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = nullptr;
    if (bs->LocateProtocol(&EfiGuid::GOP, nullptr, reinterpret_cast<void**>(&gop)) != EFI_SUCCESS || !gop || !gop->Mode) {
        return;
    }
    info.gop_mode_count = gop->Mode->MaxMode;

    // v4.1: Prefere a resolucao nativa do painel (modo ativo inicializado pelo firmware GOP
    // ou modo 0 / 1366x768) sem escolher cegamente a maior resolucao disponivel.
    // Quando giraos.cfg informa resolucao=WxH explicitamente, busca correspondencia exata primeiro.
    const uint32_t cur_mode = gop->Mode->Mode;
    auto is_usable_res = [](uint32_t w, uint32_t h) -> bool {
        return w >= 640 && h >= 480 && w <= g_max_w && h <= g_max_h;
    };
    bool keep_current = false;
    if (!g_res_explicit && gop->Mode->Info) {
        const auto* ci = gop->Mode->Info;
        if (ci->PixelFormat <= 1 && gop->Mode->FrameBufferBase != 0 &&
            ci->HorizontalResolution >= 800 && ci->VerticalResolution >= 600 &&
            ci->HorizontalResolution <= g_max_w && ci->VerticalResolution <= g_max_h) {
            keep_current = true; // firmware ja inicializou o painel na resolucao nativa linear
        }
    }
    if (!keep_current) {
        uint32_t exact_lin = ~0u, mode0_lin = ~0u, panel_1366 = ~0u;
        uint32_t best_lin = cur_mode, best_blt = cur_mode;
        uint64_t area_lin = 0, area_blt = 0;
        for (uint32_t m = 0; m < gop->Mode->MaxMode; ++m) {
            EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* mi = nullptr;
            uintptr_t sz = 0;
            if (gop->QueryMode(gop, m, &sz, &mi) != EFI_SUCCESS || !mi) continue;
            if (is_usable_res(mi->HorizontalResolution, mi->VerticalResolution)) {
                uint64_t area = static_cast<uint64_t>(mi->HorizontalResolution) * mi->VerticalResolution;
                if (mi->PixelFormat <= 1) {
                    if (g_res_explicit && mi->HorizontalResolution == g_max_w && mi->VerticalResolution == g_max_h && exact_lin == ~0u) {
                        exact_lin = m;
                    }
                    if (m == 0 && mi->HorizontalResolution >= 800 && mi->VerticalResolution >= 600) {
                        mode0_lin = m;
                    }
                    if (mi->HorizontalResolution == 1366 && mi->VerticalResolution == 768 && panel_1366 == ~0u) {
                        panel_1366 = m;
                    }
                    if (area > area_lin) { area_lin = area; best_lin = m; }
                } else if (area > area_blt) {
                    area_blt = area; best_blt = m;
                }
            }
            bs->FreePool(mi);
        }
        uint32_t chosen = cur_mode;
        bool has_choice = false;
        if (g_res_explicit && exact_lin != ~0u) { chosen = exact_lin; has_choice = true; }
        else if (!g_res_explicit && mode0_lin != ~0u) { chosen = mode0_lin; has_choice = true; }
        else if (!g_res_explicit && panel_1366 != ~0u) { chosen = panel_1366; has_choice = true; }
        else if (area_lin) { chosen = best_lin; has_choice = true; }
        else if (area_blt) { chosen = best_blt; has_choice = true; }
        if (has_choice && chosen != cur_mode) {
            (void)gop->SetMode(gop, chosen); // mantem o modo atual se o firmware recusar
        }
    }

    auto* mi = gop->Mode->Info;
    if (!mi) return;
    if (gop->Mode->FrameBufferBase != 0 && mi->PixelFormat <= 1) {
        info.fb.base_addr           = gop->Mode->FrameBufferBase;
        info.fb.size_bytes          = gop->Mode->FrameBufferSize;
        info.fb.width               = mi->HorizontalResolution;
        info.fb.height              = mi->VerticalResolution;
        info.fb.pixels_per_scanline = mi->PixelsPerScanLine;
        info.fb.pixel_order         = (mi->PixelFormat == 0) ? PixelOrder::RGBX : PixelOrder::BGRX;
    } else if (gop->Blt && mi->HorizontalResolution >= 640 && mi->VerticalResolution >= 480) {
        info.fb.base_addr           = 0;
        info.fb.size_bytes          = 0;
        info.fb.width               = mi->HorizontalResolution;
        info.fb.height              = mi->VerticalResolution;
        info.fb.pixels_per_scanline = mi->HorizontalResolution;
        info.fb.pixel_order         = PixelOrder::BGRX;
        info.fb.blt_gop             = reinterpret_cast<uintptr_t>(gop);
    }
}

void read_firmware_clock(EFI_RUNTIME_SERVICES* rt, BootInfo& info) {
    if (!rt || !rt->GetTime) return;
    EFI_TIME t{};
    if (rt->GetTime(&t, nullptr) != EFI_SUCCESS) return;
    if (t.Year < 2000 || t.Year > 2200 || t.Month < 1 || t.Month > 12 || t.Day < 1 || t.Day > 31) return;
    info.boot_time = {t.Year, t.Month, t.Day, t.Hour, t.Minute, t.Second, 1, t.TimeZone};
}

// Semente de entropia do firmware (EFI_RNG_PROTOCOL), se existir. Alimenta o
// gerador de numeros aleatorios do kernel junto com RDSEED/RDRAND/RNDR.
void read_firmware_rng(EFI_BOOT_SERVICES* bs, BootInfo& info) {
    info.rng_seed_len = 0;
    EFI_RNG_PROTOCOL* rng = nullptr;
    if (!bs || bs->LocateProtocol(&EfiGuid::RNG, nullptr, reinterpret_cast<void**>(&rng)) != EFI_SUCCESS || !rng || !rng->GetRNG) return;
    if (rng->GetRNG(rng, nullptr, sizeof(info.rng_seed), info.rng_seed) == EFI_SUCCESS) info.rng_seed_len = sizeof(info.rng_seed);
}

// Bateria via EFI_BATTERY_CHARGING_PROTOCOL (quando exposto pelo firmware UEFI).
void read_firmware_battery(EFI_BOOT_SERVICES* bs, BootInfo& info) {
    EFI_BATTERY_CHARGING_PROTOCOL* bat = nullptr;
    if (!bs || bs->LocateProtocol(&EfiGuid::BATTERY_CHARGING, nullptr, reinterpret_cast<void**>(&bat)) != EFI_SUCCESS || !bat || !bat->GetBatteryStatus) return;
    uint32_t soc = 0xFF, cap = 0;
    int32_t cur = 0;
    if (bat->GetBatteryStatus(bat, &soc, &cap, &cur) == EFI_SUCCESS && soc <= 100) {
        info.efi_battery.present = 1;
        info.efi_battery.soc_pct = static_cast<uint8_t>(soc);
        info.efi_battery.charging = cur > 0 ? 1 : 0;
        info.efi_battery.ac_online = cur >= 0 ? 1 : 0;
        info.efi_battery.charge_current_ma = cur;
        info.efi_battery.rated_cap_mwh = cap;
    }
}

void load_settings(EFI_RUNTIME_SERVICES* rt, BootInfo& info) {
    if (!rt || !rt->GetVariable) return;
    PersistedSettings s{};
    uintptr_t size = sizeof(s);
    uint32_t attrs = 0;
    if (rt->GetVariable(giraos_settings_var_name(), &GIRAOS_VENDOR_GUID, &attrs, &size, &s) != EFI_SUCCESS) return;
    // v1 (16 bytes) e v2 (32 bytes): os campos comuns tem o mesmo leiaute.
    if ((size == 16 || size == 32 || size == sizeof(s)) && s.magic == SETTINGS_MAGIC) {
        if (size == 16) s.version = 1;
        info.saved_settings  = s;
        info.settings_loaded = 1;
    }
}

// ---------------------------------------------------------------------------
// giraos.cfg (raiz do volume de boot), texto "chave=valor":
//   modo=auto|nativo|firmware   resolucao=2560x1440   escala=100|125|150|200
//   teclado=abnt2|us   (layout inicial, se nada foi salvo na NVRAM)
enum class CfgMode { AUTO, NATIVE, FIRMWARE };
struct BootCfg {
    CfgMode mode = CfgMode::AUTO; uint32_t w = 0, h = 0, scale = 0, flags = 0;
    uint8_t data_guid[16]{}; bool has_data_guid = false;   // v1.9: dados=<GUID>
    bool dualboot = false; bool open_installer = false; bool verbose = false; uint32_t menu_s = 5; bool default_windows = false; // v2.6/v4.1: dualboot=1 debug=1 tempo=5 padrao=windows
    char name[48] = ""; char user[32] = ""; char host[32] = ""; char pw[128] = ""; int16_t tz = 0; bool has_tz = false;
};

// v2.6: copia o valor ate o fim da linha (sem \r), truncando com seguranca.
void cfg_value(const char* p, char* out, size_t cap) {
    size_t n = 0;
    while (p[n] && p[n] != '\n' && p[n] != '\r' && n + 1 < cap) { out[n] = p[n]; ++n; }
    out[n] = 0;
}

uint32_t parse_u32(const char*& p) {
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10 + static_cast<uint32_t>(*p - '0'); ++p; }
    return v;
}

void parse_cfg(const char* txt, BootCfg& c) {
    const char* p = txt;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (*p == '#') { while (*p && *p != '\n') ++p; continue; }
        char key[24]; size_t k = 0;
        while (*p && *p != '=' && *p != '\n' && k + 1 < sizeof(key)) key[k++] = *p++;
        key[k] = 0;
        while (k > 0 && (key[k - 1] == ' ')) key[--k] = 0;
        if (*p != '=') { while (*p && *p != '\n') ++p; continue; }
        ++p;
        while (*p == ' ') ++p;
        if (kstd::streq(key, "modo")) {
            if (kstd::starts_with(p, "nativo")) c.mode = CfgMode::NATIVE;
            else if (kstd::starts_with(p, "firmware")) c.mode = CfgMode::FIRMWARE;
        } else if (kstd::streq(key, "resolucao")) {
            c.w = parse_u32(p);
            if (*p == 'x' || *p == 'X') { ++p; c.h = parse_u32(p); }
        } else if (kstd::streq(key, "escala")) {
            c.scale = parse_u32(p);
        } else if (kstd::streq(key, "nome")) { cfg_value(p, c.name, sizeof(c.name));
        } else if (kstd::streq(key, "usuario")) { cfg_value(p, c.user, sizeof(c.user));
        } else if (kstd::streq(key, "hostname")) { cfg_value(p, c.host, sizeof(c.host));
        } else if (kstd::streq(key, "senha")) { cfg_value(p, c.pw, sizeof(c.pw));
        } else if (kstd::streq(key, "fuso")) {
            bool neg = *p == '-'; if (neg || *p == '+') ++p;
            uint32_t v = parse_u32(p);
            if (v <= 840) { c.tz = static_cast<int16_t>(neg ? -static_cast<int32_t>(v) : static_cast<int32_t>(v)); c.has_tz = true; }
        } else if (kstd::streq(key, "instalador")) {
            c.open_installer = *p == '1';
        } else if (kstd::streq(key, "debug") || kstd::streq(key, "verbose")) {
            c.verbose = *p == '1';
        } else if (kstd::streq(key, "dualboot")) {
            c.dualboot = *p == '1';
        } else if (kstd::streq(key, "gira_link")) {
            // v4.5 GiraLink L1: gira_link=off desliga o agente remoto.
            if (kstd::starts_with(p, "off")) c.flags |= CFG_GIRALINK_OFF;
        } else if (kstd::streq(key, "tempo")) {
            c.menu_s = parse_u32(p);
            if (c.menu_s > 60) c.menu_s = 60;
        } else if (kstd::streq(key, "padrao")) {
            c.default_windows = kstd::starts_with(p, "windows");
        } else if (kstd::streq(key, "teclado")) {
            if (kstd::starts_with(p, "us") || kstd::starts_with(p, "US")) c.flags = (c.flags & ~CFG_KB_MASK) | CFG_KB_US;
            else if (kstd::starts_with(p, "abnt") || kstd::starts_with(p, "ABNT")) c.flags = (c.flags & ~CFG_KB_MASK) | CFG_KB_ABNT2;
        } else if (kstd::streq(key, "dados")) {
            // GUID unico da particao "GiraOS Data" (8-4-4-4-12, gravado pelo instalador)
            static constexpr int order[16] = {3,2,1,0, 5,4, 7,6, 8,9, 10,11,12,13,14,15};
            uint8_t g[16]{}; int nib = 0; bool ok = true;
            for (int pos = 0; pos < 36 && ok; ++pos) {
                char ch = p[pos];
                if (pos == 8 || pos == 13 || pos == 18 || pos == 23) { ok = ch == '-'; continue; }
                int v = (ch >= '0' && ch <= '9') ? ch - '0' : (ch >= 'a' && ch <= 'f') ? ch - 'a' + 10 : (ch >= 'A' && ch <= 'F') ? ch - 'A' + 10 : -1;
                if (v < 0) { ok = false; break; }
                uint8_t& b = g[order[nib / 2]];
                b = (nib & 1) ? static_cast<uint8_t>(b | v) : static_cast<uint8_t>(v << 4);
                ++nib;
            }
            if (ok && nib == 32) { memcpy(c.data_guid, g, 16); c.has_data_guid = true; }
        } else if (kstd::streq(key, "rotacao")) {
            uint32_t deg = parse_u32(p);
            uint32_t q = deg == 90 ? 1 : deg == 180 ? 2 : deg == 270 ? 3 : 0;
            c.flags = (c.flags & ~CFG_ROT_MASK) | (q << CFG_ROT_SHIFT);
        }
        while (*p && *p != '\n') ++p;
    }
}

// v2.6: estado do Secure Boot (variaveis globais "SecureBoot" e "SetupMode").
void read_secure_boot(EFI_RUNTIME_SERVICES* rt, BootInfo& info) {
    info.secure_boot = 0xFF;
    if (!rt || !rt->GetVariable) { ldlog("secure boot: desconhecido (sem GetVariable)"); return; }
    static const EFI_GUID GLOBAL = {0x8BE4DF61, 0x93CA, 0x11D2, {0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C}};
    uint8_t v = 0; uintptr_t n = 1; uint32_t at = 0;
    EFI_STATUS sb = rt->GetVariable(reinterpret_cast<const uint16_t*>(u"SecureBoot"), &GLOBAL, &at, &n, &v);
    bool absent = sb == EFI_NOT_FOUND;
    if (sb == EFI_SUCCESS) info.secure_boot = v ? 1 : 0;
    else if (absent) info.secure_boot = 0;          // UEFI 2.10 §32.3: sem a variavel, a plataforma nao aplica Secure Boot
    v = 0; n = 1;
    if (rt->GetVariable(reinterpret_cast<const uint16_t*>(u"SetupMode"), &GLOBAL, &at, &n, &v) == EFI_SUCCESS) info.setup_mode = v ? 1 : 0;
    ldlog("secure boot: ", info.secure_boot == 1 ? "LIGADO" : info.secure_boot == 0 ? (absent ? "desligado (variavel ausente: firmware sem Secure Boot)" : "desligado") : "desconhecido (erro ao ler a variavel)",
          info.setup_mode ? " (Setup Mode)" : "");
}

void read_cfg(EFI_BOOT_SERVICES* bs, EFI_HANDLE device, BootCfg& cfg) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
    if (!device || bs->HandleProtocol(device, &EfiGuid::SIMPLE_FS, reinterpret_cast<void**>(&sfs)) != EFI_SUCCESS || !sfs) return;
    EFI_FILE_PROTOCOL* root = nullptr;
    if (sfs->OpenVolume(sfs, &root) != EFI_SUCCESS || !root) return;
    EFI_FILE_PROTOCOL* f = nullptr;
    // v2.6: na ESP do Windows (dual boot) o cfg fica em \EFI\GiraOS para nao poluir a raiz.
    const char* where = nullptr;
    if (root->Open(root, &f, reinterpret_cast<const uint16_t*>(u"giraos.cfg"), EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && f) where = "\\giraos.cfg";
    else if (root->Open(root, &f, reinterpret_cast<const uint16_t*>(u"\\EFI\\GiraOS\\giraos.cfg"), EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && f) where = "\\EFI\\GiraOS\\giraos.cfg";
    if (where) {
        char buf[1024];
        uintptr_t n = sizeof(buf) - 1;
        if (f->Read(f, &n, buf) == EFI_SUCCESS) {
            buf[n] = 0; parse_cfg(buf, cfg);
            ldlog("cfg: lido de ", where);
            // copia para o registro, sem a senha (so o tipo do registro)
            for (const char* p = buf; *p;) {
                const char* e = p; while (*e && *e != '\n') ++e;
                char line[160]; size_t k = 0;
                for (const char* q = p; q < e && k + 1 < sizeof(line); ++q) if (*q != '\r') line[k++] = *q;
                line[k] = 0;
                if (k && line[0] != '#') {
                    if (kstd::starts_with(line, "senha=")) ldlog("cfg:   senha=<registro PBKDF2 omitido>");
                    else ldlog("cfg:   ", line);
                }
                p = *e ? e + 1 : e;
            }
        } else ldlog("cfg: ERRO ao ler ", where);
        f->Close(f);
    } else ldlog("cfg: nenhum giraos.cfg (\\giraos.cfg nem \\EFI\\GiraOS\\giraos.cfg) — padroes");
    root->Close(root);
}

// ---- v2.6: menu de inicializacao dual boot (GiraOS / Windows) ----------------
// Mostrado quando giraos.cfg tem dualboot=1 e o mesmo volume contem o gerenciador
// de boot do Windows. Escolher Windows encadeia \EFI\Microsoft\Boot\bootmgfw.efi via
// LoadImage/StartImage (o Windows inicia exatamente como pelo firmware).
using LoadImageFn  = EFI_STATUS (*)(bool, EFI_HANDLE, void*, void*, uintptr_t, EFI_HANDLE*);
using StartImageFn = EFI_STATUS (*)(EFI_HANDLE, uintptr_t*, uint16_t**);
constexpr char16_t WIN_BOOT[] = u"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";

bool volume_has(EFI_BOOT_SERVICES* bs, EFI_HANDLE dev, const char16_t* path) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
    if (!dev || bs->HandleProtocol(dev, &EfiGuid::SIMPLE_FS, reinterpret_cast<void**>(&sfs)) != EFI_SUCCESS || !sfs) return false;
    EFI_FILE_PROTOCOL* root = nullptr;
    if (sfs->OpenVolume(sfs, &root) != EFI_SUCCESS || !root) return false;
    EFI_FILE_PROTOCOL* f = nullptr;
    bool ok = root->Open(root, &f, reinterpret_cast<const uint16_t*>(path), EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && f;
    if (ok) f->Close(f);
    root->Close(root);
    return ok;
}

EFI_STATUS chainload_windows(EFI_HANDLE image, EFI_BOOT_SERVICES* bs, EFI_HANDLE dev) {
    uint8_t* dp = nullptr;
    if (bs->HandleProtocol(dev, &EfiGuid::DEVICE_PATH, reinterpret_cast<void**>(&dp)) != EFI_SUCCESS || !dp) return EFI_NOT_FOUND;
    static uint8_t full[1024];
    size_t o = 0;
    for (const uint8_t* n = dp;;) {                          // copia ate o no final (7F FF)
        uint16_t len = static_cast<uint16_t>(n[2] | (n[3] << 8));
        if ((n[0] == 0x7F && n[1] == 0xFF) || len < 4) break;
        if (o + len + 4 + sizeof(WIN_BOOT) + 4 > sizeof(full)) return EFI_BUFFER_TOO_SMALL;
        memcpy(full + o, n, len); o += len; n += len;
    }
    const uint16_t flen = static_cast<uint16_t>(4 + sizeof(WIN_BOOT));
    full[o] = 4; full[o + 1] = 4; full[o + 2] = static_cast<uint8_t>(flen); full[o + 3] = static_cast<uint8_t>(flen >> 8);
    memcpy(full + o + 4, WIN_BOOT, sizeof(WIN_BOOT)); o += flen;
    full[o] = 0x7F; full[o + 1] = 0xFF; full[o + 2] = 4; full[o + 3] = 0;
    EFI_HANDLE h = nullptr;
    EFI_STATUS st = reinterpret_cast<LoadImageFn>(bs->LoadImage)(false, image, full, nullptr, 0, &h);
    if (st != EFI_SUCCESS || !h) return st;
    return reinterpret_cast<StartImageFn>(bs->StartImage)(h, nullptr, nullptr);
}

// Retorna true se o usuario escolheu Windows.
bool dualboot_menu(EFI_SYSTEM_TABLE* st, const BootCfg& cfg) {
    EFI_BOOT_SERVICES* bs = st->BootServices;
    auto* out = st->ConOut;
    auto* in = st->ConIn;
    if (!out || !in) return cfg.default_windows;
    int sel = cfg.default_windows ? 1 : 0;
    int left_ms = static_cast<int>(cfg.menu_s) * 1000;
    bool touched = false;
    if (bs->SetWatchdogTimer) bs->SetWatchdogTimer(0, 0, 0, nullptr);
    for (;;) {
        out->ClearScreen(out);
        con_print(st, u"\r\n   GiraOS Elite  -  Menu de inicializacao\r\n   ------------------------------------------\r\n\r\n");
        con_print(st, sel == 0 ? u"   > GiraOS Elite\r\n" : u"     GiraOS Elite\r\n");
        con_print(st, sel == 1 ? u"   > Windows (Gerenciador de Inicializacao)\r\n" : u"     Windows (Gerenciador de Inicializacao)\r\n");
        con_print(st, u"\r\n   Setas ou 1/2 para escolher, Enter para iniciar.\r\n");
        if (!touched) {
            char16_t msg[48] = u"   Iniciando automaticamente em   s\r\n";
            int s = (left_ms + 999) / 1000;
            msg[32] = static_cast<char16_t>(s >= 10 ? u'0' + s / 10 : u' ');
            msg[33] = static_cast<char16_t>(u'0' + s % 10);
            con_print(st, msg);
        }
        for (int t = 0; t < 10; ++t) {                         // ~500 ms por quadro
            EFI_INPUT_KEY k{};
            if (in->ReadKeyStroke(in, &k) == EFI_SUCCESS) {
                touched = true;
                if (k.ScanCode == 1 || k.ScanCode == 2) sel ^= 1;                  // cima/baixo
                else if (k.UnicodeChar == u'1') sel = 0;
                else if (k.UnicodeChar == u'2') sel = 1;
                else if (k.UnicodeChar == u'\r' || k.UnicodeChar == u'\n') { out->ClearScreen(out); return sel == 1; }
                break;
            }
            bs->Stall(50000);
            if (!touched) left_ms -= 50;
        }
        if (!touched && left_ms <= 0) { out->ClearScreen(out); return sel == 1; }
    }
}

// v1.9: inventario USB pelo firmware. Cada handle USB_IO e uma interface; guarda o
// descritor de dispositivo (VID:PID, classe) e o da interface. Nao transfere nada no
// barramento alem do que o proprio firmware ja leu (os descritores ficam em cache).
void read_usb_inventory(EFI_BOOT_SERVICES* bs, BootInfo& info) {
    info.usb_fw_count = 0;
    uintptr_t n = 0;
    EFI_HANDLE* hs = nullptr;
    if (bs->LocateHandleBuffer(2 /* ByProtocol */, &EfiGuid::USB_IO, nullptr, &n, &hs) != EFI_SUCCESS || !hs) return;
    for (uintptr_t i = 0; i < n && info.usb_fw_count < MAX_USB_RECORDS; ++i) {
        void* p = nullptr;
        if (bs->HandleProtocol(hs[i], &EfiGuid::USB_IO, &p) != EFI_SUCCESS || !p) continue;
        auto* io = static_cast<EFI_USB_IO_PROTOCOL*>(p);
        EFI_USB_DEVICE_DESCRIPTOR dd{};
        EFI_USB_INTERFACE_DESCRIPTOR id{};
        if (!io->UsbGetDeviceDescriptor || io->UsbGetDeviceDescriptor(io, &dd) != EFI_SUCCESS) continue;
        bool has_if = io->UsbGetInterfaceDescriptor && io->UsbGetInterfaceDescriptor(io, &id) == EFI_SUCCESS;
        UsbDevRecord& r = info.usb_fw[info.usb_fw_count++];
        r.vid = dd.IdVendor; r.pid = dd.IdProduct;
        r.dev_class = dd.DeviceClass; r.dev_sub = dd.DeviceSubClass; r.dev_proto = dd.DeviceProtocol;
        r.if_class = has_if ? id.InterfaceClass : 0; r.if_sub = has_if ? id.InterfaceSubClass : 0;
        r.if_proto = has_if ? id.InterfaceProtocol : 0; r.if_num = has_if ? id.InterfaceNumber : 0; r.reserved = 0;
    }
    bs->FreePool(hs);
}

// v1.8.1: le o proprio carregador (\EFI\BOOT\BOOTX64.EFI) para o instalador.
// O ImageBase do LOADED_IMAGE e a imagem ja relocada na RAM, nao o arquivo PE
// original; por isso o arquivo e relido do volume de boot.
// v1.9: percorre o EFI_DEVICE_PATH do volume de boot e copia o no "Hard Drive Media"
// (tipo 0x04, subtipo 0x01; UEFI 2.10 secao 10.3.5.1): inicio, tamanho e assinatura.
struct HdNode { uint8_t sig_type = 0; uint8_t sig[16]{}; uint64_t start = 0, size = 0; };

bool read_hd_node(EFI_BOOT_SERVICES* bs, EFI_HANDLE device, HdNode& out) {
    out = HdNode{};
    if (!device) return false;
    void* dp = nullptr;
    if (bs->HandleProtocol(device, &EfiGuid::DEVICE_PATH, &dp) != EFI_SUCCESS || !dp) return false;
    const uint8_t* n = static_cast<const uint8_t*>(dp);
    for (int guard = 0; guard < 64; ++guard) {
        uint8_t type = n[0], sub = n[1];
        uint16_t len = static_cast<uint16_t>(n[2] | (n[3] << 8));
        if (type == 0x7F && sub == 0xFF) break;          // fim do caminho
        if (len < 4) break;                               // no malformado: para
        if (type == 0x04 && sub == 0x01 && len >= 42) {
            uint8_t sig_type = n[41];                     // 0x01 MBR, 0x02 GUID
            if (sig_type == 0x01 || sig_type == 0x02) {
                for (int i = 7; i >= 0; --i) { out.start = (out.start << 8) | n[8 + i]; out.size = (out.size << 8) | n[16 + i]; }
                for (int i = 0; i < 16; ++i) out.sig[i] = n[24 + i];
                out.sig_type = sig_type;
            }
        }
        n += len;
    }
    return out.sig_type != 0;
}

void read_boot_partition_id(EFI_BOOT_SERVICES* bs, EFI_HANDLE device, BootInfo& info) {
    HdNode h{};
    info.boot_part_sig_type = 0;
    if (!read_hd_node(bs, device, h)) return;
    memcpy(info.boot_part_sig, h.sig, 16);
    info.boot_part_sig_type = h.sig_type;
    info.boot_part_start = h.start;
    info.boot_part_size = h.size;
}

// v1.9: procura, entre os volumes FAT que o firmware montou, a particao GPT com o GUID
// unico pedido (no HD do device path). Devolve o handle SFS ou nullptr.
EFI_HANDLE find_partition_handle(EFI_BOOT_SERVICES* bs, const uint8_t guid[16]) {
    uintptr_t n = 0;
    EFI_HANDLE* hs = nullptr;
    if (bs->LocateHandleBuffer(2 /* ByProtocol */, &EfiGuid::SIMPLE_FS, nullptr, &n, &hs) != EFI_SUCCESS || !hs) return nullptr;
    EFI_HANDLE found = nullptr;
    for (uintptr_t i = 0; i < n && !found; ++i) {
        HdNode h{};
        if (read_hd_node(bs, hs[i], h) && h.sig_type == 2 && memcmp(h.sig, guid, 16) == 0) found = hs[i];
    }
    bs->FreePool(hs);
    return found;
}

// v1.8.1: le o proprio carregador (\\EFI\\BOOT\\BOOTX64.EFI) para o instalador.
// O ImageBase do LOADED_IMAGE e a imagem ja relocada na RAM, nao o arquivo PE
// original; por isso o arquivo e relido do volume de boot.
void read_boot_efi(EFI_BOOT_SERVICES* bs, EFI_HANDLE device, BootInfo& info) {
#if defined(__x86_64__)
    static const char16_t* const NAMES[] = {u"\\EFI\\BOOT\\BOOTX64.EFI"};
#else
    static const char16_t* const NAMES[] = {u"\\EFI\\BOOT\\BOOTAA64.EFI"};
#endif
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
    if (!device || bs->HandleProtocol(device, &EfiGuid::SIMPLE_FS, reinterpret_cast<void**>(&sfs)) != EFI_SUCCESS || !sfs) return;
    EFI_FILE_PROTOCOL* root = nullptr;
    if (sfs->OpenVolume(sfs, &root) != EFI_SUCCESS || !root) return;
    EFI_FILE_PROTOCOL* f = nullptr;
    if (root->Open(root, &f, reinterpret_cast<const uint16_t*>(NAMES[0]), EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && f) {
        uint64_t size = 0;
        if (f->SetPosition(f, ~0ULL) == EFI_SUCCESS && f->GetPosition(f, &size) == EFI_SUCCESS &&
            size >= 512 && size <= (64ULL << 20) && f->SetPosition(f, 0) == EFI_SUCCESS) {
            void* buf = nullptr;
            if (bs->AllocatePool(EfiMem::LOADER_DATA, static_cast<uintptr_t>(size), &buf) == EFI_SUCCESS && buf) {
                uint64_t got = 0;
                while (got < size) {
                    uintptr_t n = static_cast<uintptr_t>(size - got);
                    if (f->Read(f, &n, static_cast<uint8_t*>(buf) + got) != EFI_SUCCESS || n == 0) break;
                    got += n;
                }
                if (got == size) {
                    info.boot_efi_image = reinterpret_cast<uintptr_t>(buf);
                    info.boot_efi_size = size;
                } else {
                    bs->FreePool(buf);
                }
            }
        }
        f->Close(f);
    }
    root->Close(root);
}

// Ha algum virtio-input (1AF4:1052) no barramento PCI? (EFI_PCI_IO_PROTOCOL)
bool has_virtio_input(EFI_BOOT_SERVICES* bs) {
    uintptr_t n = 0;
    EFI_HANDLE* handles = nullptr;
    if (bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::PCI_IO, nullptr, &n, &handles) != EFI_SUCCESS || !handles) return false;
    bool found = false;
    for (uintptr_t i = 0; i < n && !found; ++i) {
        EFI_PCI_IO_PROTOCOL* io = nullptr;
        if (bs->HandleProtocol(handles[i], &EfiGuid::PCI_IO, reinterpret_cast<void**>(&io)) != EFI_SUCCESS || !io) continue;
        uint32_t id = 0xFFFFFFFFu;
        if (io->Pci.Read(io, 2 /* Uint32 */, 0, 1, &id) == EFI_SUCCESS && id == 0x10521AF4u) found = true;
    }
    bs->FreePool(handles);
    return found;
}

// Ha teclado, mouse ou toque USB (classe HID)? Antes, conecta os controladores USB do PCI
// (classe 0x0C03) para o firmware enumerar os dispositivos. Tambem diz se todos os
// controladores USB sao xHCI (interface 0x30) e se algum HID esta atras de um hub
// (mais de um no USB no caminho do dispositivo): o driver nativo so cobre portas raiz de xHCI.
struct UsbScan { bool hid = false, all_xhci = true, behind_hub = false; };
UsbScan scan_usb(EFI_BOOT_SERVICES* bs) {
    UsbScan u;
    uintptr_t n = 0;
    EFI_HANDLE* hs = nullptr;
    if (bs->ConnectController && bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::PCI_IO, nullptr, &n, &hs) == EFI_SUCCESS && hs) {
        for (uintptr_t i = 0; i < n; ++i) {
            EFI_PCI_IO_PROTOCOL* io = nullptr;
            if (bs->HandleProtocol(hs[i], &EfiGuid::PCI_IO, reinterpret_cast<void**>(&io)) != EFI_SUCCESS || !io) continue;
            uint32_t cls = 0;
            if (io->Pci.Read(io, 2 /* Uint32 */, 8, 1, &cls) == EFI_SUCCESS && (cls >> 16) == 0x0C03u) {
                if (((cls >> 8) & 0xFF) != 0x30) u.all_xhci = false;
                bs->ConnectController(hs[i], nullptr, nullptr, true);
            }
        }
        bs->FreePool(hs);
    }
    n = 0;
    hs = nullptr;
    if (bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::USB_IO, nullptr, &n, &hs) != EFI_SUCCESS || !hs) return u;
    for (uintptr_t i = 0; i < n; ++i) {
        EFI_USB_IO_PROTOCOL* io = nullptr;
        EFI_USB_INTERFACE_DESCRIPTOR ifd{};
        if (bs->HandleProtocol(hs[i], &EfiGuid::USB_IO, reinterpret_cast<void**>(&io)) != EFI_SUCCESS || !io ||
            io->UsbGetInterfaceDescriptor(io, &ifd) != EFI_SUCCESS || ifd.InterfaceClass != 3) continue;
        u.hid = true;
        const uint8_t* dp = nullptr;
        if (bs->HandleProtocol(hs[i], &EfiGuid::DEVICE_PATH, reinterpret_cast<void**>(const_cast<uint8_t**>(&dp))) == EFI_SUCCESS && dp) {
            int usb_nodes = 0;
            for (int guard = 0; guard < 32 && dp[0] != 0x7F; ++guard) {    // 0x7F = fim do caminho
                if (dp[0] == 3 && dp[1] == 5) ++usb_nodes;                   // Messaging / USB
                uint16_t len = static_cast<uint16_t>(dp[2] | (dp[3] << 8));
                if (len < 4) break;
                dp += len;
            }
            if (usb_nodes > 1) u.behind_hub = true;
        } else {
            u.behind_hub = true;                                             // sem caminho: nao arrisca
        }
    }
    bs->FreePool(hs);
    return u;
}

#if defined(__x86_64__)
// CPUID.1:ECX[31]: rodando sob um hipervisor (QEMU/KVM, VirtualBox, Hyper-V...).
bool under_hypervisor() {
    uint32_t a = 1, b = 0, c = 0, d = 0;
    asm volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (c >> 31) & 1;
}
#endif

// Modo de operacao: nativo (ExitBootServices) ou firmware (Boot Services ativos).
// O modo nativo le PS/2, virtio-input e (v1.3) USB HID em portas raiz de xHCI direto do
// hardware. O driver xHCI nativo foi validado so no QEMU; por isso, com entrada apenas
// USB, o modo nativo automatico vale so em maquina virtual x86_64 (CPUID hypervisor),
// com todos os controladores USB xHCI e nenhum HID atras de hub. Em hardware fisico a
// entrada USB continua pelo firmware (modo=nativo no giraos.cfg forca o driver proprio).
// Video so por Blt (virtio-gpu) exige o modo firmware.
BootMode choose_mode(EFI_BOOT_SERVICES* bs, const BootCfg& cfg, bool blt_only, uint32_t& reason) {
    // Sem framebuffer linear a imagem so chega a tela pelo GOP.Blt, que exige
    // os Boot Services: vale ate sobre "modo=nativo" (seria tela preta).
    if (blt_only) { reason = 8; return BootMode::FIRMWARE; }
    if (cfg.mode == CfgMode::NATIVE)   { reason = 1; return BootMode::NATIVE; }
    if (cfg.mode == CfgMode::FIRMWARE) { reason = 2; return BootMode::FIRMWARE; }
    bool vin = has_virtio_input(bs);
    if (!vin) {
        UsbScan u = scan_usb(bs);
        if (u.hid) {
#if defined(__x86_64__)
            if (u.all_xhci && !u.behind_hub && under_hypervisor()) { reason = 10; return BootMode::NATIVE; }
#endif
            reason = 9;
            return BootMode::FIRMWARE;
        }
    }
#if defined(__x86_64__)
    // Barramento flutuante (0xFF) = sem controlador 8042: notebook/desktop so-USB.
    if (port_inb(0x64) != 0xFF) { reason = 3; return BootMode::NATIVE; }
    reason = 4;
    return BootMode::FIRMWARE;
#else
    if (vin) { reason = 5; return BootMode::NATIVE; }
    reason = 6;
    return BootMode::FIRMWARE;
#endif
}

// ---------------------------------------------------------------------------
// Importacao do volume FAT de boot (pasta \\giraos_disk ou raiz) para DiskEntry[].
constexpr uint32_t DISK_MAX_ENTRIES = 8192;
constexpr uint64_t DISK_MAX_FILE    = 64ULL << 20;
constexpr uint64_t DISK_MAX_TOTAL   = 384ULL << 20;
alignas(8) uint8_t g_dirinfo[4096];

struct DiskWalker {
    EFI_BOOT_SERVICES* bs;
    BootInfo*          info;
    DiskEntry*         entries;

    DiskEntry* add(const char* path, bool dir) {
        if (info->disk_entry_count >= DISK_MAX_ENTRIES) { ++info->disk_skipped; return nullptr; }
        DiskEntry* e = &entries[info->disk_entry_count++];
        memset(e, 0, sizeof(*e));
        kstd::strcpy_safe(e->path, path, sizeof(e->path));
        e->is_dir = dir ? 1 : 0;
        return e;
    }

    static void name_to_utf8(const uint16_t* n, char* out, size_t cap) {
        size_t o = 0;
        for (size_t i = 0; n[i] && o + 4 < cap; ++i) {
            uint32_t cp = n[i];
            if (cp >= 0xD800 && cp <= 0xDBFF && n[i + 1] >= 0xDC00 && n[i + 1] <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (n[i + 1] - 0xDC00);
                ++i;
                if (cp >= 0x10000) { out[o++] = '?'; continue; }
            }
            o += static_cast<size_t>(kstd::utf8_encode(cp, out + o));
        }
        out[o] = '\0';
    }

    void read_file(EFI_FILE_PROTOCOL* dir, const uint16_t* name16, const char* path, uint64_t size) {
        DiskEntry* e = add(path, false);
        if (!e) return;
        e->size = size;
        if (size > DISK_MAX_FILE || info->disk_total_bytes + size > DISK_MAX_TOTAL) { e->truncated = 1; ++info->disk_skipped; return; }
        EFI_FILE_PROTOCOL* f = nullptr;
        if (dir->Open(dir, &f, name16, EFI_FILE_MODE_READ, 0) != EFI_SUCCESS || !f) { e->truncated = 1; return; }
        void* buf = nullptr;
        if (size && bs->AllocatePool(EfiMem::LOADER_DATA, static_cast<uintptr_t>(size), &buf) != EFI_SUCCESS) { f->Close(f); e->truncated = 1; return; }
        uint64_t got = 0;
        while (got < size) {
            uintptr_t chunk = static_cast<uintptr_t>(size - got);
            if (f->Read(f, &chunk, static_cast<uint8_t*>(buf) + got) != EFI_SUCCESS || chunk == 0) break;
            got += chunk;
        }
        f->Close(f);
        e->data = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(buf));
        e->size = got;
        info->disk_total_bytes += got;
    }

    // Sem /giraos_disk a raiz do volume e importada, mas sem o que e do
    // firmware/boot (v0.4.1 copiava EFI/BOOT/*.EFI e, no Raspberry Pi,
    // start4.elf, fixup4.dat, overlays/ etc. para a RAM).
    static bool skip_at_root(const char* name, bool dir) {
        static constexpr const char* DIRS[] = {"EFI", "efi", "System Volume Information", "giraos_disk", "overlays", "firmware", "boot"};
        for (const char* d : DIRS) if (dir && kstd::streq(name, d)) return true;
        if (dir) return false;
        static constexpr const char* EXT[] = {".elf", ".dat", ".fd", ".bin", ".dtb", ".efi", ".EFI", ".img", ".sys", ".cfg", ".txt.bak"};
        size_t n = kstd::strlen(name);
        for (const char* e : EXT) {
            size_t k = kstd::strlen(e);
            if (n >= k && kstd::streq(name + n - k, e)) return true;
        }
        return kstd::streq(name, "config.txt") || kstd::streq(name, "cmdline.txt") || kstd::streq(name, "giraos.cfg");
    }

    void walk(EFI_FILE_PROTOCOL* dir, const char* prefix, int depth, bool top_root) {
        if (depth > 16) return;
        for (;;) {
            uintptr_t sz = sizeof(g_dirinfo);
            if (dir->Read(dir, &sz, g_dirinfo) != EFI_SUCCESS || sz == 0) break;
            if (sz < 82) continue; // EFI_FILE_INFO truncado (v0.4.1 lia lixo aqui)
            // EFI_FILE_INFO: Size(0) FileSize(8) PhysicalSize(16) 3x EFI_TIME(24..71) Attribute(72) FileName(80)
            uint64_t file_size, attr;
            memcpy(&file_size, g_dirinfo + 8, 8);
            memcpy(&attr, g_dirinfo + 72, 8);
            uint16_t name16[256];
            memcpy(name16, g_dirinfo + 80, kstd::min_u64(sz - 80, sizeof(name16) - 2));
            name16[255] = 0;
            char name[256];
            name_to_utf8(name16, name, sizeof(name));
            if (kstd::streq(name, ".") || kstd::streq(name, "..") || !name[0]) continue;
            if (top_root && skip_at_root(name, (attr & EFI_FILE_DIRECTORY) != 0)) continue;
            char path[240];
            kstd::strcpy_safe(path, prefix, sizeof(path));
            if (prefix[0]) kstd::strcat_safe(path, "/", sizeof(path));
            kstd::strcat_safe(path, name, sizeof(path));
            if (attr & EFI_FILE_DIRECTORY) {
                if (!add(path, true)) continue;
                EFI_FILE_PROTOCOL* sub = nullptr;
                if (dir->Open(dir, &sub, name16, EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && sub) {
                    walk(sub, path, depth + 1, false);
                    sub->Close(sub);
                }
            } else {
                read_file(dir, name16, path, file_size);
            }
        }
    }
};

void ingest_boot_volume(EFI_BOOT_SERVICES* bs, EFI_HANDLE device, BootInfo& info) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
    if (!device || bs->HandleProtocol(device, &EfiGuid::SIMPLE_FS, reinterpret_cast<void**>(&sfs)) != EFI_SUCCESS || !sfs) {
        info.disk_status = 1;
        return;
    }
    EFI_FILE_PROTOCOL* root = nullptr;
    if (sfs->OpenVolume(sfs, &root) != EFI_SUCCESS || !root) { info.disk_status = 2; return; }
    void* table = nullptr;
    if (bs->AllocatePool(EfiMem::LOADER_DATA, sizeof(DiskEntry) * DISK_MAX_ENTRIES, &table) != EFI_SUCCESS) {
        root->Close(root);
        info.disk_status = 2;
        return;
    }
    info.disk_entries = reinterpret_cast<uintptr_t>(table);
    DiskWalker w{bs, &info, static_cast<DiskEntry*>(table)};
    EFI_FILE_PROTOCOL* sub = nullptr;
    if (root->Open(root, &sub, reinterpret_cast<const uint16_t*>(u"giraos_disk"), EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && sub) {
        info.disk_from_subdir = 1;
        w.walk(sub, "", 0, false);
        sub->Close(sub);
    } else {
        w.walk(root, "", 0, true);
    }
    root->Close(root);
}

// Analisa o mapa de memoria para BootInfo (nao aloca nada: seguro entre GetMemoryMap e EBS).
void parse_memory_map(const uint8_t* map, uintptr_t map_size, uintptr_t desc_size, BootInfo& info) {
    info.region_count      = 0;
    info.regions_truncated = 0;
    info.total_ram_bytes   = 0;
    info.usable_ram_bytes  = 0;
    info.reclaimable_bytes = 0;
    for (uintptr_t off = 0; off + desc_size <= map_size; off += desc_size) {
        EFI_MEMORY_DESCRIPTOR d;
        memcpy(&d, map + off, sizeof(d)); // descritores podem nao estar alinhados a 8 (ARMv7)
        uint64_t bytes = d.NumberOfPages * 4096ULL;
        if (EfiMem::is_ram(d.Type)) info.total_ram_bytes += bytes;
        bool usable = (d.Type == EfiMem::CONVENTIONAL);
        if (usable) info.usable_ram_bytes += bytes;
        if (d.Type == EfiMem::BS_CODE || d.Type == EfiMem::BS_DATA) info.reclaimable_bytes += bytes;

        // Funde regioes adjacentes do mesmo tipo para economizar entradas.
        if (info.region_count > 0) {
            MemoryRegion& last = info.regions[info.region_count - 1];
            if (last.efi_type == d.Type && last.base + last.pages * 4096ULL == d.PhysicalStart) {
                last.pages += d.NumberOfPages;
                continue;
            }
        }
        if (info.region_count < MAX_MEM_REGIONS) {
            info.regions[info.region_count++] = {d.PhysicalStart, d.NumberOfPages, d.Type, usable ? 1u : 0u};
        } else {
            info.regions_truncated = 1;
        }
    }
}

bool get_map(EFI_BOOT_SERVICES* bs, uint8_t*& map_buf, uintptr_t& map_cap, bool& pool_ok,
             uintptr_t& map_size, uintptr_t& map_key, uintptr_t& desc_size) {
    uint32_t desc_ver = 0;
    map_size = map_cap;
    EFI_STATUS st = bs->GetMemoryMap(&map_size, reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(map_buf), &map_key, &desc_size, &desc_ver);
    if (st == EFI_BUFFER_TOO_SMALL && !pool_ok) {
        // O mapa nao cabe em 64 KiB: aloca do pool com folga (a alocacao muda o mapa).
        void* p = nullptr;
        uintptr_t want = map_size + 16 * (desc_size ? desc_size : 64);
        if (bs->AllocatePool(EfiMem::LOADER_DATA, want, &p) == EFI_SUCCESS && p) {
            map_buf = static_cast<uint8_t*>(p);
            map_cap = want;
            pool_ok = true;
        }
        return false;
    }
    return st == EFI_SUCCESS && desc_size >= sizeof(EFI_MEMORY_DESCRIPTOR);
}

// Modo firmware: o kernel nao pode tocar em EfiConventionalMemory (o firmware
// continua alocando). Reserva um bloco grande como EfiLoaderData e o publica
// como a unica regiao utilizavel.
bool reserve_firmware_heap(EFI_BOOT_SERVICES* bs, BootInfo& info) {
    uint64_t want = info.usable_ram_bytes > (160ULL << 20) ? info.usable_ram_bytes - (96ULL << 20) : info.usable_ram_bytes / 2;
    uint64_t cap = (sizeof(uintptr_t) == 4) ? (512ULL << 20) : (1024ULL << 20);
    if (want > cap) want = cap;
    for (; want >= (32ULL << 20); want = want * 3 / 4) {
        uint64_t addr = 0;
        uintptr_t pages = static_cast<uintptr_t>(want >> 12);
        if (bs->AllocatePages(EFI_ALLOCATE_ANY_PAGES, EfiMem::LOADER_DATA, pages, &addr) == EFI_SUCCESS && addr) {
            for (uint32_t i = 0; i < info.region_count; ++i) info.regions[i].usable = 0;
            uint32_t slot = info.region_count < MAX_MEM_REGIONS ? info.region_count++ : MAX_MEM_REGIONS - 1;
            info.regions[slot] = {addr, pages, EfiMem::LOADER_DATA, 1u};
            return true;
        }
    }
    return false;
}
} // namespace

// [v2.5] efi_main real. O ponto de entrada exportado (abaixo) nao tem
// protetor de pilha e semeia __security_cookie antes de chamar esta funcao.
[[gnu::noinline]] static EFI_STATUS efi_main_impl(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE* SystemTable) {
#if defined(__arm__)
    // Habilita VFP/NEON (CPACR cp10/cp11 = 0b11, FPEXC.EN = 1) no ARMv7 UEFI.
    {
        uint32_t cpacr = 0;
        asm volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(cpacr));
        cpacr |= (0xFu << 20);
        asm volatile("mcr p15, 0, %0, c1, c0, 2\n\tisb" :: "r"(cpacr) : "memory");
        uint32_t fpexc = 0x40000000u;
        asm volatile("vmsr fpexc, %0\n\tisb" :: "r"(fpexc) : "memory");
    }
#endif
    if (!SystemTable || !SystemTable->BootServices) return EFI_INVALID_PARAMETER;
    EFI_BOOT_SERVICES* bs = SystemTable->BootServices;

    bs->SetWatchdogTimer(0, 0, 0, nullptr);

    if (SystemTable->ConOut) {
        SystemTable->ConOut->ClearScreen(SystemTable->ConOut);
        if (SystemTable->ConOut->EnableCursor) SystemTable->ConOut->EnableCursor(SystemTable->ConOut, false);
    }

    memset(&g_boot_info, 0, sizeof(BootInfo));
    g_boot_info.magic          = 0x474952414F53454CULL;
    g_boot_info.boot_stack_ptr = current_stack_pointer();
    g_boot_info.efi_system_table = reinterpret_cast<uintptr_t>(SystemTable);
    g_boot_info.efi_image_handle = reinterpret_cast<uintptr_t>(ImageHandle);

    // 1. Faixa exata da imagem carregada (excluida do heap).
    EFI_LOADED_IMAGE_PROTOCOL* loaded_img = nullptr;
    if (bs->HandleProtocol(ImageHandle, &EfiGuid::LOADED_IMAGE, reinterpret_cast<void**>(&loaded_img)) == EFI_SUCCESS && loaded_img) {
        g_boot_info.kernel_image_base = reinterpret_cast<uintptr_t>(loaded_img->ImageBase);
        g_boot_info.kernel_image_size = loaded_img->ImageSize;
        g_boot_info.efi_boot_device   = reinterpret_cast<uintptr_t>(loaded_img->DeviceHandle);
    }
    EFI_HANDLE boot_dev = loaded_img ? loaded_img->DeviceHandle : nullptr;

    // 2. giraos.cfg (opcional) e CPU/firmware.
    BootCfg cfg;
    read_cfg(bs, boot_dev, cfg);
    {
        char nb[24];
        ldlog("carregador: GiraOS Elite " GIRAOS_VERSAO);
        ldlog("firmware: UEFI rev ", ldnum(SystemTable->Hdr.Revision >> 16, nb, sizeof(nb)), ".", ldnum((SystemTable->Hdr.Revision & 0xFFFF) / 10, nb + 12, 12));
        g_boot_info.uefi_revision = SystemTable->Hdr.Revision;
        ldlog("imagem: base ", ldnum(g_boot_info.kernel_image_base, nb, sizeof(nb), true), loaded_img ? "" : " (LOADED_IMAGE indisponivel!)");
        read_secure_boot(SystemTable->RuntimeServices, g_boot_info);
    }
    if (cfg.dualboot) {
        bool has_win = volume_has(bs, boot_dev, WIN_BOOT);
        ldlog("dualboot: ativo; \\EFI\\Microsoft\\Boot\\bootmgfw.efi ", has_win ? "encontrado" : "NAO encontrado (menu omitido)");
        if (has_win && dualboot_menu(SystemTable, cfg)) {
            ldlog("dualboot: escolhido Windows; encadeando bootmgfw.efi");
            EFI_STATUS wst = chainload_windows(ImageHandle, bs, boot_dev);
            char nb[24];
            ldlog("dualboot: ERRO — Windows retornou/nao iniciou, status ", ldnum(static_cast<uint64_t>(wst), nb, sizeof(nb), true), "; seguindo com o GiraOS");
            con_print(SystemTable, u"[GiraOS Elite] Nao foi possivel iniciar o Windows; seguindo com o GiraOS.\r\n");
        } else if (has_win) ldlog("dualboot: escolhido GiraOS");
    }
    read_boot_efi(bs, boot_dev, g_boot_info);
    read_boot_partition_id(bs, boot_dev, g_boot_info);
    read_usb_inventory(bs, g_boot_info);
    if (cfg.w >= 640 && cfg.h >= 480) { g_max_w = cfg.w; g_max_h = cfg.h; g_res_explicit = true; }
    g_boot_info.cfg_ui_scale = cfg.scale;
    g_boot_info.cfg_flags = cfg.flags;
    kstd::strcpy_safe(g_boot_info.cfg_name, cfg.name, sizeof(g_boot_info.cfg_name));
    kstd::strcpy_safe(g_boot_info.cfg_user, cfg.user, sizeof(g_boot_info.cfg_user));
    kstd::strcpy_safe(g_boot_info.cfg_host, cfg.host, sizeof(g_boot_info.cfg_host));
    kstd::strcpy_safe(g_boot_info.cfg_pw, cfg.pw, sizeof(g_boot_info.cfg_pw));
    g_boot_info.cfg_tz_min = cfg.tz;
    g_boot_info.cfg_tz_valid = cfg.has_tz ? 1 : 0;
    g_boot_info.cfg_dualboot = cfg.dualboot ? 1 : 0;
    g_boot_info.cfg_open_installer = cfg.open_installer ? 1 : 0;
    if (cfg.open_installer) ldlog("cfg: instalador=1 — o Instalador abre ao entrar (modo substituir o Windows)");
    detect_cpu_identity(g_boot_info);
    g_boot_info.firmware_revision = SystemTable->FirmwareRevision;
    if (SystemTable->FirmwareVendor) {
        size_t i = 0;
        while (i + 1 < sizeof(g_boot_info.firmware_vendor) && SystemTable->FirmwareVendor[i]) {
            uint16_t c = SystemTable->FirmwareVendor[i];
            g_boot_info.firmware_vendor[i] = (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
            ++i;
        }
        g_boot_info.firmware_vendor[i] = '\0';
    }

    // 3. ACPI 2.0 (preferido), ACPI 1.0 (fallback) e Device Tree.
    uint64_t acpi1 = 0;
    for (uintptr_t i = 0; i < SystemTable->NumberOfTableEntries; ++i) {
        const auto& entry = SystemTable->ConfigurationTable[i];
        uint64_t addr = reinterpret_cast<uintptr_t>(entry.VendorTable);
        if (efi_guid_eq(entry.VendorGuid, EfiGuid::ACPI2))      g_boot_info.acpi_rsdp = addr;
        else if (efi_guid_eq(entry.VendorGuid, EfiGuid::ACPI1)) acpi1 = addr;
        else if (efi_guid_eq(entry.VendorGuid, EfiGuid::DTB))   g_boot_info.dtb_addr = addr;
        else if (efi_guid_eq(entry.VendorGuid, EfiGuid::SMBIOS3) && addr) {
            const auto* ep = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(addr));
            if (!memcmp(ep, "_SM3_", 5)) {
                uint32_t mx; uint64_t ta;
                memcpy(&mx, ep + 0x0C, 4); memcpy(&ta, ep + 0x10, 8);
                read_smbios(reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(ta)), mx, 0, g_boot_info);
            }
        } else if (efi_guid_eq(entry.VendorGuid, EfiGuid::SMBIOS) && addr && !g_boot_info.smbios_cpu[0]) {
            const auto* ep = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(addr));
            if (!memcmp(ep, "_SM_", 4)) {
                uint16_t tl, cnt; uint32_t ta;
                memcpy(&tl, ep + 0x16, 2); memcpy(&ta, ep + 0x18, 4); memcpy(&cnt, ep + 0x1C, 2);
                read_smbios(reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(ta)), tl, cnt, g_boot_info);
            }
        }
    }
    if (!g_boot_info.acpi_rsdp) g_boot_info.acpi_rsdp = acpi1;
    {
        char nb[24];
        ldlog("firmware: ", g_boot_info.firmware_vendor[0] ? g_boot_info.firmware_vendor : "(sem nome)", " rev ", ldnum(g_boot_info.firmware_revision, nb, sizeof(nb), true));
        ldlog("smbios: ", g_boot_info.smbios_maker[0] ? g_boot_info.smbios_maker : "(sem fabricante)", " / ", g_boot_info.smbios_product[0] ? g_boot_info.smbios_product : "(sem produto)");
        ldlog("smbios: BIOS ", g_boot_info.smbios_bios_vendor, " versao ", g_boot_info.smbios_bios_version[0] ? g_boot_info.smbios_bios_version : "?");
        ldlog("smbios: data do BIOS ", g_boot_info.smbios_bios_date, "; CPU ", g_boot_info.smbios_cpu);
        ldlog("smbios: bateria tipo 22 ", g_boot_info.smbios_battery.present ? "presente" : "ausente");
        ldlog("acpi: RSDP ", g_boot_info.acpi_rsdp ? ldnum(g_boot_info.acpi_rsdp, nb, sizeof(nb), true) : "NAO encontrado", acpi1 && g_boot_info.acpi_rsdp == acpi1 ? " (so ACPI 1.0)" : "");
        if (g_boot_info.dtb_addr) ldlog("dtb: presente");
        ldlog("usb (firmware): ", ldnum(g_boot_info.usb_fw_count, nb, sizeof(nb)), " interface(s)");
        ldlog("boot: particao ", g_boot_info.boot_part_sig_type == 2 ? "GPT" : g_boot_info.boot_part_sig_type == 1 ? "MBR" : "sem no HD() (volume sem tabela)",
              " inicio ", ldnum(g_boot_info.boot_part_start, nb, sizeof(nb)));
    }

    // 4. Relogio de hardware e configuracoes persistidas (servicos de runtime).
    g_boot_info.runtime_services = reinterpret_cast<uintptr_t>(SystemTable->RuntimeServices);
    read_firmware_clock(SystemTable->RuntimeServices, g_boot_info);
    load_settings(SystemTable->RuntimeServices, g_boot_info);
    read_firmware_rng(bs, g_boot_info);
    read_firmware_battery(bs, g_boot_info);

    // 5. Video GOP.
    setup_graphics(bs, g_boot_info);
    {
        char a[24], b[24], c[24];
        ldlog("gop: resolucao ", ldnum(g_boot_info.fb.width, a, sizeof(a)), "x", ldnum(g_boot_info.fb.height, b, sizeof(b)));
        ldlog("gop: ", ldnum(g_boot_info.gop_mode_count, a, sizeof(a)), " modo(s); ",
              g_boot_info.fb.base_addr ? "framebuffer linear em " : "SEM framebuffer linear (so Blt)", g_boot_info.fb.base_addr ? ldnum(g_boot_info.fb.base_addr, c, sizeof(c), true) : "");
    }
    if (g_boot_info.fb.base_addr == 0 && g_boot_info.fb.blt_gop) {
        con_debug(SystemTable, cfg.verbose, u"[GiraOS Elite] Video sem framebuffer linear (ex.: virtio-gpu): imagem por GOP.Blt no modo firmware.\r\n");
    } else if (g_boot_info.fb.base_addr == 0) {
        con_debug(SystemTable, cfg.verbose, u"[GiraOS Elite] AVISO: GOP linear indisponivel; somente serial.\r\n");
    }

    // 6. Volume de boot -> DiskEntry[] (copiado para /disco pelo kernel).
    con_debug(SystemTable, cfg.verbose, u"[GiraOS Elite] Importando arquivos do volume de boot...\r\n");
    // v1.9: /disco vem da particao "GiraOS Data" quando o giraos.cfg a indica e o
    // firmware a montou; senao, do proprio volume de boot (comportamento anterior).
    EFI_HANDLE disk_dev = boot_dev;
    if (cfg.has_data_guid) {
        if (EFI_HANDLE h = find_partition_handle(bs, cfg.data_guid)) {
            disk_dev = h;
            g_boot_info.efi_data_device = reinterpret_cast<uintptr_t>(h);
            memcpy(g_boot_info.data_part_sig, cfg.data_guid, 16);
            g_boot_info.data_part_valid = 1;
        }
    }
    ingest_boot_volume(bs, disk_dev, g_boot_info);
    {
        char nb[24];
        if (cfg.has_data_guid) ldlog("dados: particao GiraOS Data ", g_boot_info.data_part_valid ? "encontrada pelo firmware" : "NAO encontrada (o /disco cai no volume de boot)");
        ldlog("disco: ", ldnum(g_boot_info.disk_entry_count, nb, sizeof(nb)), " arquivo(s) importados; status ",
              g_boot_info.disk_status == 0 ? "ok" : g_boot_info.disk_status == 1 ? "sem SimpleFileSystem" : "erro ao abrir volume");
    }

    // 7. Modo de operacao.
    uint32_t reason = 0;
    BootMode mode = choose_mode(bs, cfg, g_boot_info.fb.base_addr == 0 && g_boot_info.fb.blt_gop != 0, reason);
    g_boot_info.boot_mode = mode;
    g_boot_info.boot_mode_reason = reason;
    ldlog("modo: ", mode == BootMode::FIRMWARE ? "firmware (Boot Services ativos)" : "nativo (ExitBootServices)", " — ", boot_mode_reason_str(reason));

    uint8_t*  map_buf = g_mmap_static;
    uintptr_t map_cap = sizeof(g_mmap_static);
    bool      pool_ok = false;

    if (mode == BootMode::FIRMWARE) {
        for (uint32_t attempt = 1; attempt <= 4; ++attempt) {
            uintptr_t map_size = 0, map_key = 0, desc_size = 0;
            if (!get_map(bs, map_buf, map_cap, pool_ok, map_size, map_key, desc_size)) continue;
            parse_memory_map(map_buf, map_size, desc_size, g_boot_info);
            break;
        }
        if (reserve_firmware_heap(bs, g_boot_info)) {
            if (SystemTable->ConOut && SystemTable->ConOut->EnableCursor) SystemTable->ConOut->EnableCursor(SystemTable->ConOut, false);
            kernel_main(&g_boot_info); // nao retorna
        }
        ldlog("modo: firmware sem memoria; tentando modo nativo");
        con_debug(SystemTable, cfg.verbose, u"[GiraOS Elite] Modo firmware sem memoria; tentando modo nativo.\r\n");
        g_boot_info.boot_mode = BootMode::NATIVE;
    }

    // 8. Modo nativo: conformidade estrita UEFI 2.10 §7.4.
    //    Pre-aloca buffer generoso antes da primeira chamada a ExitBootServices().
    {
        uintptr_t probe_sz = 0, probe_key = 0, probe_dsz = 0;
        if (!get_map(bs, map_buf, map_cap, pool_ok, probe_sz, probe_key, probe_dsz)) {
            get_map(bs, map_buf, map_cap, pool_ok, probe_sz, probe_key, probe_dsz);
        }
    }
    bool ebs_called = false;
    for (uint32_t attempt = 1; attempt <= 16; ++attempt) {
        g_boot_info.ebs_attempts = attempt;
        uintptr_t map_size = map_cap, map_key = 0, desc_size = 0;
        uint32_t desc_ver = 0;
        if (!ebs_called) {
            if (!get_map(bs, map_buf, map_cap, pool_ok, map_size, map_key, desc_size)) continue;
        } else {
            // Apos a primeira chamada a ExitBootServices(), UEFI 2.10 §7.4 permite APENAS
            // GetMemoryMap() + ExitBootServices() (zero AllocatePool/AllocatePages/ConOut).
            EFI_STATUS st = bs->GetMemoryMap(&map_size, reinterpret_cast<EFI_MEMORY_DESCRIPTOR*>(map_buf),
                                             &map_key, &desc_size, &desc_ver);
            if (st != EFI_SUCCESS || desc_size < sizeof(EFI_MEMORY_DESCRIPTOR)) break;
        }
        parse_memory_map(map_buf, map_size, desc_size, g_boot_info);
        ebs_called = true;
        if (bs->ExitBootServices(ImageHandle, map_key) == EFI_SUCCESS) {
            g_boot_info.efi_system_table = 0; // Boot Services nao existem mais
            char a[24], b[24];
            ldlog("memoria: ", ldnum(g_boot_info.total_ram_bytes >> 20, a, sizeof(a)), " MiB de RAM; livres ", ldnum(g_boot_info.usable_ram_bytes >> 20, b, sizeof(b)));
            ldlog("ExitBootServices: ok na tentativa ", ldnum(attempt, a, sizeof(a)));
            kernel_main(&g_boot_info); // nao retorna
            break;
        }
    }

    // UEFI 2.10 §7.4: apos ExitBootServices() falhar, Boot Services nao podem mais ser invocados.
    if (ebs_called) {
        if (SystemTable && SystemTable->RuntimeServices && SystemTable->RuntimeServices->ResetSystem) {
            SystemTable->RuntimeServices->ResetSystem(EfiResetCold, EFI_LOAD_ERROR, 0, nullptr);
        }
        for (;;) {}
    }
    con_print(SystemTable, u"[GiraOS Elite] ERRO: GetMemoryMap falhou antes de ExitBootServices.\r\n");
    if (pool_ok) bs->FreePool(map_buf);
    return EFI_LOAD_ERROR;
}

#if defined(_WIN32) || defined(_WIN64) || defined(__WINDOWS__)
extern "C" uintptr_t __security_cookie;
#endif
// [v2.5] Entrada UEFI: semeia o canario da pilha com o contador do ciclo
// (TSC/CNTVCT) antes de qualquer quadro protegido e entrega para efi_main_impl.
extern "C" [[gnu::no_stack_protector]] EFI_STATUS efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE* SystemTable) {
#if defined(_WIN32) || defined(_WIN64) || defined(__WINDOWS__)
    uint64_t t = 0;
#if defined(__x86_64__)
    uint32_t lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); t = (static_cast<uint64_t>(hi) << 32) | lo;
    // [GIRA-40] Mistura RDRAND na semeadura do stack canary quando CPUID.01H:ECX[30] estiver ativo
    uint32_t eax = 1u, ebx = 0u, ecx = 0u, edx = 0u;
    asm volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    if (ecx & (1u << 30)) {
        uint64_t r = 0; uint8_t ok = 0;
        for (int tries = 0; tries < 8 && !ok; ++tries) {
            asm volatile("rdrand %0; setc %1" : "=r"(r), "=qm"(ok));
        }
        if (ok) t ^= r;
    }
#elif defined(__aarch64__)
    asm volatile("mrs %0, cntvct_el0" : "=r"(t));
#endif
    t ^= reinterpret_cast<uintptr_t>(SystemTable) * 0x9E3779B97F4A7C15ULL;
    t ^= t >> 29; t *= 0xBF58476D1CE4E5B9ULL; t ^= t >> 32;
    if (t) __security_cookie = static_cast<uintptr_t>(t & ~static_cast<uint64_t>(0xFF));
#endif
    return efi_main_impl(ImageHandle, SystemTable);
}
