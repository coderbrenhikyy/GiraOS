// Fase 1 — Rodada 1 (Test-1): Testes host RED->GREEN de PMM e Page Fault
// Cobre kernel/pmm.hpp (pmm::PhysicalMemoryManager) e kernel/page_fault.hpp (pf::*).
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#include "kernel/pmm.hpp"
#include "kernel/page_fault.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

// ============================================================================
// PMM Tests
// ============================================================================

void test_pmm_init_raw_oom_free_realloc() {
    // 256 KiB = 64 frames de 4 KiB
    constexpr size_t ARENA_FRAMES = 64;
    constexpr size_t ARENA_BYTES = ARENA_FRAMES * pmm::PAGE_SIZE;
    alignas(4096) static uint8_t arena[ARENA_BYTES];
    std::memset(arena, 0xA5, sizeof(arena));

    pmm::PhysicalMemoryManager mgr;
    check(!mgr.is_initialized(), "PMM inicialmente nao inicializado");
    check(mgr.alloc_frame() == 0, "alloc_frame antes de init_raw retorna 0");
    check(!mgr.init_raw(0x1000000ULL, pmm::PAGE_SIZE - 1, arena),
          "init_raw rejeita tamanho < PAGE_SIZE");

    const uint64_t phys_base = 0x20000000ULL;
    check(mgr.init_raw(phys_base, ARENA_BYTES, arena), "init_raw com arena em RAM sucede");
    check(mgr.is_initialized(), "PMM marcado como inicializado");
    check(mgr.total_frames() == ARENA_FRAMES, "total_frames corresponde a arena");
    check(mgr.reserved_frames() >= 1, "frames de metadados reservados no inicio da arena");
    check(mgr.used_frames() == 0, "used_frames == 0 logo apos init_raw");
    check(mgr.free_frames() + mgr.reserved_frames() == mgr.total_frames(),
          "free + reserved == total");
    check(mgr.base_phys() == phys_base, "base_phys corresponde ao esperado");
    check(mgr.end_phys() == phys_base + ARENA_BYTES, "end_phys corresponde ao esperado");

    const size_t initial_free = mgr.free_frames();
    check(initial_free > 0 && initial_free < ARENA_FRAMES,
          "initial_free valido apos reserva de metadados");

    // Alocacao ate OOM com zero_via_virt=true
    uint64_t addrs[ARENA_FRAMES]{};
    bool all_valid = true;
    bool all_zeroed = true;
    bool all_unique = true;

    for (size_t i = 0; i < initial_free; ++i) {
        uint64_t p = mgr.alloc_frame(true);
        if (p == 0 || (p & (pmm::PAGE_SIZE - 1)) != 0 ||
            p < mgr.base_phys() || p >= mgr.end_phys()) {
            all_valid = false;
        }
        addrs[i] = p;
        for (size_t j = 0; j < i; ++j) {
            if (addrs[j] == p) {
                all_unique = false;
            }
        }
        void* v = mgr.phys_to_virt(p);
        if (v == nullptr || mgr.virt_to_phys(v) != p) {
            all_valid = false;
        } else {
            const uint8_t* bytes = static_cast<const uint8_t*>(v);
            for (size_t b = 0; b < pmm::PAGE_SIZE; ++b) {
                if (bytes[b] != 0) {
                    all_zeroed = false;
                    break;
                }
            }
            // Escreve padrao para validar zeroing em ciclos posteriores
            std::memset(v, 0x5A, pmm::PAGE_SIZE);
        }
    }

    check(all_valid, "todos os frames alocados sao alinhados, na faixa e traduziveis");
    check(all_unique, "todos os frames alocados ate OOM sao unicos");
    check(all_zeroed, "zero_via_virt=true zera todos os 4096 bytes de cada frame");
    check(mgr.free_frames() == 0, "free_frames == 0 em OOM");
    check(mgr.used_frames() == initial_free, "used_frames == initial_free em OOM");
    check(mgr.peak_used_frames() == initial_free, "peak_used_frames registra pico");
    check(mgr.alloc_frame() == 0, "alloc_frame retorna 0 em OOM");
    check(mgr.alloc_contiguous(2) == 0, "alloc_contiguous retorna 0 em OOM");

    // Liberacao de todos os frames
    bool all_freed = true;
    for (size_t i = 0; i < initial_free; ++i) {
        if (!mgr.free_frame(addrs[i])) {
            all_freed = false;
        }
    }
    check(all_freed, "free_frame libera todos os frames alocados");
    check(mgr.used_frames() == 0, "used_frames == 0 apos liberar todos");
    check(mgr.free_frames() == initial_free, "free_frames restaurado apos liberar todos");

    // Realocacao completa (prova que nao e bump arena)
    size_t realloc_count = 0;
    uint64_t addrs2[ARENA_FRAMES]{};
    bool reused_some = false;
    while (true) {
        uint64_t p = mgr.alloc_frame(true);
        if (p == 0) {
            break;
        }
        if (realloc_count < ARENA_FRAMES) {
            addrs2[realloc_count] = p;
        }
        for (size_t j = 0; j < initial_free; ++j) {
            if (addrs[j] == p) {
                reused_some = true;
                break;
            }
        }
        ++realloc_count;
    }
    check(realloc_count == initial_free,
          "realocacao apos free total entrega mesma quantidade (nao e bump arena)");
    check(reused_some, "realocacao reutiliza enderecos fisicos liberados");

    // Libera tudo novamente
    for (size_t i = 0; i < realloc_count; ++i) {
        check(mgr.free_frame(addrs2[i]), "free_frame no segundo ciclo sucede");
    }
    check(mgr.free_frames() == initial_free && mgr.used_frames() == 0,
          "estado limpo apos segundo ciclo de alloc/free");
}

void test_pmm_inline_and_zero_phys_guard() {
    pmm::PhysicalMemoryManager mgr;
    // phys_base == 0 nao pode jamais retornar endereco fisico 0
    check(mgr.init_raw(0ULL, 8 * pmm::PAGE_SIZE, nullptr),
          "init_raw inline com phys_base=0 sucede");
    check(mgr.reserved_frames() == 1, "frame 0 reservado quando base_phys == 0");
    check(mgr.free_frames() == 7, "7 frames livres de 8 quando frame 0 e reservado");

    bool saw_zero = false;
    size_t count = 0;
    uint64_t f = 0;
    while ((f = mgr.alloc_frame()) != 0) {
        if (f == 0) {
            saw_zero = true;
        }
        ++count;
    }
    check(!saw_zero && count == 7, "frame fisico 0 nunca e alocado");
    check(mgr.phys_to_virt(pmm::PAGE_SIZE) == nullptr,
          "phys_to_virt retorna nullptr quando virt_base == nullptr");
    check(mgr.virt_to_phys(&mgr) == 0,
          "virt_to_phys retorna 0 quando virt_base == nullptr");

    // Alinhamento para cima quando phys_base e desalinhado
    check(mgr.init_raw(0x100123ULL, 4 * pmm::PAGE_SIZE, nullptr),
          "init_raw aceita phys_base desalinhado e alinha para cima");
    check((mgr.base_phys() & (pmm::PAGE_SIZE - 1)) == 0 && mgr.base_phys() == 0x101000ULL,
          "base_phys alinhado para cima para 0x101000");
    check(mgr.total_frames() == 3, "tamanho ajustado para 3 frames completos");
}

void test_pmm_double_free_and_invalid_addrs() {
    alignas(4096) static uint8_t arena[32 * pmm::PAGE_SIZE];
    pmm::PhysicalMemoryManager mgr;
    check(mgr.init_raw(0x40000000ULL, sizeof(arena), arena), "init_raw para teste de erros");

    const size_t init_free = mgr.free_frames();
    const uint64_t f1 = mgr.alloc_frame();
    const uint64_t f2 = mgr.alloc_frame();
    check(f1 != 0 && f2 != 0 && f1 != f2, "dois frames alocados");
    check(mgr.double_free_rejects() == 0, "double_free_rejects inicial == 0");

    // Enderecos desalinhados
    check(!mgr.free_frame(f1 + 1), "free_frame rejeita endereco +1 desalinhado");
    check(!mgr.free_frame(f1 + 2048), "free_frame rejeita endereco +2048 desalinhado");
    check(!mgr.free_frame(f1 + pmm::PAGE_SIZE - 1), "free_frame rejeita +4095 desalinhado");
    check(!mgr.ref_frame(f1 + 16), "ref_frame rejeita endereco desalinhado");
    check(mgr.ref_count(f1 + 16) == 0, "ref_count retorna 0 para endereco desalinhado");

    // Enderecos fora da faixa
    check(!mgr.free_frame(0ULL), "free_frame rejeita endereco 0");
    check(!mgr.free_frame(mgr.base_phys() - pmm::PAGE_SIZE),
          "free_frame rejeita abaixo de base_phys");
    check(!mgr.free_frame(mgr.end_phys()), "free_frame rejeita end_phys (exclusivo)");
    check(!mgr.free_frame(mgr.end_phys() + pmm::PAGE_SIZE),
          "free_frame rejeita acima de end_phys");
    check(!mgr.free_frame(UINT64_MAX & ~0xFFFULL), "free_frame rejeita endereco maximo");
    check(!mgr.ref_frame(mgr.end_phys()), "ref_frame rejeita fora da faixa");
    check(mgr.used_frames() == 2, "erros de alinhamento/faixa nao corrompem used_frames");

    // Double-free em frame valido
    check(mgr.free_frame(f1), "primeiro free_frame(f1) sucede");
    check(mgr.used_frames() == 1 && mgr.free_frames() == init_free - 1,
          "contadores atualizados apos primeiro free");
    check(!mgr.free_frame(f1), "segundo free_frame(f1) (double-free) retorna false");
    check(mgr.double_free_rejects() == 1, "double_free_rejects incrementado para 1");
    check(!mgr.free_frame(f1), "terceiro free_frame(f1) tambem retorna false");
    check(mgr.double_free_rejects() == 2, "double_free_rejects incrementado para 2");
    check(mgr.used_frames() == 1 && mgr.free_frames() == init_free - 1,
          "double-free nao corrompe used_frames nem free_frames");

    // Free de frame nunca alocado dentro da faixa valida
    const uint64_t never_alloc = mgr.end_phys() - pmm::PAGE_SIZE;
    check(!mgr.free_frame(never_alloc), "free_frame em frame livre nunca alocado falha");
    check(mgr.double_free_rejects() == 3, "double_free_rejects incrementado para 3");

    check(mgr.free_frame(f2), "free_frame(f2) sucede");
    check(mgr.used_frames() == 0 && mgr.free_frames() == init_free,
          "todos os frames livres novamente");
}

void test_pmm_refcounting() {
    alignas(4096) static uint8_t arena[16 * pmm::PAGE_SIZE];
    pmm::PhysicalMemoryManager mgr;
    check(mgr.init_raw(0x50000000ULL, sizeof(arena), arena), "init_raw para teste de refcount");

    const size_t init_free = mgr.free_frames();
    const uint64_t f = mgr.alloc_frame();
    check(f != 0, "frame alocado para refcount");
    check(mgr.ref_count(f) == 1, "ref_count inicial == 1");

    check(mgr.ref_frame(f), "primeiro ref_frame sucede");
    check(mgr.ref_count(f) == 2, "ref_count == 2");
    check(mgr.ref_frame(f), "segundo ref_frame sucede");
    check(mgr.ref_count(f) == 3, "ref_count == 3");
    check(mgr.used_frames() == 1, "ref_frame nao altera used_frames");

    // Primeiro free: 3 -> 2 (continua alocado)
    check(mgr.free_frame(f), "free_frame 3->2 sucede");
    check(mgr.ref_count(f) == 2, "ref_count == 2 apos primeiro free");
    check(mgr.used_frames() == 1 && mgr.free_frames() == init_free - 1,
          "frame permanece alocado com refcount 2");

    // Segundo free: 2 -> 1 (continua alocado)
    check(mgr.free_frame(f), "free_frame 2->1 sucede");
    check(mgr.ref_count(f) == 1, "ref_count == 1 apos segundo free");
    check(mgr.used_frames() == 1, "frame permanece alocado com refcount 1");

    // Terceiro free: 1 -> 0 (efetivamente liberado)
    check(mgr.free_frame(f), "free_frame 1->0 sucede");
    check(mgr.ref_count(f) == 0, "ref_count == 0 apos liberacao final");
    check(mgr.used_frames() == 0 && mgr.free_frames() == init_free,
          "frame devolvido ao pool livre quando refcount chega a 0");

    // ref_frame em frame livre falha
    check(!mgr.ref_frame(f), "ref_frame em frame livre retorna false");
    // Quarto free gera double-free
    check(!mgr.free_frame(f), "free_frame apos refcount 0 falha como double-free");
    check(mgr.double_free_rejects() == 1, "double_free_rejects == 1 apos free extra");
}

void test_pmm_contiguous_and_atomic_rollback() {
    alignas(4096) static uint8_t arena[32 * pmm::PAGE_SIZE];
    std::memset(arena, 0xCC, sizeof(arena));
    pmm::PhysicalMemoryManager mgr;
    check(mgr.init_raw(0x60000000ULL, sizeof(arena), arena), "init_raw para teste contiguo");

    const size_t init_free = mgr.free_frames();
    check(mgr.alloc_contiguous(0) == 0, "alloc_contiguous(0) retorna 0");
    check(!mgr.free_contiguous(mgr.base_phys(), 0), "free_contiguous(0) retorna false");

    // Aloca bloco contiguo de 4 frames com zeroing
    const uint64_t blk = mgr.alloc_contiguous(4, true);
    check(blk != 0 && (blk & (pmm::PAGE_SIZE - 1)) == 0, "alloc_contiguous(4) sucede");
    check(mgr.used_frames() == 4 && mgr.free_frames() == init_free - 4,
          "used_frames == 4 apos alloc_contiguous(4)");

    bool blk_zeroed = true;
    const uint8_t* vblk = static_cast<const uint8_t*>(mgr.phys_to_virt(blk));
    check(vblk != nullptr, "phys_to_virt valido para bloco contiguo");
    if (vblk != nullptr) {
        for (size_t i = 0; i < 4 * pmm::PAGE_SIZE; ++i) {
            if (vblk[i] != 0) {
                blk_zeroed = false;
                break;
            }
        }
    }
    check(blk_zeroed, "alloc_contiguous(4, true) zera todos os 4 frames");
    for (size_t i = 0; i < 4; ++i) {
        check(mgr.ref_count(blk + i * pmm::PAGE_SIZE) == 1,
              "cada frame do bloco contiguo tem ref_count == 1");
    }

    // Teste de rollback/rejeicao atomica de free parcial:
    // Libera o frame 2 individualmente; depois tenta free_contiguous(blk, 4).
    const uint64_t mid = blk + 2 * pmm::PAGE_SIZE;
    check(mgr.free_frame(mid), "libera frame interno [2] do bloco");
    check(mgr.used_frames() == 3, "used_frames == 3 apos liberar frame interno");

    const uint64_t rejects_before = mgr.double_free_rejects();
    check(!mgr.free_contiguous(blk, 4),
          "free_contiguous rejeita bloco com frame interno ja livre");
    check(mgr.double_free_rejects() == rejects_before + 1,
          "free_contiguous parcial incrementa double_free_rejects");
    // Rollback: frames 0, 1 e 3 devem permanecer intactos com ref_count == 1!
    check(mgr.used_frames() == 3, "used_frames intacto (sem liberacao parcial)");
    check(mgr.ref_count(blk + 0 * pmm::PAGE_SIZE) == 1, "frame [0] intacto apos rollback");
    check(mgr.ref_count(blk + 1 * pmm::PAGE_SIZE) == 1, "frame [1] intacto apos rollback");
    check(mgr.ref_count(blk + 2 * pmm::PAGE_SIZE) == 0, "frame [2] continua livre");
    check(mgr.ref_count(blk + 3 * pmm::PAGE_SIZE) == 1, "frame [3] intacto apos rollback");

    // free_contiguous que ultrapassa end_phys falha sem mutacao
    check(!mgr.free_contiguous(blk, 100), "free_contiguous alem de end_phys rejeitado");
    check(mgr.used_frames() == 3, "used_frames intacto apos free_contiguous OOB");

    // Limpa os 3 restantes
    check(mgr.free_frame(blk + 0 * pmm::PAGE_SIZE), "limpa frame [0]");
    check(mgr.free_frame(blk + 1 * pmm::PAGE_SIZE), "limpa frame [1]");
    check(mgr.free_frame(blk + 3 * pmm::PAGE_SIZE), "limpa frame [3]");
    check(mgr.used_frames() == 0 && mgr.free_frames() == init_free,
          "pool totalmente limpo apos limpeza manual");

    // Alocacao e liberacao contigua normal de 6 frames
    const uint64_t blk6 = mgr.alloc_contiguous(6);
    check(blk6 != 0, "alloc_contiguous(6) sucede");
    check(mgr.free_contiguous(blk6, 6), "free_contiguous(6) sucede");
    check(mgr.used_frames() == 0 && mgr.free_frames() == init_free,
          "free_contiguous(6) restaura free_frames");

    // Fragmentacao: aloca todos os frames, libera apenas indices pares -> nenhum par contiguo
    uint64_t all[32]{};
    size_t n = 0;
    while (n < 32) {
        uint64_t f = mgr.alloc_frame();
        if (f == 0) {
            break;
        }
        all[n++] = f;
    }
    check(n == init_free, "preencheu arena inteira para teste de fragmentacao");
    size_t freed_even = 0;
    for (size_t i = 0; i < n; i += 2) {
        check(mgr.free_frame(all[i]), "libera frame par");
        ++freed_even;
    }
    check(mgr.free_frames() == freed_even && freed_even >= 2,
          "multiplos frames livres mas fragmentados");
    check(mgr.alloc_contiguous(2) == 0,
          "alloc_contiguous(2) retorna 0 quando nao ha 2 frames adjacentes");
}

void test_pmm_reserve_range() {
    alignas(4096) static uint8_t arena[32 * pmm::PAGE_SIZE];
    pmm::PhysicalMemoryManager mgr;
    const uint64_t base = 0x70000000ULL;
    check(mgr.init_raw(base, sizeof(arena), arena), "init_raw para teste reserve_range");

    const size_t init_resv = mgr.reserved_frames();
    const size_t init_free = mgr.free_frames();

    // Reserva 3 frames no meio da arena (com offset desalinhado para testar arredondamento)
    const uint64_t resv_frame_start = base + 10 * pmm::PAGE_SIZE;
    const uint64_t resv_frame_end = base + 13 * pmm::PAGE_SIZE;
    mgr.reserve_range(resv_frame_start + 128, 2 * pmm::PAGE_SIZE + 512);

    check(mgr.reserved_frames() == init_resv + 3, "reserve_range reservou 3 frames");
    check(mgr.free_frames() == init_free - 3, "free_frames reduziu em 3");

    // Reserva duplicada da mesma faixa e idempotente
    mgr.reserve_range(resv_frame_start, 3 * pmm::PAGE_SIZE);
    check(mgr.reserved_frames() == init_resv + 3, "reserve_range duplicado e idempotente");

    // Nenhum frame reservado pode ser alocado ate OOM
    bool allocated_reserved = false;
    size_t alloc_cnt = 0;
    uint64_t f = 0;
    while ((f = mgr.alloc_frame()) != 0) {
        if (f >= resv_frame_start && f < resv_frame_end) {
            allocated_reserved = true;
        }
        ++alloc_cnt;
    }
    check(!allocated_reserved, "frames reservados nunca sao alocados");
    check(alloc_cnt == init_free - 3, "total alocado exclui exatamente os frames reservados");

    // Frames reservados nunca podem ser liberados nem referenciados
    const uint64_t rejects_before = mgr.double_free_rejects();
    for (uint64_t addr = resv_frame_start; addr < resv_frame_end; addr += pmm::PAGE_SIZE) {
        check(!mgr.free_frame(addr), "free_frame rejeita frame reservado");
        check(!mgr.ref_frame(addr), "ref_frame rejeita frame reservado");
        check(mgr.ref_count(addr) == 0, "ref_count de frame reservado e 0");
    }
    check(!mgr.free_contiguous(resv_frame_start, 3),
          "free_contiguous rejeita faixa reservada");
    check(mgr.double_free_rejects() == rejects_before,
          "rejeicao de reservado nao incrementa double_free_rejects");
    check(mgr.reserved_frames() == init_resv + 3, "reserved_frames permanece intacto");
}

void test_pmm_init_from_boot_info() {
    // Aloca buffer real de 4 MiB alinhado a 4 KiB no host para simular RAM identity-mapped
    constexpr size_t SIM_RAM_BYTES = 4u * 1024u * 1024u; // 4 MiB = 1024 paginas
    void* raw_ram = std::aligned_alloc(4096, SIM_RAM_BYTES);
    check(raw_ram != nullptr, "alocou buffer real de 4 MiB para init_from_boot_info");
    if (raw_ram == nullptr) {
        return;
    }
    std::memset(raw_ram, 0, SIM_RAM_BYTES);

    BootInfo* binfo = new (std::nothrow) BootInfo{};
    check(binfo != nullptr, "alocou BootInfo no heap");
    if (binfo == nullptr) {
        std::free(raw_ram);
        return;
    }

    const uint64_t ram_base = reinterpret_cast<uint64_t>(raw_ram);
    const uint64_t kernel_base = ram_base;
    const uint64_t kernel_size = 256ULL * 1024ULL; // 256 KiB (+ 64 KiB margem = 320 KiB)
    const uint64_t kernel_excl_end = kernel_base + kernel_size + 0x10000ULL;

    const uint64_t vram_base = ram_base + 3ULL * 1024ULL * 1024ULL; // ultimo 1 MiB
    const uint64_t vram_size = 1ULL * 1024ULL * 1024ULL;
    const uint64_t vram_end = vram_base + vram_size;

    // Caso 1: apenas regiao 0..2MiB -> deve falhar (inteiramente excluida)
    binfo->region_count = 1;
    binfo->regions[0] = MemoryRegion{0ULL, (2ULL * 1024ULL * 1024ULL) / pmm::PAGE_SIZE,
                                     EfiMem::CONVENTIONAL, 1};
    binfo->boot_stack_ptr = 0x100000ULL; // dentro de 0..2MiB, longe do buffer de teste

    pmm::PhysicalMemoryManager mgr;
    check(!mgr.init_from_boot_info(*binfo),
          "init_from_boot_info rejeita BootInfo com apenas 0..2MiB");
    check(!mgr.is_initialized(), "PMM permanece nao inicializado apos falha");

    // Caso 2: 0..2MiB + RAM real de 4 MiB com exclusoes de kernel (inicio) e VRAM (fim)
    binfo->region_count = 3;
    binfo->regions[0] = MemoryRegion{0ULL, 512, EfiMem::CONVENTIONAL, 1};
    binfo->regions[1] = MemoryRegion{ram_base, SIM_RAM_BYTES / pmm::PAGE_SIZE,
                                     EfiMem::CONVENTIONAL, 1};
    // Regiao nao usavel (MMIO) deve ser ignorada
    binfo->regions[2] = MemoryRegion{ram_base + SIM_RAM_BYTES, 4096, EfiMem::MMIO, 0};

    binfo->kernel_image_base = kernel_base;
    binfo->kernel_image_size = kernel_size;
    binfo->fb.base_addr = vram_base;
    binfo->fb.size_bytes = vram_size;
    binfo->boot_stack_ptr = 0x100000ULL;
    binfo->dtb_addr = 0;
    binfo->acpi_rsdp = 0;

    check(mgr.init_from_boot_info(*binfo),
          "init_from_boot_info sucede com RAM real e exclusoes");
    check(mgr.is_initialized(), "PMM inicializado via BootInfo");
    check(mgr.base_phys() >= 0x200000ULL, "arena escolhida fora de 0..2MiB");
    check(mgr.base_phys() >= kernel_excl_end,
          "arena escolhida exclui imagem do kernel + margem de 64 KiB");
    check(mgr.end_phys() <= vram_base, "arena escolhida exclui regiao de VRAM");
    check(mgr.free_frames() > 0, "arena escolhida possui frames livres");

    // Aloca amostra de frames e valida que nenhum intersecta 0..2MiB, kernel ou VRAM
    bool no_overlap = true;
    uint64_t sample[32]{};
    size_t got = 0;
    for (size_t i = 0; i < 32; ++i) {
        uint64_t f = mgr.alloc_frame(true);
        if (f == 0) {
            break;
        }
        sample[got++] = f;
        if (f < 0x200000ULL) {
            no_overlap = false;
        }
        if (f >= kernel_base && f < kernel_excl_end) {
            no_overlap = false;
        }
        if (f >= vram_base && f < vram_end) {
            no_overlap = false;
        }
    }
    check(got == 32 && no_overlap,
          "frames alocados via init_from_boot_info nao invadem 0..2MiB, kernel ou VRAM");
    for (size_t i = 0; i < got; ++i) {
        check(mgr.free_frame(sample[i]), "free_frame apos init_from_boot_info sucede");
    }

    delete binfo;
    std::free(raw_ram);
}

// ============================================================================
// Page Fault Tests
// ============================================================================

bool dummy_demand_pager_ok(const pf::FaultContext& ctx, void* user_data) {
    int* calls = static_cast<int*>(user_data);
    if (calls != nullptr) {
        ++(*calls);
    }
    return ctx.fault_addr >= GIRAOS_USER_VA_MIN;
}

bool dummy_demand_pager_fail(const pf::FaultContext&, void* user_data) {
    int* calls = static_cast<int*>(user_data);
    if (calls != nullptr) {
        ++(*calls);
    }
    return false;
}

void test_pf_decode_x86() {
    // User read (not present)
    {
        const uint64_t err = pf::x86_pf_bits::USER;
        const auto ctx = pf::decode_x86_pf(0x401000ULL, 0x400100ULL, err, 42u);
        check(ctx.fault_addr == 0x401000ULL && ctx.rip_or_elr == 0x400100ULL &&
              ctx.raw_error == err && ctx.pid == 42u,
              "x86 #PF preserva CR2, RIP, raw_error e PID");
        check(ctx.from_user && ctx.access == pf::AccessType::READ &&
              !ctx.present && !ctx.reserved_bit,
              "x86 #PF decodifica user read not-present");
    }

    // User write (protection)
    {
        const uint64_t err = pf::x86_pf_bits::PRESENT | pf::x86_pf_bits::WRITE | pf::x86_pf_bits::USER;
        const auto ctx = pf::decode_x86_pf(0x500000ULL, 0x400200ULL, err, 7u);
        check(ctx.from_user && ctx.access == pf::AccessType::WRITE &&
              ctx.present && !ctx.reserved_bit,
              "x86 #PF decodifica user write protection");
    }

    // User exec (instruction fetch on NX/present page)
    {
        const uint64_t err = pf::x86_pf_bits::PRESENT | pf::x86_pf_bits::USER | pf::x86_pf_bits::INSTR_FETCH;
        const auto ctx = pf::decode_x86_pf(0x600000ULL, 0x600000ULL, err, 9u);
        check(ctx.from_user && ctx.access == pf::AccessType::EXEC &&
              ctx.present && !ctx.reserved_bit,
              "x86 #PF decodifica user instruction fetch (EXEC)");
    }

    // Reserved bit violation
    {
        const uint64_t err = pf::x86_pf_bits::PRESENT | pf::x86_pf_bits::RESERVED;
        const auto ctx = pf::decode_x86_pf(0x700000ULL, 0xFFFF800000100000ULL, err, 0u);
        check(!ctx.from_user && ctx.present && ctx.reserved_bit &&
              ctx.access == pf::AccessType::READ,
              "x86 #PF decodifica reserved bit violation");
    }

    // Kernel write fault (not present)
    {
        const uint64_t err = pf::x86_pf_bits::WRITE;
        const auto ctx = pf::decode_x86_pf(0xFFFF8000DEADBEEFULL, 0xFFFF800000200010ULL, err, 0u);
        check(!ctx.from_user && ctx.access == pf::AccessType::WRITE &&
              !ctx.present && !ctx.reserved_bit,
              "x86 #PF decodifica kernel write not-present");
    }
}

void test_pf_decode_arm64() {
    auto make_esr = [](uint32_t ec, bool wnr, uint32_t fsc) -> uint64_t {
        uint64_t v = (static_cast<uint64_t>(ec) << pf::arm64_esr::EC_SHIFT) | (fsc & pf::arm64_esr::FSC_MASK);
        if (wnr) {
            v |= pf::arm64_esr::DABT_WNR_BIT;
        }
        return v;
    };

    // EL0 Instruction Abort - translation fault (L3 = 0x07)
    {
        const uint64_t esr = make_esr(pf::arm64_esr::EC_IABT_LOWER, false, 0x07u);
        const auto ctx = pf::decode_arm64_abort(0x400000ULL, 0x400000ULL, esr, 11u);
        check(ctx.from_user && ctx.access == pf::AccessType::EXEC &&
              !ctx.present && !ctx.reserved_bit && ctx.pid == 11u,
              "ARM64 ESR decodifica EL0 IABT translation fault");
    }

    // EL0 Instruction Abort - permission fault (L3 = 0x0F)
    {
        const uint64_t esr = make_esr(pf::arm64_esr::EC_IABT_LOWER, false, 0x0Fu);
        const auto ctx = pf::decode_arm64_abort(0x402000ULL, 0x402000ULL, esr, 12u);
        check(ctx.from_user && ctx.access == pf::AccessType::EXEC && ctx.present,
              "ARM64 ESR decodifica EL0 IABT permission fault");
    }

    // EL1 Instruction Abort - permission fault (L2 = 0x0E)
    {
        const uint64_t esr = make_esr(pf::arm64_esr::EC_IABT_SAME, false, 0x0Eu);
        const auto ctx = pf::decode_arm64_abort(0xFFFF800000010000ULL, 0xFFFF800000010000ULL, esr, 0u);
        check(!ctx.from_user && ctx.access == pf::AccessType::EXEC && ctx.present,
              "ARM64 ESR decodifica EL1 IABT permission fault");
    }

    // EL0 Data Abort read - translation fault (L1 = 0x05)
    {
        const uint64_t esr = make_esr(pf::arm64_esr::EC_DABT_LOWER, false, 0x05u);
        const auto ctx = pf::decode_arm64_abort(0x800000ULL, 0x400500ULL, esr, 13u);
        check(ctx.from_user && ctx.access == pf::AccessType::READ && !ctx.present,
              "ARM64 ESR decodifica EL0 DABT read translation fault");
    }

    // EL0 Data Abort write - permission fault (L3 = 0x0F)
    {
        const uint64_t esr = make_esr(pf::arm64_esr::EC_DABT_LOWER, true, 0x0Fu);
        const auto ctx = pf::decode_arm64_abort(0x801000ULL, 0x400600ULL, esr, 14u);
        check(ctx.from_user && ctx.access == pf::AccessType::WRITE && ctx.present,
              "ARM64 ESR decodifica EL0 DABT write permission fault");
    }

    // EL1 Data Abort write - translation fault (L0 = 0x04)
    {
        const uint64_t esr = make_esr(pf::arm64_esr::EC_DABT_SAME, true, 0x04u);
        const auto ctx = pf::decode_arm64_abort(0x0000000000100000ULL, 0xFFFF800000200000ULL, esr, 0u);
        check(!ctx.from_user && ctx.access == pf::AccessType::WRITE && !ctx.present,
              "ARM64 ESR decodifica EL1 DABT write translation fault");
    }

    // EL1 Data Abort read - permission fault (L0 = 0x0C)
    {
        const uint64_t esr = make_esr(pf::arm64_esr::EC_DABT_SAME, false, 0x0Cu);
        const auto ctx = pf::decode_arm64_abort(0xFFFF800000300000ULL, 0xFFFF800000200080ULL, esr, 0u);
        check(!ctx.from_user && ctx.access == pf::AccessType::READ && ctx.present,
              "ARM64 ESR decodifica EL1 DABT read permission fault");
    }
}

void test_pf_fixup_table_and_policies() {
    pf::FixupTable table;
    check(table.size() == 0, "FixupTable inicialmente vazia");
    check(!table.register_fixup(0ULL, 0x1000ULL), "FixupTable rejeita fault_pc == 0");
    check(!table.register_fixup(0x1000ULL, 0ULL), "FixupTable rejeita fixup_pc == 0");
    check(table.lookup(0ULL) == 0ULL, "FixupTable lookup(0) retorna 0");

    const uint64_t copy_pc  = 0xFFFF800000123456ULL;
    const uint64_t fixup_pc = 0xFFFF800000123490ULL;
    check(table.register_fixup(copy_pc, fixup_pc), "register_fixup sucede");
    check(table.size() == 1 && table.lookup(copy_pc) == fixup_pc,
          "FixupTable retorna fixup_pc registrado");

    // Atualizacao de entrada existente nao duplica
    const uint64_t fixup_pc2 = 0xFFFF8000001234A0ULL;
    check(table.register_fixup(copy_pc, fixup_pc2), "register_fixup atualiza entrada existente");
    check(table.size() == 1 && table.lookup(copy_pc) == fixup_pc2,
          "FixupTable atualizou fixup_pc mantendo size == 1");

    pf::FaultStats stats{};

    // 1) Kernel copy_from_user fault com entrada no FixupTable -> FIXUP_KERNEL_COPY
    {
        const auto ctx = pf::decode_x86_pf(0x0000000000400000ULL, copy_pc, 0ULL, 5u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::FIXUP_KERNEL_COPY,
              "kernel fault com fixup retorna FIXUP_KERNEL_COPY");
        check(res.reason == pf::FaultReason::NOT_PRESENT,
              "kernel fault not-present classifica como NOT_PRESENT");
        check(res.resume_pc == fixup_pc2, "resume_pc aponta para fixup_pc");
        check(res.signal_or_errno == GIRA_EFAULT, "fixup retorna GIRA_EFAULT");
        check(pf::FaultStats::load(stats.fixups_applied) == 1 &&
              pf::FaultStats::load(stats.kernel_panics) == 0,
              "stats registra fixup sem kernel_panic");
    }

    // 2) User fault no MESMO PC registrado no FixupTable -> rejeitado para user (KILL_USER_PROCESS)
    {
        const auto ctx = pf::decode_x86_pf(0x0000000000400000ULL, copy_pc,
                                           pf::x86_pf_bits::USER, 5u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::KILL_USER_PROCESS,
              "user fault nunca usa FixupTable (retorna KILL_USER_PROCESS)");
        check(res.resume_pc == 0ULL, "user fault retorna resume_pc == 0");
        check(pf::FaultStats::load(stats.fixups_applied) == 1 &&
              pf::FaultStats::load(stats.user_kills) == 1,
              "user fault nao incrementa fixups_applied, incrementa user_kills");
    }

    // 3) Kernel fault SEM fixup -> KERNEL_PANIC
    {
        const uint64_t unreg_pc = 0xFFFF800000999999ULL;
        const auto ctx = pf::decode_x86_pf(0xFFFF800012345000ULL, unreg_pc,
                                           pf::x86_pf_bits::PRESENT | pf::x86_pf_bits::WRITE, 0u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::KERNEL_PANIC,
              "kernel fault sem fixup retorna KERNEL_PANIC");
        check(res.reason == pf::FaultReason::PROTECTION,
              "kernel fault present classifica como PROTECTION");
        check(res.resume_pc == 0ULL && res.signal_or_errno == GIRA_EFAULT,
              "kernel panic retorna resume_pc=0 e GIRA_EFAULT");
        check(pf::FaultStats::load(stats.kernel_panics) == 1,
              "kernel_panics incrementado para 1");
    }

    // 4) NULL_GUARD (< 64 KiB)
    {
        const auto ctx0 = pf::decode_x86_pf(0x0ULL, 0x400100ULL, pf::x86_pf_bits::USER, 10u);
        const auto res0 = pf::handle_fault(ctx0, &table, false, false, nullptr, nullptr, &stats);
        check(res0.action == pf::Action::KILL_USER_PROCESS &&
              res0.reason == pf::FaultReason::NULL_GUARD &&
              res0.signal_or_errno == GIRA_EFAULT,
              "fault user em 0x0 -> KILL_USER_PROCESS + NULL_GUARD");

        const auto ctx_edge = pf::decode_x86_pf(GIRAOS_USER_VA_MIN - 1ULL, 0x400100ULL,
                                                pf::x86_pf_bits::USER, 10u);
        const auto res_edge = pf::handle_fault(ctx_edge, &table, false, false, nullptr, nullptr, &stats);
        check(res_edge.action == pf::Action::KILL_USER_PROCESS &&
              res_edge.reason == pf::FaultReason::NULL_GUARD,
              "fault user em 64 KiB - 1 -> NULL_GUARD");
        check(pf::FaultStats::load(stats.null_guards) == 2,
              "stats.null_guards == 2");
    }

    // 5) KERNEL_ADDR_FROM_USER
    {
        const auto ctx_hi = pf::decode_x86_pf(0xFFFF800000001000ULL, 0x400100ULL,
                                              pf::x86_pf_bits::USER, 11u);
        const auto res_hi = pf::handle_fault(ctx_hi, &table, false, false, nullptr, nullptr, &stats);
        check(res_hi.action == pf::Action::KILL_USER_PROCESS &&
              res_hi.reason == pf::FaultReason::KERNEL_ADDR_FROM_USER &&
              res_hi.signal_or_errno == GIRA_EFAULT,
              "user acessando endereco de kernel -> KERNEL_ADDR_FROM_USER");

        const auto ctx_nc = pf::decode_x86_pf(GIRAOS_USER_VA_MAX + 1ULL, 0x400100ULL,
                                              pf::x86_pf_bits::USER, 11u);
        const auto res_nc = pf::handle_fault(ctx_nc, &table, false, false, nullptr, nullptr, &stats);
        check(res_nc.action == pf::Action::KILL_USER_PROCESS &&
              res_nc.reason == pf::FaultReason::KERNEL_ADDR_FROM_USER,
              "user acessando USER_VA_MAX + 1 -> KERNEL_ADDR_FROM_USER");
        check(pf::FaultStats::load(stats.kernel_addr_attempts) == 2,
              "stats.kernel_addr_attempts == 2");
    }

    // 6) GUARD_PAGE
    {
        const auto ctx = pf::decode_x86_pf(0x0000000000800000ULL, 0x400200ULL,
                                           pf::x86_pf_bits::USER | pf::x86_pf_bits::WRITE, 12u);
        const auto res = pf::handle_fault(ctx, &table, /*is_guard_page=*/true,
                                          false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::KILL_USER_PROCESS &&
              res.reason == pf::FaultReason::GUARD_PAGE &&
              res.signal_or_errno == GIRA_EFAULT,
              "acesso a guard page -> KILL_USER_PROCESS + GUARD_PAGE");
    }

    // 7) WX_VIOLATION (present exec e pte_is_wx_exec_on_nx)
    {
        const auto ctx1 = pf::decode_x86_pf(0x0000000000900000ULL, 0x0000000000900000ULL,
                                            pf::x86_pf_bits::PRESENT | pf::x86_pf_bits::USER |
                                            pf::x86_pf_bits::INSTR_FETCH, 13u);
        const auto res1 = pf::handle_fault(ctx1, &table, false, false, nullptr, nullptr, &stats);
        check(res1.action == pf::Action::KILL_USER_PROCESS &&
              res1.reason == pf::FaultReason::WX_VIOLATION &&
              res1.signal_or_errno == GIRA_EPERM,
              "user EXEC em pagina presente NX -> WX_VIOLATION + GIRA_EPERM");

        const auto ctx2 = pf::decode_x86_pf(0x0000000000901000ULL, 0x0000000000901000ULL,
                                            pf::x86_pf_bits::USER | pf::x86_pf_bits::INSTR_FETCH, 13u);
        const auto res2 = pf::handle_fault(ctx2, &table, false, /*pte_is_wx_exec_on_nx=*/true,
                                           nullptr, nullptr, &stats);
        check(res2.action == pf::Action::KILL_USER_PROCESS &&
              res2.reason == pf::FaultReason::WX_VIOLATION &&
              res2.signal_or_errno == GIRA_EPERM,
              "user EXEC com flag pte_is_wx_exec_on_nx -> WX_VIOLATION + GIRA_EPERM");
        check(pf::FaultStats::load(stats.wx_violations) == 2,
              "stats.wx_violations == 2");
    }

    // 8) RESERVED_BIT (sempre KERNEL_PANIC mesmo se from_user == true)
    {
        const auto ctx = pf::decode_x86_pf(0x0000000000A00000ULL, 0x400300ULL,
                                           pf::x86_pf_bits::PRESENT | pf::x86_pf_bits::USER |
                                           pf::x86_pf_bits::RESERVED, 14u);
        const auto res = pf::handle_fault(ctx, &table, false, false, nullptr, nullptr, &stats);
        check(res.action == pf::Action::KERNEL_PANIC &&
              res.reason == pf::FaultReason::RESERVED_BIT,
              "RESERVED_BIT gera KERNEL_PANIC mesmo vindo de user");
        check(pf::FaultStats::load(stats.kernel_panics) == 2,
              "kernel_panics == 2 apos RESERVED_BIT");
    }

    // 9) Demand-paging opcional em pagina user nao-presente
    {
        int calls = 0;
        const auto ctx = pf::decode_x86_pf(0x0000000000B00000ULL, 0x400400ULL,
                                           pf::x86_pf_bits::USER, 15u);
        const auto res_ok = pf::handle_fault(ctx, &table, false, false,
                                             dummy_demand_pager_ok, &calls, &stats);
        check(res_ok.action == pf::Action::RESOLVED &&
              res_ok.reason == pf::FaultReason::NOT_PRESENT &&
              res_ok.resume_pc == 0x400400ULL &&
              res_ok.signal_or_errno == GIRA_OK &&
              calls == 1,
              "demand_pager com sucesso retorna RESOLVED + GIRA_OK");

        const auto res_fail = pf::handle_fault(ctx, &table, false, false,
                                               dummy_demand_pager_fail, &calls, &stats);
        check(res_fail.action == pf::Action::KILL_USER_PROCESS &&
              res_fail.reason == pf::FaultReason::NOT_PRESENT &&
              res_fail.signal_or_errno == GIRA_EFAULT &&
              calls == 2,
              "demand_pager com falha retorna KILL_USER_PROCESS + GIRA_EFAULT");
    }

    // 10) Capacidade e clear() da FixupTable
    {
        table.clear();
        check(table.size() == 0 && table.lookup(copy_pc) == 0ULL,
              "FixupTable::clear limpa entradas");
        bool filled = true;
        for (size_t i = 0; i < pf::FixupTable::CAPACITY; ++i) {
            if (!table.register_fixup(0x10000ULL + i * 16, 0x20000ULL + i * 16)) {
                filled = false;
            }
        }
        check(filled && table.size() == pf::FixupTable::CAPACITY,
              "FixupTable aceita exatamente CAPACITY (64) entradas");
        check(!table.register_fixup(0x99999ULL, 0x88888ULL),
              "FixupTable rejeita insercao alem de CAPACITY");
    }
}

} // namespace

int main() {
    test_pmm_init_raw_oom_free_realloc();
    test_pmm_inline_and_zero_phys_guard();
    test_pmm_double_free_and_invalid_addrs();
    test_pmm_refcounting();
    test_pmm_contiguous_and_atomic_rollback();
    test_pmm_reserve_range();
    test_pmm_init_from_boot_info();

    test_pf_decode_x86();
    test_pf_decode_arm64();
    test_pf_fixup_table_and_policies();

    std::printf("[GiraOS Fase 1 PMM + PageFault Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
