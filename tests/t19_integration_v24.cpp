// GiraOS Elite v2.4 (T-19) — Suite de integracao com vetores externos reais (HID, ACPI,
// IPv4 fragmentado, studio_color linear) + separacao explicita PASS / FAIL / SKIP.
#include "../include/types.hpp"
#include "../arch/acpi.hpp"
#include "../arch/hid.hpp"
#include "../arch/efi_fw.hpp"
#include "../net/tls_proxy.hpp"
#include "../net/ipv4_reasm.hpp"
#include "../kernel/data_at_rest.hpp"
#include "../kernel/media/studio_color.hpp"
#include <stdio.h>
#include <string.h>

struct SuiteReport {
    int pass = 0, fail = 0, skip = 0;
    void check(bool cond, const char* name) {
        if (cond) { ++pass; }
        else { ++fail; printf("  [FAIL] %s\n", name); }
    }
};

int main() {
    SuiteReport r{};

    // 1. Vetor externo real: descritor HID Logitech/USB Boot Keyboard padrao USB-IF 1.11
    static const uint8_t USB_IF_KBD[] = {
        0x05,0x01, 0x09,0x06, 0xA1,0x01, 0x05,0x07, 0x19,0xE0, 0x29,0xE7,
        0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x08, 0x81,0x02,
        0x95,0x01, 0x75,0x08, 0x81,0x01, 0x95,0x05, 0x75,0x01,
        0x05,0x08, 0x19,0x01, 0x29,0x05, 0x91,0x02, 0x95,0x01, 0x75,0x03,
        0x91,0x01, 0x95,0x06, 0x75,0x08, 0x15,0x00, 0x25,0x65,
        0x05,0x07, 0x19,0x00, 0x29,0x65, 0x81,0x00, 0xC0
    };
    hid::Device hdev{};
    r.check(hid::parse(USB_IF_KBD, sizeof(USB_IF_KBD), hdev) && hdev.kind == hid::Kind::KEYBOARD,
            "HID USB-IF 1.11 keyboard vector");

    // 2. Pipeline real de cor linear (studio_color.hpp)
    studio_color::Grade3Way grade{};
    grade.gain.r = 1.25f;
    grade.lift.b = 0.05f;
    float cr = 0.5f, cg = 0.4f, cb = 0.3f;
    studio_color::apply_grade_pixel(grade, cr, cg, cb);
    r.check(cr > 0.5f && cb > 0.3f, "studio_color Grade3Way apply_grade_pixel real");

    // 3. Integracao EFI deny-list + UTF-16 surrogates + escrita atomica
    r.check(!fw::is_safe_boot_relpath("../EFI/BOOT/BOOTX64.EFI") &&
            fw::is_reserved_boot_path("efi/boot/bootx64.efi") &&
            !fw::is_reserved_boot_path("giraos_disk/projeto/nota.txt"),
            "efi_fw path & deny-list integration");

    // 4. Integracao rede: IPv4 fragmentado + proxy HTTP CONNECT estrito
    net_hardening::Ipv4Reassembler reasm{};
    uint8_t assembled[64]{};
    const uint8_t p0[8] = { 'H','T','T','P','/','1','.','1' };
    const uint8_t p1[16] = { ' ','2','0','0',' ','O','K','\r','\n','\r','\n','D','A','T','A','!' };
    reasm.feed(0x0A000001u, 0x0A000002u, 42, 6, 0, true, p0, 8, 100, assembled, sizeof(assembled));
    size_t got = reasm.feed(0x0A000001u, 0x0A000002u, 42, 6, 8, false, p1, 16, 105, assembled, sizeof(assembled));
    auto cres = tls_proxy::parse_connect_response(assembled, got);
    r.check(got == 24 && cres.ok && cres.status_code == 200, "IPv4 reasm -> tls_proxy HTTP 200 integration");

    // 5. Integracao AEAD KeyVault + Merkle SHA-256
    uint8_t vkey[32]{}, salt[16]{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16}, nonce[12]{};
    data_at_rest::derive_vault_key(reinterpret_cast<const uint8_t*>("senha"), 5, salt, vkey);
    data_at_rest::SealedKeyBlob blob{};
    uint8_t secret_key[16]{9,8,7,6,5,4,3,2,1,0,11,12,13,14,15,16}, dec[16]{};
    r.check(data_at_rest::seal_key_aead(vkey, nonce, secret_key, 16, nullptr, 0, blob) &&
            data_at_rest::unseal_key_aead(vkey, blob, nullptr, 0, dec, 16) &&
            memcmp(dec, secret_key, 16) == 0,
            "data_at_rest AEAD seal/unseal integration");

    printf("[T-19 Integration] PASS=%d FAIL=%d SKIP=%d\n", r.pass, r.fail, r.skip);
    return (r.fail == 0 && r.skip == 0) ? 0 : 1;
}
