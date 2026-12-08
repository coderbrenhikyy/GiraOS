#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v2.4 (T-13) — Modelo em RAM de isolamento Ring 3 / EL0 + Syscalls ABI v1.
// NOTA: Modelo de referencia em RAM (nao executa hardware Ring 3 / EL0 real; ver docs/PLANO-RING3-EL0.md / T-30).
// Freestanding C++20: validacao estrita de ponteiros user-space, politica W^X, deteccao de sobreposicao de VMAs.
#include "../include/types.hpp"
#include "../include/giraos_abi_v1.h"

namespace ring3 {

enum PagePerm : uint8_t {
    P_READ  = 1u << 0,
    P_WRITE = 1u << 1,
    P_EXEC  = 1u << 2,
    P_USER  = 1u << 3
};

enum class MapError : int32_t {
    OK          = 0,
    ERR_FULL    = -1,
    ERR_ALIGN   = -2,
    ERR_RANGE   = -3,
    ERR_WX      = -4,
    ERR_OVERLAP = -5,
    ERR_NONCANON = -6
};

struct Vma {
    uint64_t base = 0;
    uint64_t size = 0;
    uint8_t  perm = 0;
};

struct UserProcess {
    static constexpr size_t MAX_VMAS = 16;
    uint32_t pid = 0;
    bool     is_ring3_el0 = true;
    Vma      vmas[MAX_VMAS]{};
    size_t   nvmas = 0;
    int64_t  exit_code = 0;
    bool     exited = false;
    uint64_t syscalls_handled = 0;
    MapError last_map_error = MapError::OK;
    uint64_t (*clock_ms)() = nullptr; // [T-13] Relogio real injetavel; sem relogio -> GIRA_ERR_NOSYS

    static constexpr bool is_canonical_user(uint64_t addr) {
        // Endereco canonico de user-space (bit 47 == 0 em 48-bit VA, abaixo de GIRAOS_USER_VA_MAX).
        return addr != 0 && addr <= GIRAOS_USER_VA_MAX && ((addr >> 47) == 0);
    }

    // [T-13] Mapeamento com erro tipado, validacao canonica, W^X e rejeicao de sobreposicao.
    MapError map_vma_ex(uint64_t base, uint64_t size, uint8_t perm) {
        if (nvmas >= MAX_VMAS) { last_map_error = MapError::ERR_FULL; return last_map_error; }
        if (size == 0 || (base & 0xFFFu) != 0 || (size & 0xFFFu) != 0) {
            last_map_error = MapError::ERR_ALIGN; return last_map_error;
        }
        if (!is_canonical_user(base)) {
            last_map_error = MapError::ERR_NONCANON; return last_map_error;
        }
        if (size > GIRAOS_USER_VA_MAX - base) {
            last_map_error = MapError::ERR_RANGE; return last_map_error;
        }
        if ((perm & P_WRITE) && (perm & P_EXEC)) {
            last_map_error = MapError::ERR_WX; return last_map_error;
        }
        const uint64_t end = base + size;
        for (size_t i = 0; i < nvmas; ++i) {
            const uint64_t vbase = vmas[i].base;
            const uint64_t vend  = vbase + vmas[i].size;
            if (base < vend && vbase < end) {
                last_map_error = MapError::ERR_OVERLAP;
                return last_map_error;
            }
        }
        vmas[nvmas++] = Vma{base, size, static_cast<uint8_t>(perm | P_USER)};
        last_map_error = MapError::OK;
        return MapError::OK;
    }

    // Politica W^X estrita + anti-sobreposicao (wrapper booleano compativel).
    bool map_vma(uint64_t base, uint64_t size, uint8_t perm) {
        return map_vma_ex(base, size, perm) == MapError::OK;
    }

    // Valida se um intervalo de ponteiro de user-space pertence a uma VMA com a permissao pedida.
    bool validate_user_ptr(uint64_t addr, uint64_t len, uint8_t req_perm) const {
        if (!is_canonical_user(addr) || len == 0 || len > GIRAOS_USER_VA_MAX - addr) return false;
        uint64_t end = addr + len;
        for (size_t i = 0; i < nvmas; ++i) {
            if (addr >= vmas[i].base && end <= vmas[i].base + vmas[i].size) {
                return (vmas[i].perm & req_perm) == req_perm;
            }
        }
        return false;
    }

    int64_t dispatch_syscall(uint32_t num, uint64_t a0, uint64_t a1, uint64_t a2) {
        ++syscalls_handled;
        switch (num) {
            case GIRA_SYS_EXIT:
                exit_code = static_cast<int64_t>(a0);
                exited = true;
                return GIRA_OK;
            case GIRA_SYS_WRITE:
                if (!validate_user_ptr(a0, a1, P_READ | P_USER)) return GIRA_ERR_FAULT;
                return static_cast<int64_t>(a1);
            case GIRA_SYS_TIME_MS:
                if (!clock_ms) return GIRA_ERR_NOSYS;
                return static_cast<int64_t>(clock_ms());
            case GIRA_SYS_MAP: {
                MapError err = map_vma_ex(a0, a1, static_cast<uint8_t>(a2));
                if (err == MapError::OK) return GIRA_OK;
                if (err == MapError::ERR_WX) return GIRA_ERR_PERM;
                return GIRA_ERR_INVAL;
            }
            default:
                return GIRA_ERR_NOSYS;
        }
    }
};

}  // namespace ring3
