#include "../experimental/ring3_el0.hpp"
extern "C" int printf(const char*, ...);

static uint64_t fake_real_clock() { return 987654321ULL; }

int main() {
    ring3::UserProcess p{};
    // PoC T-13: sobreposicao exata RW depois RX deve falhar
    if (!p.map_vma(0x10000, 0x2000, ring3::P_READ | ring3::P_WRITE)) {
        printf("FAIL: primeira VMA RW falhou\n"); return 1;
    }
    if (p.map_vma(0x10000, 0x2000, ring3::P_READ | ring3::P_EXEC) ||
        p.last_map_error != ring3::MapError::ERR_OVERLAP) {
        printf("FAIL: sobreposicao exata RW+RX foi aceita!\n"); return 1;
    }
    // Sobreposicao parcial
    if (p.map_vma(0x11000, 0x2000, ring3::P_READ) ||
        p.last_map_error != ring3::MapError::ERR_OVERLAP) {
        printf("FAIL: sobreposicao parcial foi aceita!\n"); return 1;
    }
    // Adjacente (sem sobreposicao) deve passar
    if (!p.map_vma(0x12000, 0x1000, ring3::P_READ | ring3::P_EXEC)) {
        printf("FAIL: VMA adjacente falhou\n"); return 1;
    }
    // Wrap 64 bits
    if (p.map_vma(GIRAOS_USER_VA_MAX - 0xFFFULL, 0x2000, ring3::P_READ)) {
        printf("FAIL: wrap/limite aceito\n"); return 1;
    }
    // Endereco nao-canonico (kernel space)
    if (p.map_vma(0xFFFF800000000000ULL, 0x1000, ring3::P_READ) ||
        p.last_map_error != ring3::MapError::ERR_NONCANON) {
        printf("FAIL: endereco nao-canonico aceito\n"); return 1;
    }
    // W^X direto
    if (p.map_vma(0x30000, 0x1000, ring3::P_WRITE | ring3::P_EXEC) ||
        p.last_map_error != ring3::MapError::ERR_WX) {
        printf("FAIL: W^X aceito\n"); return 1;
    }
    // GIRA_SYS_TIME_MS sem relogio -> GIRA_ERR_NOSYS (nunca constante 123456)
    if (p.dispatch_syscall(GIRA_SYS_TIME_MS, 0, 0, 0) != GIRA_ERR_NOSYS) {
        printf("FAIL: TIME_MS sem relogio nao retornou GIRA_ERR_NOSYS\n"); return 1;
    }
    p.clock_ms = fake_real_clock;
    if (p.dispatch_syscall(GIRA_SYS_TIME_MS, 0, 0, 0) != 987654321LL) {
        printf("FAIL: TIME_MS com relogio falhou\n"); return 1;
    }
    // Esgotamento MAX_VMAS -> ERR_FULL tipado
    for (size_t i = p.nvmas; i < ring3::UserProcess::MAX_VMAS; ++i) {
        if (!p.map_vma(0x100000 + i * 0x2000, 0x1000, ring3::P_READ)) {
            printf("FAIL: preenchimento VMA %zu\n", i); return 1;
        }
    }
    if (p.map_vma_ex(0x500000, 0x1000, ring3::P_READ) != ring3::MapError::ERR_FULL) {
        printf("FAIL: ERR_FULL nao retornado\n"); return 1;
    }
    printf("PASS: ring3_el0 VMA overlap/canonical/WX/ERR_FULL/TIME_MS ok\n");
    return 0;
}
