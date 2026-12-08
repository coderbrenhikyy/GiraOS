// GiraOS Elite — Gerenciador de Memória Física (PMM - Physical Memory Manager)
// Alocador de frames físicos de 4 KiB baseado em bitmap + contagem de referências
// 100% freestanding C++20, protegido por gira::Spinlock / gira::IrqSpinGuard.
#ifndef GIRAOS_KERNEL_PMM_HPP
#define GIRAOS_KERNEL_PMM_HPP

#include "../include/types.hpp"
#include "../include/boot_info.hpp"
#include "spinlock.hpp"

namespace pmm {

inline constexpr size_t PAGE_SIZE = 4096;
inline constexpr uint64_t MAX_MANAGED_BYTES = 1024ULL * 1024 * 1024; // 1 GiB

class PhysicalMemoryManager {
public:
    static constexpr size_t PAGE_SIZE = pmm::PAGE_SIZE;
    // Buffer inline de fallback quando init_raw() é chamado com virt_base == nullptr
    // (ex.: testes em host sem backing buffer). Suporta até 64 MiB (16384 frames).
    // Quando virt_base != nullptr (bare-metal ou arena alocada no host), os metadados
    // são posicionados no início da própria região gerenciada, suportando 1 MiB a 1 GiB+.
    static constexpr size_t INLINE_MAX_FRAMES = 16384;
    static constexpr size_t INLINE_BITMAP_WORDS = (INLINE_MAX_FRAMES + 63) / 64;
    static constexpr uint16_t MAX_REFCOUNT = 0xFFFFu;

    constexpr PhysicalMemoryManager() = default;
    ~PhysicalMemoryManager() = default;

    PhysicalMemoryManager(const PhysicalMemoryManager&) = delete;
    PhysicalMemoryManager& operator=(const PhysicalMemoryManager&) = delete;

    // Inicializa o PMM sobre uma região física contígua [phys_base, phys_base + size_bytes).
    // Se virt_base != nullptr, mapeia a região gerenciada para acesso virtual (zero_via_virt,
    // phys_to_virt, virt_to_phys) e aloja bitmap/refcounts nos primeiros frames da arena.
    bool init_raw(uint64_t phys_base, size_t size_bytes, void* virt_base = nullptr) {
        gira::IrqSpinGuard guard(lock_);
        reset_locked();

        if (size_bytes < PAGE_SIZE) {
            return false;
        }

        // Alinha phys_base para cima no limite de PAGE_SIZE
        uint64_t misalign = phys_base & (PAGE_SIZE - 1);
        uint64_t pad = misalign ? (PAGE_SIZE - misalign) : 0;
        if (pad >= size_bytes) {
            return false;
        }
        if (U64_MAX - phys_base < pad) {
            return false;
        }

        uint64_t aligned_phys = phys_base + pad;
        size_t aligned_size = (size_bytes - static_cast<size_t>(pad)) & ~(PAGE_SIZE - 1);
        if (aligned_size < PAGE_SIZE) {
            return false;
        }

        // Evita overflow em aligned_phys + aligned_size
        if (U64_MAX - aligned_phys < static_cast<uint64_t>(aligned_size)) {
            aligned_size = static_cast<size_t>((U64_MAX - aligned_phys) & ~(PAGE_SIZE - 1));
            if (aligned_size < PAGE_SIZE) {
                return false;
            }
        }

        uint8_t* aligned_virt = nullptr;
        if (virt_base != nullptr) {
            const uintptr_t vraw = reinterpret_cast<uintptr_t>(virt_base);
            const uintptr_t uptr_max = ~static_cast<uintptr_t>(0);
            if (static_cast<uint64_t>(uptr_max - vraw) < pad ||
                static_cast<size_t>(uptr_max - (vraw + static_cast<uintptr_t>(pad))) < aligned_size) {
                return false;
            }
            aligned_virt = static_cast<uint8_t*>(virt_base) + static_cast<size_t>(pad);
        }

        size_t frames = aligned_size / PAGE_SIZE;
        size_t meta_frames = 0;

        if (aligned_virt != nullptr) {
            size_t words = (frames + 63) / 64;
            uintptr_t vptr = reinterpret_cast<uintptr_t>(aligned_virt);
            size_t align_pad = (alignof(uint64_t) - (vptr & (alignof(uint64_t) - 1))) & (alignof(uint64_t) - 1);
            size_t alloc_bytes = words * sizeof(uint64_t);
            size_t resv_bytes = words * sizeof(uint64_t);
            size_t ref_bytes = frames * sizeof(uint16_t);
            size_t total_meta_bytes = align_pad + alloc_bytes + resv_bytes + ref_bytes;
            meta_frames = (total_meta_bytes + PAGE_SIZE - 1) / PAGE_SIZE;

            if (meta_frames >= frames) {
                return false;
            }

            uint8_t* meta_base = aligned_virt + align_pad;
            alloc_bitmap_ = reinterpret_cast<uint64_t*>(meta_base);
            reserved_bitmap_ = reinterpret_cast<uint64_t*>(meta_base + alloc_bytes);
            refcounts_ = reinterpret_cast<uint16_t*>(meta_base + alloc_bytes + resv_bytes);
            bitmap_words_ = words;
        } else {
            if (frames > INLINE_MAX_FRAMES) {
                frames = INLINE_MAX_FRAMES;
                aligned_size = frames * PAGE_SIZE;
            }
            alloc_bitmap_ = inline_alloc_bitmap_;
            reserved_bitmap_ = inline_reserved_bitmap_;
            refcounts_ = inline_refcounts_;
            bitmap_words_ = (frames + 63) / 64;
        }

        // Zera metadados
        for (size_t i = 0; i < bitmap_words_; ++i) {
            alloc_bitmap_[i] = 0;
            reserved_bitmap_[i] = 0;
        }
        for (size_t i = 0; i < frames; ++i) {
            refcounts_[i] = 0;
        }

        base_phys_ = aligned_phys;
        end_phys_ = aligned_phys + static_cast<uint64_t>(aligned_size);
        virt_base_ = aligned_virt;
        total_frames_ = frames;
        free_frames_ = frames;
        used_frames_ = 0;
        reserved_frames_ = 0;
        peak_used_frames_ = 0;
        double_free_rejects_ = 0;
        next_hint_ = 0;
        initialized_ = true;

        // Reserva frames de metadados no início da arena (quando virt_base != nullptr)
        if (meta_frames > 0) {
            reserve_frames_locked(0, meta_frames);
            next_hint_ = (meta_frames < total_frames_) ? meta_frames : 0;
        }

        // Nunca permite alocar endereço físico 0 (0 sinaliza OOM)
        if (base_phys_ == 0 && total_frames_ > 0) {
            reserve_frames_locked(0, 1);
            if (next_hint_ == 0 && total_frames_ > 1) {
                next_hint_ = 1;
            }
        }

        return true;
    }

    // Inicializa a partir do BootInfo do UEFI/bootloader, subtraindo exatamente as mesmas
    // regiões de exclusão de kernel/mm.hpp: 0..2MiB, imagem do kernel, boot stack,
    // framebuffer, DTB, ACPI RSDP e a própria struct BootInfo.
    bool init_from_boot_info(const BootInfo& info) {
        struct Range {
            uint64_t start;
            uint64_t end;
        };

        volatile uint8_t stack_marker = 0;
        uint64_t sp = info.boot_stack_ptr
            ? info.boot_stack_ptr
            : reinterpret_cast<uint64_t>(&stack_marker);

        uint64_t kernel_end = 0;
        if (info.kernel_image_size > 0 || info.kernel_image_base != 0) {
            uint64_t extra = (U64_MAX - info.kernel_image_size < 0x10000ULL)
                ? U64_MAX
                : (info.kernel_image_size + 0x10000ULL);
            kernel_end = (U64_MAX - info.kernel_image_base < extra)
                ? U64_MAX
                : (info.kernel_image_base + extra);
        }

        uint64_t fb_end = 0;
        if (info.fb.size_bytes > 0) {
            fb_end = (U64_MAX - info.fb.base_addr < info.fb.size_bytes)
                ? U64_MAX
                : (info.fb.base_addr + info.fb.size_bytes);
        }

        uint64_t dtb_end = 0;
        if (info.dtb_addr != 0) {
            dtb_end = (U64_MAX - info.dtb_addr < 0x100000ULL)
                ? U64_MAX
                : (info.dtb_addr + 0x100000ULL);
        }

        uint64_t acpi_base = info.acpi_rsdp & ~0xFFFULL;
        uint64_t acpi_end = info.acpi_rsdp
            ? ((U64_MAX - acpi_base < 0x1000ULL) ? U64_MAX : (acpi_base + 0x1000ULL))
            : 0;

        uint64_t binfo_base = reinterpret_cast<uint64_t>(&info);
        uint64_t binfo_end = (U64_MAX - binfo_base < sizeof(BootInfo))
            ? U64_MAX
            : (binfo_base + sizeof(BootInfo));

        uint64_t sp_start = (sp > 0x40000ULL) ? (sp - 0x40000ULL) : 0;
        uint64_t sp_end = (U64_MAX - sp < 0x40000ULL) ? U64_MAX : (sp + 0x40000ULL);

        Range excl[7] = {
            {0ULL, 0x200000ULL},
            {info.kernel_image_base, kernel_end},
            {sp_start, sp_end},
            {info.fb.base_addr, fb_end},
            {info.dtb_addr, dtb_end},
            {acpi_base, acpi_end},
            {binfo_base, binfo_end},
        };

        uint64_t best_base = 0;
        uint64_t best_len = 0;

        uint32_t rcount = info.region_count;
        if (rcount > MAX_MEM_REGIONS) {
            rcount = static_cast<uint32_t>(MAX_MEM_REGIONS);
        }

        for (uint32_t i = 0; i < rcount; ++i) {
            const MemoryRegion& r = info.regions[i];
            if (!r.usable || r.pages == 0) {
                continue;
            }
            if (r.pages > U64_MAX / PAGE_SIZE) {
                continue;
            }
            uint64_t rsize = r.pages * PAGE_SIZE;
            if (U64_MAX - r.base < rsize) {
                continue;
            }

            constexpr int MAX_PIECES = 16;
            Range pieces[MAX_PIECES];
            int np = 1;
            pieces[0] = {r.base, r.base + rsize};

            for (int e = 0; e < 7; ++e) {
                if (excl[e].end <= excl[e].start) {
                    continue;
                }
                Range next[MAX_PIECES];
                int nn = 0;
                for (int p = 0; p < np; ++p) {
                    uint64_t a = pieces[p].start;
                    uint64_t b = pieces[p].end;
                    uint64_t x = excl[e].start;
                    uint64_t y = excl[e].end;
                    if (y <= a || x >= b) {
                        if (nn < MAX_PIECES) {
                            next[nn++] = {a, b};
                        }
                    } else {
                        if (x > a && nn < MAX_PIECES) {
                            next[nn++] = {a, x};
                        }
                        if (y < b && nn < MAX_PIECES) {
                            next[nn++] = {y, b};
                        }
                    }
                }
                np = nn;
                for (int p = 0; p < np; ++p) {
                    pieces[p] = next[p];
                }
            }

            for (int p = 0; p < np; ++p) {
                if (pieces[p].start > U64_MAX - (PAGE_SIZE - 1)) {
                    continue;
                }
                uint64_t a = (pieces[p].start + (PAGE_SIZE - 1)) & ~static_cast<uint64_t>(PAGE_SIZE - 1);
                uint64_t b = pieces[p].end & ~static_cast<uint64_t>(PAGE_SIZE - 1);
                if (b > a && (b - a) > best_len) {
                    best_base = a;
                    best_len = b - a;
                }
            }
        }

        if (best_len < 2 * PAGE_SIZE) {
            gira::IrqSpinGuard guard(lock_);
            reset_locked();
            return false;
        }

        if (best_len > MAX_MANAGED_BYTES) {
            best_len = MAX_MANAGED_BYTES;
        }

        void* virt = reinterpret_cast<void*>(static_cast<uintptr_t>(best_base));
        return init_raw(best_base, static_cast<size_t>(best_len), virt);
    }

    // Aloca um frame físico de 4096 bytes. Retorna 0 em caso de OOM.
    uint64_t alloc_frame(bool zero_via_virt = false) {
        uint64_t phys = 0;
        void* virt_to_zero = nullptr;

        {
            gira::IrqSpinGuard guard(lock_);
            if (!initialized_ || free_frames_ == 0) {
                return 0;
            }

            size_t found = find_free_frame_locked();
            if (found == total_frames_) {
                return 0;
            }

            set_alloc_locked(found);
            refcounts_[found] = 1;
            ++used_frames_;
            --free_frames_;
            if (used_frames_ > peak_used_frames_) {
                peak_used_frames_ = used_frames_;
            }
            next_hint_ = (found + 1 < total_frames_) ? (found + 1) : 0;

            phys = base_phys_ + static_cast<uint64_t>(found) * PAGE_SIZE;
            if (zero_via_virt && virt_base_ != nullptr) {
                virt_to_zero = virt_base_ + found * PAGE_SIZE;
            }
        }

        if (virt_to_zero != nullptr) {
            zero_bytes(virt_to_zero, PAGE_SIZE);
        }
        return phys;
    }

    // Libera um frame físico (decrementa refcount; libera bit quando chega a 0).
    // Rejeita desalinhamento, fora da faixa, reservado ou double-free sem corromper estado.
    bool free_frame(uint64_t phys_addr) {
        gira::IrqSpinGuard guard(lock_);
        size_t idx = 0;
        if (!addr_to_index_locked(phys_addr, idx)) {
            return false;
        }
        if (test_reserved_locked(idx)) {
            return false;
        }
        if (!test_alloc_locked(idx) || refcounts_[idx] == 0) {
            ++double_free_rejects_;
            return false;
        }

        --refcounts_[idx];
        if (refcounts_[idx] == 0) {
            clear_alloc_locked(idx);
            --used_frames_;
            ++free_frames_;
            if (idx < next_hint_) {
                next_hint_ = idx;
            }
        }
        return true;
    }

    // Incrementa a contagem de referências de um frame alocado.
    // Rejeita frame livre, reservado, inválido ou overflow de uint16_t.
    bool ref_frame(uint64_t phys_addr) {
        gira::IrqSpinGuard guard(lock_);
        size_t idx = 0;
        if (!addr_to_index_locked(phys_addr, idx)) {
            return false;
        }
        if (test_reserved_locked(idx) || !test_alloc_locked(idx) || refcounts_[idx] == 0) {
            return false;
        }
        if (refcounts_[idx] == MAX_REFCOUNT) {
            return false;
        }
        ++refcounts_[idx];
        return true;
    }

    // Retorna a contagem de referências atual do frame (0 se livre, reservado ou inválido).
    uint16_t ref_count(uint64_t phys_addr) const {
        gira::IrqSpinGuard guard(lock_);
        size_t idx = 0;
        if (!addr_to_index_locked(phys_addr, idx)) {
            return 0;
        }
        if (test_reserved_locked(idx) || !test_alloc_locked(idx)) {
            return 0;
        }
        return refcounts_[idx];
    }

    // Aloca num_frames frames físicos contíguos. Retorna 0 em caso de OOM.
    uint64_t alloc_contiguous(size_t num_frames, bool zero_via_virt = false) {
        if (num_frames == 0) {
            return 0;
        }
        if (num_frames == 1) {
            return alloc_frame(zero_via_virt);
        }

        uint64_t phys = 0;
        void* virt_to_zero = nullptr;

        {
            gira::IrqSpinGuard guard(lock_);
            if (!initialized_ || num_frames > free_frames_ || num_frames > total_frames_) {
                return 0;
            }

            size_t run_start = 0;
            size_t run_len = 0;
            bool found = false;

            size_t idx = 0;
            while (idx < total_frames_) {
                // Salto rápido por palavra de 64 bits quando totalmente ocupada
                if ((idx & 63) == 0 && alloc_bitmap_[idx >> 6] == ~0ULL) {
                    run_len = 0;
                    idx += 64;
                    continue;
                }

                if (!test_alloc_locked(idx)) {
                    if (run_len == 0) {
                        run_start = idx;
                    }
                    ++run_len;
                    if (run_len == num_frames) {
                        found = true;
                        break;
                    }
                } else {
                    run_len = 0;
                }
                ++idx;
            }

            if (!found) {
                return 0;
            }

            for (size_t i = 0; i < num_frames; ++i) {
                size_t f = run_start + i;
                set_alloc_locked(f);
                refcounts_[f] = 1;
            }

            used_frames_ += num_frames;
            free_frames_ -= num_frames;
            if (used_frames_ > peak_used_frames_) {
                peak_used_frames_ = used_frames_;
            }
            next_hint_ = (run_start + num_frames < total_frames_) ? (run_start + num_frames) : 0;

            phys = base_phys_ + static_cast<uint64_t>(run_start) * PAGE_SIZE;
            if (zero_via_virt && virt_base_ != nullptr) {
                virt_to_zero = virt_base_ + run_start * PAGE_SIZE;
            }
        }

        if (virt_to_zero != nullptr) {
            zero_bytes(virt_to_zero, num_frames * PAGE_SIZE);
        }
        return phys;
    }

    // Libera num_frames frames contíguos de forma atômica: valida todos os frames antes
    // de efetuar qualquer decremento/liberação, prevenindo double-free parcial.
    bool free_contiguous(uint64_t phys_addr, size_t num_frames) {
        if (num_frames == 0) {
            return false;
        }

        gira::IrqSpinGuard guard(lock_);
        size_t start = 0;
        if (!addr_to_index_locked(phys_addr, start)) {
            return false;
        }
        if (num_frames > total_frames_ - start) {
            return false;
        }

        // Fase 1: validação completa sem mutações
        for (size_t i = 0; i < num_frames; ++i) {
            size_t idx = start + i;
            if (test_reserved_locked(idx)) {
                return false;
            }
            if (!test_alloc_locked(idx) || refcounts_[idx] == 0) {
                ++double_free_rejects_;
                return false;
            }
        }

        // Fase 2: commit atômico
        for (size_t i = 0; i < num_frames; ++i) {
            size_t idx = start + i;
            --refcounts_[idx];
            if (refcounts_[idx] == 0) {
                clear_alloc_locked(idx);
                --used_frames_;
                ++free_frames_;
                if (idx < next_hint_) {
                    next_hint_ = idx;
                }
            }
        }
        return true;
    }

    // Marca os frames que intersectam [phys_start, phys_start + size_bytes) como
    // reservados (nunca alocáveis nem liberáveis).
    void reserve_range(uint64_t phys_start, uint64_t size_bytes) {
        gira::IrqSpinGuard guard(lock_);
        if (!initialized_ || size_bytes == 0) {
            return;
        }

        uint64_t phys_end = (U64_MAX - phys_start < size_bytes)
            ? U64_MAX
            : (phys_start + size_bytes);

        if (phys_end <= base_phys_ || phys_start >= end_phys_) {
            return;
        }

        uint64_t clamped_start = (phys_start < base_phys_) ? base_phys_ : phys_start;
        uint64_t clamped_end = (phys_end > end_phys_) ? end_phys_ : phys_end;

        uint64_t rel_start = clamped_start - base_phys_;
        uint64_t rel_end = clamped_end - base_phys_;

        size_t first_frame = static_cast<size_t>(rel_start / PAGE_SIZE);
        size_t last_frame = static_cast<size_t>((rel_end + PAGE_SIZE - 1) / PAGE_SIZE);
        if (last_frame > total_frames_) {
            last_frame = total_frames_;
        }

        reserve_frames_locked(first_frame, last_frame);
    }

    // Tradução segura físico -> virtual dentro da região gerenciada.
    void* phys_to_virt(uint64_t phys_addr) const {
        gira::IrqSpinGuard guard(lock_);
        if (!initialized_ || virt_base_ == nullptr) {
            return nullptr;
        }
        if (phys_addr < base_phys_ || phys_addr >= end_phys_) {
            return nullptr;
        }
        return static_cast<void*>(virt_base_ + static_cast<size_t>(phys_addr - base_phys_));
    }

    // Tradução segura virtual -> físico dentro da região gerenciada.
    uint64_t virt_to_phys(const void* ptr) const {
        gira::IrqSpinGuard guard(lock_);
        if (!initialized_ || virt_base_ == nullptr || ptr == nullptr) {
            return 0;
        }
        uintptr_t vbase = reinterpret_cast<uintptr_t>(virt_base_);
        uintptr_t vaddr = reinterpret_cast<uintptr_t>(ptr);
        size_t span = total_frames_ * PAGE_SIZE;
        if (vaddr < vbase || (vaddr - vbase) >= span) {
            return 0;
        }
        return base_phys_ + static_cast<uint64_t>(vaddr - vbase);
    }

    // Rebase da base virtual apos transicao de paginacao (ex.: ativacao do
    // higher-half pelo VMM e remocao do identity map). A regiao fisica
    // gerenciada nao muda; apenas o endereco virtual pelo qual o PMM acessa a
    // arena (e seus metadados, que vivem no inicio da arena) passa a ser
    // new_virt_base. Sem isso, o primeiro acesso a alloc_bitmap_ apos a
    // remocao do identity map provocaria Page Fault (P1, r1_adv_pmm).
    // Retorna false sem alterar estado quando: PMM nao inicializado, PMM com
    // metadados inline (init_raw sem virt_base: nao ha mapeamento a rebasar),
    // new_virt_base nulo ou desalinhado, ou [new_virt_base, +span) com
    // wraparound de uintptr_t. Rebase para a mesma base e no-op valido.
    bool rebase_virt(void* new_virt_base) {
        gira::IrqSpinGuard guard(lock_);
        if (!initialized_ || virt_base_ == nullptr || new_virt_base == nullptr) {
            return false;
        }
        const uintptr_t vnew = reinterpret_cast<uintptr_t>(new_virt_base);
        if ((vnew & (PAGE_SIZE - 1)) != 0) {
            return false;
        }
        const size_t span = total_frames_ * PAGE_SIZE;
        const uintptr_t uptr_max = ~static_cast<uintptr_t>(0);
        if (uptr_max - vnew < span) {
            return false;
        }

        // Os metadados vivem dentro da arena: preserva seus offsets em relacao
        // a base antiga para continuarem apontando para os mesmos metadados
        // fisicos sob a nova base (exato mesmo que a base antiga nao fosse
        // alinhada a 8 bytes; a nova base e alinhada a pagina por construcao).
        const uintptr_t vold = reinterpret_cast<uintptr_t>(virt_base_);
        const size_t off_alloc = static_cast<size_t>(
            reinterpret_cast<uintptr_t>(alloc_bitmap_) - vold);
        const size_t off_resv = static_cast<size_t>(
            reinterpret_cast<uintptr_t>(reserved_bitmap_) - vold);
        const size_t off_ref = static_cast<size_t>(
            reinterpret_cast<uintptr_t>(refcounts_) - vold);

        uint8_t* nbase = static_cast<uint8_t*>(new_virt_base);
        virt_base_ = nbase;
        alloc_bitmap_ = reinterpret_cast<uint64_t*>(nbase + off_alloc);
        reserved_bitmap_ = reinterpret_cast<uint64_t*>(nbase + off_resv);
        refcounts_ = reinterpret_cast<uint16_t*>(nbase + off_ref);
        return true;
    }

    // Estatísticas
    size_t total_frames() const {
        gira::IrqSpinGuard guard(lock_);
        return total_frames_;
    }

    size_t free_frames() const {
        gira::IrqSpinGuard guard(lock_);
        return free_frames_;
    }

    size_t used_frames() const {
        gira::IrqSpinGuard guard(lock_);
        return used_frames_;
    }

    size_t reserved_frames() const {
        gira::IrqSpinGuard guard(lock_);
        return reserved_frames_;
    }

    size_t peak_used_frames() const {
        gira::IrqSpinGuard guard(lock_);
        return peak_used_frames_;
    }

    uint64_t base_phys() const {
        gira::IrqSpinGuard guard(lock_);
        return base_phys_;
    }

    uint64_t end_phys() const {
        gira::IrqSpinGuard guard(lock_);
        return end_phys_;
    }

    uint64_t double_free_rejects() const {
        gira::IrqSpinGuard guard(lock_);
        return double_free_rejects_;
    }

    bool is_initialized() const {
        gira::IrqSpinGuard guard(lock_);
        return initialized_;
    }

private:
    static constexpr uint64_t U64_MAX = ~0ULL;

    static void zero_bytes(void* ptr, size_t bytes) {
        uint8_t* b = static_cast<uint8_t*>(ptr);
        size_t i = 0;
        if ((reinterpret_cast<uintptr_t>(b) & 7u) == 0) {
            uint64_t* w = reinterpret_cast<uint64_t*>(b);
            size_t words = bytes / sizeof(uint64_t);
            for (size_t k = 0; k < words; ++k) {
                w[k] = 0;
            }
            i = words * sizeof(uint64_t);
        }
        for (; i < bytes; ++i) {
            b[i] = 0;
        }
    }

    void reset_locked() {
        base_phys_ = 0;
        end_phys_ = 0;
        virt_base_ = nullptr;
        alloc_bitmap_ = nullptr;
        reserved_bitmap_ = nullptr;
        refcounts_ = nullptr;
        bitmap_words_ = 0;
        total_frames_ = 0;
        free_frames_ = 0;
        used_frames_ = 0;
        reserved_frames_ = 0;
        peak_used_frames_ = 0;
        double_free_rejects_ = 0;
        next_hint_ = 0;
        initialized_ = false;
    }

    bool addr_to_index_locked(uint64_t phys_addr, size_t& out_idx) const {
        if (!initialized_) {
            return false;
        }
        if ((phys_addr & (PAGE_SIZE - 1)) != 0) {
            return false;
        }
        if (phys_addr < base_phys_ || phys_addr >= end_phys_) {
            return false;
        }
        out_idx = static_cast<size_t>((phys_addr - base_phys_) / PAGE_SIZE);
        return out_idx < total_frames_;
    }

    bool test_alloc_locked(size_t idx) const {
        return (alloc_bitmap_[idx >> 6] & (1ULL << (idx & 63))) != 0;
    }

    void set_alloc_locked(size_t idx) {
        alloc_bitmap_[idx >> 6] |= (1ULL << (idx & 63));
    }

    void clear_alloc_locked(size_t idx) {
        alloc_bitmap_[idx >> 6] &= ~(1ULL << (idx & 63));
    }

    bool test_reserved_locked(size_t idx) const {
        return (reserved_bitmap_[idx >> 6] & (1ULL << (idx & 63))) != 0;
    }

    void set_reserved_locked(size_t idx) {
        reserved_bitmap_[idx >> 6] |= (1ULL << (idx & 63));
    }

    void reserve_frames_locked(size_t first, size_t last) {
        for (size_t idx = first; idx < last; ++idx) {
            if (!test_reserved_locked(idx)) {
                set_reserved_locked(idx);
                ++reserved_frames_;
                if (test_alloc_locked(idx)) {
                    if (used_frames_ > 0) {
                        --used_frames_;
                    }
                    refcounts_[idx] = 0;
                } else {
                    set_alloc_locked(idx);
                    if (free_frames_ > 0) {
                        --free_frames_;
                    }
                    refcounts_[idx] = 0;
                }
            }
        }
    }

    size_t find_free_frame_locked() const {
        size_t start_word = next_hint_ >> 6;
        for (size_t pass = 0; pass < 2; ++pass) {
            size_t w_begin = (pass == 0) ? start_word : 0;
            size_t w_end = (pass == 0) ? bitmap_words_ : start_word;
            for (size_t w = w_begin; w < w_end; ++w) {
                uint64_t inv = ~alloc_bitmap_[w];
                if (inv != 0) {
                    unsigned bit = static_cast<unsigned>(__builtin_ctzll(inv));
                    size_t idx = (w << 6) + bit;
                    if (idx < total_frames_) {
                        return idx;
                    }
                }
            }
        }
        return total_frames_;
    }

    mutable gira::Spinlock lock_{};
    uint64_t base_phys_ = 0;
    uint64_t end_phys_ = 0;
    uint8_t* virt_base_ = nullptr;
    uint64_t* alloc_bitmap_ = nullptr;
    uint64_t* reserved_bitmap_ = nullptr;
    uint16_t* refcounts_ = nullptr;
    size_t bitmap_words_ = 0;
    size_t total_frames_ = 0;
    size_t free_frames_ = 0;
    size_t used_frames_ = 0;
    size_t reserved_frames_ = 0;
    size_t peak_used_frames_ = 0;
    uint64_t double_free_rejects_ = 0;
    size_t next_hint_ = 0;
    bool initialized_ = false;

    uint64_t inline_alloc_bitmap_[INLINE_BITMAP_WORDS]{};
    uint64_t inline_reserved_bitmap_[INLINE_BITMAP_WORDS]{};
    uint16_t inline_refcounts_[INLINE_MAX_FRAMES]{};
};

// Singleton global seguro (constinit em .bss, sem __cxa_guard nem destrutor).
inline PhysicalMemoryManager& global_pmm() {
    static constinit PhysicalMemoryManager instance{};
    return instance;
}

} // namespace pmm

#endif // GIRAOS_KERNEL_PMM_HPP
