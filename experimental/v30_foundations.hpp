#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v3.0 Foundation — OTA A/B, Secure Boot, ACPI AML, Perifericos v3 e Perfis Hardware (Fase 6).
// Freestanding C++20: zero heap obrigatorio, zero libc.
#include "../include/types.hpp"
#include "../kernel/crypto/sha2.hpp"

namespace v30_foundations {

// ============================================================ 1. OTA A/B + Recovery UI State
struct OtaSlot {
    char     version[16]{};
    uint8_t  tries_left = 0;
    bool     successful = false;
    bool     bootable = false;
};

struct OtaAbController {
    OtaSlot slots[2]{};  // 0 = Slot A, 1 = Slot B
    uint8_t active = 0;
    bool    recovery_mode = false;

    void init_slot_a(const char* ver) {
        kstd::strcpy_safe(slots[0].version, ver, sizeof(slots[0].version));
        slots[0].bootable = true; slots[0].successful = true; slots[0].tries_left = 3;
        active = 0; recovery_mode = false;
    }

    // Grava atualizacao no slot inativo e agenda boot de teste com 2 tentativas.
    bool stage_ota(const char* new_ver) {
        uint8_t target = active ^ 1u;
        kstd::strcpy_safe(slots[target].version, new_ver, sizeof(slots[target].version));
        slots[target].bootable = true;
        slots[target].successful = false;
        slots[target].tries_left = 2;
        active = target;
        return true;
    }

    // Seleciona slot no boot: se esgotar tentativas sem confirmacao, faz fallback automatico.
    uint8_t select_boot_slot() {
        if (slots[active].bootable && (slots[active].successful || slots[active].tries_left > 0)) {
            if (!slots[active].successful) --slots[active].tries_left;
            return active;
        }
        uint8_t other = active ^ 1u;
        if (slots[other].bootable && slots[other].successful) {
            active = other; // Fallback automatico para o slot saudavel!
            return active;
        }
        recovery_mode = true;
        return 0xFF;
    }

    void mark_boot_successful() {
        if (active < 2) { slots[active].successful = true; slots[active].tries_left = 3; }
    }
};

// ============================================================ 2. Allowlist de Hash de Boot (modelo em RAM; nao e Secure Boot UEFI PK/KEK/db/dbx)
struct BootHashAllowlist {
    static constexpr size_t MAX_ENTRIES = 8;
    uint8_t db_hashes[MAX_ENTRIES][32]{};
    size_t  db_count = 0;
    uint8_t dbx_hashes[MAX_ENTRIES][32]{};
    size_t  dbx_count = 0;
    bool    enforced = true;

    bool allow_hash(const uint8_t h[32]) {
        if (db_count >= MAX_ENTRIES) return false;
        memcpy(db_hashes[db_count++], h, 32);
        return true;
    }

    bool revoke_hash(const uint8_t h[32]) {
        if (dbx_count >= MAX_ENTRIES) return false;
        memcpy(dbx_hashes[dbx_count++], h, 32);
        return true;
    }

    bool verify_image(const uint8_t* img, size_t len) const {
        if (!enforced) return true;
        if (!img || len == 0) return false;
        uint8_t h[32]{};
        crypto::Sha256::hash(img, len, h);
        // dbx (revogados) tem precedencia absoluta sobre db
        for (size_t i = 0; i < dbx_count; ++i) {
            if (crypto::ct_equal(dbx_hashes[i], h, 32)) return false;
        }
        for (size_t i = 0; i < db_count; ++i) {
            if (crypto::ct_equal(db_hashes[i], h, 32)) return true;
        }
        return false;
    }
};

// Alias de compatibilidade (T-08): renomeado honestamente para BootHashAllowlist.
using SecureBootPolicy = BootHashAllowlist;

// ============================================================ 3. ACPI AML (_S5 parser minimo)
struct AcpiS5 {
    bool    found = false;
    uint8_t slp_typa = 0;
    uint8_t slp_typb = 0;
};

// Localiza pacote "_S5_" na tabela DSDT/SSDT AML e extrai SLP_TYPa / SLP_TYPb.
// [T-23] Parser AML _S5_ com NameOp (0x08) obrigatorio e PkgLength multi-byte (1..4 bytes).
inline AcpiS5 parse_aml_s5(const uint8_t* aml, size_t len) {
    AcpiS5 r{};
    if (!aml || len < 10) return r;
    for (size_t i = 1; i + 6 < len; ++i) {
        if (aml[i - 1] != 0x08) continue; // Exige NameOp (0x08) antes de "_S5_"
        if (aml[i] == '_' && aml[i + 1] == 'S' && aml[i + 2] == '5' && aml[i + 3] == '_') {
            size_t p = i + 4;
            if (p >= len || aml[p] != 0x12) continue; // PackageOp
            ++p;
            if (p >= len) continue;
            // Decodifica PkgLength multi-byte (ACPI spec 20.2.4): bits [7:6] = bytes extras (0..3)
            uint8_t lead = aml[p];
            uint8_t extra = static_cast<uint8_t>(lead >> 6);
            size_t pkglen_bytes = 1u + extra;
            if (p + pkglen_bytes >= len) continue;
            p += pkglen_bytes;
            if (p >= len) continue;
            ++p; // NumElements
            auto read_val = [&](uint8_t& out) -> bool {
                if (p >= len) return false;
                if (aml[p] == 0x0A && p + 1 < len) { out = aml[p + 1]; p += 2; return true; } // BytePrefix
                if (aml[p] == 0x00) { out = 0; ++p; return true; } // ZeroOp
                if (aml[p] == 0x01) { out = 1; ++p; return true; } // OneOp
                return false;
            };
            if (read_val(r.slp_typa) && read_val(r.slp_typb)) {
                r.found = true;
                return r;
            }
        }
    }
    return r;
}

// ============================================================ 4. Perifericos v3.0 (UAC/HDMI/UVC/I2C-HID/IPP)
struct I2cHidTouch {
    uint8_t  tip_switch = 0;
    uint8_t  contact_id = 0;
    uint16_t x = 0, y = 0;
};

inline bool parse_i2c_hid_touch(const uint8_t* rpt, size_t len, I2cHidTouch& out) {
    if (!rpt || len < 6) return false;
    out.tip_switch = rpt[0] & 1u;
    out.contact_id = (rpt[0] >> 1) & 0x0Fu;
    out.x = static_cast<uint16_t>(rpt[2] | (rpt[3] << 8));
    out.y = static_cast<uint16_t>(rpt[4] | (rpt[5] << 8));
    return true;
}

// Monta cabecalho IPP (RFC 8010) Print-Job (op 0x0002, version 2.0)
inline size_t build_ipp_print_job(uint32_t req_id, uint8_t* out, size_t cap) {
    if (!out || cap < 9) return 0;
    out[0] = 0x02; out[1] = 0x00; // IPP 2.0
    out[2] = 0x00; out[3] = 0x02; // Print-Job
    out[4] = static_cast<uint8_t>(req_id >> 24);
    out[5] = static_cast<uint8_t>(req_id >> 16);
    out[6] = static_cast<uint8_t>(req_id >> 8);
    out[7] = static_cast<uint8_t>(req_id);
    out[8] = 0x03;                // end-of-attributes-tag
    return 9;
}

// ============================================================ 5. Perfis de Hardware Fisico + OOBE State
struct HardwareProfile {
    const char* name;
    const char* arch;
    const char* storage;
    const char* display;
    uint32_t    ram_mib;
    bool        verified_ci;
};

inline constexpr HardwareProfile HW_PROFILES[3] = {
    {"Dell i3-5005U (Broadwell / HD 5500)", "x86_64 UEFI", "SATA AHCI Kingston SA400 240G", "GOP 1366x768/HDMI", 16384, false},
    {"QEMU Virt (OVMF / AAVMF)",            "x86_64/ARM64", "NVMe + VirtIO-Blk",            "VirtIO-GPU 2D 4K",  4096,  true},
    {"Smartphone ARMv8/v9 Headless USB-C",  "ARM64 EL1",   "UFS / eMMC",                   "USB-C Alt-Mode HDMI", 8192, false}
};

struct OobeState {
    uint8_t step = 0;         // 0=Idioma, 1=Teclado, 2=Rede, 3=Privacidade/Eco, 4=Pronto
    char    locale[16] = "pt-BR";
    uint8_t kb_layout = 0;    // 0=ABNT2, 1=US
    bool    narrator_on = false;
    bool    completed = false;

    bool advance() {
        if (step < 4) { ++step; return true; }
        completed = true;
        return false;
    }
};

}  // namespace v30_foundations
