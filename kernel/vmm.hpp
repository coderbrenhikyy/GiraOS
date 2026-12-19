#ifndef GIRAOS_KERNEL_VMM_HPP
#define GIRAOS_KERNEL_VMM_HPP

// GiraOS Elite v4.4 - Virtual Memory Manager (VMM)
// Tabelas de pagina de 4 niveis por processo (x86_64 e ARM64) com W^X absoluto.
// Codigo 100% freestanding C++20 sem dependencias de libc/STL.

#include <stdint.h>
#include <stddef.h>

#include "../include/types.hpp"
#include "abi/giraos_abi_v1.h"
#include "user_access.hpp"
#include "spinlock.hpp"

namespace vmm {

// ============================================================================
// Arquiteturas suportadas e codigos de status
// ============================================================================

enum class Arch : uint8_t {
    X86_64 = 0,
    ARM64  = 1,
};

enum class Status : int32_t {
    OK                  =  0,
    ERR_INVALID_ARG     = -1,
    ERR_UNALIGNED       = -2,
    ERR_NON_CANONICAL   = -3,
    ERR_WX              = -4,
    ERR_ALREADY_MAPPED  = -5,
    ERR_NOT_MAPPED      = -6,
    ERR_OOM             = -7,
    ERR_NOT_INITIALIZED = -8,
};

// ============================================================================
// Constantes de paginacao (4 KiB, 4 niveis, 512 entradas por tabela)
// ============================================================================

inline constexpr uint64_t PAGE_SIZE         = GIRAOS_PAGE_SIZE;
inline constexpr uint64_t PAGE_MASK         = PAGE_SIZE - 1ULL;
inline constexpr size_t   ENTRIES_PER_TABLE = 512u;

// ============================================================================
// Flags reais de hardware - x86_64 (PML4 -> PDPT -> PD -> PT, 4 KiB)
// ============================================================================

inline constexpr uint64_t X86_P         = 1ULL << 0;
inline constexpr uint64_t X86_RW        = 1ULL << 1;
inline constexpr uint64_t X86_US        = 1ULL << 2;
inline constexpr uint64_t X86_PWT       = 1ULL << 3;
inline constexpr uint64_t X86_PCD       = 1ULL << 4;
inline constexpr uint64_t X86_A         = 1ULL << 5;
inline constexpr uint64_t X86_D         = 1ULL << 6;
inline constexpr uint64_t X86_NX        = 1ULL << 63;
inline constexpr uint64_t X86_ADDR_MASK = 0x000FFFFFFFFFF000ULL;

// Bit disponivel para software (AVL[0] = bit 9) usado para marcar pagina guarda
inline constexpr uint64_t X86_SW_GUARD  = 1ULL << 9;

// ============================================================================
// Flags reais de hardware - ARM64 (L0 -> L1 -> L2 -> L3, granulo 4 KiB)
// ============================================================================

inline constexpr uint64_t A64_VALID         = 1ULL << 0;
inline constexpr uint64_t A64_TABLE_OR_PAGE = 1ULL << 1;
inline constexpr uint64_t A64_ATTR_NORMAL   = (0ULL << 2);
inline constexpr uint64_t A64_AP_EL0_RW     = (1ULL << 6);
inline constexpr uint64_t A64_AP_EL1_RO     = (2ULL << 6);
inline constexpr uint64_t A64_AP_EL0_RO     = (3ULL << 6);
inline constexpr uint64_t A64_AP_MASK       = (3ULL << 6);
inline constexpr uint64_t A64_SH_INNER      = (3ULL << 8);
inline constexpr uint64_t A64_AF            = (1ULL << 10);
inline constexpr uint64_t A64_PXN           = 1ULL << 53;
inline constexpr uint64_t A64_UXN           = 1ULL << 54;
inline constexpr uint64_t A64_ADDR_MASK     = 0x0000FFFFFFFFF000ULL;

// Bit disponivel para software (PBHA/SW[0] = bit 55) usado para marcar pagina guarda
inline constexpr uint64_t A64_SW_GUARD      = 1ULL << 55;

// ============================================================================
// Permissoes portaveis (bitmask uint32_t)
// ============================================================================

inline constexpr uint32_t PERM_READ  = 1u;
inline constexpr uint32_t PERM_WRITE = 2u;
inline constexpr uint32_t PERM_EXEC  = 4u;
inline constexpr uint32_t PERM_USER  = 8u;
inline constexpr uint32_t PERM_GUARD = 16u;

// ============================================================================
// Interface leve FrameAllocator (desacoplada do PMM)
// ============================================================================

struct FrameAllocator {
    void* ctx = nullptr;
    uint64_t (*alloc_frame)(void* ctx) = nullptr;
    void (*free_frame)(void* ctx, uint64_t phys) = nullptr;
    void* (*phys_to_virt)(void* ctx, uint64_t phys) = nullptr;
    void (*invalidate_tlb)(void* ctx, uint64_t vaddr) = nullptr;

    constexpr bool valid() const noexcept {
        return alloc_frame != nullptr &&
               free_frame != nullptr &&
               phys_to_virt != nullptr;
    }
};

namespace detail {

inline void* to_virt_ptr(void* p) noexcept {
    return p;
}

inline void* to_virt_ptr(uint64_t addr) noexcept {
    return reinterpret_cast<void*>(static_cast<uintptr_t>(addr));
}

inline void zero_table(uint64_t* table) noexcept {
    for (size_t i = 0; i < ENTRIES_PER_TABLE; ++i) {
        table[i] = 0ULL;
    }
}

inline constexpr size_t level_index(uint64_t vaddr, uint8_t level) noexcept {
    // level 0: bits [47:39], level 1: [38:30], level 2: [29:21], level 3: [20:12]
    const uint32_t shift = static_cast<uint32_t>(39u - static_cast<uint32_t>(level) * 9u);
    return static_cast<size_t>((vaddr >> shift) & 0x1FFULL);
}

inline constexpr bool is_canonical_addr(Arch arch, uint64_t vaddr) noexcept {
    if (arch == Arch::X86_64) {
        const uint64_t top = vaddr >> 47;
        return top == 0ULL || top == 0x1FFFFULL;
    }
    // ARM64 TTBR0_EL1 (espaco de processo de raiz unica): aceita apenas metade baixa (0x0000...),
    // bloqueando aliasing com TTBR1 (0xFFFF...) na mesma tabela raiz.
    const uint64_t top16 = vaddr >> 48;
    return top16 == 0ULL;
}

inline constexpr bool is_wx_violation_perms(uint32_t perms) noexcept {
    return (perms & (PERM_WRITE | PERM_EXEC)) == (PERM_WRITE | PERM_EXEC);
}

} // namespace detail

// Adaptador inline para conectar qualquer PhysicalMemoryManager ao FrameAllocator
template <typename PmmT>
inline FrameAllocator make_allocator(PmmT& pmm) noexcept {
    FrameAllocator alloc{};
    alloc.ctx = static_cast<void*>(&pmm);
    alloc.alloc_frame = [](void* c) -> uint64_t {
        return static_cast<PmmT*>(c)->alloc_frame();
    };
    alloc.free_frame = [](void* c, uint64_t phys) -> void {
        static_cast<void>(static_cast<PmmT*>(c)->free_frame(phys));
    };
    alloc.phys_to_virt = [](void* c, uint64_t phys) -> void* {
        if constexpr (requires(PmmT& p, uint64_t pa) { p.phys_to_virt(pa); }) {
            return detail::to_virt_ptr(static_cast<PmmT*>(c)->phys_to_virt(phys));
        } else {
            return reinterpret_cast<void*>(static_cast<uintptr_t>(phys));
        }
    };
    return alloc;
}

// ============================================================================
// VmmSpace - Espaco de enderecamento virtual por processo (4 niveis)
// ============================================================================

class VmmSpace {
public:
    constexpr VmmSpace() noexcept = default;
    VmmSpace(const VmmSpace&) = delete;
    VmmSpace& operator=(const VmmSpace&) = delete;

    // Aloca frame raiz (PML4 ou L0) zerado.
    Status init(Arch arch, FrameAllocator alloc) noexcept {
        gira::IrqSpinGuard guard(lock_);

        if (!alloc.valid()) {
            return Status::ERR_INVALID_ARG;
        }
        if (root_phys_ != 0ULL) {
            destroy_locked(false);
        }

        const uint64_t root = alloc.alloc_frame(alloc.ctx);
        if (root == 0ULL) {
            return Status::ERR_OOM;
        }
        const uint64_t root_mask = (arch == Arch::X86_64) ? X86_ADDR_MASK : A64_ADDR_MASK;
        if ((root & PAGE_MASK) != 0ULL || (root & ~root_mask) != 0ULL) {
            alloc.free_frame(alloc.ctx, root);
            return Status::ERR_UNALIGNED;
        }

        auto* root_tbl = static_cast<uint64_t*>(alloc.phys_to_virt(alloc.ctx, root));
        if (root_tbl == nullptr) {
            alloc.free_frame(alloc.ctx, root);
            return Status::ERR_INVALID_ARG;
        }
        detail::zero_table(root_tbl);

        arch_         = arch;
        alloc_        = alloc;
        root_phys_    = root;
        mapped_pages_ = 0u;
        table_frames_ = 1u;
        return Status::OK;
    }

    // Percorre recursivamente a arvore de 4 niveis liberando tabelas intermediarias
    // (e opcionalmente os frames de dados mapeados) e zera root_phys_.
    void destroy(bool free_mapped_frames = false) noexcept {
        gira::IrqSpinGuard guard(lock_);
        destroy_locked(free_mapped_frames);
    }

    // Mapeia uma pagina 4 KiB aplicando W^X, validacao canonica e rollback em OOM.
    Status map_page(uint64_t vaddr, uint64_t paddr, uint32_t perms) noexcept {
        gira::IrqSpinGuard guard(lock_);

        if (root_phys_ == 0ULL) {
            return Status::ERR_NOT_INITIALIZED;
        }
        if ((vaddr & PAGE_MASK) != 0ULL || (paddr & PAGE_MASK) != 0ULL) {
            return Status::ERR_UNALIGNED;
        }
        if ((paddr & ~addr_mask()) != 0ULL) {
            return Status::ERR_INVALID_ARG;
        }
        if (!detail::is_canonical_addr(arch_, vaddr)) {
            return Status::ERR_NON_CANONICAL;
        }
        if ((perms & PERM_USER) != 0u && !user_access::is_canonical_user_addr(vaddr)) {
            return Status::ERR_NON_CANONICAL;
        }
        constexpr uint32_t KNOWN_PERMS = PERM_READ | PERM_WRITE | PERM_EXEC | PERM_USER | PERM_GUARD;
        if ((perms & ~KNOWN_PERMS) != 0u) {
            return Status::ERR_INVALID_ARG;
        }
        if ((perms & (PERM_READ | PERM_WRITE | PERM_EXEC | PERM_GUARD)) == 0u) {
            return Status::ERR_INVALID_ARG;
        }
        if (detail::is_wx_violation_perms(perms)) {
            return Status::ERR_WX;
        }

        uint64_t* created_slots[3] = { nullptr, nullptr, nullptr };
        uint64_t  created_phys[3]  = { 0ULL, 0ULL, 0ULL };
        size_t    created_count    = 0u;

        uint64_t cur_phys = root_phys_;
        for (uint8_t level = 0; level < 3u; ++level) {
            auto* table = table_ptr(cur_phys);
            if (table == nullptr) {
                rollback_tables(created_slots, created_phys, created_count);
                return Status::ERR_INVALID_ARG;
            }

            const size_t idx = detail::level_index(vaddr, level);
            uint64_t entry = table[idx];

            if (!is_table_present(entry)) {
                const uint64_t next_phys = alloc_.alloc_frame(alloc_.ctx);
                if (next_phys == 0ULL) {
                    rollback_tables(created_slots, created_phys, created_count);
                    return Status::ERR_OOM;
                }
                if ((next_phys & PAGE_MASK) != 0ULL || (next_phys & ~addr_mask()) != 0ULL) {
                    alloc_.free_frame(alloc_.ctx, next_phys);
                    rollback_tables(created_slots, created_phys, created_count);
                    return Status::ERR_UNALIGNED;
                }

                auto* next_tbl = table_ptr(next_phys);
                if (next_tbl == nullptr) {
                    alloc_.free_frame(alloc_.ctx, next_phys);
                    rollback_tables(created_slots, created_phys, created_count);
                    return Status::ERR_INVALID_ARG;
                }
                detail::zero_table(next_tbl);

                table[idx] = encode_table_entry(next_phys, (perms & PERM_USER) != 0u);
                created_slots[created_count] = &table[idx];
                created_phys[created_count]  = next_phys;
                ++created_count;
                ++table_frames_;

                cur_phys = next_phys;
            } else {
                // Em x86_64, entradas intermediarias precisam de X86_US se houver folha user abaixo.
                if (arch_ == Arch::X86_64 && (perms & PERM_USER) != 0u && (entry & X86_US) == 0ULL) {
                    table[idx] = entry | X86_US;
                }
                cur_phys = entry & addr_mask();
            }
        }

        auto* leaf_table = table_ptr(cur_phys);
        if (leaf_table == nullptr) {
            rollback_tables(created_slots, created_phys, created_count);
            return Status::ERR_INVALID_ARG;
        }

        const size_t leaf_idx = detail::level_index(vaddr, 3u);
        if (is_leaf_occupied(leaf_table[leaf_idx])) {
            rollback_tables(created_slots, created_phys, created_count);
            return Status::ERR_ALREADY_MAPPED;
        }

        leaf_table[leaf_idx] = encode_leaf_entry(paddr, perms);
        ++mapped_pages_;
        return Status::OK;
    }

    // Remove o mapeamento da folha e retorna o endereco fisico se out_paddr != nullptr.
    // VMM-07: apos limpar a folha, poda em cascata as tabelas intermediarias que
    // ficaram vazias (PT -> PD -> PDPT), devolvendo seus frames ao alocador e
    // atualizando table_frames_. A raiz nunca e liberada. Uma tabela so e podada
    // quando TODAS as suas 512 entradas estao zeradas, logo nenhuma pagina
    // vizinha e afetada e nenhuma tabela ainda referenciada e liberada.
    Status unmap_page(uint64_t vaddr, uint64_t* out_paddr = nullptr) noexcept {
        gira::IrqSpinGuard guard(lock_);

        if (root_phys_ == 0ULL) {
            return Status::ERR_NOT_INITIALIZED;
        }
        if ((vaddr & PAGE_MASK) != 0ULL) {
            return Status::ERR_UNALIGNED;
        }
        if (!detail::is_canonical_addr(arch_, vaddr)) {
            return Status::ERR_NON_CANONICAL;
        }

        uint64_t* tables[4] = { nullptr, nullptr, nullptr, nullptr };
        uint64_t* parent_slots[3] = { nullptr, nullptr, nullptr };
        uint64_t cur_phys = root_phys_;
        for (uint8_t level = 0; level < 3u; ++level) {
            auto* table = table_ptr(cur_phys);
            if (table == nullptr) {
                return Status::ERR_INVALID_ARG;
            }
            tables[level] = table;
            const size_t idx = detail::level_index(vaddr, level);
            const uint64_t entry = table[idx];
            if (!is_table_present(entry)) {
                return Status::ERR_NOT_MAPPED;
            }
            parent_slots[level] = &table[idx];
            cur_phys = entry & addr_mask();
        }

        auto* leaf_table = table_ptr(cur_phys);
        if (leaf_table == nullptr) {
            return Status::ERR_INVALID_ARG;
        }
        tables[3] = leaf_table;

        const size_t leaf_idx = detail::level_index(vaddr, 3u);
        uint64_t* leaf_slot = &leaf_table[leaf_idx];
        if (!is_leaf_occupied(*leaf_slot)) {
            return Status::ERR_NOT_MAPPED;
        }

        if (out_paddr != nullptr) {
            *out_paddr = (*leaf_slot) & addr_mask();
        }
        *leaf_slot = 0ULL;
        // Revoke stale translations before the backing frame can be recycled.
        if (alloc_.invalidate_tlb != nullptr) {
            alloc_.invalidate_tlb(alloc_.ctx, vaddr);
        }
        if (mapped_pages_ > 0u) {
            --mapped_pages_;
        }

        // Poda em cascata: da folha em direcao a raiz, libera cada tabela
        // intermediaria que ficou totalmente vazia (para no primeiro nivel
        // que ainda contem alguma entrada).
        for (int level = 3; level >= 1; --level) {
            if (!is_table_empty(tables[level])) {
                break;
            }
            const uint64_t child_phys = (*parent_slots[level - 1]) & addr_mask();
            *parent_slots[level - 1] = 0ULL;
            if (child_phys != 0ULL) {
                alloc_.free_frame(alloc_.ctx, child_phys);
                if (table_frames_ > 0u) {
                    --table_frames_;
                }
            }
        }
        return Status::OK;
    }

    // Atualiza permissoes de uma pagina ja mapeada aplicando W^X absoluto.
    Status protect_page(uint64_t vaddr, uint32_t new_perms) noexcept {
        gira::IrqSpinGuard guard(lock_);

        if (root_phys_ == 0ULL) {
            return Status::ERR_NOT_INITIALIZED;
        }
        if ((vaddr & PAGE_MASK) != 0ULL) {
            return Status::ERR_UNALIGNED;
        }
        if (!detail::is_canonical_addr(arch_, vaddr)) {
            return Status::ERR_NON_CANONICAL;
        }
        if ((new_perms & PERM_USER) != 0u && !user_access::is_canonical_user_addr(vaddr)) {
            return Status::ERR_NON_CANONICAL;
        }
        constexpr uint32_t KNOWN_PERMS = PERM_READ | PERM_WRITE | PERM_EXEC | PERM_USER | PERM_GUARD;
        if ((new_perms & ~KNOWN_PERMS) != 0u || (new_perms & (PERM_READ | PERM_WRITE | PERM_EXEC | PERM_GUARD)) == 0u) {
            return Status::ERR_INVALID_ARG;
        }
        if (detail::is_wx_violation_perms(new_perms)) {
            return Status::ERR_WX;
        }

        uint64_t* leaf_slot = walk_to_leaf_slot(vaddr, false);
        if (leaf_slot == nullptr || !is_leaf_occupied(*leaf_slot)) {
            return Status::ERR_NOT_MAPPED;
        }
        const uint32_t old_perms = decode_leaf_perms(*leaf_slot);
        // Proibe promocao silenciosa de pagina de supervisor para user-space em protect_page.
        if ((old_perms & PERM_USER) == 0u && (new_perms & PERM_USER) != 0u) {
            return Status::ERR_INVALID_ARG;
        }
        if ((new_perms & PERM_USER) != 0u) {
            (void)walk_to_leaf_slot(vaddr, true);
        }

        const uint64_t paddr = (*leaf_slot) & addr_mask();
        *leaf_slot = encode_leaf_entry(paddr, new_perms);
        if (alloc_.invalidate_tlb != nullptr) {
            alloc_.invalidate_tlb(alloc_.ctx, vaddr);
        }
        return Status::OK;
    }

    // Faz walk real nos 4 niveis traduzindo vaddr -> paddr (+ offset), permissoes e PTE bruto.
    bool translate(uint64_t vaddr,
                   uint64_t* out_paddr,
                   uint32_t* out_perms = nullptr,
                   uint64_t* out_raw_pte = nullptr) const noexcept {
        gira::IrqSpinGuard guard(lock_);

        if (root_phys_ == 0ULL || !detail::is_canonical_addr(arch_, vaddr)) {
            return false;
        }

        uint64_t cur_phys = root_phys_;
        for (uint8_t level = 0; level < 3u; ++level) {
            const auto* table = table_ptr(cur_phys);
            if (table == nullptr) {
                return false;
            }
            const uint64_t entry = table[detail::level_index(vaddr, level)];
            if (!is_table_present(entry)) {
                return false;
            }
            cur_phys = entry & addr_mask();
        }

        const auto* leaf_table = table_ptr(cur_phys);
        if (leaf_table == nullptr) {
            return false;
        }

        const uint64_t leaf = leaf_table[detail::level_index(vaddr, 3u)];
        if (out_raw_pte != nullptr) {
            *out_raw_pte = leaf;
        }
        if (out_perms != nullptr) {
            *out_perms = decode_leaf_perms(leaf);
        }

        if (!is_leaf_present(leaf)) {
            return false;
        }

        if (out_paddr != nullptr) {
            *out_paddr = (leaf & addr_mask()) | (vaddr & PAGE_MASK);
        }
        return true;
    }

    // Audita TODAS as folhas da arvore verificando 0 paginas RWX (e em ARM64, 0 User sem PXN).
    bool verify_wx_invariant(size_t* out_pages_checked = nullptr,
                             size_t* out_violations = nullptr) const noexcept {
        gira::IrqSpinGuard guard(lock_);

        size_t checked    = 0u;
        size_t violations = 0u;

        if (root_phys_ != 0ULL) {
            audit_level(root_phys_, 0u, checked, violations);
        }

        if (out_pages_checked != nullptr) {
            *out_pages_checked = checked;
        }
        if (out_violations != nullptr) {
            *out_violations = violations;
        }
        return violations == 0u;
    }

    // Visita cada folha presente (ou guarda) da arvore, em ordem de VA
    // crescente, chamando fn(va, paddr, perms, raw_pte). Devolve o numero de
    // folhas visitadas. Usado pelo espelho Ring 3 (P-RING3-1, correcao
    // P0-1): enumerar exatamente as paginas do processo sem varrer o
    // espaco de enderecos inteiro. A folha de guarda e visitada com
    // PERM_GUARD (o chamador decide se a espelha — o espelho NAO a inclui).
    template <typename Fn>
    size_t for_each_leaf(Fn&& fn) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        size_t visited = 0u;
        if (root_phys_ != 0ULL) {
            for_each_leaf_level(root_phys_, 0u, 0ULL, fn, visited);
        }
        return visited;
    }

    uint64_t root_phys() const noexcept {
        gira::IrqSpinGuard guard(lock_);
        return root_phys_;
    }

    Arch arch() const noexcept {
        gira::IrqSpinGuard guard(lock_);
        return arch_;
    }

    size_t mapped_pages() const noexcept {
        gira::IrqSpinGuard guard(lock_);
        return mapped_pages_;
    }

    size_t table_frames() const noexcept {
        gira::IrqSpinGuard guard(lock_);
        return table_frames_;
    }

    // Valor pronto para registrador CR3 (x86_64)
    uint64_t cr3_value() const noexcept {
        gira::IrqSpinGuard guard(lock_);
        return root_phys_ & X86_ADDR_MASK;
    }

    // Valor pronto para registrador TTBR0_EL1 (ARM64: ASID[63:48] | BADDR[47:12])
    uint64_t ttbr0_value(uint16_t asid = 0u) const noexcept {
        gira::IrqSpinGuard guard(lock_);
        return (static_cast<uint64_t>(asid) << 48) | (root_phys_ & A64_ADDR_MASK);
    }

private:
    mutable gira::Spinlock lock_{};
    Arch           arch_         = Arch::X86_64;
    FrameAllocator alloc_{};
    uint64_t       root_phys_    = 0ULL;
    size_t         mapped_pages_ = 0u;
    size_t         table_frames_ = 0u;

    uint64_t addr_mask() const noexcept {
        return (arch_ == Arch::X86_64) ? X86_ADDR_MASK : A64_ADDR_MASK;
    }

    uint64_t* table_ptr(uint64_t phys) const noexcept {
        if (phys == 0ULL || alloc_.phys_to_virt == nullptr) {
            return nullptr;
        }
        return static_cast<uint64_t*>(alloc_.phys_to_virt(alloc_.ctx, phys));
    }

    // Verdadeiro quando TODAS as 512 entradas da tabela estao zeradas
    // (nenhuma folha e nenhuma sub-tabela referenciada por ela).
    static bool is_table_empty(const uint64_t* table) noexcept {
        for (size_t i = 0; i < ENTRIES_PER_TABLE; ++i) {
            if (table[i] != 0ULL) {
                return false;
            }
        }
        return true;
    }

    bool is_table_present(uint64_t entry) const noexcept {
        if (arch_ == Arch::X86_64) {
            return (entry & X86_P) != 0ULL;
        }
        return (entry & (A64_VALID | A64_TABLE_OR_PAGE)) == (A64_VALID | A64_TABLE_OR_PAGE);
    }

    bool is_leaf_present(uint64_t entry) const noexcept {
        if (arch_ == Arch::X86_64) {
            return (entry & X86_P) != 0ULL;
        }
        return (entry & (A64_VALID | A64_TABLE_OR_PAGE)) == (A64_VALID | A64_TABLE_OR_PAGE);
    }

    bool is_leaf_guard(uint64_t entry) const noexcept {
        if (arch_ == Arch::X86_64) {
            return (entry & X86_P) == 0ULL && (entry & X86_SW_GUARD) != 0ULL;
        }
        return (entry & A64_VALID) == 0ULL && (entry & A64_SW_GUARD) != 0ULL;
    }

    bool is_leaf_occupied(uint64_t entry) const noexcept {
        return is_leaf_present(entry) || is_leaf_guard(entry);
    }

    uint64_t encode_table_entry(uint64_t next_phys, bool user) const noexcept {
        if (arch_ == Arch::X86_64) {
            uint64_t e = (next_phys & X86_ADDR_MASK) | X86_P | X86_RW;
            if (user) {
                e |= X86_US;
            }
            return e;
        }
        return (next_phys & A64_ADDR_MASK) | A64_VALID | A64_TABLE_OR_PAGE;
    }

    uint64_t encode_leaf_entry(uint64_t paddr, uint32_t perms) const noexcept {
        const bool is_user  = (perms & PERM_USER) != 0u;
        const bool is_write = (perms & PERM_WRITE) != 0u;
        const bool is_exec  = (perms & PERM_EXEC) != 0u;
        const bool is_guard = (perms & PERM_GUARD) != 0u;

        if (arch_ == Arch::X86_64) {
            if (is_guard) {
                uint64_t e = (paddr & X86_ADDR_MASK) | X86_NX | X86_SW_GUARD;
                if (is_user) {
                    e |= X86_US;
                }
                return e;
            }

            uint64_t e = (paddr & X86_ADDR_MASK) | X86_P;
            if (is_user) {
                e |= X86_US;
            }
            if (is_exec) {
                // W^X: executavel nunca pode ter X86_RW ligado
                e &= ~X86_RW;
            } else {
                // W^X: toda pagina sem PERM_EXEC deve ter X86_NX ligado
                e |= X86_NX;
                if (is_write) {
                    e |= X86_RW;
                }
            }
            return e;
        }

        // ARM64 (L3 page descriptor)
        if (is_guard) {
            uint64_t e = (paddr & A64_ADDR_MASK) | A64_PXN | A64_UXN | A64_SW_GUARD;
            if (is_user) {
                e |= A64_AP_EL0_RO;
            }
            return e;
        }

        uint64_t e = (paddr & A64_ADDR_MASK)
                   | A64_VALID
                   | A64_TABLE_OR_PAGE
                   | A64_ATTR_NORMAL
                   | A64_SH_INNER
                   | A64_AF;

        if (is_user) {
            // Defesa SMEP/PXN: kernel NUNCA executa pagina de usuario
            e |= A64_PXN;
            if (is_exec) {
                // W^X: pagina executavel de usuario deve ser Read-Only
                e |= A64_AP_EL0_RO;
            } else {
                // Toda pagina sem PERM_EXEC deve ter A64_UXN ligado
                e |= A64_UXN;
                e |= is_write ? A64_AP_EL0_RW : A64_AP_EL0_RO;
            }
        } else {
            // Pagina de kernel: usuario nunca executa
            e |= A64_UXN;
            if (is_exec) {
                // W^X: pagina executavel de kernel deve ser Read-Only
                e |= A64_AP_EL1_RO;
            } else {
                e |= A64_PXN;
                if (!is_write) {
                    e |= A64_AP_EL1_RO;
                }
                // Se is_write && !is_exec: AP[7:6] = 00 (EL1 RW, EL0 None)
            }
        }
        return e;
    }

    uint32_t decode_leaf_perms(uint64_t entry) const noexcept {
        if (arch_ == Arch::X86_64) {
            if (is_leaf_guard(entry)) {
                uint32_t p = PERM_GUARD;
                if ((entry & X86_US) != 0ULL) {
                    p |= PERM_USER;
                }
                return p;
            }
            if (!is_leaf_present(entry)) {
                return 0u;
            }
            uint32_t p = PERM_READ;
            if ((entry & X86_RW) != 0ULL) {
                p |= PERM_WRITE;
            }
            if ((entry & X86_NX) == 0ULL) {
                p |= PERM_EXEC;
            }
            if ((entry & X86_US) != 0ULL) {
                p |= PERM_USER;
            }
            return p;
        }

        // ARM64
        const uint64_t ap = entry & A64_AP_MASK;
        const bool is_user = (ap == A64_AP_EL0_RW || ap == A64_AP_EL0_RO);

        if (is_leaf_guard(entry)) {
            uint32_t p = PERM_GUARD;
            if (is_user) {
                p |= PERM_USER;
            }
            return p;
        }
        if (!is_leaf_present(entry)) {
            return 0u;
        }

        uint32_t p = PERM_READ;
        const bool is_writable = (ap == 0ULL || ap == A64_AP_EL0_RW);
        if (is_user) {
            p |= PERM_USER;
            if ((entry & A64_UXN) == 0ULL) {
                p |= PERM_EXEC;
            }
        } else {
            if ((entry & A64_PXN) == 0ULL) {
                p |= PERM_EXEC;
            }
        }
        if (is_writable) {
            p |= PERM_WRITE;
        }
        return p;
    }

    uint64_t* walk_to_leaf_slot(uint64_t vaddr, bool ensure_x86_user) noexcept {
        uint64_t cur_phys = root_phys_;
        for (uint8_t level = 0; level < 3u; ++level) {
            auto* table = table_ptr(cur_phys);
            if (table == nullptr) {
                return nullptr;
            }
            const size_t idx = detail::level_index(vaddr, level);
            const uint64_t entry = table[idx];
            if (!is_table_present(entry)) {
                return nullptr;
            }
            if (ensure_x86_user && arch_ == Arch::X86_64 && (entry & X86_US) == 0ULL) {
                table[idx] = entry | X86_US;
            }
            cur_phys = entry & addr_mask();
        }

        auto* leaf_table = table_ptr(cur_phys);
        if (leaf_table == nullptr) {
            return nullptr;
        }
        return &leaf_table[detail::level_index(vaddr, 3u)];
    }

    void rollback_tables(uint64_t* const slots[3],
                         const uint64_t phys[3],
                         size_t count) noexcept {
        for (size_t i = count; i > 0u; --i) {
            const size_t idx = i - 1u;
            if (slots[idx] != nullptr) {
                *slots[idx] = 0ULL;
            }
            if (phys[idx] != 0ULL) {
                alloc_.free_frame(alloc_.ctx, phys[idx]);
                if (table_frames_ > 0u) {
                    --table_frames_;
                }
            }
        }
    }

    void destroy_level(uint64_t table_phys, uint8_t level, bool free_mapped_frames) noexcept {
        auto* table = table_ptr(table_phys);
        if (table != nullptr) {
            if (level < 3u) {
                for (size_t i = 0; i < ENTRIES_PER_TABLE; ++i) {
                    const uint64_t entry = table[i];
                    if (is_table_present(entry)) {
                        const uint64_t child_phys = entry & addr_mask();
                        table[i] = 0ULL;
                        if (child_phys != 0ULL) {
                            destroy_level(child_phys, static_cast<uint8_t>(level + 1u), free_mapped_frames);
                        }
                    }
                }
            } else {
                for (size_t i = 0; i < ENTRIES_PER_TABLE; ++i) {
                    const uint64_t entry = table[i];
                    if (free_mapped_frames && is_leaf_occupied(entry)) {
                        const uint64_t frame_phys = entry & addr_mask();
                        if (frame_phys != 0ULL) {
                            alloc_.free_frame(alloc_.ctx, frame_phys);
                        }
                    }
                    table[i] = 0ULL;
                }
            }
        }
        alloc_.free_frame(alloc_.ctx, table_phys);
    }

    void destroy_locked(bool free_mapped_frames) noexcept {
        if (root_phys_ == 0ULL) {
            return;
        }
        if (alloc_.valid()) {
            destroy_level(root_phys_, 0u, free_mapped_frames);
        }
        root_phys_    = 0ULL;
        mapped_pages_ = 0u;
        table_frames_ = 0u;
    }

    // Caminha a arvore chamando fn(va, paddr, perms, raw_pte) por folha
    // presente ou guarda. `base_va` e o VA do inicio da sub-arvore.
    template <typename Fn>
    void for_each_leaf_level(uint64_t table_phys, uint8_t level, uint64_t base_va,
                             Fn&& fn, size_t& visited) const noexcept {
        const auto* table = table_ptr(table_phys);
        if (table == nullptr) {
            return;
        }
        const uint64_t span = (level < 3u) ? (1ULL << (39u - static_cast<uint32_t>(level) * 9u))
                                           : PAGE_SIZE;
        for (size_t i = 0; i < ENTRIES_PER_TABLE; ++i) {
            const uint64_t entry = table[i];
            const uint64_t va = base_va + static_cast<uint64_t>(i) * span;
            if (level < 3u) {
                if (is_table_present(entry)) {
                    const uint64_t child_phys = entry & addr_mask();
                    if (child_phys != 0ULL) {
                        for_each_leaf_level(child_phys, static_cast<uint8_t>(level + 1u), va, fn,
                                            visited);
                    }
                }
            } else if (is_leaf_occupied(entry)) {
                fn(va, entry & addr_mask(), decode_leaf_perms(entry), entry);
                ++visited;
            }
        }
    }

    void audit_level(uint64_t table_phys,
                     uint8_t level,
                     size_t& checked,
                     size_t& violations) const noexcept {
        const auto* table = table_ptr(table_phys);
        if (table == nullptr) {
            ++violations;
            return;
        }

        if (level < 3u) {
            for (size_t i = 0; i < ENTRIES_PER_TABLE; ++i) {
                const uint64_t entry = table[i];
                if (is_table_present(entry)) {
                    const uint64_t child_phys = entry & addr_mask();
                    if (child_phys != 0ULL) {
                        audit_level(child_phys, static_cast<uint8_t>(level + 1u), checked, violations);
                    }
                }
            }
            return;
        }

        // Nivel 3: folhas
        for (size_t i = 0; i < ENTRIES_PER_TABLE; ++i) {
            const uint64_t pte = table[i];
            if (!is_leaf_present(pte)) {
                continue;
            }
            ++checked;

            if (arch_ == Arch::X86_64) {
                const bool writable   = (pte & X86_RW) != 0ULL;
                const bool executable = (pte & X86_NX) == 0ULL;
                if (writable && executable) {
                    ++violations;
                }
            } else {
                const uint64_t ap     = pte & A64_AP_MASK;
                const bool is_user    = (ap == A64_AP_EL0_RW || ap == A64_AP_EL0_RO);
                const bool writable   = (ap == 0ULL || ap == A64_AP_EL0_RW);
                const bool user_exec  = (pte & A64_UXN) == 0ULL;
                const bool kern_exec  = (pte & A64_PXN) == 0ULL;

                const bool rwx_violation  = writable && (user_exec || kern_exec);
                const bool pxn_violation  = is_user && kern_exec;
                const bool uxn_violation  = !is_user && user_exec;
                if (rwx_violation || pxn_violation || uxn_violation) {
                    ++violations;
                }
            }
        }
    }
};

} // namespace vmm

#endif // GIRAOS_KERNEL_VMM_HPP
