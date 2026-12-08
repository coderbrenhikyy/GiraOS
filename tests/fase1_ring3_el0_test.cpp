// GiraOS Elite - Fase 1, Rodada 2: Testes Host de Ring 3 (x86_64) e EL0 (ARM64)
// Compilacao:
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti
//       -fsanitize=address,undefined -fno-sanitize-recover=undefined
//       -I. tests/fase1_ring3_el0_test.cpp -o build/host/fase1_ring3_el0_test

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "arch/x86_64/ring3_x86.hpp"
#include "arch/arm64/el0_arm64.hpp"
#include "kernel/elf_validate.hpp"

namespace {

int g_tests_run = 0;
int g_tests_passed = 0;
int g_tests_failed = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__,     \
                         #cond);                                                 \
            return false;                                                        \
        }                                                                        \
    } while (0)

#define RUN_TEST(fn)                                                             \
    do {                                                                         \
        ++g_tests_run;                                                           \
        if (fn()) {                                                              \
            ++g_tests_passed;                                                    \
            std::printf("[PASS] %s\n", #fn);                                     \
        } else {                                                                 \
            ++g_tests_failed;                                                    \
            std::printf("[FAIL] %s\n", #fn);                                     \
        }                                                                        \
    } while (0)

// ============================================================================
// 1. Testes x86_64 (ring3_x86)
// ============================================================================

bool test_x86_gdt_user_descriptors() {
    const uint64_t ucode = ring3_x86::make_user_code_desc();
    const uint64_t udata = ring3_x86::make_user_data_desc();

    // User CS 64-bit: P=1, DPL=3, S=1, E=1, R=1, G=1, D=0, L=1
    CHECK(ucode == 0x00AFFA000000FFFFULL);
    CHECK((ucode & (1ULL << 47)) != 0ULL);          // P=1
    CHECK(((ucode >> 45) & 3ULL) == 3ULL);          // DPL=3
    CHECK((ucode & (1ULL << 44)) != 0ULL);          // S=1
    CHECK((ucode & (1ULL << 43)) != 0ULL);          // E=1 (codigo)
    CHECK((ucode & (1ULL << 41)) != 0ULL);          // R=1
    CHECK((ucode & (1ULL << 55)) != 0ULL);          // G=1
    CHECK((ucode & (1ULL << 54)) == 0ULL);          // D=0 (obrigatorio com L=1)
    CHECK((ucode & (1ULL << 53)) != 0ULL);          // L=1 (64-bit)

    // User DS 64-bit: P=1, DPL=3, S=1, E=0, W=1, G=1, DB=1, L=0
    CHECK(udata == 0x00CFF2000000FFFFULL);
    CHECK((udata & (1ULL << 47)) != 0ULL);          // P=1
    CHECK(((udata >> 45) & 3ULL) == 3ULL);          // DPL=3
    CHECK((udata & (1ULL << 44)) != 0ULL);          // S=1
    CHECK((udata & (1ULL << 43)) == 0ULL);          // E=0 (dados)
    CHECK((udata & (1ULL << 41)) != 0ULL);          // W=1
    CHECK((udata & (1ULL << 55)) != 0ULL);          // G=1
    CHECK((udata & (1ULL << 54)) != 0ULL);          // DB=1
    CHECK((udata & (1ULL << 53)) == 0ULL);          // L=0
    return true;
}

bool test_x86_star_and_sfmask_msrs() {
    const uint64_t star = ring3_x86::compute_star_msr();
    const uint64_t syscall_base = (star >> 32) & 0xFFFFULL;
    const uint64_t sysret_base  = (star >> 48) & 0xFFFFULL;

    CHECK(syscall_base == 0x0008ULL);
    CHECK(((sysret_base + 8ULL) | 3ULL) == 0x1BULL);
    CHECK(((sysret_base + 16ULL) | 3ULL) == 0x23ULL);
    CHECK(((sysret_base + 8ULL) | 3ULL) == ring3_x86::SEL_USER_DS);
    CHECK(((sysret_base + 16ULL) | 3ULL) == ring3_x86::SEL_USER_CS);

    const uint64_t sfmask = ring3_x86::compute_sfmask();
    CHECK((sfmask & 0x100ULL) != 0ULL);             // TF (bit 8)
    CHECK((sfmask & 0x200ULL) != 0ULL);             // IF (bit 9)
    CHECK((sfmask & 0x400ULL) != 0ULL);             // DF (bit 10)
    CHECK((sfmask & (1ULL << 18)) != 0ULL);         // AC (bit 18)
    return true;
}

bool test_x86_cve_2012_0217_sysret_rip() {
    // Aceita RIP canonico de usuario
    CHECK(ring3_x86::is_safe_sysret_rip(0x0000000000400000ULL));
    CHECK(ring3_x86::is_safe_sysret_rip(0x00007FFFFFFFE000ULL));

    // Rejeita nao-canonico, kernel e null
    CHECK(!ring3_x86::is_safe_sysret_rip(0x0000800000000000ULL));
    CHECK(!ring3_x86::is_safe_sysret_rip(0xFFFF800000000000ULL));
    CHECK(!ring3_x86::is_safe_sysret_rip(0x0ULL));
    return true;
}

bool test_x86_iret_frame_and_rflags_sanitization() {
    ring3_x86::IretFrame frame{};

    // Valido
    const uint64_t valid_rip = 0x0000000000400000ULL;
    const uint64_t valid_rsp = 0x00007FFFFFFFE000ULL;
    CHECK(ring3_x86::build_iret_frame(valid_rip, valid_rsp, frame));
    CHECK(frame.rip == valid_rip);
    CHECK(frame.rsp == valid_rsp);
    CHECK(frame.cs == ring3_x86::SEL_USER_CS);
    CHECK(frame.ss == ring3_x86::SEL_USER_DS);
    CHECK(frame.rflags == ring3_x86::USER_RFLAGS_SAFE);

    // Rejeita pilha desalinhada (nao multiplo de 16)
    CHECK(!ring3_x86::build_iret_frame(valid_rip, valid_rsp + 8ULL, frame));
    CHECK(!ring3_x86::build_iret_frame(valid_rip, valid_rsp + 1ULL, frame));

    // Rejeita RIP de kernel / nao-canonico / null e SP de kernel
    CHECK(!ring3_x86::build_iret_frame(0xFFFF800000400000ULL, valid_rsp, frame));
    CHECK(!ring3_x86::build_iret_frame(0x0000800000000000ULL, valid_rsp, frame));
    CHECK(!ring3_x86::build_iret_frame(0x0ULL, valid_rsp, frame));
    CHECK(!ring3_x86::build_iret_frame(valid_rip, 0xFFFF800000800000ULL, frame));

    // Sanitizacao de RFLAGS
    const uint64_t evil_rflags = ~0ULL;
    const uint64_t safe_rflags = ring3_x86::sanitize_user_rflags(evil_rflags);
    CHECK((safe_rflags & ring3_x86::USER_RFLAGS_SAFE) == ring3_x86::USER_RFLAGS_SAFE);
    CHECK((safe_rflags & (1ULL << 8)) == 0ULL);      // TF limpo
    CHECK((safe_rflags & (3ULL << 12)) == 0ULL);     // IOPL == 0
    CHECK((safe_rflags & (1ULL << 14)) == 0ULL);     // NT limpo
    CHECK((safe_rflags & (1ULL << 16)) == 0ULL);     // RF limpo
    CHECK((safe_rflags & (1ULL << 17)) == 0ULL);     // VM limpo
    CHECK((safe_rflags & (1ULL << 19)) == 0ULL);     // VIF limpo
    CHECK((safe_rflags & (1ULL << 20)) == 0ULL);     // VIP limpo
    CHECK((safe_rflags & ~0x003FFFFFULL) == 0ULL);   // bits superiores reservados limpos
    CHECK(ring3_x86::sanitize_user_rflags(0ULL) == ring3_x86::USER_RFLAGS_SAFE);
    return true;
}

bool test_x86_minimal_elf64_validation() {
    uint8_t buf[16384]{};

    // Rejeita buffer nulo ou insuficiente
    CHECK(ring3_x86::build_minimal_x86_elf64(nullptr, sizeof(buf)) == 0u);
    CHECK(ring3_x86::build_minimal_x86_elf64(buf, 64u) == 0u);

    const size_t len = ring3_x86::build_minimal_x86_elf64(buf, sizeof(buf));
    CHECK(len == ring3_x86::MINIMAL_ELF_TOTAL_SIZE);

    elf_val::Summary sum{};
    const elf_val::Err err = elf_val::validate_elf64(buf, len, sum);
    CHECK(err == elf_val::Err::OK);
    CHECK(sum.machine == elf_val::EM_X86_64);
    CHECK(sum.entry == ring3_x86::MINIMAL_ELF_TEXT_VADDR);
    CHECK(sum.load_count == 2u);

    // Segmento 0: .text (PF_R | PF_X, sem PF_W -> W^X)
    CHECK(sum.loads[0].vaddr == ring3_x86::MINIMAL_ELF_TEXT_VADDR);
    CHECK(sum.loads[0].flags == (elf_val::PF_R | elf_val::PF_X));
    CHECK((sum.loads[0].flags & elf_val::PF_W) == 0u);

    // Segmento 1: .rodata (PF_R, sem PF_W nem PF_X -> W^X)
    CHECK(sum.loads[1].vaddr == ring3_x86::MINIMAL_ELF_RODATA_VADDR);
    CHECK(sum.loads[1].flags == elf_val::PF_R);
    CHECK((sum.loads[1].flags & (elf_val::PF_W | elf_val::PF_X)) == 0u);

    // Verifica mensagem em .rodata
    CHECK(std::memcmp(buf + sum.loads[1].offset, "GiraOS Ring3 OK\n", 16u) == 0);
    return true;
}

// ============================================================================
// 2. Testes ARM64 (el0_arm64)
// ============================================================================

bool test_arm64_spsr_el0_validation_and_sanitization() {
    // Aceita EL0t (0x0) e EL0t com flags NZCV
    CHECK(el0_arm64::is_valid_el0_spsr(0x0ULL));
    CHECK(el0_arm64::is_valid_el0_spsr(el0_arm64::SPSR_EL0T_SAFE));
    CHECK(el0_arm64::is_valid_el0_spsr(0xF0000000ULL));

    // Rejeita EL1h (0x5), EL1t (0x4) e DAIF mascarado
    CHECK(!el0_arm64::is_valid_el0_spsr(0x5ULL));
    CHECK(!el0_arm64::is_valid_el0_spsr(0x4ULL));
    CHECK(!el0_arm64::is_valid_el0_spsr(1ULL << 6));   // F mascarado
    CHECK(!el0_arm64::is_valid_el0_spsr(1ULL << 7));   // I mascarado
    CHECK(!el0_arm64::is_valid_el0_spsr(0xFULL << 6)); // DAIF todo mascarado
    CHECK(!el0_arm64::is_valid_el0_spsr(0x5ULL | (0xFULL << 6)));

    // Sanitiza qualquer valor privilegiado
    const uint64_t dirty_el1 = 0x5ULL | el0_arm64::SPSR_DAIF_MASK |
                               el0_arm64::SPSR_IL_BIT | el0_arm64::SPSR_SS_BIT;
    const uint64_t san1 = el0_arm64::sanitize_spsr_el0(dirty_el1);
    CHECK(san1 == 0x0ULL);
    CHECK(el0_arm64::is_valid_el0_spsr(san1));

    const uint64_t san_all = el0_arm64::sanitize_spsr_el0(~0ULL);
    CHECK(san_all == el0_arm64::SPSR_NZCV_MASK);
    CHECK(el0_arm64::is_valid_el0_spsr(san_all));
    return true;
}

bool test_arm64_encode_ttbr0() {
    const uint64_t pa   = 0x0000000041234000ULL;
    const uint16_t asid = 0xBEEFu;
    const uint64_t ttbr = el0_arm64::encode_ttbr0(pa, asid);

    CHECK(((ttbr >> 48) & 0xFFFFULL) == asid);
    CHECK((ttbr & el0_arm64::TTBR0_BADDR_MASK) == pa);
    CHECK((ttbr & el0_arm64::TTBR0_PAGE_MASK) == 0ULL);

    // Rejeita PA nulo, desalinhado ou acima de 48 bits
    CHECK(el0_arm64::encode_ttbr0(0ULL, asid) == 0ULL);
    CHECK(el0_arm64::encode_ttbr0(pa + 1ULL, asid) == 0ULL);
    CHECK(el0_arm64::encode_ttbr0(pa + 0x800ULL, asid) == 0ULL);
    CHECK(el0_arm64::encode_ttbr0(0x0001000000000000ULL, asid) == 0ULL);
    return true;
}

bool test_arm64_esr_svc0_from_el0() {
    const uint64_t esr_svc0 = (static_cast<uint64_t>(0x15u) << 26) | 0ULL;
    const uint64_t esr_svc1 = (static_cast<uint64_t>(0x15u) << 26) | 1ULL;
    const uint64_t esr_dabt = (static_cast<uint64_t>(0x24u) << 26) | 0ULL;

    CHECK(el0_arm64::is_svc0_from_el0(esr_svc0));
    CHECK(!el0_arm64::is_svc0_from_el0(esr_svc1));
    CHECK(!el0_arm64::is_svc0_from_el0(esr_dabt));
    return true;
}

bool test_arm64_build_el0_frame_and_svc_abi() {
    el0_arm64::El0TrapFrame tf{};
    const uint64_t valid_pc = 0x0000000000400000ULL;
    const uint64_t valid_sp = 0x00007FFFFFFFE000ULL;

    // Preenche lixo antes para garantir limpeza de x[0..30]
    for (size_t i = 0; i < 31u; ++i) {
        tf.x[i] = 0xDEADBEEFULL;
    }

    CHECK(el0_arm64::build_el0_frame(valid_pc, valid_sp, tf));
    CHECK(tf.elr_el1 == valid_pc);
    CHECK(tf.sp_el0 == valid_sp);
    CHECK(tf.spsr_el1 == el0_arm64::SPSR_EL0T_SAFE);
    for (size_t i = 0; i < 31u; ++i) {
        CHECK(tf.x[i] == 0ULL);
    }

    // Rejeita PC desalinhado a 4 bytes
    CHECK(!el0_arm64::build_el0_frame(valid_pc + 1ULL, valid_sp, tf));
    CHECK(!el0_arm64::build_el0_frame(valid_pc + 2ULL, valid_sp, tf));

    // Rejeita SP desalinhado a 16 bytes
    CHECK(!el0_arm64::build_el0_frame(valid_pc, valid_sp + 4ULL, tf));
    CHECK(!el0_arm64::build_el0_frame(valid_pc, valid_sp + 8ULL, tf));

    // Rejeita PC/SP de kernel ou nao-canonicos
    CHECK(!el0_arm64::build_el0_frame(0xFFFF000000400000ULL, valid_sp, tf));
    CHECK(!el0_arm64::build_el0_frame(valid_pc, 0xFFFF000000800000ULL, tf));
    CHECK(!el0_arm64::build_el0_frame(0x0ULL, valid_sp, tf));

    // Extracao de argumentos e retorno de syscall AArch64
    tf.x[8] = GIRA_SYS_WRITE;
    tf.x[0] = 1ULL;
    tf.x[1] = 0x401000ULL;
    tf.x[2] = 14ULL;
    const auto args = el0_arm64::extract_svc_args(tf);
    CHECK(args.nr == GIRA_SYS_WRITE);
    CHECK(args.a0 == 1ULL);
    CHECK(args.a1 == 0x401000ULL);
    CHECK(args.a2 == 14ULL);

    el0_arm64::set_svc_return(tf, -22);
    CHECK(static_cast<int64_t>(tf.x[0]) == -22);
    return true;
}

bool test_arm64_minimal_elf64_validation() {
    uint8_t buf[16384]{};

    CHECK(el0_arm64::build_minimal_arm64_elf64(nullptr, sizeof(buf)) == 0u);
    CHECK(el0_arm64::build_minimal_arm64_elf64(buf, 64u) == 0u);

    const size_t len = el0_arm64::build_minimal_arm64_elf64(buf, sizeof(buf));
    CHECK(len > 0x2000u);

    elf_val::Summary sum{};
    const elf_val::Err err = elf_val::validate_elf64(buf, len, sum);
    CHECK(err == elf_val::Err::OK);
    CHECK(sum.machine == elf_val::EM_AARCH64);
    CHECK(sum.entry == 0x0000000000400000ULL);
    CHECK(sum.load_count == 2u);

    // Segmento 0: .text (PF_R | PF_X, sem PF_W -> W^X)
    CHECK(sum.loads[0].vaddr == 0x0000000000400000ULL);
    CHECK(sum.loads[0].flags == (elf_val::PF_R | elf_val::PF_X));
    CHECK((sum.loads[0].flags & elf_val::PF_W) == 0u);

    // Segmento 1: .rodata (PF_R, sem PF_W nem PF_X -> W^X)
    CHECK(sum.loads[1].vaddr == 0x0000000000401000ULL);
    CHECK(sum.loads[1].flags == elf_val::PF_R);
    CHECK((sum.loads[1].flags & (elf_val::PF_W | elf_val::PF_X)) == 0u);

    // Verifica mensagem em .rodata
    CHECK(std::memcmp(buf + sum.loads[1].offset, "GiraOS EL0 OK\n", 14u) == 0);
    return true;
}

} // namespace

int main() {
    std::printf("=== GiraOS Fase 1 Rodada 2: Ring 3 (x86_64) & EL0 (ARM64) Tests ===\n");

    RUN_TEST(test_x86_gdt_user_descriptors);
    RUN_TEST(test_x86_star_and_sfmask_msrs);
    RUN_TEST(test_x86_cve_2012_0217_sysret_rip);
    RUN_TEST(test_x86_iret_frame_and_rflags_sanitization);
    RUN_TEST(test_x86_minimal_elf64_validation);

    RUN_TEST(test_arm64_spsr_el0_validation_and_sanitization);
    RUN_TEST(test_arm64_encode_ttbr0);
    RUN_TEST(test_arm64_esr_svc0_from_el0);
    RUN_TEST(test_arm64_build_el0_frame_and_svc_abi);
    RUN_TEST(test_arm64_minimal_elf64_validation);

    std::printf("=== Resultado: %d/%d passaram (%d falhas) ===\n",
                g_tests_passed, g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? 0 : 1;
}
