// Rodada 3 — Bloco C (R3-C2): Testes unitarios em host da preparacao Ring 3/EL0
// (ABI v1, user_access, elf_validate). NAO implica Ring 3 ativo em producao.
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../kernel/abi/giraos_abi_v1.h"
#include "../kernel/user_access.hpp"
#include "../kernel/elf_validate.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) ++g_pass;
    else { ++g_fail; std::fprintf(stderr, "FAIL: %s\n", msg); }
}

void wr16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
void wr32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF); }
void wr64(uint8_t* p, uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF); }

std::vector<uint8_t> make_elf64(uint32_t flags, uint64_t vaddr, uint64_t offset, uint64_t filesz, uint64_t memsz) {
    std::vector<uint8_t> img(8192, 0);
    img[0] = 0x7F; img[1] = 'E'; img[2] = 'L'; img[3] = 'F';
    img[4] = 2; img[5] = 1; img[6] = 1;
    wr16(img.data() + 16, 2);   // ET_EXEC
    wr16(img.data() + 18, 62);  // EM_X86_64
    wr64(img.data() + 24, vaddr);
    wr64(img.data() + 32, 64);  // e_phoff
    wr16(img.data() + 54, 56);  // e_phentsize
    wr16(img.data() + 56, 1);   // e_phnum
    uint8_t* ph = img.data() + 64;
    wr32(ph + 0, elf_val::PT_LOAD);
    wr32(ph + 4, flags);
    wr64(ph + 8, offset);
    wr64(ph + 16, vaddr);
    wr64(ph + 32, filesz);
    wr64(ph + 40, memsz);
    wr64(ph + 48, 4096);
    return img;
}

} // namespace

int main() {
    // 1) user_access
    check(!user_access::validate_user_range(0x0, 16), "Null pointer rejected");
    check(!user_access::validate_user_range(0x1000, 16), "Null-guard (<64 KiB) rejected");
    check(!user_access::validate_user_range(0xFFFF800000000000ULL, 16), "Kernel-space pointer rejected");
    check(!user_access::validate_user_range(GIRAOS_USER_VA_MAX - 4, 16), "Boundary crossing USER_VA_MAX rejected");
    check(!user_access::validate_user_range(0xFFFFFFFFFFFFFFF0ULL, 64), "Wraparound overflow rejected");
    check(user_access::validate_user_range(0x0000000000400000ULL, 4096), "Valid user range accepted");

    // 2) elf_validate
    elf_val::Summary sum{};
    auto good = make_elf64(elf_val::PF_R | elf_val::PF_X, 0x400000, 0x1000, 256, 256);
    check(elf_val::validate_elf64(good.data(), good.size(), sum) == elf_val::Err::OK && sum.load_count == 1,
          "Valid RX ELF64 accepted");

    auto wx = make_elf64(elf_val::PF_R | elf_val::PF_W | elf_val::PF_X, 0x400000, 0x1000, 256, 256);
    check(elf_val::validate_elf64(wx.data(), wx.size(), sum) == elf_val::Err::WX_VIOLATION,
          "W+X ELF64 segment rejected");

    auto kern = make_elf64(elf_val::PF_R | elf_val::PF_X, 0xFFFF800000400000ULL, 0x1000, 256, 256);
    check(elf_val::validate_elf64(kern.data(), kern.size(), sum) == elf_val::Err::NON_USER_ADDRESS,
          "Kernel-address ELF64 rejected");

    auto bad_align = make_elf64(elf_val::PF_R, 0x400123, 0x1000, 256, 256);
    check(elf_val::validate_elf64(bad_align.data(), bad_align.size(), sum) == elf_val::Err::BAD_ALIGNMENT,
          "Misaligned vaddr/offset ELF64 rejected");

    auto oob = make_elf64(elf_val::PF_R, 0x400000, 0x1000, 99999, 99999);
    check(elf_val::validate_elf64(oob.data(), oob.size(), sum) == elf_val::Err::BAD_SIZES,
          "File OOB ELF64 rejected");

    std::printf("[GiraOS R3-C2 Ring3/EL0 Prep Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
