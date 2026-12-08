#include "../kernel/data_at_rest.hpp"
#include <stdio.h>

int main() {
    // 1. Cofre AEAD para chaves BT/SSP (nunca em claro)
    const uint8_t secret[] = "segredo-tpm-usuario-giraos";
    const uint8_t salt[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t vkey[32]{};
    data_at_rest::derive_vault_key(secret, sizeof(secret) - 1, salt, vkey);
    const uint8_t nonce[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
    const uint8_t bt_link_key[16] = {0xAA,0xBB,0xCC,0xDD,1,2,3,4,5,6,7,8,9,0xEE,0xFF,0x42};
    const uint8_t aad[] = "bt:AA:BB:CC:DD:EE:FF";

    data_at_rest::SealedKeyBlob blob{};
    if (!data_at_rest::seal_key_aead(vkey, nonce, bt_link_key, 16, aad, sizeof(aad) - 1, blob)) {
        printf("FAIL: seal_key_aead falhou\n"); return 1;
    }
    if (memcmp(blob.ciphertext, bt_link_key, 16) == 0) {
        printf("FAIL: chave BT ficou em texto claro!\n"); return 1;
    }
    uint8_t dec[32]{};
    if (!data_at_rest::unseal_key_aead(vkey, blob, aad, sizeof(aad) - 1, dec, sizeof(dec)) ||
        memcmp(dec, bt_link_key, 16) != 0) {
        printf("FAIL: unseal_key_aead valido falhou\n"); return 1;
    }
    blob.ciphertext[3] ^= 1;
    if (data_at_rest::unseal_key_aead(vkey, blob, aad, sizeof(aad) - 1, dec, sizeof(dec))) {
        printf("FAIL: ciphertext adulterado aceito!\n"); return 1;
    }

    // 2. Raiz Merkle SHA-256
    uint8_t hashes[4][32]{};
    for (int i = 0; i < 4; ++i) {
        uint8_t blk[16]{}; blk[0] = uint8_t(i + 10);
        crypto::Sha256::hash(blk, sizeof(blk), hashes[i]);
    }
    uint8_t root1[32]{}, root2[32]{};
    data_at_rest::compute_merkle_root(hashes, 4, root1);
    hashes[2][0] ^= 0x80;
    data_at_rest::compute_merkle_root(hashes, 4, root2);
    if (memcmp(root1, root2, 32) == 0) {
        printf("FAIL: raiz Merkle nao detectou alteracao de bloco!\n"); return 1;
    }

    // 3. OTA A/B anti-rollback + corte de energia entre duas copias de metadados
    data_at_rest::OtaMeta m0{}, m1{}, sel{};
    m0.generation = 1; m0.min_security_ver = 2; m0.active_slot = 0; m0.slot_ver[0] = 2;
    data_at_rest::seal_ota_meta(m0);
    m1 = m0;
    if (data_at_rest::apply_ota_update(m1, 1)) {
        printf("FAIL: anti-rollback permitiu downgrade v2 -> v1!\n"); return 1;
    }
    if (!data_at_rest::apply_ota_update(m1, 3) || m1.active_slot != 1 || m1.generation != 2) {
        printf("FAIL: upgrade valido v2 -> v3 falhou\n"); return 1;
    }
    // Simula corte de energia corrompendo m1 -> select_latest recupera m0 integro!
    data_at_rest::OtaMeta m1_corrupt = m1;
    m1_corrupt.generation = 999; // sem selar sha256
    if (!data_at_rest::select_latest_ota_meta(m0, m1_corrupt, sel) || sel.generation != 1) {
        printf("FAIL: recuperacao de corte de energia OTA falhou\n"); return 1;
    }

    // 4. CrashDump raw polling-only + validacao no boot seguinte
    uint8_t raw_part[512]{};
    if (!data_at_rest::write_raw_crash_polling(raw_part, sizeof(raw_part), 1, 0xFFFF80001234ULL, 0x7000ULL, 0, 14, "page fault")) {
        printf("FAIL: write_raw_crash_polling falhou\n"); return 1;
    }
    data_at_rest::RawCrashRecord loaded{};
    if (!data_at_rest::verify_raw_crash_on_next_boot(raw_part, sizeof(raw_part), loaded) || loaded.ip != 0xFFFF80001234ULL) {
        printf("FAIL: verify_raw_crash_on_next_boot falhou\n"); return 1;
    }
    raw_part[16] ^= 1;
    if (data_at_rest::verify_raw_crash_on_next_boot(raw_part, sizeof(raw_part), loaded)) {
        printf("FAIL: crash dump corrompido aceito!\n"); return 1;
    }

    printf("PASS: T-21 AEAD key vault + Merkle SHA-256 + OTA anti-rollback + raw CrashDump ok\n");
    return 0;
}
