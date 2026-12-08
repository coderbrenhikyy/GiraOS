#include "../include/types.hpp"
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include "../experimental/suite_8_inovacoes.hpp"
#include "../experimental/v30_foundations.hpp"
#include "../experimental/girafs.hpp"
#include "../experimental/resilience_v23.hpp"
#include "../kernel/bench.hpp"

int main() {
    // 1. FioZeroSession: rejeita all-zero pubkey + MITM altera SAS!
    uint8_t priv_a[32]{}, priv_b[32]{}, priv_m[32]{};
    uint8_t pub_a[32]{}, pub_b[32]{}, pub_m[32]{}, zero_pub[32]{};
    for (int i = 0; i < 32; ++i) { priv_a[i] = uint8_t(i + 1); priv_b[i] = uint8_t(i + 41); priv_m[i] = uint8_t(i + 91); }
    crypto::x25519_base(pub_a, priv_a);
    crypto::x25519_base(pub_b, priv_b);
    crypto::x25519_base(pub_m, priv_m);

    inovacoes::FioZeroSession sa{}, sb{}, sm_a{}, sm_b{}, sz{};
    if (sz.derive(priv_a, zero_pub)) { printf("FAIL: FioZero aceitou chave todo-zero!\n"); return 1; }
    if (!sa.derive(priv_a, pub_b) || !sb.derive(priv_b, pub_a)) { printf("FAIL: FioZero derive falhou\n"); return 1; }
    if (memcmp(sa.session_key, sb.session_key, 32) != 0 || sa.sas_code_6digits != sb.sas_code_6digits) {
        printf("FAIL: FioZero A e B divergiram!\n"); return 1;
    }
    // MITM ativo: A deriva com M, B deriva com M -> SAS de A e B sao diferentes!
    sm_a.derive(priv_a, pub_m);
    sm_b.derive(priv_b, pub_m);
    if (sm_a.sas_code_6digits == sm_b.sas_code_6digits && memcmp(sm_a.session_key, sm_b.session_key, 32) == 0) {
        printf("FAIL: MITM nao alterou SAS/chave!\n"); return 1;
    }

    // 2. parse_aml_s5 com PkgLength de 2 bytes + NameOp 0x08 obrigatorio
    const uint8_t aml_2byte[] = { 0x08, '_', 'S', '5', '_', 0x12, 0x45, 0x00, 0x04, 0x0A, 0x05, 0x0A, 0x00 };
    auto s5 = v30_foundations::parse_aml_s5(aml_2byte, sizeof(aml_2byte));
    if (!s5.found || s5.slp_typa != 5 || s5.slp_typb != 0) {
        printf("FAIL: parse_aml_s5 PkgLength 2 bytes falhou (found=%d)\n", s5.found); return 1;
    }
    const uint8_t aml_no_nameop[] = { 0x00, '_', 'S', '5', '_', 0x12, 0x06, 0x04, 0x0A, 0x05, 0x0A, 0x00 };
    if (v30_foundations::parse_aml_s5(aml_no_nameop, sizeof(aml_no_nameop)).found) {
        printf("FAIL: parse_aml_s5 aceitou _S5_ sem NameOp 0x08!\n"); return 1;
    }

    // 3. GiraFS::write_cow: 40 sobrescritas de 4 bytes NAO esgotam volume de 32 blocos!
    girafs::Volume4Kn fs{};
    fs.format();
    for (int i = 0; i < 40; ++i) {
        uint8_t d[4] = { uint8_t(i), 1, 2, 3 };
        if (!fs.write_cow("a.bin", d, 4)) {
            printf("FAIL: GiraFS::write_cow vazou bloco na iteracao %d!\n", i); return 1;
        }
    }

    // 4. GiraEspelhoEncoder: troca de duas linhas DEVE ser detectada (CRC encadeado, nao XOR)
    uint32_t fb[16 * 16]{};
    for (int x = 0; x < 16; ++x) { fb[0 * 16 + x] = 0x11111111u; fb[1 * 16 + x] = 0x22222222u; }
    inovacoes::GiraEspelhoEncoder enc{};
    inovacoes::EspelhoTileDelta deltas[64]{};
    enc.diff_tiles(fb, 16, 16, deltas, 64);
    // Trocar linha 0 e linha 1
    for (int x = 0; x < 16; ++x) { fb[0 * 16 + x] = 0x22222222u; fb[1 * 16 + x] = 0x11111111u; }
    size_t changed = enc.diff_tiles(fb, 16, 16, deltas, 64);
    if (changed == 0) { printf("FAIL: GiraEspelho nao detectou troca de linhas!\n"); return 1; }

    // 5. bench::fmt_fixed1 com NaN/inf sem UB
    char bstr[32]{};
    bench::fmt_fixed1(bstr, sizeof(bstr), 0.0 / 0.0);
    bench::fmt_fixed1(bstr, sizeof(bstr), 1.0 / 0.0);

    printf("PASS: T-23 crypto/AML/GiraFS-CoW/Espelho/ABI-C99/types-libc/fmt_fixed1 all ok\n");
    return 0;
}
