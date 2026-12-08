#pragma once
// GiraOS Elite v2.3 / Fundacoes v3.0 — Suite de Verificacao do Marco 3 (Fase 6).
#include "../include/types.hpp"
#include "../experimental/ring3_el0.hpp"
#include "../experimental/girafs.hpp"
#include "../experimental/v30_foundations.hpp"

namespace marco3_tests {

struct Stats { int pass = 0, fail = 0; };
inline void check(Stats& st, bool cond, const char* msg) {
    if (cond) ++st.pass; else { ++st.fail; __builtin_printf("FAIL: %s\n", msg); }
}

inline Stats run_all() {
    Stats st{};

    // ---- 1. Ring 3 / EL0 + W^X + Syscalls ABI v1 ----
    {
        ring3::UserProcess up{};
        up.pid = 42;
        check(st, up.map_vma(0x400000, 4096, ring3::P_READ | ring3::P_EXEC), "Ring3 RX mapeado");
        check(st, up.map_vma(0x600000, 4096, ring3::P_READ | ring3::P_WRITE), "Ring3 RW mapeado");
        check(st, !up.map_vma(0x800000, 4096, ring3::P_READ | ring3::P_WRITE | ring3::P_EXEC), "Ring3 W^X bloqueia RWX");
        check(st, !up.validate_user_ptr(0xFFFF800000001000ULL, 16, ring3::P_READ | ring3::P_USER), "Ring3 rejeita ponteiro kernel");
        check(st, up.dispatch_syscall(GIRA_SYS_WRITE, 0x600000, 64, 0) == 64, "Syscall WRITE valido");
        check(st, up.dispatch_syscall(GIRA_SYS_WRITE, 0xFFFF800000001000ULL, 64, 0) == GIRA_ERR_FAULT, "Syscall WRITE bloqueia kernel ptr");
        check(st, up.dispatch_syscall(GIRA_SYS_EXIT, 0, 0, 0) == GIRA_OK && up.exited && up.exit_code == 0, "Syscall EXIT");
    }

    // ---- 2. GiraFS CoW 4Kn + Snapshots + CRC-32C + exFAT/NTFS/ext4 ----
    {
        static girafs::Volume4Kn vol{};
        vol.format();
        check(st, vol.verify_superblock() && vol.sb.block_size == 4096, "GiraFS 4Kn superbloco valido");
        const uint8_t v1[] = "conteudo_v1_girafs";
        const uint8_t v2[] = "conteudo_v2_sobrescrito";
        check(st, vol.write_cow("nota.txt", v1, sizeof(v1)), "GiraFS CoW write v1");
        vol.take_snapshot();
        check(st, vol.write_cow("nota.txt", v2, sizeof(v2)), "GiraFS CoW write v2");
        uint8_t out[64]{}; uint32_t olen = 0;
        check(st, vol.read_verified("nota.txt", out, sizeof(out), olen) && memcmp(out, v2, sizeof(v2)) == 0, "GiraFS leitura verificada v2");
        check(st, vol.rollback_snapshot() && vol.read_verified("nota.txt", out, sizeof(out), olen) &&
              memcmp(out, v1, sizeof(v1)) == 0, "GiraFS rollback snapshot restaura v1");
        // Corrupcao silenciosa detectada por CRC-32C
        vol.blocks[vol.files[0].block_idx][0] ^= 0xFF;
        check(st, !vol.read_verified("nota.txt", out, sizeof(out), olen), "GiraFS CRC-32C detecta corrupcao");

        // Interop exFAT / NTFS / ext4
        uint8_t img[2048]{};
        memcpy(img + 3, "EXFAT   ", 8); img[108] = 9; img[109] = 3; img[510] = 0x55; img[511] = 0xAA;
        auto pe = girafs::probe_filesystem(img, sizeof(img));
        check(st, pe.kind == girafs::FsKind::EXFAT && pe.block_or_cluster_bytes == 4096, "Probe exFAT");

        memset(img, 0, sizeof(img));
        memcpy(img + 3, "NTFS    ", 8); img[11] = 0x00; img[12] = 0x02; img[13] = 8; img[510] = 0x55; img[511] = 0xAA;
        auto pn = girafs::probe_filesystem(img, sizeof(img));
        check(st, pn.kind == girafs::FsKind::NTFS && pn.block_or_cluster_bytes == 4096, "Probe NTFS");

        memset(img, 0, sizeof(img));
        img[1024 + 56] = 0x53; img[1024 + 57] = 0xEF; img[1024 + 24] = 2; // 4096B block
        auto px = girafs::probe_filesystem(img, sizeof(img));
        check(st, px.kind == girafs::FsKind::EXT4 && px.block_or_cluster_bytes == 4096, "Probe ext4");
    }

    // ---- 3. OTA A/B + Fallback + Secure Boot (db/dbx) + ACPI AML _S5 + Perifericos + OOBE ----
    {
        v30_foundations::OtaAbController ota{};
        ota.init_slot_a("2.3.0");
        ota.stage_ota("3.0.0-rc1");
        check(st, ota.select_boot_slot() == 1 && ota.select_boot_slot() == 1, "OTA Slot B 2 tentativas");
        check(st, ota.select_boot_slot() == 0 && kstd::streq(ota.slots[0].version, "2.3.0"), "OTA fallback automatico para Slot A");

        v30_foundations::SecureBootPolicy sb{};
        const uint8_t kernel_img[] = "BOOTX64.EFI_SIGNED_V23";
        uint8_t h[32]{};
        crypto::Sha256::hash(kernel_img, sizeof(kernel_img), h);
        check(st, !sb.verify_image(kernel_img, sizeof(kernel_img)), "Secure Boot bloqueia imagem desconhecida");
        sb.allow_hash(h);
        check(st, sb.verify_image(kernel_img, sizeof(kernel_img)), "Secure Boot aceita imagem em db");
        sb.revoke_hash(h);
        check(st, !sb.verify_image(kernel_img, sizeof(kernel_img)), "Secure Boot dbx revoga imagem mesmo em db");

        const uint8_t aml[] = {0x08, '_', 'S', '5', '_', 0x12, 0x06, 0x04, 0x0A, 0x05, 0x0A, 0x05};
        auto s5 = v30_foundations::parse_aml_s5(aml, sizeof(aml));
        check(st, s5.found && s5.slp_typa == 5 && s5.slp_typb == 5, "ACPI AML _S5 parser");

        const uint8_t rpt[6] = {0x03, 0x00, 0x40, 0x01, 0x20, 0x02};
        v30_foundations::I2cHidTouch tc{};
        check(st, v30_foundations::parse_i2c_hid_touch(rpt, 6, tc) && tc.tip_switch == 1 && tc.x == 320 && tc.y == 544, "I2C-HID touch");

        uint8_t ipp[16]{};
        check(st, v30_foundations::build_ipp_print_job(99, ipp, sizeof(ipp)) == 9 && ipp[0] == 2 && ipp[3] == 2, "IPP Print-Job");

        v30_foundations::OobeState oobe{};
        while (oobe.advance()) {}
        check(st, oobe.completed && v30_foundations::HW_PROFILES[0].ram_mib == 16384, "OOBE + Perfis hardware");
    }

    return st;
}

}  // namespace marco3_tests
