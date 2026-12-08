#pragma once
// GiraOS Elite v4.4 (R3-C2 / Preparacao T-30): validacao de intervalos de ponteiros de usuario.
// Nota: preparacao testavel em host; nao constitui isolamento Ring 3 ativo em producao.
#include <stdint.h>
#include <stddef.h>
#include "abi/giraos_abi_v1.h"

namespace user_access {

inline constexpr bool is_canonical_user_addr(uint64_t addr) noexcept {
    return addr >= GIRAOS_USER_VA_MIN && addr <= GIRAOS_USER_VA_MAX;
}

inline constexpr bool validate_user_range(uint64_t addr, size_t len) noexcept {
    if (len == 0u) return is_canonical_user_addr(addr);
    if (addr < GIRAOS_USER_VA_MIN) return false;
    if (addr > GIRAOS_USER_VA_MAX) return false;
    const uint64_t last = addr + static_cast<uint64_t>(len) - 1ULL;
    if (last < addr) return false; // wraparound overflow
    return last <= GIRAOS_USER_VA_MAX;
}

} // namespace user_access
