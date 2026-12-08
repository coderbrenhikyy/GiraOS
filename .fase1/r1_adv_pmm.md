# Revisão Adversarial — PMM (`kernel/pmm.hpp`) — Fase 1, Rodada 1

- **Revisor:** Subagente Adv-1 (Revisão Adversarial de PMM)
- **Alvo:** `kernel/pmm.hpp` (744 linhas, revisado após ajuste `U64_MAX` / include guard `GIRAOS_KERNEL_PMM_HPP`)
- **Referências cruzadas:** `kernel/mm.hpp`, `kernel/spinlock.hpp`, `include/boot_info.hpp`, `include/types.hpp`
- **Compilação freestanding verificada:** `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow -Wundef` -> **EXIT 0** (0 warnings em `kernel/pmm.hpp`, 0 chamadas a `__cxa_guard` / `__cxa_atexit` no assembly `-O2`).

---

## Sumário Executivo

| Severidade | Quantidade | Achados |
| :--- | :---: | :--- |
| **P0-CRITICO** | 2 | Overflow em alinhamento de `pieces[p].start` (`L260`) permitindo bypass total das exclusões e alocação em `0x0`; colisão de arena com `MemoryManager` (`kernel/mm.hpp`) em `init_from_boot_info` (`L147-281`). |
| **P1-ALTO** | 4 | Overflow em `info.kernel_image_size + 0x10000ULL` (`L160`); ausência de validação de wraparound de ponteiro virtual em `init_raw` (`L68-71`); risco de self-deadlock antes de `register_irq_hooks()` e lock hold time $O(N)$ com IRQs desligadas (`L37, L392-446, L461-495`); divergências/lacunas de exclusão e identity-map fixo frente a `kernel/mm.hpp` e `BootInfo` (`L159, L180-183, L269, L279`). |
| **P2-MEDIO** | 4 | Confisco silencioso de frames já alocados em `reserve_frames_locked` (`L673-692`); janela de corrida em `zero_bytes` fora do lock (`L314-316, L448-450`); truncamento `uint64_t -> uintptr_t` em 32 bits (`L279`); `init_raw` retorna `true` com 0 frames livres quando `meta_frames == frames` (`L86`) e pegada de ~36 KiB por instância na stack/BSS (`L730-732`). |
| **OK** | 6 | Proteção contra wraparound de `refcount` (`uint16_t`); `free_contiguous` atômico em 2 fases sem double-free parcial; rejeição segura de double-free / desalinhado / reservado / fora da faixa; `num_frames * PAGE_SIZE` e `find_free_frame_locked()` sem out-of-bounds; conformidade freestanding C++20 e `constinit` singleton sem `__cxa_guard`. |

---

## Achados Detalhados

### 1. Integer Overflows (endereços, `size_bytes`, `num_frames * PAGE_SIZE`, bitmap, `refcount`)

#### [P0-CRITICO] Wraparound em `pieces[p].start + (PAGE_SIZE - 1)` permite bypass total das exclusões e alocação em `0x0`
- **Localização:** `kernel/pmm.hpp:260`
- **Código:**
  ```cpp
  uint64_t a = (pieces[p].start + (PAGE_SIZE - 1)) & ~static_cast<uint64_t>(PAGE_SIZE - 1);
  uint64_t b = pieces[p].end & ~static_cast<uint64_t>(PAGE_SIZE - 1);
  if (b > a && (b - a) > best_len) {
      best_base = a;
      best_len = b - a;
  }
  ```
- **Cenário de ataque/falha:** Se uma entrada `MemoryRegion` utilizável em `BootInfo` não for alinhada a página próxima ao topo de 64 bits (ex.: `r.base = 0xFFFFFFFFFFFFE500ULL`, `r.pages = 1` -> `[0xFFFFFFFFFFFFE500, 0xFFFFFFFFFFFFF500)` passa na checagem da linha 220) e for recortada por uma exclusão com `end = 0xFFFFFFFFFFFFF100ULL`, o fragmento restante terá `pieces[p].start = 0xFFFFFFFFFFFFF100ULL` e `pieces[p].end = 0xFFFFFFFFFFFFF500ULL`. Na linha 260, `pieces[p].start + 0xFFFULL` sofre overflow de `uint64_t` e vira `0x0000000000000000ULL` (`a = 0`), enquanto `b = 0xFFFFFFFFFFFFF000ULL`. Como `b > a`, `b - a` resulta em ~16 EiB, vencendo todas as regiões legítimas: `best_base` vira `0` e `best_len` é truncado para `MAX_MANAGED_BYTES` (1 GiB). Na linha 279, `virt` vira `nullptr` (`reinterpret_cast<void*>(0)`), fazendo `init_raw(0, 1 GiB, nullptr)` inicializar silenciosamente em modo inline a partir do endereço físico `0x0`, **contornando completamente todas as 7 exclusões** (`0..2 MiB`, imagem do kernel, stack, framebuffer, DTB, ACPI e `BootInfo`).
- **Correção recomendada:** Antes da linha 260, rejeitar qualquer fragmento cujo início não possa ser arredondado para cima sem overflow:
  ```cpp
  if (pieces[p].start > U64_MAX - (PAGE_SIZE - 1)) {
      continue;
  }
  ```

#### [P1-ALTO] Integer overflow em `info.kernel_image_size + 0x10000ULL` encolhe exclusão da imagem do kernel
- **Localização:** `kernel/pmm.hpp:160`
- **Código:**
  ```cpp
  if (info.kernel_image_size > 0) {
      uint64_t extra = info.kernel_image_size + 0x10000ULL;
      kernel_end = (U64_MAX - info.kernel_image_base < extra)
          ? U64_MAX
          : (info.kernel_image_base + extra);
  }
  ```
- **Cenário de ataque/falha:** A linha 161 protege `kernel_image_base + extra`, mas a linha 160 soma `0x10000ULL` sem checagem de saturação. Com `BootInfo` corrompido ou malicioso contendo `kernel_image_size = 0xFFFFFFFFFFFF8000ULL`, `extra` sofre wraparound para `0x8000ULL` (32 KiB). O intervalo de exclusão do kernel encolhe drasticamente e o PMM pode alocar frames sobre a própria imagem do kernel em execução.
- **Correção recomendada:** Saturar `extra`:
  ```cpp
  uint64_t extra = (U64_MAX - info.kernel_image_size < 0x10000ULL)
      ? U64_MAX
      : (info.kernel_image_size + 0x10000ULL);
  ```

#### [P1-ALTO] Ausência de verificação de wraparound do espaço virtual (`virt_base + pad + aligned_size`) em `init_raw`
- **Localização:** `kernel/pmm.hpp:68-71`, `kernel/pmm.hpp:90-94`, `kernel/pmm.hpp:310`, `kernel/pmm.hpp:444`, `kernel/pmm.hpp:538`, `kernel/pmm.hpp:547-553`
- **Cenário de ataque/falha:** `init_raw` protege `phys_base + pad + aligned_size` contra overflow de `uint64_t` (linhas 50 e 61), mas não verifica se `reinterpret_cast<uintptr_t>(virt_base) + pad + aligned_size` excede `~uintptr_t{0}`. Se um chamador (ex.: mapeamento higher-half mal configurado ou teste adversário) passar `virt_base` próximo ao topo do espaço virtual, a aritmética `aligned_virt + align_pad` / `virt_base_ + found * PAGE_SIZE` sofre wraparound (comportamento indefinido em C++) e `virt_to_phys` passa a falhar ou aceitar endereços incorretos.
- **Correção recomendada:** Validar `static_cast<uintptr_t>(~uintptr_t{0}) - reinterpret_cast<uintptr_t>(virt_base) >= pad` e `>= aligned_size` antes de aceitar `virt_base`.

#### [P2-MEDIO] Truncamento silencioso `uint64_t -> uintptr_t` em alvos de 32 bits (`ARM32`)
- **Localização:** `kernel/pmm.hpp:279`
- **Código:** `void* virt = reinterpret_cast<void*>(static_cast<uintptr_t>(best_base));`
- **Cenário de ataque/falha:** `include/types.hpp:19` e `include/boot_info.hpp:18` declaram suporte explícito a arquiteturas de 32 bits (`CpuArch::ARM32`). Em sistemas 32-bit com PAE/LPAE onde `best_base >= 4 GiB`, o cast para `uintptr_t` trunca silenciosamente os 32 bits superiores (podendo até virar `nullptr` se `best_base == 0x100000000ULL`), corrompendo o ponteiro virtual dos metadados.
- **Correção recomendada:** Rejeitar `best_base > static_cast<uint64_t>(~uintptr_t{0})` (ou ignorar regiões acima do teto virtual em `init_from_boot_info` quando em identity-map).

#### [OK] Proteção de `refcount` (`uint16_t`), `num_frames * PAGE_SIZE`, `free_contiguous` e índices de bitmap
- **Localização:** `kernel/pmm.hpp:25`, `kernel/pmm.hpp:359-362`, `kernel/pmm.hpp:393`, `kernel/pmm.hpp:404`, `kernel/pmm.hpp:466`, `kernel/pmm.hpp:506-524`, `kernel/pmm.hpp:649-650`, `kernel/pmm.hpp:694-711`
- **Verificação:**
  - `ref_frame` checa `refcounts_[idx] == MAX_REFCOUNT` (`0xFFFFu`) antes de incrementar, impedindo wraparound para `0`.
  - `alloc_contiguous` valida `num_frames <= free_frames_ && num_frames <= total_frames_`; como `total_frames_ * PAGE_SIZE == aligned_size <= SIZE_MAX`, `num_frames * PAGE_SIZE` e `run_start * PAGE_SIZE` não sofrem overflow.
  - `free_contiguous` usa `num_frames > total_frames_ - start` (sem soma propensa a overflow).
  - `reserve_range` satura `phys_end` em `U64_MAX`; como `rel_end <= end_phys_ - base_phys_ <= U64_MAX - (PAGE_SIZE - 1)`, `rel_end + PAGE_SIZE - 1` na linha 521 não sofre overflow.
  - `find_free_frame_locked()` e `alloc_contiguous` respeitam `total_frames_` nos bits residuais da última palavra de 64 bits do bitmap.

---

### 2. Double-Free, Use-After-Free, Frames Reservados/Desalinhados e `free_contiguous`

#### [P2-MEDIO] `reserve_frames_locked` confisca silenciosamente frames já alocados (risco de UAF e vazamento em `free_contiguous`)
- **Localização:** `kernel/pmm.hpp:673-692` (chamado por `reserve_range`, `L500-527`)
- **Cenário de ataque/falha:** Se `reserve_range(phys_start, size_bytes)` for chamado após o início das alocações e intersectar um frame já em uso (`test_alloc_locked(idx) == true`, `refcounts_[idx] >= 1`), `reserve_frames_locked` silenciosamente marca o frame como reservado, decrementa `used_frames_` e zera `refcounts_[idx]` sem retornar erro (`void`). O proprietário legítimo continua usando o frame enquanto outro subsistema assume exclusividade (UAF/aliasing). Quando o proprietário tentar liberar o bloco via `free_contiguous(phys, N)`, a Fase 1 rejeitará a operação inteira por encontrar um frame reservado, vazando permanentemente os demais `N - 1` frames do bloco.
- **Correção recomendada:** Tornar `reserve_range` retornando `bool` (ou contador de conflitos) e recusar (ou sinalizar explicitamente) caso algum frame do intervalo já esteja alocado (`test_alloc_locked(idx) && !test_reserved_locked(idx)`).

#### [P2-MEDIO] `init_raw` retorna `true` com 0 frames utilizáveis quando `meta_frames == frames`
- **Localização:** `kernel/pmm.hpp:86-88`, `kernel/pmm.hpp:128-131`
- **Cenário de ataque/falha:** Ao chamar `init_raw(0x100000, 4096, buf)` (`virt_base != nullptr`), tem-se `frames = 1` e `meta_frames = 1`. A condição `if (meta_frames > frames)` é falsa; a função retorna `true`, reserva o único frame para os metadados e deixa `free_frames_ == 0`. Qualquer alocação subsequente falha com OOM apesar de `is_initialized() == true`.
- **Correção recomendada:** Trocar a verificação na linha 86 para `if (meta_frames >= frames) { return false; }` (ou `meta_frames + (aligned_phys == 0 ? 1 : 0) >= frames`), mantendo coerência com `init_from_boot_info` (`best_len < 2 * PAGE_SIZE`).

#### [OK] Proteção contra double-free, liberação de reservado/desalinhado e atomicidade de `free_contiguous`
- **Localização:** `kernel/pmm.hpp:322-346`, `kernel/pmm.hpp:456-496`, `kernel/pmm.hpp:639-651`
- **Verificação:**
  - `addr_to_index_locked` rejeita `!initialized_`, endereços não múltiplos de `4096` (`(phys_addr & (PAGE_SIZE - 1)) != 0`) e endereços fora de `[base_phys_, end_phys_)`.
  - `free_frame` rejeita frames reservados (`test_reserved_locked`), livres ou com `refcounts_[idx] == 0`, incrementando `double_free_rejects_` sem mutar contadores nem bitmap.
  - `free_contiguous` executa validação integral na Fase 1 (`L471-480`) antes de qualquer decremento na Fase 2 (`L483-494`), eliminando completamente o risco de double-free ou liberação parcial.
  - Quando `base_phys_ == 0`, o frame 0 é reservado (`L134-139`), impedindo retorno ambíguo `0` (sentinela de OOM).

---

### 3. Race Conditions, Segurança de `Spinlock` e Contexto de IRQ

#### [P1-ALTO] Self-deadlock se IRQs dispararem antes de `register_irq_hooks()` e lock hold time $O(N)$ com IRQs desabilitadas
- **Localização:** `kernel/pmm.hpp:37`, `kernel/pmm.hpp:392-446`, `kernel/pmm.hpp:461-495` (e `kernel/spinlock.hpp:43-95`)
- **Cenário de ataque/falha:**
  1. **Pré-registro de hooks de IRQ:** `gira::IrqSpinGuard` delega `irq_save_safe()` a ponteiros de função globais que começam como `nullptr` (no-op). Se o kernel habilitar interrupções antes de invocar `gira::register_irq_hooks(...)` e um handler de IRQ chamar `alloc_frame`/`free_frame` enquanto a mesma CPU segura `lock_`, `gira::Spinlock` (não-reentrante) entrará em **self-deadlock permanente**. O mesmo ocorre se uma exceção síncrona (ex.: Page Fault ao acessar `alloc_bitmap_`/`refcounts_`) ou NMI invocar o PMM dentro da seção crítica.
  2. **Latência crítica de IRQ ($O(N)$ sob `IrqSpinGuard`):** `alloc_contiguous` mantém IRQs desabilitadas e o spinlock global travado durante uma busca linear de até 262.144 frames (1 GiB / 4 KiB) bit a bit quando não há palavras totalmente cheias (`~0ULL`). Da mesma forma, `init_raw` zera até ~576 KiB de metadados sob `IrqSpinGuard`. Em bare-metal com áudio HDA, timer e dispositivos seriais/USB, isso pode provocar perda de interrupções e jitter severo.
- **Correção recomendada:** Documentar/enforçar via assert ou contrato de boot que `register_irq_hooks()` deve ser chamado antes de habilitar IRQs; em `alloc_contiguous`, otimizar a varredura usando `__builtin_ctzll`/`__builtin_clzll` por palavras de 64 bits (saltando palavras inteiras `0ULL` em $O(1)$) e atualizar/usar `next_hint_` para reduzir o tempo de bloqueio.

#### [P2-MEDIO] Janela de corrida em `zero_bytes` executado após soltar `lock_`
- **Localização:** `kernel/pmm.hpp:308-316` (`alloc_frame`), `kernel/pmm.hpp:442-450` (`alloc_contiguous`)
- **Cenário de ataque/falha:** Embora soltar `lock_` antes de zerar memória seja desejável para evitar manter IRQs desligadas durante `zero_bytes(virt_to_zero, num_frames * PAGE_SIZE)`, existe uma janela entre a liberação do `IrqSpinGuard` (`L312` / `L446`) e o término de `zero_bytes` (`L315` / `L449`). Se outra CPU chamar `init_raw()` (reinicialização da arena) ou `reserve_range()` durante essa janela, `zero_bytes` continuará escrevendo zeros na memória antiga, podendo apagar os novos metadados do PMM ou dados de uma região recém-reservada.
- **Correção recomendada:** Documentar explicitamente que `init_raw()`/`init_from_boot_info()` são operações exclusivas de boot single-core (não concorrentes com alocadores) e reforçar `reserve_range()` para não confiscar frames já alocados.

---

### 4. Conformidade Freestanding e Warnings (`-Wall -Wextra -Werror`)

#### [P2-MEDIO] Pegada de ~36 KiB por instância de `PhysicalMemoryManager` (risco de stack overflow se instanciado localmente)
- **Localização:** `kernel/pmm.hpp:23-24`, `kernel/pmm.hpp:730-732`
- **Cenário de ataque/falha:** Os buffers inline (`inline_alloc_bitmap_[256]` + `inline_reserved_bitmap_[256]` + `inline_refcounts_[16384]`) somam `2048 + 2048 + 32768 = 36.864` bytes (~36 KiB) dentro de cada instância de `PhysicalMemoryManager`. Para `global_pmm()`, isso consome 36 KiB permanentes em `.bss` que nunca são usados em bare-metal (pois `init_from_boot_info` sempre usa metadados na própria arena); em testes ou código de kernel que instanciem `PhysicalMemoryManager` na stack, pode estourar stacks de kernel pequenas (16–32 KiB).
- **Correção recomendada:** Avaliar separar o armazenamento inline em um wrapper de teste ou reduzir `INLINE_MAX_FRAMES` quando não necessário em bare-metal.

#### [OK] Freestanding C++20 limpo e zero warnings sob `-Wall -Wextra -Werror`
- **Localização:** `kernel/pmm.hpp:4-9`, `kernel/pmm.hpp:603`, `kernel/pmm.hpp:736-739`
- **Verificação:**
  - Inclui exclusivamente headers internos do projeto (`../include/types.hpp`, `../include/boot_info.hpp`, `spinlock.hpp`), sem qualquer header libc/STL.
  - Uso de `static constexpr uint64_t U64_MAX = ~0ULL;` elimina dependência de `<cstdint>`/`UINT64_MAX`.
  - Compila com 0 erros e 0 warnings em `g++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow -Wundef`.
  - `global_pmm()` usa `static constinit PhysicalMemoryManager instance{};` e o assembly `-O2` confirma ausência total de `__cxa_guard_acquire`/`__cxa_atexit`.

---

### 5. Regressões e Desalinhamento com `kernel/mm.hpp` e `include/boot_info.hpp`

#### [P0-CRITICO] Colisão direta de memória física entre `PhysicalMemoryManager::init_from_boot_info()` e `MemoryManager::init()` (`kernel/mm.hpp`)
- **Localização:** `kernel/pmm.hpp:147-281` vs. `kernel/mm.hpp:21-83`
- **Cenário de ataque/falha:** Ambas as funções percorrem `BootInfo::regions[]`, aplicam exatamente as mesmas 7 faixas de exclusão e selecionam o **mesmo** maior bloco livre `[best_base, best_base + best_len)`. Durante a convivência do novo PMM com `MemoryManager` (que atualmente sustenta o `KHeap` e subsistemas legados do GiraOS), chamar ambos sobre o mesmo `BootInfo` faz com que `pmm` e `mm` reivindiquem a **mesma arena física**. Como `pmm::init_raw` escreve seus bitmaps e `refcounts_` logo no início de `best_base` (`L90-113`), ele sobrescreve o início do heap do `MemoryManager`, e cada `mm.alloc()` subsequente corrompe os metadados do PMM — resultando em corrupção silenciosa ou crash imediato no boot.
- **Correção recomendada:** Definir um contrato único de posse da RAM no boot: ou (a) `MemoryManager` deixa de chamar `init(boot_info)` e passa a receber sua arena via `pmm.alloc_contiguous(...)` + `mm.init_raw(...)`, ou (b) `pmm::init_from_boot_info` reserva explicitamente a faixa `[mm.heap_base(), mm.heap_base() + mm.heap_cap())` caso `MemoryManager` inicialize primeiro.

#### [P1-ALTO] Desalinhamentos com `kernel/mm.hpp` e `include/boot_info.hpp` (identity-map fixo, `kernel_image_size == 0`, `acpi_rsdp` cross-page, validação de `BootInfo::magic`)
- **Localização:** `kernel/pmm.hpp:159`, `kernel/pmm.hpp:180-183`, `kernel/pmm.hpp:212-215`, `kernel/pmm.hpp:269`, `kernel/pmm.hpp:279`
- **Cenário de ataque/falha:**
  1. **Identity-map rígido (`L279`):** `virt_base_` assume mapeamento 1:1 (`virt == best_base`) sem método para atualizar a base virtual após o VMM ativar paginação higher-half ou remover o identity map. Ao desmapear endereços baixos, o primeiro `alloc_frame` ou `free_frame` provocará Page Fault ao ler `alloc_bitmap_`.
  2. **`kernel_image_size == 0` (`L159`):** `kernel/mm.hpp:34` sempre exclui `[kernel_image_base, kernel_image_base + kernel_image_size + 0x10000ULL)`, mesmo quando `kernel_image_size == 0`. Em `pmm.hpp:159`, se `kernel_image_size == 0`, a exclusão do kernel é completamente pulada.
  3. **`acpi_rsdp` cruzando página (`L180-183`):** Exclui apenas 1 página alinhada (`[acpi_rsdp & ~0xFFF, +0x1000)`). Se a struct RSDP v2 (36 bytes) começar em offset `> 0xFDC`, sua cauda na página seguinte não fica protegida.
  4. **Limite mínimo divergente (`L269` vs `kernel/mm.hpp:78`):** `mm.hpp` exige `>= 4 MiB`; `pmm.hpp` aceita `>= 8 KiB` (2 páginas).
  5. **Ausência de validação de `BootInfo::magic` (`0x474952414F53454C`) e `r.efi_type`:** Confia cegamente em `info.region_count` e `r.usable` sem conferir o magic definido em `include/boot_info.hpp:173`.
- **Correção recomendada:** Validar `info.magic` (ou documentar exceção para testes sintéticos), proteger 2 páginas para `acpi_rsdp` quando `(acpi_rsdp & 0xFFF) + 36 > 0x1000`, alinhar tratamento de `kernel_image_size == 0` com `mm.hpp` quando `kernel_image_base != 0`, e prover um método `rebase_virt(void* new_virt_base)` para transição de paginação do VMM.

---

## Veredito da Rodada 1

**BLOQUEADO PARA MERGE (2 achados `P0-CRITICO` e 4 achados `P1-ALTO`).**
Corrigir prioritariamente:
1. O overflow em `kernel/pmm.hpp:260` (`pieces[p].start + (PAGE_SIZE - 1)`).
2. A estratégia de coexistência/posse de arena entre `pmm::init_from_boot_info` e `MemoryManager::init` (`kernel/mm.hpp`).
3. Os overflows em `kernel/pmm.hpp:160` (`kernel_image_size + 0x10000ULL`) e validação de wraparound de `virt_base` em `init_raw` (`L68-71`).
