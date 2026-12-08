#include "../experimental/girafs.hpp"
#include <stdio.h>

int main() {
    static_assert(sizeof(girafs::Superblock::total_blocks) == 8, "total_blocks deve ser uint64_t (64 bits)");
    girafs::Volume4Kn vol{};
    vol.format();
    const uint8_t d1[] = "dados_v1";
    const uint8_t d2[] = "dados_v2_novo";
    if (!vol.write_cow("a.txt", d1, sizeof(d1))) return 1; // gen=1 -> sb_alt[1]
    if (!vol.write_cow("a.txt", d2, sizeof(d2))) return 1; // gen=2 -> sb_alt[0]
    uint64_t g_ok = vol.sb.generation;

    // Simula corte de energia corrompendo o superbloco mais novo (sb_alt[g_ok & 1])
    vol.sb_alt[g_ok & 1u].crc32c ^= 0xDEADBEEFu;
    if (!vol.recover_superblock()) { printf("FAIL: recover_superblock falhou\n"); return 1; }
    if (vol.sb.generation != g_ok - 1) {
        printf("FAIL: esperado fallback para gen=%llu, obtido %llu\n",
               (unsigned long long)(g_ok - 1), (unsigned long long)vol.sb.generation);
        return 1;
    }
    printf("PASS: T-33 GiraFS 64-bit total_blocks + dual alternating superblock recovery ok (gen %llu -> %llu)\n",
           (unsigned long long)g_ok, (unsigned long long)vol.sb.generation);
    return 0;
}
